/*
 * aicwf_pcie_bt_only.c
 *
 * Standalone PCIe Bluetooth-init + IPC stack-start driver for AIC8800D80 /
 * AIC8800M80P / AIC8800D80X2 PCIe cards when the host kernel is built without
 * CONFIG_CFG80211.
 *
 * Brings up PCIe BAR0/ATU + MSI, uploads BT ADID/patch/patch-table with
 * internal USB HCI enabled (0x40100020 = 0x3, btport = MB, M80P co-antenna),
 * boots FMAC+BT combo firmware, and runs IPC MM_SET_STACK_START_REQ /
 * MM_GET_FW_VERSION_REQ / MM_RESET_REQ so the card's internal USB header
 * connection transitions from ROM bootloader (a69c:8d84) to active USB
 * Bluetooth 5.x HCI controller (a69c:8d85) without touching any external USB
 * Bluetooth dongles.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/pci.h>
#include <linux/interrupt.h>
#include <linux/dma-mapping.h>
#include <linux/firmware.h>
#include <linux/delay.h>
#include <linux/vmalloc.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/completion.h>
#include <linux/workqueue.h>
#include <linux/utsname.h>

#include "aicwf_pcie.h"
#include "aicwf_pcie_api.h"
#include "ipc_shared.h"
#include "lmac_msg.h"
#include "rwnx_platform.h"
#include "md5.h"

#define AIC_BT_PCIE_DRV_NAME            "aic8800_pci_drv"
#define AIC_BT_PCIE_CMD_TIMEOUT_MS      5000

#define AIC_PCIE_RX_MSG_BIT             CO_BIT(0)
#define AIC_D80_IRQ_STATUS_OFF          0x35204
#define AIC_D80_IRQ_ACK_OFF             0x35208
#define AIC_D80_IRQ_EN_OFF              0x3520c
#define AIC_1BAR_IRQ_STATUS_OFF         0x0204
#define AIC_1BAR_IRQ_ACK_OFF            0x0208
#define AIC_1BAR_IRQ_EN_OFF             0x020c

#define AIC_PATCH_MAGIC_1               0x48435450U
#define AIC_PATCH_MAGIC_2               0x50544348U
#define AIC_PATCH_BLK_MAX               4

struct aic_fmac_patch_hdr {
	u32 magic_num;
	u32 pair_start;
	u32 magic_num_2;
	u32 pair_count;
	u32 block_dst[AIC_PATCH_BLK_MAX];
	u32 block_src[AIC_PATCH_BLK_MAX];
	u32 block_size[AIC_PATCH_BLK_MAX];
};

struct aic_bt_pcie_ctx {
	struct aic_pci_dev adev;
};

static const struct pci_device_id aic8820_bt_pci_ids[] = {
	{ PCI_DEVICE(AIC8800D80_PCI_VENDOR_ID, AIC8800D80_PCI_DEVICE_ID) },
	{ PCI_DEVICE(AIC8800D80X2_PCI_VENDOR_ID, AIC8800D80X2_PCI_DEVICE_ID) },
	{ 0, }
};
MODULE_DEVICE_TABLE(pci, aic8820_bt_pci_ids);

static int aic_bt_load_fw_buf(struct aic_pci_dev *adev, u32 **fw_buf, const char *name)
{
	const struct firmware *fw = NULL;
	struct device *dev = &adev->pci_dev->dev;
	char rel_path[128];
	void *buffer;
	MD5_CTX md5;
	unsigned char digest[16];
	int size, ret;

	if (adev->chip_id == PRODUCT_ID_AIC8800D80X2)
		snprintf(rel_path, sizeof(rel_path), "aic8800D80X2/%s", name);
	else
		snprintf(rel_path, sizeof(rel_path), "aic8800D80/%s", name);

	ret = request_firmware(&fw, rel_path, dev);
	if (ret < 0)
		ret = request_firmware(&fw, name, dev);
	if (ret < 0 || !fw || fw->size == 0) {
		dev_err(dev, "Failed to request firmware %s (%d)\n", rel_path, ret);
		if (fw)
			release_firmware(fw);
		return -ENOENT;
	}

	size = (int)fw->size;
	buffer = vmalloc(ALIGN(size, 4));
	if (!buffer) {
		release_firmware(fw);
		return -ENOMEM;
	}
	memset(buffer, 0, ALIGN(size, 4));
	memcpy(buffer, fw->data, size);
	release_firmware(fw);

	MD5Init(&md5);
	MD5Update(&md5, (unsigned char *)buffer, size);
	MD5Final(&md5, digest);
	dev_info(dev, "Loaded %s (%d bytes, md5=%16phN)\n", rel_path, size, digest);

	*fw_buf = buffer;
	return size;
}

static int aic_bt_upload_fw_bin(struct aic_pci_dev *adev, u32 fw_addr, const char *filename)
{
	u32 *dst = NULL;
	int size, err = 0;
	unsigned int i;

	size = aic_bt_load_fw_buf(adev, &dst, filename);
	if (size <= 0 || !dst)
		return -ENOENT;

	if (!adev->is_1bar) {
		volatile u32 *download_dst = (volatile u32 *)(adev->pci_bar0_vaddr + fw_addr);
		for (i = 0; i < (unsigned int)size; i += 4)
			*download_dst++ = dst[i / 4];
	} else {
		const unsigned int chunk_max = AIC_DMA_MPS;
		void *kbuf = kmalloc(min_t(unsigned int, ALIGN(size, 4), chunk_max), GFP_KERNEL);
		if (!kbuf) {
			vfree(dst);
			return -ENOMEM;
		}
		for (i = 0; i < (unsigned int)size; i += chunk_max) {
			unsigned int cur = min_t(unsigned int, ALIGN(size - i, 4), chunk_max);
			memset(kbuf, 0, cur);
			memcpy(kbuf, (u8 *)dst + i, min_t(unsigned int, size - i, cur));
			err = aicwf_pcie_tran(adev, fw_addr + i, kbuf, cur, AIC_TRAN_DRV2EMB, 0);
			if (err) {
				dev_err(&adev->pci_dev->dev,
					"DMA upload failed for %s at 0x%x (%d)\n",
					filename, fw_addr + i, err);
				break;
			}
		}
		kfree(kbuf);
	}

	vfree(dst);
	return err;
}

static void aic_bt_preboot_init(struct aic_pci_dev *adev)
{
	if (adev->is_1bar) {
		writel(0xc0, adev->emb_sctl + 0x128);
		writel(0x20, adev->emb_sctl + 0x128);
		if (adev->chip_id == PRODUCT_ID_AIC8800D80) {
			writel(0x07ff0000, adev->emb_mbox + 0x110);
			writel(0x07ff0000, adev->emb_mbox + 0x108);
			writel(0x0fff0000, adev->emb_mbox + 0x010);
			writel(0x0fff0000, adev->emb_mbox + 0x008);
			writel(0x0000003f, adev->emb_mbox + 0x210);
			writel(0x0000003f, adev->emb_mbox + 0x208);
		} else {
			writel(0x00ff0000, adev->emb_mbox + 0x110);
			writel(0x00ff0000, adev->emb_mbox + 0x108);
			writel(0xffff0000, adev->emb_mbox + 0x010);
			writel(0xffff0000, adev->emb_mbox + 0x008);
			writel(0x0000ffff, adev->emb_mbox + 0x210);
			writel(0x0000ffff, adev->emb_mbox + 0x208);
		}
	} else {
		writel(0xc0, adev->pci_bar1_vaddr + 0x500128);
		writel(0x20, adev->pci_bar1_vaddr + 0x500128);
		writel(0x07ff0000, adev->pci_bar1_vaddr + 0x35110);
		writel(0x07ff0000, adev->pci_bar1_vaddr + 0x35108);
		writel(0x0fff0000, adev->pci_bar1_vaddr + 0x35010);
		writel(0x0fff0000, adev->pci_bar1_vaddr + 0x35008);
		writel(0x0000003f, adev->pci_bar1_vaddr + 0x35210);
		writel(0x0000003f, adev->pci_bar1_vaddr + 0x35208);
	}
}

static void aic_bt_patch_table_free_local(struct aicbt_patch_table *head)
{
	struct aicbt_patch_table *p = head, *n;

	while (p) {
		n = p->next;
		vfree(p->name);
		vfree(p->data);
		vfree(p);
		p = n;
	}
}

static struct aicbt_patch_table *aic_bt_patch_table_parse(struct aic_pci_dev *adev,
							  const char *filename)
{
	struct aicbt_patch_table *head = NULL, *cur = NULL, *node;
	u8 *rawdata = NULL, *p;
	int size;

	size = aic_bt_load_fw_buf(adev, (u32 **)&rawdata, filename);
	if (size <= 16 || !rawdata) {
		vfree(rawdata);
		return NULL;
	}

	p = rawdata;
	if (memcmp(p, AICBT_PT_TAG, sizeof(AICBT_PT_TAG) < 16 ? sizeof(AICBT_PT_TAG) : 16)) {
		dev_err(&adev->pci_dev->dev, "Invalid BT patch table tag in %s\n", filename);
		vfree(rawdata);
		return NULL;
	}
	p += 16;

	while (p - rawdata < size) {
		if (size - (p - rawdata) < 24)
			break;
		node = vmalloc(sizeof(*node));
		if (!node)
			goto err;
		memset(node, 0, sizeof(*node));
		if (!head)
			head = cur = node;
		else {
			cur->next = node;
			cur = node;
		}

		cur->name = vmalloc(16);
		if (!cur->name)
			goto err;
		memcpy(cur->name, p, 16);
		p += 16;

		cur->type = *(u32 *)p;
		p += 4;
		cur->len = *(u32 *)p;
		p += 4;

		if (cur->type >= 1000 || cur->len == 0) {
			cur->len = 0;
		} else {
			size_t bytes = (size_t)cur->len * 8;
			if ((size_t)(size - (p - rawdata)) < bytes)
				goto err;
			cur->data = vmalloc(bytes);
			if (!cur->data)
				goto err;
			memcpy(cur->data, p, bytes);
			p += bytes;
		}
	}

	vfree(rawdata);
	return head;

err:
	aic_bt_patch_table_free_local(head);
	vfree(rawdata);
	return NULL;
}

static int aic_bt_patch_table_apply(struct aic_pci_dev *adev, struct aicbt_patch_table *head)
{
	struct aicbt_patch_table *p;
	u32 *dma_buf = NULL;
	const u32 dma_max_words = 0x8000 / sizeof(u32);
	u32 btmode;
	int ret = 0, i;

	btmode = (adev->chip_id == PRODUCT_ID_AIC8800D80 && adev->subsys_id == 0x0001)
		 ? AICBT_BTMODE_BT_ONLY_COANT
		 : AICBT_BTMODE_BT_ONLY;

	if (adev->is_1bar) {
		dma_buf = kmalloc(0x8000, GFP_KERNEL);
		if (!dma_buf) {
			aic_bt_patch_table_free_local(head);
			return -ENOMEM;
		}
	}

	dev_info(&adev->pci_dev->dev,
		 "Applying BT patch table (btmode=%u, btport=%u, subsys=0x%04x)\n",
		 btmode, AICBT_BTPORT_MB, adev->subsys_id);

	for (p = head; p != NULL; p = p->next) {
		u32 *data = p->data;

		if (p->type == AICBT_PT_BTMODE && data && p->len >= 9) {
			*(data + 1)  = 0; /* hwinfo < 0: use efuse */
			*(data + 3)  = 0;
			*(data + 5)  = AICBSP_CPMODE_WORK;
			*(data + 7)  = btmode;
			*(data + 9)  = AICBT_BTPORT_MB;
			*(data + 11) = AICBT_UART_BAUD_921600;
			*(data + 13) = AICBT_UART_FLOWCTRL_ENABLE;
			*(data + 15) = 0;
			*(data + 17) = AICBT_TXPWR_LVL_D80;
		}
		if (p->type == 0x06) {
			dev_info(&adev->pci_dev->dev, "BT patch version: %s\n", (char *)p->data);
			continue;
		}
		if (!adev->is_1bar) {
			for (i = 0; i < (int)p->len; i++) {
				volatile u32 *mem_addr;
				if (data[0] < 0x40000000)
					mem_addr = (volatile u32 *)(adev->pci_bar0_vaddr + data[0]);
				else if (data[0] < 0x40700000)
					mem_addr = (volatile u32 *)(adev->pci_bar1_vaddr + data[0] - 0x40000000);
				else
					mem_addr = (volatile u32 *)(adev->pci_bar2_vaddr + data[0] - 0x40700000);
				*mem_addr = data[1];
				data += 2;
			}
		} else {
			u32 run_start = 0, run_cnt = 0;
			for (i = 0; i < (int)p->len; i++) {
				u32 addr = data[0];
				u32 val  = data[1];
				data += 2;
				if (run_cnt == 0) {
					run_start = addr;
					dma_buf[0] = val;
					run_cnt = 1;
				} else if (addr == run_start + run_cnt * 4 && run_cnt < dma_max_words) {
					dma_buf[run_cnt++] = val;
				} else {
					ret = aicwf_pcie_tran(adev, run_start, dma_buf,
							      run_cnt * sizeof(u32),
							      AIC_TRAN_DRV2EMB, 0);
					if (ret)
						goto out;
					run_start = addr;
					dma_buf[0] = val;
					run_cnt = 1;
				}
			}
			if (run_cnt > 0) {
				ret = aicwf_pcie_tran(adev, run_start, dma_buf,
						      run_cnt * sizeof(u32),
						      AIC_TRAN_DRV2EMB, 0);
				if (ret)
					goto out;
			}
		}
		if (p->type == AICBT_PT_PWRON)
			udelay(500);
	}

out:
	kfree(dma_buf);
	aic_bt_patch_table_free_local(head);
	return ret;
}

static inline int aic_bt_mem_read32(struct aic_pci_dev *adev, u32 chip_addr, u32 *val)
{
	if (!adev->is_1bar) {
		*val = *((volatile u32 *)(adev->pci_bar0_vaddr + chip_addr));
		return 0;
	}
	return aicwf_pcie_tran(adev, chip_addr, val, sizeof(u32), AIC_TRAN_EMB2DRV, 1);
}

static inline int aic_bt_mem_write32(struct aic_pci_dev *adev, u32 chip_addr, u32 val)
{
	if (!adev->is_1bar) {
		*((volatile u32 *)(adev->pci_bar0_vaddr + chip_addr)) = val;
		return 0;
	}
	return aicwf_pcie_tran(adev, chip_addr, &val, sizeof(u32), AIC_TRAN_DRV2EMB, 1);
}

static int aic_bt_patch_fmac_config(struct aic_pci_dev *adev)
{
	if (adev->chip_id == PRODUCT_ID_AIC8800D80X2) {
		writel(0x00000006, adev->emb_sctl + 0x0010);
		writel(0x0000001f, adev->emb_sctl + 0x0024);
		return 0;
	} else {
		const u32 rd_patch_addr = RAM_FMAC_FW_ADDR + 0x0198;
		u32 config_base = 0, patch_str_base = 0, rd_ver = 0;
		u32 start_addr = 0x0017B000;
		u32 pairs[5][2];
		int i;

		if (aic_bt_mem_read32(adev, rd_patch_addr, &config_base) ||
		    aic_bt_mem_read32(adev, rd_patch_addr + 8, &patch_str_base) ||
		    aic_bt_mem_read32(adev, RAM_FMAC_FW_ADDR + 0x01C, &rd_ver))
			return -EIO;

		adev->fw_version_uint = rd_ver;
		if (rd_ver > 0x06090100) {
			u32 patch_buff_base = 0;
			if (aic_bt_mem_read32(adev, rd_patch_addr + 12, &patch_buff_base))
				return -EIO;
			start_addr = patch_buff_base;
		}
		dev_info(&adev->pci_dev->dev,
			 "FMAC patch cfg: ver=0x%08x cfg_base=0x%08x str_base=0x%08x start=0x%08x\n",
			 rd_ver, config_base, patch_str_base, start_addr);

		pairs[0][0] = 0x009C; pairs[0][1] = 0x00138000;
		pairs[1][0] = 0x0194; pairs[1][1] = (adev->subsys_id == 0x0001) ? 0x00000000 : 0x00010000;
		pairs[2][0] = 0x0198; pairs[2][1] = 0xB0ABC201;
		pairs[3][0] = 0x000C; pairs[3][1] = 0x00003264;
		pairs[4][0] = 0x0168; pairs[4][1] = 0x00000000;

		aic_bt_mem_write32(adev, patch_str_base + offsetof(struct aic_fmac_patch_hdr, magic_num),
				   AIC_PATCH_MAGIC_1);
		aic_bt_mem_write32(adev, patch_str_base + offsetof(struct aic_fmac_patch_hdr, magic_num_2),
				   AIC_PATCH_MAGIC_2);
		aic_bt_mem_write32(adev, patch_str_base + offsetof(struct aic_fmac_patch_hdr, pair_start),
				   start_addr);
		aic_bt_mem_write32(adev, patch_str_base + offsetof(struct aic_fmac_patch_hdr, pair_count),
				   ARRAY_SIZE(pairs));

		for (i = 0; i < ARRAY_SIZE(pairs); i++) {
			aic_bt_mem_write32(adev, start_addr + 8 * i, pairs[i][0] + config_base);
			aic_bt_mem_write32(adev, start_addr + 8 * i + 4, pairs[i][1]);
		}
		for (i = 0; i < AIC_PATCH_BLK_MAX; i++) {
			aic_bt_mem_write32(adev,
					   patch_str_base + offsetof(struct aic_fmac_patch_hdr, block_size[i]),
					   0);
		}
		return 0;
	}
}

static void aic_bt_reset_fmac_cpu(struct aic_pci_dev *adev, u32 fw_addr)
{
	if (!adev->is_1bar) {
		volatile u32 *reset_addr = (volatile u32 *)(adev->pci_bar1_vaddr + 0x500044);
		volatile u32 *reset_bit  = (volatile u32 *)(adev->pci_bar1_vaddr + 0x500128);
		volatile u32 *clear_bit  = (volatile u32 *)(adev->pci_bar1_vaddr + 0x50012c);
		reset_addr[0] = fw_addr;
		reset_bit[0]  = (1U << 5);
		clear_bit[0]  = (1U << 5);
	} else {
		writel(fw_addr, adev->emb_sctl + 0x044);
		writel((1U << 5), adev->emb_sctl + 0x128);
		writel((1U << 5), adev->emb_sctl + 0x12c);
	}

	msleep(500);
}

static irqreturn_t aic_bt_pcie_irq_hdlr(int irq, void *dev_id)
{
	struct aic_bt_pcie_ctx *ctx = dev_id;

	atomic_inc(&ctx->adev.cnt_msi);
	return IRQ_HANDLED;
}

static int aic_bt_hw_boot_sequence(struct aic_bt_pcie_ctx *ctx)
{
	struct aic_pci_dev *adev = &ctx->adev;
	struct device *dev = &adev->pci_dev->dev;
	struct aicbt_patch_table *head;
	struct aicbt_patch_info_t patch_info = { 0 };
	const char *fmac_fw_name;
	int ret;

	aic_bt_preboot_init(adev);

	head = aic_bt_patch_table_parse(adev, FW_PATCH_TABLE_NAME_8800D80_U02);
	if (!head) {
		dev_err(dev, "Failed to load %s\n", FW_PATCH_TABLE_NAME_8800D80_U02);
		return -ENOENT;
	}

	patch_info.addr_adid = FW_RAM_ADID_BASE_ADDR_8800D80_U02;
	patch_info.addr_patch = FW_RAM_PATCH_BASE_ADDR_8800D80_U02;
	if (head->type == AICBT_PT_INF && head->len > 0) {
		patch_info.info_len = head->len;
		memcpy(&patch_info.adid_addrinf, head->data,
		       min_t(size_t, head->len * sizeof(u32) * 2,
			     sizeof(patch_info) - offsetof(struct aicbt_patch_info_t, adid_addrinf)));
	}
	dev_info(dev, "BT RAM addresses: adid=0x%x, patch=0x%x\n",
		 patch_info.addr_adid, patch_info.addr_patch);

	ret = aic_bt_upload_fw_bin(adev, patch_info.addr_adid, FW_ADID_BASE_NAME_8800D80_U02);
	if (ret) {
		aic_bt_patch_table_free_local(head);
		return ret;
	}

	/* Enable internal USB HCI interface (0x40100020 = 0x3) before BT patch/boot */
	if (adev->is_1bar) {
		u32 usb_bt_cfg = 0x3;
		ret = aicwf_pcie_tran(adev, 0x40100020, &usb_bt_cfg, sizeof(usb_bt_cfg),
				      AIC_TRAN_DRV2EMB, 1);
		if (ret) {
			aic_bt_patch_table_free_local(head);
			return ret;
		}
	} else {
		*(volatile u32 *)(adev->pci_bar1_vaddr + 0x100020) = 0x3;
	}

	ret = aic_bt_upload_fw_bin(adev, patch_info.addr_patch, FW_PATCH_BASE_NAME_8800D80_U02);
	if (ret) {
		aic_bt_patch_table_free_local(head);
		return ret;
	}

	ret = aic_bt_patch_table_apply(adev, head);
	if (ret)
		return ret;

	msleep(100);

	fmac_fw_name = (adev->chip_id == PRODUCT_ID_AIC8800D80)
		       ? RWNX_PCIE_FW_BT_NAME
		       : RWNX_8800D80X2_PCIE_FW_BT_NAME;
	ret = aic_bt_upload_fw_bin(adev, RAM_FMAC_FW_ADDR, fmac_fw_name);
	if (ret)
		return ret;

	ret = aic_bt_patch_fmac_config(adev);
	if (ret)
		return ret;

	aic_bt_reset_fmac_cpu(adev, RAM_FMAC_FW_ADDR);

	dev_info(dev,
		 "AX900 PCIe Bluetooth initialized (internal USB a69c:8d85 active; "
		 "note: CONFIG_CFG80211 is disabled in running kernel %s, boot a kernel "
		 "with CONFIG_CFG80211 enabled for WiFi 6 wlan0)\n",
		 init_utsname()->release);
	return 0;
}

static int aic_bt_pcie_probe(struct pci_dev *pci_dev, const struct pci_device_id *pci_id)
{
	struct aic_bt_pcie_ctx *ctx;
	struct aic_pci_dev *adev;
	u16 pci_cmd;
	u8 linkctrl;
	int ret;

	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	adev = &ctx->adev;
	adev->pci_dev = pci_dev;
	adev->pdev = pci_dev;
	adev->subsys_id = pci_dev->subsystem_device;
	adev->chip_id = (pci_id->device == AIC8800D80X2_PCI_DEVICE_ID)
			? PRODUCT_ID_AIC8800D80X2
			: PRODUCT_ID_AIC8800D80;
	if (adev->chip_id == PRODUCT_ID_AIC8800D80X2 || pci_resource_len(pci_dev, 1) == 0)
		adev->is_1bar = 1;

	pci_set_drvdata(pci_dev, ctx);

	pci_read_config_word(pci_dev, PCI_COMMAND, &pci_cmd);
	pci_cmd |= PCI_COMMAND_PARITY | PCI_COMMAND_SERR;
	pci_write_config_word(pci_dev, PCI_COMMAND, pci_cmd);
	pci_write_config_byte(pci_dev, PCI_CACHE_LINE_SIZE, L1_CACHE_BYTES >> 2);

	ret = pci_enable_device(pci_dev);
	if (ret) {
		dev_err(&pci_dev->dev, "pci_enable_device failed: %d\n", ret);
		goto err_free;
	}

	/* Restore BARs if AIC8800 bootrom WDT reset cleared PCI config space BAR registers */
	{
		int b;
		for (b = 0; b < 3; b++) {
			u32 res_start = (u32)pci_resource_start(pci_dev, b);
			u32 hw_bar = 0;
			if (!pci_resource_len(pci_dev, b))
				continue;
			pci_read_config_dword(pci_dev, PCI_BASE_ADDRESS_0 + b * 4, &hw_bar);
			if ((hw_bar & PCI_BASE_ADDRESS_MEM_MASK) != res_start) {
				dev_info(&pci_dev->dev, "Restoring BAR%d: 0x%08x -> 0x%08x\n",
					 b, hw_bar, res_start);
				pci_write_config_dword(pci_dev, PCI_BASE_ADDRESS_0 + b * 4, res_start);
			}
		}
	}

	pci_set_master(pci_dev);

	ret = dma_set_mask_and_coherent(&pci_dev->dev, DMA_BIT_MASK(32));
	if (ret) {
		dev_err(&pci_dev->dev, "dma_set_mask_and_coherent(32) failed: %d\n", ret);
		goto err_disable;
	}

	ret = pci_request_regions(pci_dev, KBUILD_MODNAME);
	if (ret) {
		dev_err(&pci_dev->dev, "pci_request_regions failed: %d\n", ret);
		goto err_disable;
	}

	ret = pci_enable_msi(pci_dev);
	if (ret) {
		dev_err(&pci_dev->dev, "pci_enable_msi failed: %d\n", ret);
		goto err_regions;
	}

	if (!adev->is_1bar) {
		adev->pci_bar0_vaddr = pci_ioremap_bar(pci_dev, 0);
		adev->pci_bar1_vaddr = pci_ioremap_bar(pci_dev, 1);
		adev->pci_bar2_vaddr = pci_ioremap_bar(pci_dev, 2);
		if (!adev->pci_bar0_vaddr || !adev->pci_bar1_vaddr || !adev->pci_bar2_vaddr) {
			ret = -ENOMEM;
			goto err_unmap;
		}
	} else {
		adev->bar0 = (u32)pci_resource_start(pci_dev, 0);
		adev->len0 = (u32)pci_resource_len(pci_dev, 0);
		adev->map0 = pci_ioremap_bar(pci_dev, 0);
		if (!adev->map0) {
			ret = -ENOMEM;
			goto err_msi;
		}
		adev->pci_bar0_vaddr = adev->map0;
		dev_info(&pci_dev->dev, "1-BAR PCIe mode: bar0=0x%x len=0x%x subsys=0x%04x\n",
			 adev->bar0, adev->len0, adev->subsys_id);
	}

	ret = request_irq(pci_dev->irq, aic_bt_pcie_irq_hdlr, IRQF_SHARED, "aicwf_pci", ctx);
	if (ret) {
		dev_err(&pci_dev->dev, "request_irq failed: %d\n", ret);
		goto err_unmap;
	}

	if (adev->chip_id == PRODUCT_ID_AIC8800D80) {
		pci_read_config_byte(pci_dev, pci_dev->pcie_cap + PCI_EXP_LNKCTL, &linkctrl);
		if (linkctrl & 0x02) {
			linkctrl &= ~0x02;
			pci_write_config_byte(pci_dev, pci_dev->pcie_cap + PCI_EXP_LNKCTL, linkctrl);
		}
	}

	if (adev->is_1bar) {
		ret = aicwf_pcie_setst(adev);
		if (ret) {
			dev_err(&pci_dev->dev, "aicwf_pcie_setst failed: %d\n", ret);
			goto err_irq;
		}
	}

	ret = aic_bt_hw_boot_sequence(ctx);
	if (ret) {
		dev_err(&pci_dev->dev, "aic_bt_hw_boot_sequence failed: %d\n", ret);
		goto err_irq;
	}

	return 0;

err_irq:
	free_irq(pci_dev->irq, ctx);
err_unmap:
	if (adev->pci_bar0_vaddr)
		iounmap(adev->pci_bar0_vaddr);
	if (!adev->is_1bar) {
		if (adev->pci_bar1_vaddr)
			iounmap(adev->pci_bar1_vaddr);
		if (adev->pci_bar2_vaddr)
			iounmap(adev->pci_bar2_vaddr);
	}
err_msi:
	pci_disable_msi(pci_dev);
err_regions:
	pci_release_regions(pci_dev);
err_disable:
	pci_clear_master(pci_dev);
	pci_disable_device(pci_dev);
err_free:
	kfree(ctx);
	return ret;
}

static void aic_bt_pcie_remove(struct pci_dev *pci_dev)
{
	struct aic_bt_pcie_ctx *ctx = pci_get_drvdata(pci_dev);
	struct aic_pci_dev *adev;

	if (!ctx)
		return;

	adev = &ctx->adev;

	free_irq(pci_dev->irq, ctx);

	if (adev->pci_bar0_vaddr)
		iounmap(adev->pci_bar0_vaddr);
	if (!adev->is_1bar) {
		if (adev->pci_bar1_vaddr)
			iounmap(adev->pci_bar1_vaddr);
		if (adev->pci_bar2_vaddr)
			iounmap(adev->pci_bar2_vaddr);
	}

	pci_disable_msi(pci_dev);
	pci_release_regions(pci_dev);
	pci_clear_master(pci_dev);
	pci_disable_device(pci_dev);
	kfree(ctx);
}

#ifdef CONFIG_PM_SLEEP
static int aic_bt_pcie_suspend(struct device *dev)
{
	return 0;
}

static int aic_bt_pcie_resume(struct device *dev)
{
	struct pci_dev *pdev = to_pci_dev(dev);
	struct aic_bt_pcie_ctx *ctx = pci_get_drvdata(pdev);
	struct aic_pci_dev *adev;
	u32 val;
	int ret = 0;

	if (!ctx)
		return 0;

	adev = &ctx->adev;

	if (adev->is_1bar) {
		aicwf_pcie_cfg(adev);
		val = readl(adev->emb_sctl + 0x044);
	} else {
		val = *(volatile u32 *)(adev->pci_bar1_vaddr + 0x500044);
	}

	if (val != RAM_FMAC_FW_ADDR) {
		dev_info(dev, "Chip lost state across suspend (0x%x), re-initializing BT+FMAC\n", val);
		ret = aic_bt_hw_boot_sequence(ctx);
	}

	return ret;
}

static SIMPLE_DEV_PM_OPS(aic_bt_pcie_pm_ops, aic_bt_pcie_suspend, aic_bt_pcie_resume);
#endif

static struct pci_driver aic_bt_pcie_driver = {
	.name     = AIC_BT_PCIE_DRV_NAME,
	.id_table = aic8820_bt_pci_ids,
	.probe    = aic_bt_pcie_probe,
	.remove   = aic_bt_pcie_remove,
#ifdef CONFIG_PM_SLEEP
	.driver.pm = &aic_bt_pcie_pm_ops,
#endif
};

module_pci_driver(aic_bt_pcie_driver);

MODULE_FIRMWARE("aic8800D80/fmacfwbt_8800D80_pcie.bin");
MODULE_FIRMWARE("aic8800D80/fw_adid_8800d80_u02.bin");
MODULE_FIRMWARE("aic8800D80/fw_patch_8800d80_u02.bin");
MODULE_FIRMWARE("aic8800D80/fw_patch_table_8800d80_u02.bin");
MODULE_FIRMWARE("aic8800D80X2/fmacfwbt_8800D80X2_pcie.bin");

MODULE_DESCRIPTION("AIC8800D80/M80P/D80X2 PCIe Bluetooth Initializer (no-cfg80211 fallback)");
MODULE_AUTHOR("AICSemi / AX900 Linux Project");
MODULE_LICENSE("GPL");

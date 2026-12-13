#include <linux/init.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/delay.h>
#include <asm/delay.h>
#include "aicwf_pcie_api.h"


void aicwf_pcie_cfg_x(struct aic_pci_dev *adev, u32 addr, u32 wr)
{
	//u32  rd, bk;
	//pci_read_config_dword (adev->pdev, addr, &rd);
	pci_write_config_dword(adev->pdev, addr,  wr);
	//pci_read_config_dword (adev->pdev, addr, &bk);
    //LOG_INFO("w %08x %08x, %08x -> %08x", addr, wr, rd, bk);
}

static void aic_pcie_map_set(struct aic_pci_dev *adev, u8 idx, u32 base, u32 limt, u32 addr)
{
    u32 bar0 ;
    // set aic pcie map table, tbl[idx] map [base] to [addr] in [limt] on bar0
    LOG_INFO("map %d: %04x~%04x -> %08x", idx, base, limt, addr);
    bar0 = adev->bar0;
    aicwf_pcie_cfg_x(adev, 0x900, 0x80000000 + idx);
    aicwf_pcie_cfg_x(adev, 0x90C, bar0 + base);
    aicwf_pcie_cfg_x(adev, 0x910, 0);
    aicwf_pcie_cfg_x(adev, 0x914, bar0 + limt);
    aicwf_pcie_cfg_x(adev, 0x918, addr);
    aicwf_pcie_cfg_x(adev, 0x91C, 0);
    aicwf_pcie_cfg_x(adev, 0x904, 0);
    aicwf_pcie_cfg_x(adev, 0x908, 0x80000000);
}

void aicwf_pcie_cfg(struct aic_pci_dev *adev)
{
    u32 shrm_base, shrm_limt, shrm_addr;
    u32 bar0_hw = 0;
    u16 cmd = 0;

    /* Ensure hardware BAR0 & Memory/BusMaster bits are programmed even if chip WDT reset */
    pci_read_config_dword(adev->pdev, PCI_BASE_ADDRESS_0, &bar0_hw);
    if ((bar0_hw & PCI_BASE_ADDRESS_MEM_MASK) != adev->bar0) {
        LOG_INFO("restoring BAR0: hw=0x%08x -> 0x%08x\n", bar0_hw, adev->bar0);
        pci_write_config_dword(adev->pdev, PCI_BASE_ADDRESS_0, adev->bar0);
    }
    pci_read_config_word(adev->pdev, PCI_COMMAND, &cmd);
    if ((cmd & (PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER)) !=
        (PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER)) {
        pci_write_config_word(adev->pdev, PCI_COMMAND,
                              cmd | PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER);
    }

    //1. aic pcie config
    //# set 0 <linkctl clkreq en>, <aspm l1>, <aspm l1.1>, <aspm l1.2>
    pcie_capability_clear_word(adev->pdev, PCI_EXP_LNKCTL,
                               PCI_EXP_LNKCTL_CLKREQ_EN | PCI_EXP_LNKCTL_ASPM_L1);
    pcie_capability_clear_word(adev->pdev, PCI_L1SS_CTL1 , PCI_L1SS_CTL1_ASPM_L1_1 );
    pcie_capability_clear_word(adev->pdev, PCI_L1SS_CTL1 , PCI_L1SS_CTL1_ASPM_L1_2 );

    if (adev->chip_id == PRODUCT_ID_AIC8800D80) {
        shrm_base = AIC_D80_MAP_SHRM_BASE;
        shrm_limt = AIC_D80_MAP_SHRM_LIMT;
        shrm_addr = AIC_D80_MAP_SHRM_ADDR;
    } else {
        shrm_base = AIC_MAP_SHRM_BASE;
        shrm_limt = AIC_MAP_SHRM_LIMT;
        shrm_addr = AIC_MAP_SHRM_ADDR;
    }

    //2. mmap aic chip domains
    LOG_INFO("host dma\n");
    aic_pcie_map_set(adev, 0, AIC_MAP_HDMA_BASE, AIC_MAP_HDMA_LIMT, AIC_MAP_HDMA_ADDR);
    LOG_INFO("top pcie\n");
    aic_pcie_map_set(adev, 1, AIC_MAP_TPCI_BASE, AIC_MAP_TPCI_LIMT, AIC_MAP_TPCI_ADDR);
    LOG_INFO("mail box\n");
    aic_pcie_map_set(adev, 2, AIC_MAP_MBOX_BASE, AIC_MAP_MBOX_LIMT, AIC_MAP_MBOX_ADDR);
    LOG_INFO("cpu sys\n");
    aic_pcie_map_set(adev, 3, AIC_MAP_SCTL_BASE, AIC_MAP_SCTL_LIMT, AIC_MAP_SCTL_ADDR);
    LOG_INFO("share mem\n");
    aic_pcie_map_set(adev, 4, shrm_base, shrm_limt, shrm_addr);

    adev->emb_hdma = adev->map0 + AIC_MAP_HDMA_BASE;
    adev->emb_tpci = adev->map0 + AIC_MAP_TPCI_BASE;
    adev->emb_mbox = adev->map0 + AIC_MAP_MBOX_BASE;
    adev->emb_sctl = adev->map0 + AIC_MAP_SCTL_BASE;
    adev->emb_shrm = adev->map0 + shrm_base;

    atomic_set(&adev->cnt_msi, 0);
}

int aicwf_pcie_dma(struct aic_pci_dev *adev, u32 dst, u32 src, u32 size, u8 dir)
{
    //> aic pcie dma api
    //! CAUTION USAGE: YOU SHOULD ONLY CALL FOR INITIALIZE(BEFORE FIRMWARE RUNNING)

    volatile struct aicdma *adma;
    u32 k, max_loops, rd, root_off, lli_off;
    u32 shrm_addr, shrm_dma_off;
    u16 num = 0, ctrl, lli_old, lli_tar;

    shrm_addr = (adev->chip_id == PRODUCT_ID_AIC8800D80) ?
                AIC_D80_MAP_SHRM_ADDR : AIC_MAP_SHRM_ADDR;
    shrm_dma_off = (adev->chip_id == PRODUCT_ID_AIC8800D80) ?
                   AIC_D80_MAP_SHRM_DMA_OFF : AIC_MAP_SHRM_DMA_OFF;

    adma = (volatile struct aicdma *)(adev->emb_shrm + shrm_dma_off);

    ctrl = 0x1F;    // count_en=1, count_no=F

    while (size > AIC_DMA_MPS)
    {
        num++;

        writel(src, &adma->src);
        writel(dst, &adma->dst);
        writel(AIC_DMA_MPS | (ctrl << 16), &adma->misc);
        writel(shrm_addr + shrm_dma_off + num * 16, &adma->next);

        src  += AIC_DMA_MPS;
        dst  += AIC_DMA_MPS;
        size -= AIC_DMA_MPS;
        adma += 1;
    }
    writel(src, &adma->src);
    writel(dst, &adma->dst);
    writel(size | (ctrl << 16), &adma->misc);
    writel(0, &adma->next);
    num++;

    root_off = (dir == AIC_TRAN_DRV2EMB) ? 0x08 : 0x00; // lli_root2 : lli_root0
    lli_off  = 0xBC;    // lli_counter15
    lli_old = readl(adev->emb_hdma + lli_off) & 0xffff;
    lli_tar = (lli_old + num) & 0xffff;
    wmb();
    writel(shrm_addr + shrm_dma_off, adev->emb_hdma + root_off);
    wmb();

    max_loops = 500 * (u32)num;
    for (k = 0; k < max_loops; k++) {
        udelay(20);
        rd = readl(adev->emb_hdma + lli_off) & 0xffff;
        if (rd == lli_tar)
            return 0;
    }

    LOG_WARN("    aic dma timeout: %08x -> %08x, lli_cnt %u -> %u (tar %u)\n",
             src, dst, lli_old, rd, lli_tar);
    return -1;
}

int aicwf_pcie_tran(struct aic_pci_dev *adev, u32 addr_emb, void *buf, u32 blen, u8 dir, u8 rem)
{
    //> transfer data for: driver <-> firmware dir=AIC_TRAN_DRV2EMB/AIC_TRAN_EMB2DRV
    //! CAUTION USAGE: YOU SHOULD ONLY CALL FOR INITIALIZE(BEFORE FIRMWARE RUNNING)
    // rem  : need re-malloc, 1: the <buf> can't be used for dma_map directly

    void *addr_cpu;
    dma_addr_t addr_dma;
    enum dma_data_direction dma_dir;
    struct device *dev;
    int ret;

    dma_dir = (dir == AIC_TRAN_DRV2EMB) ? DMA_TO_DEVICE : DMA_FROM_DEVICE;

    dev = &adev->pdev->dev;

    addr_cpu = buf;
    if (rem)
    {
        addr_cpu = kmalloc(blen, GFP_KERNEL);
        if (addr_cpu == NULL)
        {
            LOG_WARN("kmalloc for tran failed\n");
            return -1;
        }
        if (dir == AIC_TRAN_DRV2EMB)
            memcpy(addr_cpu, buf, blen);
    }

    // 2. dma map
    addr_dma = dma_map_single(dev, addr_cpu, blen, dma_dir);
    if (dma_mapping_error(dev, addr_dma))
    {
        if (rem)
            kfree(addr_cpu);
        LOG_WARN("dma_map_single for tran failed\n");
        return -2;
    }

    if (upper_32_bits(addr_dma)) {
        dma_unmap_single(dev, addr_dma, blen, dma_dir);
        if (rem)
            kfree(addr_cpu);
        LOG_ERROR("DMA address above 4GB: %pad\n", &addr_dma);
        return -3;
    }

    // 3. device transfer
    if (dir == AIC_TRAN_DRV2EMB)
    {
        ret = aicwf_pcie_dma(adev, addr_emb, (u32)addr_dma, blen, dir);
    }
    else
    {
        ret = aicwf_pcie_dma(adev, (u32)addr_dma, addr_emb, blen, dir);
        udelay(20);
        dma_sync_single_for_cpu(dev, addr_dma, blen, dma_dir);
        if (rem)
            memcpy(buf, addr_cpu, blen);
    }

    dma_unmap_single(dev, addr_dma, blen, dma_dir);
    if (rem)
        kfree(addr_cpu);
    return ret;
}

int aicwf_pcie_test_dma(struct aic_pci_dev *adev, u32 off, u16 wlen, u8 dir)
{
    void *addr_cpu;
    u32 addr_emb, shrm_addr;
    u8   *addr_emb_map;
    dma_addr_t addr_dma;
    enum dma_data_direction dma_dir;
    u32  blen, k;
    struct device *dev;
    u32  xref, xdut;
    int  ret;

    shrm_addr    = (adev->chip_id == PRODUCT_ID_AIC8800D80) ?
                   AIC_D80_MAP_SHRM_ADDR : AIC_MAP_SHRM_ADDR;
    addr_emb     = shrm_addr      + off;
    addr_emb_map = adev->emb_shrm + off;

    LOG_INFO("***** TEST TRANSFER DATA %s *****\n", (dir == AIC_TRAN_DRV2EMB) ? "drv2emb" : "emb2drv");

    dma_dir = (dir == AIC_TRAN_DRV2EMB) ? DMA_TO_DEVICE : DMA_FROM_DEVICE;

    dev = &adev->pdev->dev;

    blen = wlen*4;
    addr_cpu = kmalloc(blen, GFP_KERNEL);
    if(addr_cpu == NULL)
    {
        LOG_WARN("kmalloc for test failed\n");
        return -1;
    }

    // 1. prepare src data
    for(k=0; k<wlen; k++)
    {
        xref = (k | (k<<8) | (k<<16) | (k<<24));
        if(dir == AIC_TRAN_DRV2EMB)
            ((u32 *)addr_cpu)[k] = xref;
        else
            writel(xref, addr_emb_map + k*4);
    }
    wmb();

    // 2. dma map
    addr_dma = dma_map_single(dev, addr_cpu, blen, dma_dir);
    if(dma_mapping_error(dev, addr_dma))
    {
        kfree(addr_cpu);
        LOG_WARN("dma_map_single for test failed\n");
        return -2;
    }

    // 3. device transfer
    if(dir == AIC_TRAN_DRV2EMB)
    {
        ret = aicwf_pcie_dma(adev, addr_emb, (u32)addr_dma, blen, dir);
    }
    else
    {
        ret = aicwf_pcie_dma(adev, (u32)addr_dma, addr_emb, blen, dir);
        udelay(20);
        dma_sync_single_for_cpu(dev, addr_dma, blen, dma_dir);
    }

    // 4. verify transfer
    if(ret == 0)
    {
        for(k=0; k<wlen; k++)
        {
            xref = (k | (k<<8) | (k<<16) | (k<<24));

            xdut = (dir == AIC_TRAN_DRV2EMB) ? readl(addr_emb_map + k*4) : ((u32 *)addr_cpu)[k];
            if(xref != xdut)
            {
                LOG_WARN("FAIL itran[%x], %x, %x\n", k, xref, xdut);
                ret = -3;
                break;
            }
        }
    }

    dma_unmap_single(dev, addr_dma, blen, dma_dir);
    kfree(addr_cpu);
    return ret;
}

int aicwf_pcie_test_accs_emb(struct aic_pci_dev *adev)
{
    u8 *addr;
    u32 rd0, rd1, rd2;

    LOG_INFO("***** TEST ACCESS EMB *****");
    addr = adev->emb_hdma + 0xc0;  // [ 3:0] oft_readback_addr
    rd0 = readl(addr);
    writel(  0, addr); rd1 = readl(addr);
    writel( -1, addr); rd2 = readl(addr);
    writel(rd0, addr);
    LOG_INFO("\tTEST host dma: %08x, %08x, %08x", rd0, rd1, rd2);
    if((rd1 != 0) || (rd2 != 0xF))
    {
        LOG_ERROR("\tERROR");
        return -1;
    }

    addr = adev->emb_tpci + 0x0fc;  // [31:0] rg_reserved_3
    rd0 = readl(addr);
    writel(  0, addr); rd1 = readl(addr);
    writel( -1, addr); rd2 = readl(addr);
    writel(rd0, addr);
    LOG_INFO("\tTEST top pcie: %08x, %08x, %08x", rd0, rd1, rd2);
    if((rd1 != 0) || (rd2 !=  -1))
    {
        LOG_ERROR("\tERROR");
        return -2;
    }

    addr = adev->emb_mbox + 0x29c;  // [31:0] g1_comreg7
    rd0 = readl(addr);
    writel(  0, addr); rd1 = readl(addr);
    writel( -1, addr); rd2 = readl(addr);
    writel(rd0, addr);
    LOG_INFO("\tTEST mail box: %08x, %08x, %08x", rd0, rd1, rd2);
    if((rd1 != 0) || (rd2 !=  -1))
    {
        LOG_ERROR("\tERROR");
        return -3;
    }

    addr = adev->emb_sctl + 0x040;  // [15:0] tports_sel
    rd0 = readl(addr);
    writel(  0, addr); rd1 = readl(addr);
    writel( -1, addr); rd2 = readl(addr);
    writel(rd0, addr);
    LOG_INFO("\tTEST sys ctrl: %08x, %08x, %08x", rd0, rd1, rd2);
    if((rd1 != 0) || (rd2 != 0xFFFF))
    {
        LOG_ERROR("\tERROR");
        return -4;
    }

    addr = adev->emb_shrm + 0x7f0;  // [31:0] 0x1a07f0
    rd0 = readl(addr);
    writel(  0, addr); rd1 = readl(addr);
    writel( -1, addr); rd2 = readl(addr);
    writel(rd0, addr);
    LOG_INFO("\tTEST shar mem: %08x, %08x, %08x", rd0, rd1, rd2);
    if((rd1 != 0) || (rd2 != -1))
    {
        LOG_ERROR("\tERROR");
        return -5;
    }
    return 0;
}

int aicwf_pcie_test_msi(struct aic_pci_dev *adev)
{
    u8 *addr;
    u32 n, k;
    atomic_t *cnt = &adev->cnt_msi;

    LOG_INFO("***** TEST MSI by sw_msi *****");
    addr = adev->emb_tpci + 0xec;  // sw_msi set [11:0]
    writel(0xfff, addr);
    addr = adev->emb_tpci + 0x6c;  // sw_msi clr [27:16]
    writel(0xfff0000, addr);

    k = 0;
    do {// wait for msi irq
        k++;
#ifdef AIC_PCIE_API_DELAY
        mdelay(10);
#else
        msleep(1);
#endif
        n = atomic_read(cnt);
        LOG_INFO("    %d: msi cnt = %d", k, n);
    } while((n < 12) && (k < 10));
    if(n < 12)
    {
        LOG_WARN(" MSI IRQ num < MSI TRIG num");
    }

    LOG_INFO("***** TEST MSI by emb2app *****");
    addr = adev->emb_mbox + 0x300; // g1_emb2app set
    writel(0xffff, addr);
    addr = adev->emb_mbox + 0x208; // g1_emb2app clr
    writel(0xffff, addr);

    k = 0;
    do {// wait for msi irq
        k++;
#ifdef AIC_PCIE_API_DELAY
        mdelay(10);
#else
        msleep(1);
#endif
        n = atomic_read(cnt);
        LOG_INFO("    %d: msi cnt = %d", k, n);
    } while((n < 28) && (k < 10));
    if(n < 28)
    {
        LOG_WARN(" MSI IRQ num < MSI TRIG num");
        return -1;
    }
    return 0;
}

#if 0
irqreturn_t aic_pcie_irq_hdr(int irq, void *dev_id)
{
    //x disable_irq_nosync(irq);
    LOG_INFO("msi irq: %d", atomic_read(&adev->cnt_msi));
    atomic_inc(&adev->cnt_msi);
    //x enable_irq(irq);
    return IRQ_HANDLED;
}
#endif

int aicwf_pcie_setst(struct aic_pci_dev *adev)
{
    int ret;

    // 1. hardware initial config
    aicwf_pcie_cfg(adev);

    // 2. test pcie
    ret = aicwf_pcie_test_accs_emb(adev);
    if(ret)
    {
        LOG_INFO("FAILED TEST: aic_pcie_test_accs_emb %d", ret);
        return ret;
    }

    ret = aicwf_pcie_test_dma(adev, AIC_TEST_TRAN_OFF0, AIC_TEST_TRAN_WLEN, AIC_TRAN_DRV2EMB);
    if(ret)
    {
        LOG_INFO("FAILED TEST: aic_pcie_test_accs_emb %d", ret);
        return ret;
    }

    ret = aicwf_pcie_test_dma(adev, AIC_TEST_TRAN_OFF1, AIC_TEST_TRAN_WLEN, AIC_TRAN_EMB2DRV);
    if(ret)
    {
        LOG_INFO("FAILED TEST: aic_pcie_test_accs_emb %d", ret);
        return ret;
    }

    return ret;
}


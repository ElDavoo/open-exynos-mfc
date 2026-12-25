// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * mfclab: user space access to the Exynos 7870 video codec, for writing firmware
 *
 * Load it in place of s5p-mfc. /dev/mfclab offers
 *   mmap at 0:         the shared buffer (BUF_SIZE), firmware first
 *   mmap at BUF_SIZE:  the registers (64 KiB)
 *   ioctl LAB_BASE:    address of the buffer as the codec sees it (u32)
 *   read:              waits for an interrupt, returns RISC2HOST_CMD (u32)
 */
#include <linux/clk.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/iommu.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/pm_wakeup.h>
#include <linux/poll.h>
#include <linux/sizes.h>
#include <linux/uaccess.h>

#define BUF_SIZE	SZ_128M
#define REG_SIZE	SZ_64K
#define LAB_BASE	_IOR('M', 0, u32)
#define RISC2HOST_INT	0x003c
#define RISC2HOST_CMD	0x1104
#define RISC_ON		0x0000
#define MFC_RESET	0x1070
#define BUS_RESET	0x7110
#define LAB_IOVA	0x1000000	/* where the Linux driver has the firmware as well */

/*
 * An access outside of the buffer stops the codec in the middle of a transfer,
 * and the next access to its registers hangs the whole chip. So everything
 * else is mapped to one spare megabyte. guard=0 for the last test: then such
 * an access shows as a fault, as with the real driver.
 */
static bool guard = true;
module_param(guard, bool, 0444);

struct lab {
	struct device *dev;
	struct miscdevice misc;
	struct clk *clk;
	void __iomem *regs;
	phys_addr_t regs_phys;
	void *buf;
	dma_addr_t dma;
	struct iommu_domain *domain;
	struct page *spare;
	unsigned int faults;
	wait_queue_head_t wq;
	atomic_t irqs;
	u32 cmd;
	atomic_t users;
	struct wakeup_source *awake;	/* sleep cuts the power, and with it the setup */
};

/*
 * The IOMMU driver panics on an access outside of the buffer unless somebody
 * handles it: report it and stop the processor.
 */
static int lab_fault(struct iommu_domain *domain, struct device *dev, unsigned long iova,
		     int flags, void *token)
{
	struct lab *l = token;

	if (l->faults++ < 20)
		dev_err(l->dev, "%s outside of the buffer at %#lx\n",
			flags & IOMMU_FAULT_WRITE ? "write" : "read", iova);
	writel(0, l->regs + RISC_ON);
	return 0;
}

static int lab_own_domain(struct lab *l)
{
	struct iommu_domain *dma = iommu_get_domain_for_dev(l->dev);
	size_t o;
	int ret;

	l->domain = iommu_paging_domain_alloc(l->dev);
	if (IS_ERR(l->domain))
		return PTR_ERR(l->domain);
	for (o = 0; o < BUF_SIZE; o += PAGE_SIZE) {
		ret = iommu_map(l->domain, LAB_IOVA + o, iommu_iova_to_phys(dma, l->dma + o),
				PAGE_SIZE, IOMMU_READ | IOMMU_WRITE, GFP_KERNEL);
		if (ret)
			goto err;
	}
	if (guard) {
		u64 at;

		l->spare = alloc_pages(GFP_KERNEL | __GFP_ZERO, get_order(SZ_1M));
		ret = l->spare ? 0 : -ENOMEM;
		for (at = 0; !ret && at < 0xfff00000ULL; at += SZ_1M)
			if (at < LAB_IOVA || at >= LAB_IOVA + BUF_SIZE)
				ret = iommu_map(l->domain, at, page_to_phys(l->spare), SZ_1M,
						IOMMU_READ | IOMMU_WRITE, GFP_KERNEL);
		if (ret)
			goto err;
	}
	iommu_set_fault_handler(l->domain, lab_fault, l);
	ret = iommu_attach_device(l->domain, l->dev);
	if (!ret)
		return 0;
err:
	iommu_domain_free(l->domain);
	if (l->spare)
		__free_pages(l->spare, get_order(SZ_1M));
	return ret;
}

static irqreturn_t lab_irq(int irq, void *data)
{
	struct lab *l = data;

	l->cmd = readl(l->regs + RISC2HOST_CMD);
	writel(0, l->regs + RISC2HOST_CMD);
	writel(0, l->regs + RISC2HOST_INT);
	atomic_inc(&l->irqs);
	wake_up(&l->wq);
	return IRQ_HANDLED;
}

static int lab_open(struct inode *inode, struct file *file)
{
	struct lab *l = container_of(file->private_data, struct lab, misc);

	if (atomic_cmpxchg(&l->users, 0, 1))
		return -EBUSY;
	__pm_stay_awake(l->awake);
	atomic_set(&l->irqs, 0);
	l->faults = 0;
	return 0;
}

static int lab_release(struct inode *inode, struct file *file)
{
	struct lab *l = container_of(file->private_data, struct lab, misc);
	u32 val;

	/* no access may be left on the bus when the clock goes off */
	writel(1, l->regs + BUS_RESET);
	if (readl_poll_timeout(l->regs + BUS_RESET, val, val & 2, 10, 100000))
		dev_err(l->dev, "the bus does not become idle\n");
	/* the order of the Linux driver, s5p_mfc_reset() */
	writel(0x1fff, l->regs + MFC_RESET);
	writel(0, l->regs + MFC_RESET);
	readl(l->regs + MFC_RESET);
	__pm_relax(l->awake);
	atomic_set(&l->users, 0);
	return 0;
}

static ssize_t lab_read(struct file *file, char __user *buf, size_t count, loff_t *pos)
{
	struct lab *l = container_of(file->private_data, struct lab, misc);
	int ret;

	if (count < sizeof(u32))
		return -EINVAL;
	ret = wait_event_interruptible(l->wq, atomic_read(&l->irqs));
	if (ret)
		return ret;
	atomic_dec(&l->irqs);
	return put_user(l->cmd, (u32 __user *)buf) ? -EFAULT : sizeof(u32);
}

static __poll_t lab_poll(struct file *file, poll_table *wait)
{
	struct lab *l = container_of(file->private_data, struct lab, misc);

	poll_wait(file, &l->wq, wait);
	return atomic_read(&l->irqs) ? EPOLLIN | EPOLLRDNORM : 0;
}

static long lab_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct lab *l = container_of(file->private_data, struct lab, misc);

	return cmd == LAB_BASE ? put_user((u32)LAB_IOVA, (u32 __user *)arg) : -ENOTTY;
}

static int lab_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct lab *l = container_of(file->private_data, struct lab, misc);
	size_t len = vma->vm_end - vma->vm_start;

	if (vma->vm_pgoff == BUF_SIZE >> PAGE_SHIFT) {
		if (len > REG_SIZE)
			return -EINVAL;
		vma->vm_page_prot = pgprot_device(vma->vm_page_prot);
		return io_remap_pfn_range(vma, vma->vm_start, l->regs_phys >> PAGE_SHIFT, len,
					  vma->vm_page_prot);
	}
	return dma_mmap_coherent(l->dev, vma, l->buf, l->dma, BUF_SIZE);
}

static const struct file_operations lab_fops = {
	.owner = THIS_MODULE,
	.open = lab_open,
	.release = lab_release,
	.read = lab_read,
	.poll = lab_poll,
	.unlocked_ioctl = lab_ioctl,
	.mmap = lab_mmap,
};

static int lab_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct resource *res;
	struct lab *l;
	int irq, ret;

	l = devm_kzalloc(dev, sizeof(*l), GFP_KERNEL);
	if (!l)
		return -ENOMEM;
	l->dev = dev;
	init_waitqueue_head(&l->wq);
	platform_set_drvdata(pdev, l);
	l->regs = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(l->regs))
		return PTR_ERR(l->regs);
	l->regs_phys = res->start;
	l->clk = devm_clk_get(dev, "mfc");
	if (IS_ERR(l->clk))
		return PTR_ERR(l->clk);
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(28));
	if (ret)
		return ret;
	l->buf = dmam_alloc_coherent(dev, BUF_SIZE, &l->dma, GFP_KERNEL);
	if (!l->buf)
		return -ENOMEM;
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;
	/* on as long as the module is loaded: a late access without a clock is a bus error */
	ret = pm_runtime_resume_and_get(dev);
	if (ret)
		return ret;
	ret = clk_prepare_enable(l->clk);
	if (ret)
		return ret;
	ret = devm_request_irq(dev, irq, lab_irq, 0, "mfclab", l);
	if (ret)
		return ret;
	ret = lab_own_domain(l);
	if (ret)
		return dev_err_probe(dev, ret, "no own IOMMU domain\n");
	l->awake = wakeup_source_register(dev, "mfclab");
	l->misc.minor = MISC_DYNAMIC_MINOR;
	l->misc.name = "mfclab";
	l->misc.fops = &lab_fops;
	l->misc.parent = dev;
	ret = misc_register(&l->misc);
	if (ret) {
		wakeup_source_unregister(l->awake);
		iommu_detach_device(l->domain, dev);
		iommu_domain_free(l->domain);
		return ret;
	}
	dev_info(dev, "%u MiB buffer at %#x\n", BUF_SIZE / SZ_1M, LAB_IOVA);
	return 0;
}

static void lab_remove(struct platform_device *pdev)
{
	struct lab *l = platform_get_drvdata(pdev);

	misc_deregister(&l->misc);
	wakeup_source_unregister(l->awake);
	iommu_detach_device(l->domain, l->dev);
	iommu_domain_free(l->domain);
	if (l->spare)
		__free_pages(l->spare, get_order(SZ_1M));
	clk_disable_unprepare(l->clk);
	pm_runtime_put_sync(l->dev);
}

static const struct of_device_id lab_match[] = { { .compatible = "samsung,exynos7870-mfc" }, { } };

static struct platform_driver lab_driver = {
	.probe = lab_probe,
	.remove = lab_remove,
	.driver = { .name = "mfclab", .of_match_table = lab_match },
};
module_platform_driver(lab_driver);

MODULE_DESCRIPTION("Exynos 7870 video codec access for firmware development");
MODULE_LICENSE("Dual MIT/GPL");

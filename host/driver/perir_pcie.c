// SPDX-License-Identifier: GPL-2.0
/*
 * PeriR PCIe kernel module: AMD XDMA (PG195) endpoint of the PeriR SDR board.
 *
 * Contract: docs/architecture.md section 6, uapi in include/perir_uapi.h.
 *   BAR0  PeriR register window (128 KiB), reached through the XDMA AXI4-Lite master
 *   BAR1  XDMA DMA registers (H2C/C2H channel 0, IRQ block, SGDMA), MSI-X table at 0x8000
 *
 * DMA rings: per direction `nblk` blocks of 4 KiB, each one XDMA descriptor and one stream
 * packet. Descriptor lists are circular and the channels run in descriptor credit mode
 * (PG195 SGDMA Descriptor Credit Mode Enable 0x20, Descriptor Credits 0x8C): the engine
 * fetches a descriptor only when it holds a credit, so it never reuses a block the host has
 * not handed back. Descriptors and C2H writeback words are in coherent memory. Sample blocks
 * are non-coherent pages from dma_alloc_pages(): the BCM2711 PCIe node has no dma-coherent
 * property, so coherent memory would be uncached; the driver syncs each block for the CPU or
 * the device when its ownership changes (FREE/POSTED/DONE, architecture.md 6.2).
 *
 * The hardware completed-descriptor count (PG195 Channel Completed Descriptor Count 0x48)
 * is the source of truth for completions; the interrupt on every K-th descriptor only wakes
 * waiters, and waiters re-read the count at least every 2 ms so short tails are seen too.
 *
 * Ownership: one open file at a time owns the device (FPGA OWNER = PCIe and the rings);
 * other files are read-only. Closing the owning file stops both rings and releases the
 * FPGA ownership.
 *
 * DMA addresses come only from the DMA API (never CPU physical addresses). The CM4's
 * 3 GB inbound window (bcm2711.dtsi dma-ranges) is applied by the DMA API through the
 * device's bus DMA limit.
 */

#include <linux/module.h>
#include <linux/pci.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/mm.h>
#include <linux/poll.h>
#include <linux/wait.h>
#include <linux/mutex.h>
#include <linux/kref.h>
#include <linux/idr.h>
#include <linux/delay.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/jiffies.h>
#include <linux/io.h>

#include "include/perir_uapi.h"

#define DRV_NAME "perir_pcie"

static unsigned int nblk = PERIR_PCIE_NBLK_DEFAULT;
module_param(nblk, uint, 0444);
MODULE_PARM_DESC(nblk, "blocks per DMA ring (8..1023, default 512)");

static unsigned int irq_every = PERIR_PCIE_IRQ_EVERY_DEFAULT;
module_param(irq_every, uint, 0444);
MODULE_PARM_DESC(irq_every, "completion interrupt every K blocks (default 8)");

#define BLK_BYTES	PERIR_PCIE_BLOCK_BYTES
#define POLL_SLICE_MS	2
#define STOP_TIMEOUT_US	10000

/* XDMA descriptor (PG195 "Descriptor Format"), little-endian, 32 bytes */
struct xdma_desc {
	__le32 control;		/* Magic[31:16], Nxt_adj[13:8], Control[7:0] */
	__le32 len;
	__le32 src_lo;
	__le32 src_hi;
	__le32 dst_lo;
	__le32 dst_hi;
	__le32 nxt_lo;
	__le32 nxt_hi;
};

struct perir_ring {
	bool			rx;		/* C2H (RX) or H2C (TX) */
	u32			nblk;
	struct page		**pages;
	dma_addr_t		*blk_dma;
	struct xdma_desc	*desc;
	dma_addr_t		desc_dma;
	__le32			*wb;		/* C2H stream writeback, 2 words per block */
	dma_addr_t		wb_dma;
	void __iomem		*ch;		/* channel registers */
	void __iomem		*sg;		/* SGDMA registers */
	u32			ch_bit;		/* bit in IRQ channel mask / credit mode */

	u32			state;		/* PERIR_RING_* */
	u32			xdma_status;
	u32			hw_last;	/* last hardware completed count */
	u64			completed;	/* blocks completed since start */
	u64			handed;		/* RX: credits given; TX: blocks submitted */
	u64			released;	/* RX: blocks returned by the process */
	u64			synced;		/* RX: completed blocks synced for the CPU */
	atomic_t		irq_seq;
	atomic_t		irq_err;	/* error status latched by the interrupt handler */
	atomic_t		dma_error;	/* poll reports EPOLLERR until the ring stops or restarts */
};

struct perir_dev {
	struct kref		ref;
	struct pci_dev		*pdev;
	struct miscdevice	misc;
	char			name[16];
	int			id;
	void __iomem		*bar0;
	void __iomem		*bar1;
	bool			gone;		/* removed: every call fails with ENODEV */
	struct mutex		lock;		/* ownership, rings, register access */
	struct file		*owner;
	struct address_space	*mapping;	/* owner's ring mappings, NULL if none */
	struct perir_ring	rx, tx;
	wait_queue_head_t	wq;
	u32			irq_mode;
	int			nvec;
	atomic64_t		user_irqs;
	atomic_t		user_irq_pending;
	u32			link_width, link_speed;
};

static DEFINE_IDA(perir_ida);

/* ------------------------------------------------------------------ register access */

static inline u32 win_rd(struct perir_dev *pd, u32 addr)
{
	return ioread32(pd->bar0 + addr);
}

static inline void win_wr(struct perir_dev *pd, u32 addr, u32 v)
{
	iowrite32(v, pd->bar0 + addr);
}

static inline u32 dma_rd(void __iomem *base, u32 off)
{
	return ioread32(base + off);
}

static inline void dma_wr(void __iomem *base, u32 off, u32 v)
{
	iowrite32(v, base + off);
}

#define CH_IE_MASK (PERIR_XDMA_CTRL_IE_DESC_COMPLETED | PERIR_XDMA_CTRL_IE_ALIGN_MISMATCH | \
		    PERIR_XDMA_CTRL_IE_MAGIC_STOPPED | PERIR_XDMA_CTRL_IE_INVALID_LENGTH | \
		    PERIR_XDMA_CTRL_IE_READ_ERROR | PERIR_XDMA_CTRL_IE_WRITE_ERROR | \
		    PERIR_XDMA_CTRL_IE_DESC_ERROR)

/* ------------------------------------------------------------------ rings */

static void ring_free(struct perir_dev *pd, struct perir_ring *r)
{
	struct device *dev = &pd->pdev->dev;
	enum dma_data_direction dir = r->rx ? DMA_FROM_DEVICE : DMA_TO_DEVICE;
	u32 i;

	if (r->pages) {
		for (i = 0; i < r->nblk; i++)
			if (r->pages[i])
				dma_free_pages(dev, BLK_BYTES, r->pages[i], r->blk_dma[i], dir);
	}
	kfree(r->pages);
	kfree(r->blk_dma);
	r->pages = NULL;
	r->blk_dma = NULL;
	if (r->desc)
		dma_free_coherent(dev, r->nblk * sizeof(struct xdma_desc), r->desc, r->desc_dma);
	r->desc = NULL;
	if (r->wb)
		dma_free_coherent(dev, r->nblk * PERIR_XDMA_C2H_WB_BYTES, r->wb, r->wb_dma);
	r->wb = NULL;
}

static int ring_alloc(struct perir_dev *pd, struct perir_ring *r, bool rx)
{
	struct device *dev = &pd->pdev->dev;
	enum dma_data_direction dir = rx ? DMA_FROM_DEVICE : DMA_TO_DEVICE;
	u32 i;

	r->rx = rx;
	r->nblk = nblk;
	r->ch = pd->bar1 + (rx ? PERIR_XDMA_C2H0_BASE : PERIR_XDMA_H2C0_BASE);
	r->sg = pd->bar1 + (rx ? PERIR_XDMA_C2H0_SGDMA_BASE : PERIR_XDMA_H2C0_SGDMA_BASE);
	/*
	 * One H2C channel, so C2H channel 0 is bit 1 of the IRQ channel mask (PG195 0x10).
	 * Credit-mode enable: H2C bits 3:0, C2H bits 19:16 (PG195 0x20).
	 */
	r->ch_bit = rx ? BIT(1) : BIT(0);
	atomic_set(&r->irq_seq, 0);
	atomic_set(&r->irq_err, 0);

	r->pages = kcalloc(r->nblk, sizeof(*r->pages), GFP_KERNEL);
	r->blk_dma = kcalloc(r->nblk, sizeof(*r->blk_dma), GFP_KERNEL);
	if (!r->pages || !r->blk_dma)
		goto fail;
	for (i = 0; i < r->nblk; i++) {
		r->pages[i] = dma_alloc_pages(dev, BLK_BYTES, &r->blk_dma[i], dir, GFP_KERNEL);
		if (!r->pages[i])
			goto fail;
		memset(page_address(r->pages[i]), 0, BLK_BYTES);
		dma_sync_single_for_device(dev, r->blk_dma[i], BLK_BYTES, dir);
	}
	r->desc = dma_alloc_coherent(dev, r->nblk * sizeof(struct xdma_desc), &r->desc_dma,
				     GFP_KERNEL);
	if (!r->desc)
		goto fail;
	if (rx) {
		/* 8-byte entries in a page-aligned buffer never cross a 4 KiB boundary (PG195) */
		r->wb = dma_alloc_coherent(dev, r->nblk * PERIR_XDMA_C2H_WB_BYTES, &r->wb_dma,
					   GFP_KERNEL);
		if (!r->wb)
			goto fail;
	}
	return 0;
fail:
	ring_free(pd, r);
	return -ENOMEM;
}

/* Build the circular descriptor list (PG195 Descriptor Format). */
static void ring_build(struct perir_ring *r)
{
	u32 i;

	for (i = 0; i < r->nblk; i++) {
		struct xdma_desc *d = &r->desc[i];
		dma_addr_t next = r->desc_dma + (dma_addr_t)((i + 1) % r->nblk) * sizeof(*d);
		dma_addr_t src, dst;
		u32 ctrl = 0;

		if ((i % irq_every) == irq_every - 1)
			ctrl |= PERIR_XDMA_DESC_CTRL_COMPLETED;
		if (r->rx) {
			/* C2H: the source address is the writeback location */
			src = r->wb_dma + (dma_addr_t)i * PERIR_XDMA_C2H_WB_BYTES;
			dst = r->blk_dma[i];
			r->wb[2 * i] = 0;
			r->wb[2 * i + 1] = 0;
		} else {
			src = r->blk_dma[i];
			dst = 0;
			ctrl |= PERIR_XDMA_DESC_CTRL_EOP;	/* one block = one packet */
		}
		d->control = cpu_to_le32((PERIR_XDMA_DESC_MAGIC << 16) | ctrl);	/* Nxt_adj = 0 */
		d->len = cpu_to_le32(BLK_BYTES);
		d->src_lo = cpu_to_le32(lower_32_bits(src));
		d->src_hi = cpu_to_le32(upper_32_bits(src));
		d->dst_lo = cpu_to_le32(lower_32_bits(dst));
		d->dst_hi = cpu_to_le32(upper_32_bits(dst));
		d->nxt_lo = cpu_to_le32(lower_32_bits(next));
		d->nxt_hi = cpu_to_le32(upper_32_bits(next));
	}
	wmb();	/* descriptors visible before the engine is started */
}

static void ring_add_credits(struct perir_ring *r, u32 n)
{
	/* the credit register is 10 bits wide; writes add to the current count */
	while (n) {
		u32 c = min_t(u32, n, PERIR_PCIE_NBLK_MAX);

		dma_wr(r->sg, PERIR_XDMA_SGDMA_DESC_CREDITS, c);
		n -= c;
	}
}

/* Pull the hardware completed count and the channel status into the ring. */
static void ring_update(struct perir_dev *pd, struct perir_ring *r)
{
	u32 hw, st;

	if (r->state != PERIR_RING_RUNNING || pd->gone)
		return;
	hw = dma_rd(r->ch, PERIR_XDMA_CH_COMPLETED);
	st = dma_rd(r->ch, PERIR_XDMA_CH_STATUS);
	/* the handler's clear-on-read may already have taken the error bits */
	if (st != 0xFFFFFFFFu)
		st |= (u32)atomic_xchg(&r->irq_err, 0);
	if (hw == 0xFFFFFFFFu && st == 0xFFFFFFFFu) {
		/* reads of a vanished endpoint return all ones */
		r->state = PERIR_RING_ERROR;
		r->xdma_status = st;
		return;
	}
	r->completed += (u32)(hw - r->hw_last);
	r->hw_last = hw;
	if (st & PERIR_XDMA_STAT_ERROR_MASK) {
		r->state = PERIR_RING_ERROR;
		r->xdma_status = st;
		atomic_set(&r->dma_error, 1);
	}
	if (r->completed > r->handed) {
		/* cannot happen with credit mode; treat as a hardware error */
		r->state = PERIR_RING_ERROR;
		r->completed = r->handed;
	}
}

static void ring_hw_stop(struct perir_dev *pd, struct perir_ring *r)
{
	int us;

	if (pd->gone)
		return;
	dma_wr(r->ch, PERIR_XDMA_CH_CONTROL_W1C, PERIR_XDMA_CTRL_RUN);
	for (us = 0; us < STOP_TIMEOUT_US; us += 10) {
		if (!(dma_rd(r->ch, PERIR_XDMA_CH_STATUS) & PERIR_XDMA_STAT_BUSY))
			break;
		usleep_range(10, 20);
	}
	if (us >= STOP_TIMEOUT_US)
		/* PG195: a busy engine completes its current descriptor first (Q53) */
		dev_warn(&pd->pdev->dev, "%s engine still busy after stop\n",
			 r->rx ? "C2H" : "H2C");
	dma_wr(r->ch, PERIR_XDMA_CH_INT_ENABLE, 0);
	dma_wr(pd->bar1, PERIR_XDMA_IRQ_BASE + PERIR_XDMA_IRQ_CHANNEL_INT_EN,
	       dma_rd(pd->bar1, PERIR_XDMA_IRQ_BASE + PERIR_XDMA_IRQ_CHANNEL_INT_EN) & ~r->ch_bit);
	(void)dma_rd(r->ch, PERIR_XDMA_CH_STATUS_RC);	/* clear sticky status */
}

static int ring_start(struct perir_dev *pd, struct perir_ring *r)
{
	void __iomem *common = pd->bar1 + PERIR_XDMA_SGDMA_COMMON_BASE;
	void __iomem *irqb = pd->bar1 + PERIR_XDMA_IRQ_BASE;
	u32 credit_bit = r->rx ? BIT(16) : BIT(0);

	if (r->state == PERIR_RING_RUNNING)
		return -EBUSY;
	ring_hw_stop(pd, r);
	ring_build(r);

	r->completed = 0;
	r->hw_last = 0;		/* the count resets on the rising edge of Run */
	r->released = 0;
	r->synced = 0;
	r->xdma_status = 0;
	atomic_set(&r->irq_err, 0);
	atomic_set(&r->dma_error, 0);
	r->handed = r->rx ? r->nblk : 0;
	if (r->rx) {
		u32 i;

		/* blocks of a previous run go back to the device */
		for (i = 0; i < r->nblk; i++)
			dma_sync_single_for_device(&pd->pdev->dev, r->blk_dma[i], BLK_BYTES,
						   DMA_FROM_DEVICE);
	}

	dma_wr(r->sg, PERIR_XDMA_SGDMA_DESC_LO, lower_32_bits(r->desc_dma));
	dma_wr(r->sg, PERIR_XDMA_SGDMA_DESC_HI, upper_32_bits(r->desc_dma));
	dma_wr(r->sg, PERIR_XDMA_SGDMA_DESC_ADJ, 0);
	/* SG Descriptor Mode Enable W1S (0x24) sets this channel's credit-mode bit */
	dma_wr(common, PERIR_XDMA_SGDMA_CREDIT_MODE + 4, credit_bit);

	dma_wr(r->ch, PERIR_XDMA_CH_INT_ENABLE, CH_IE_MASK);
	dma_wr(irqb, PERIR_XDMA_IRQ_CHANNEL_INT_EN,
	       dma_rd(irqb, PERIR_XDMA_IRQ_CHANNEL_INT_EN) | r->ch_bit);
	dma_wr(r->ch, PERIR_XDMA_CH_CONTROL, CH_IE_MASK | PERIR_XDMA_CTRL_RUN);
	/* credits are cleared on the rising edge of Run, so they are given afterwards */
	if (r->rx)
		ring_add_credits(r, r->nblk);
	r->state = PERIR_RING_RUNNING;
	return 0;
}

/*
 * Stop a ring and the matching FPGA stream; the FPGA block builder/parser is flushed so
 * the next start begins on a block boundary.
 */
static void ring_stop(struct perir_dev *pd, struct perir_ring *r)
{
	u32 en = r->rx ? PERIR_STRM_CTRL_RX_EN_MASK : PERIR_STRM_CTRL_TX_EN_MASK;
	u32 fl = r->rx ? PERIR_STRM_CTRL_RX_FLUSH_MASK : PERIR_STRM_CTRL_TX_FLUSH_MASK;
	u32 sc;

	if (r->state == PERIR_RING_STOPPED)
		return;
	if (!pd->gone) {
		sc = win_rd(pd, PERIR_REG_STRM_CTRL) & ~(PERIR_STRM_CTRL_RX_FLUSH_MASK |
							 PERIR_STRM_CTRL_TX_FLUSH_MASK);
		if (sc & en)
			win_wr(pd, PERIR_REG_STRM_CTRL, sc & ~en);
		ring_hw_stop(pd, r);
		win_wr(pd, PERIR_REG_STRM_CTRL, (sc & ~en) | fl);
	}
	r->state = PERIR_RING_STOPPED;
	atomic_set(&r->dma_error, 0);
	wake_up_interruptible(&pd->wq);
}

static u32 ring_avail(struct perir_ring *r)
{
	if (r->rx)
		return (u32)(r->completed - r->released);
	return r->nblk - (u32)(r->handed - r->completed);
}

/* RX: make newly completed blocks visible to the CPU. */
static void rx_sync_for_cpu(struct perir_dev *pd, struct perir_ring *r)
{
	while (r->synced < r->completed) {
		u32 i = (u32)(r->synced % r->nblk);

		dma_sync_single_for_cpu(&pd->pdev->dev, r->blk_dma[i], BLK_BYTES, DMA_FROM_DEVICE);
		r->synced++;
	}
}

/* ------------------------------------------------------------------ interrupts */

static void handle_channel(struct perir_dev *pd, struct perir_ring *r)
{
	u32 st = dma_rd(r->ch, PERIR_XDMA_CH_STATUS_RC);	/* clear on read (PG195 0x44) */

	if (st & PERIR_XDMA_STAT_ERROR_MASK) {
		atomic_or(st & PERIR_XDMA_STAT_ERROR_MASK, &r->irq_err);
		atomic_set(&r->dma_error, 1);
	}
	atomic_inc(&r->irq_seq);
}

static void handle_user(struct perir_dev *pd)
{
	void __iomem *irqb = pd->bar1 + PERIR_XDMA_IRQ_BASE;

	/*
	 * usr_irq_req stays high until software clears IRQ_STATUS (PG195 "User Interrupts"),
	 * so mask it (W1C of the enable mask, 0x0C) until the process has seen it.
	 */
	if (dma_rd(irqb, PERIR_XDMA_IRQ_USER_INT_REQ) & 1u) {
		dma_wr(irqb, PERIR_XDMA_IRQ_USER_INT_EN + 8, 1u);
		atomic64_inc(&pd->user_irqs);
		atomic_set(&pd->user_irq_pending, 1);
	}
}

static irqreturn_t perir_irq_h2c(int irq, void *data)
{
	struct perir_dev *pd = data;

	handle_channel(pd, &pd->tx);
	wake_up_interruptible(&pd->wq);
	return IRQ_HANDLED;
}

static irqreturn_t perir_irq_c2h(int irq, void *data)
{
	struct perir_dev *pd = data;

	handle_channel(pd, &pd->rx);
	wake_up_interruptible(&pd->wq);
	return IRQ_HANDLED;
}

static irqreturn_t perir_irq_user(int irq, void *data)
{
	struct perir_dev *pd = data;

	handle_user(pd);
	wake_up_interruptible(&pd->wq);
	return IRQ_HANDLED;
}

/* single MSI vector: every source shares it */
static irqreturn_t perir_irq_all(int irq, void *data)
{
	struct perir_dev *pd = data;
	u32 ch = dma_rd(pd->bar1, PERIR_XDMA_IRQ_BASE + PERIR_XDMA_IRQ_CHANNEL_INT_REQ);

	if (ch & pd->tx.ch_bit)
		handle_channel(pd, &pd->tx);
	if (ch & pd->rx.ch_bit)
		handle_channel(pd, &pd->rx);
	handle_user(pd);
	wake_up_interruptible(&pd->wq);
	return IRQ_HANDLED;
}

static int perir_setup_irqs(struct perir_dev *pd)
{
	struct pci_dev *pdev = pd->pdev;
	void __iomem *irqb = pd->bar1 + PERIR_XDMA_IRQ_BASE;
	int n, ret;

	n = pci_alloc_irq_vectors(pdev, 3, 3, PCI_IRQ_MSIX);
	if (n == 3) {
		pd->irq_mode = PERIR_IRQ_MODE_MSIX;
	} else {
		n = pci_alloc_irq_vectors(pdev, 1, 1, PCI_IRQ_MSI);
		if (n < 1) {
			dev_err(&pdev->dev, "no MSI-X or MSI vectors\n");
			return n < 0 ? n : -ENOSPC;
		}
		pd->irq_mode = PERIR_IRQ_MODE_MSI;
	}
	pd->nvec = n;

	/* nothing enabled until a ring starts or a file asks for user interrupts */
	dma_wr(irqb, PERIR_XDMA_IRQ_CHANNEL_INT_EN, 0);
	dma_wr(irqb, PERIR_XDMA_IRQ_USER_INT_EN, 0);
	if (pd->irq_mode == PERIR_IRQ_MODE_MSIX) {
		/* vector 0 = H2C0, 1 = C2H0 (PG195 0xA0: bits 4:0, 12:8), 2 = user 0 */
		dma_wr(irqb, PERIR_XDMA_IRQ_CHANNEL_VECTOR, (1u << 8) | 0u);
		dma_wr(irqb, PERIR_XDMA_IRQ_USER_VECTOR, 2u);
		ret = request_irq(pci_irq_vector(pdev, 0), perir_irq_h2c, 0, pd->name, pd);
		if (ret)
			goto fail_vec;
		ret = request_irq(pci_irq_vector(pdev, 1), perir_irq_c2h, 0, pd->name, pd);
		if (ret)
			goto fail_0;
		ret = request_irq(pci_irq_vector(pdev, 2), perir_irq_user, 0, pd->name, pd);
		if (ret)
			goto fail_1;
	} else {
		dma_wr(irqb, PERIR_XDMA_IRQ_CHANNEL_VECTOR, 0);
		dma_wr(irqb, PERIR_XDMA_IRQ_USER_VECTOR, 0);
		ret = request_irq(pci_irq_vector(pdev, 0), perir_irq_all, 0, pd->name, pd);
		if (ret)
			goto fail_vec;
	}
	return 0;
fail_1:
	free_irq(pci_irq_vector(pdev, 1), pd);
fail_0:
	free_irq(pci_irq_vector(pdev, 0), pd);
fail_vec:
	pci_free_irq_vectors(pdev);
	return ret;
}

static void perir_free_irqs(struct perir_dev *pd)
{
	int i;

	for (i = 0; i < pd->nvec; i++)
		free_irq(pci_irq_vector(pd->pdev, i), pd);
	pci_free_irq_vectors(pd->pdev);
	pd->nvec = 0;
}

/* ------------------------------------------------------------------ ownership */

static void perir_release_owner(struct perir_dev *pd)
{
	/* a former owner keeps no access to the ring pages */
	if (pd->mapping) {
		unmap_mapping_range(pd->mapping, 0, 0, 1);
		pd->mapping = NULL;
	}
	ring_stop(pd, &pd->rx);
	ring_stop(pd, &pd->tx);
	if (!pd->gone) {
		dma_wr(pd->bar1, PERIR_XDMA_IRQ_BASE + PERIR_XDMA_IRQ_USER_INT_EN, 0);
		win_wr(pd, PERIR_REG_OWNER_CTRL, PERIR_OWNER_CTRL_RELEASE_MASK);
	}
	atomic_set(&pd->user_irq_pending, 0);
	pd->owner = NULL;
}

static int perir_acquire(struct perir_dev *pd, struct file *f, u32 flags)
{
	u32 req = PERIR_OWNER_CTRL_ACQUIRE_MASK;
	u32 owner;

	if (pd->owner && pd->owner != f)
		return -EBUSY;
	if (flags & ~PERIR_ACQUIRE_FORCE)
		return -EINVAL;
	if (flags & PERIR_ACQUIRE_FORCE)
		req |= PERIR_OWNER_CTRL_FORCE_MASK;
	win_wr(pd, PERIR_REG_OWNER_CTRL, req);
	owner = (win_rd(pd, PERIR_REG_OWNER) & PERIR_OWNER_OWNER_MASK) >> PERIR_OWNER_OWNER_LSB;
	if (owner != PERIR_OWNER_PCIE)
		return -EBUSY;	/* USB owns the device and FORCE was not given */
	pd->owner = f;
	return 0;
}

/* ------------------------------------------------------------------ waiting */

static int ring_wait(struct perir_dev *pd, struct perir_ring *r, struct perir_wait *w)
{
	unsigned long deadline = jiffies + msecs_to_jiffies(w->timeout_ms);
	int seq;
	long left;

	if (w->min_blocks == 0 || w->min_blocks > r->nblk)
		return -EINVAL;
	for (;;) {
		if (pd->gone)
			return -ENODEV;
		if (r->state == PERIR_RING_STOPPED)
			return -EPIPE;
		ring_update(pd, r);
		if (r->state == PERIR_RING_ERROR)
			return -EIO;
		if (ring_avail(r) >= w->min_blocks || w->timeout_ms == 0 ||
		    time_after_eq(jiffies, deadline))
			break;
		seq = atomic_read(&r->irq_seq);
		mutex_unlock(&pd->lock);
		left = (long)(deadline - jiffies);
		left = min_t(long, max_t(long, left, 1), msecs_to_jiffies(POLL_SLICE_MS));
		left = wait_event_interruptible_timeout(pd->wq,
							atomic_read(&r->irq_seq) != seq ||
							READ_ONCE(pd->gone) ||
							READ_ONCE(r->state) != PERIR_RING_RUNNING,
							left);
		mutex_lock(&pd->lock);
		if (left < 0)
			return left;	/* -ERESTARTSYS */
	}
	if (r->rx) {
		rx_sync_for_cpu(pd, r);
		w->first = (u32)(r->released % r->nblk);
	} else {
		w->first = (u32)(r->handed % r->nblk);
	}
	w->count = ring_avail(r);
	return 0;
}

static int rx_release(struct perir_dev *pd, struct perir_ring *r, u32 n)
{
	u32 k;

	if (r->state != PERIR_RING_RUNNING)
		return r->state == PERIR_RING_ERROR ? -EIO : -EPIPE;
	ring_update(pd, r);
	if (n == 0 || n > (u32)(r->synced - r->released))
		return -EINVAL;	/* only blocks returned by RX_WAIT can be released */
	for (k = 0; k < n; k++) {
		u32 i = (u32)((r->released + k) % r->nblk);

		dma_sync_single_for_device(&pd->pdev->dev, r->blk_dma[i], BLK_BYTES,
					   DMA_FROM_DEVICE);
		r->wb[2 * i] = 0;
		r->wb[2 * i + 1] = 0;
	}
	r->released += n;
	r->handed += n;
	/* block syncs and writeback clears complete before the engine gets the credits */
	wmb();
	ring_add_credits(r, n);
	return 0;
}

static int tx_submit(struct perir_dev *pd, struct perir_ring *r, u32 n)
{
	u32 k;

	if (r->state != PERIR_RING_RUNNING)
		return r->state == PERIR_RING_ERROR ? -EIO : -EPIPE;
	ring_update(pd, r);
	if (n == 0 || n > ring_avail(r))
		return -EINVAL;
	for (k = 0; k < n; k++) {
		u32 i = (u32)((r->handed + k) % r->nblk);

		dma_sync_single_for_device(&pd->pdev->dev, r->blk_dma[i], BLK_BYTES, DMA_TO_DEVICE);
	}
	r->handed += n;
	/* block syncs complete before the engine gets the credits */
	wmb();
	ring_add_credits(r, n);
	return 0;
}

/* ------------------------------------------------------------------ file operations */

static void perir_dev_free(struct kref *ref)
{
	struct perir_dev *pd = container_of(ref, struct perir_dev, ref);

	if (pd->id >= 0)
		ida_free(&perir_ida, pd->id);
	pci_dev_put(pd->pdev);
	kfree(pd);
}

static int perir_open(struct inode *inode, struct file *f)
{
	struct perir_dev *pd = container_of(f->private_data, struct perir_dev, misc);

	mutex_lock(&pd->lock);
	if (pd->gone) {
		mutex_unlock(&pd->lock);
		return -ENODEV;
	}
	kref_get(&pd->ref);
	mutex_unlock(&pd->lock);
	f->private_data = pd;
	return 0;
}

static int perir_release(struct inode *inode, struct file *f)
{
	struct perir_dev *pd = f->private_data;

	mutex_lock(&pd->lock);
	if (pd->owner == f)
		perir_release_owner(pd);
	mutex_unlock(&pd->lock);
	kref_put(&pd->ref, perir_dev_free);
	return 0;
}

static bool reg_addr_ok(u32 addr)
{
	return addr < PERIR_WINDOW_BYTES && (addr & 3u) == 0;
}

static void ring_status(struct perir_dev *pd, struct perir_ring *r, struct perir_ring_status *s)
{
	ring_update(pd, r);
	s->state = r->state;
	s->xdma_status = r->xdma_status;
	s->completed = r->completed;
	s->handed = r->handed;
	s->avail = r->state == PERIR_RING_STOPPED ? 0 : ring_avail(r);
	s->rsvd = 0;
}

/*
 * User memory is copied only while pd->lock is not held. The copies can fault and take the
 * process's mmap_lock, and perir_mmap runs with mmap_lock held and takes pd->lock, so a copy
 * under pd->lock could deadlock two threads of one process.
 */
static long perir_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct perir_dev *pd = f->private_data;
	void __user *up = (void __user *)arg;
	union {
		struct perir_reg reg;
		struct perir_wait w;
		struct perir_info info;
		struct perir_status st;
		u32 v;
	} u;
	size_t in = 0, out = 0;
	long ret = 0;

	switch (cmd) {
	case PERIR_IOC_REG_READ:
		in = sizeof(u.reg);
		out = sizeof(u.reg);
		break;
	case PERIR_IOC_REG_WRITE:
		in = sizeof(u.reg);
		break;
	case PERIR_IOC_RX_WAIT:
	case PERIR_IOC_TX_WAIT:
		in = sizeof(u.w);
		out = sizeof(u.w);
		break;
	case PERIR_IOC_ACQUIRE:
	case PERIR_IOC_RX_RELEASE:
	case PERIR_IOC_TX_SUBMIT:
		in = sizeof(u.v);
		break;
	case PERIR_IOC_INFO:
		out = sizeof(u.info);
		break;
	case PERIR_IOC_STATUS:
		out = sizeof(u.st);
		break;
	default:
		break;
	}
	memset(&u, 0, sizeof(u));
	if (in && copy_from_user(&u, up, in))
		return -EFAULT;

	mutex_lock(&pd->lock);
	if (pd->gone) {
		ret = -ENODEV;
		goto unlock;
	}
	/* read-only commands for every file */
	switch (cmd) {
	case PERIR_IOC_INFO:
		u.info.uapi_version = PERIR_UAPI_VERSION;
		u.info.nblk = nblk;
		u.info.block_bytes = BLK_BYTES;
		u.info.irq_every = irq_every;
		u.info.rx_mmap_offset = 0;
		u.info.tx_mmap_offset = (u64)nblk * BLK_BYTES;
		u.info.irq_mode = pd->irq_mode;
		u.info.link_width = pd->link_width;
		u.info.link_speed = pd->link_speed;
		goto unlock;
	case PERIR_IOC_REG_READ:
		if (reg_addr_ok(u.reg.addr))
			u.reg.value = win_rd(pd, u.reg.addr);
		else
			ret = -EINVAL;
		goto unlock;
	case PERIR_IOC_STATUS:
		ring_status(pd, &pd->rx, &u.st.rx);
		ring_status(pd, &pd->tx, &u.st.tx);
		u.st.user_irqs = atomic64_read(&pd->user_irqs);
		u.st.owner = pd->owner == f;
		u.st.link_up = 1;
		/* the caller has seen the user interrupt: unmask it again (W1S, PG195 0x08) */
		if (u.st.owner && atomic_xchg(&pd->user_irq_pending, 0))
			dma_wr(pd->bar1, PERIR_XDMA_IRQ_BASE + PERIR_XDMA_IRQ_USER_INT_EN + 4, 1u);
		goto unlock;
	case PERIR_IOC_ACQUIRE:
		ret = perir_acquire(pd, f, u.v);
		if (!ret)	/* user interrupts are delivered to the owner */
			dma_wr(pd->bar1, PERIR_XDMA_IRQ_BASE + PERIR_XDMA_IRQ_USER_INT_EN, 1u);
		goto unlock;
	default:
		break;
	}

	/* everything else needs ownership */
	if (pd->owner != f) {
		ret = -EPERM;
		goto unlock;
	}
	switch (cmd) {
	case PERIR_IOC_REG_WRITE:
		/* ownership changes go through ACQUIRE/RELEASE so the module stays consistent */
		if (!reg_addr_ok(u.reg.addr) || u.reg.addr == PERIR_REG_OWNER_CTRL)
			ret = -EINVAL;
		else
			win_wr(pd, u.reg.addr, u.reg.value);
		break;
	case PERIR_IOC_RELEASE:
		perir_release_owner(pd);
		break;
	case PERIR_IOC_RX_START:
		ret = ring_start(pd, &pd->rx);
		break;
	case PERIR_IOC_RX_STOP:
		ring_stop(pd, &pd->rx);
		break;
	case PERIR_IOC_TX_START:
		ret = ring_start(pd, &pd->tx);
		break;
	case PERIR_IOC_TX_STOP:
		ring_stop(pd, &pd->tx);
		break;
	case PERIR_IOC_RX_WAIT:
		ret = ring_wait(pd, &pd->rx, &u.w);
		break;
	case PERIR_IOC_TX_WAIT:
		ret = ring_wait(pd, &pd->tx, &u.w);
		break;
	case PERIR_IOC_RX_RELEASE:
		ret = rx_release(pd, &pd->rx, u.v);
		break;
	case PERIR_IOC_TX_SUBMIT:
		ret = tx_submit(pd, &pd->tx, u.v);
		break;
	default:
		ret = -ENOTTY;
		break;
	}
unlock:
	mutex_unlock(&pd->lock);
	if (!ret && out && copy_to_user(up, &u, out))
		ret = -EFAULT;
	return ret;
}

static __poll_t perir_poll(struct file *f, struct poll_table_struct *wait)
{
	struct perir_dev *pd = f->private_data;
	__poll_t mask = 0;

	poll_wait(f, &pd->wq, wait);
	mutex_lock(&pd->lock);
	if (pd->gone) {
		mask = EPOLLERR | EPOLLHUP;
		goto out;
	}
	if (pd->owner == f) {
		ring_update(pd, &pd->rx);
		ring_update(pd, &pd->tx);
		if (pd->rx.state == PERIR_RING_RUNNING && ring_avail(&pd->rx))
			mask |= EPOLLIN | EPOLLRDNORM;
		if (pd->tx.state == PERIR_RING_RUNNING && ring_avail(&pd->tx))
			mask |= EPOLLOUT | EPOLLWRNORM;
		if (pd->rx.state == PERIR_RING_ERROR || pd->tx.state == PERIR_RING_ERROR ||
		    atomic_read(&pd->rx.dma_error) || atomic_read(&pd->tx.dma_error))
			mask |= EPOLLERR;
		if (atomic_read(&pd->user_irq_pending))
			mask |= EPOLLPRI;
	}
out:
	mutex_unlock(&pd->lock);
	return mask;
}

static int perir_mmap(struct file *f, struct vm_area_struct *vma)
{
	struct perir_dev *pd = f->private_data;
	unsigned long off = vma->vm_pgoff << PAGE_SHIFT;
	unsigned long len = vma->vm_end - vma->vm_start;
	unsigned long region = (unsigned long)nblk * BLK_BYTES;
	struct perir_ring *r;
	unsigned long a;
	u32 i;
	int ret = 0;

	BUILD_BUG_ON(PERIR_PCIE_BLOCK_BYTES != 4096);
	if (PAGE_SIZE != BLK_BYTES)
		return -EOPNOTSUPP;	/* one block per page: 16/64 KiB page kernels unsupported */
	mutex_lock(&pd->lock);
	if (pd->gone) {
		ret = -ENODEV;
		goto out;
	}
	if (pd->owner != f) {
		ret = -EPERM;
		goto out;
	}
	if (off == 0) {
		r = &pd->rx;
		if (vma->vm_flags & VM_WRITE) {
			ret = -EACCES;
			goto out;
		}
		vm_flags_clear(vma, VM_MAYWRITE);
	} else if (off == region) {
		r = &pd->tx;
	} else {
		ret = -EINVAL;
		goto out;
	}
	if (len > region) {
		ret = -EINVAL;
		goto out;
	}
	vm_flags_set(vma, VM_DONTEXPAND | VM_DONTDUMP);
	pd->mapping = f->f_mapping;
	for (i = 0, a = vma->vm_start; a < vma->vm_end; i++, a += PAGE_SIZE) {
		ret = vm_insert_page(vma, a, r->pages[i]);
		if (ret)
			break;
	}
out:
	mutex_unlock(&pd->lock);
	return ret;
}

static const struct file_operations perir_fops = {
	.owner		= THIS_MODULE,
	.open		= perir_open,
	.release	= perir_release,
	.unlocked_ioctl	= perir_ioctl,
	.compat_ioctl	= compat_ptr_ioctl,
	.poll		= perir_poll,
	.mmap		= perir_mmap,
	.llseek		= noop_llseek,
};

/* ------------------------------------------------------------------ probe / remove */

static int perir_check_xdma(struct perir_dev *pd)
{
	static const struct { u32 off; u32 target; } t[] = {
		{ PERIR_XDMA_H2C0_BASE, 0x0 }, { PERIR_XDMA_C2H0_BASE, 0x1 },
		{ PERIR_XDMA_IRQ_BASE, 0x2 }, { PERIR_XDMA_H2C0_SGDMA_BASE, 0x4 },
		{ PERIR_XDMA_C2H0_SGDMA_BASE, 0x5 }, { PERIR_XDMA_SGDMA_COMMON_BASE, 0x6 },
	};
	unsigned int i;

	/* identifier registers: [31:20] = 0x1FC, [19:16] = target (PG195) */
	for (i = 0; i < ARRAY_SIZE(t); i++) {
		u32 id = dma_rd(pd->bar1, t[i].off + PERIR_XDMA_CH_IDENTIFIER);

		if ((id >> 20) != PERIR_XDMA_SUBSYSTEM_ID || ((id >> 16) & 0xF) != t[i].target) {
			dev_err(&pd->pdev->dev, "XDMA target %u identifier 0x%08x unexpected\n",
				t[i].target, id);
			return -ENODEV;
		}
	}
	return 0;
}

static int perir_probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	struct perir_dev *pd;
	u16 lnksta = 0;
	u32 fpga_id;
	int ret;

	if (nblk < 8 || nblk > PERIR_PCIE_NBLK_MAX || irq_every < 1 || irq_every > nblk) {
		dev_err(&pdev->dev, "bad module parameters nblk=%u irq_every=%u\n",
			nblk, irq_every);
		return -EINVAL;
	}

	pd = kzalloc(sizeof(*pd), GFP_KERNEL);
	if (!pd)
		return -ENOMEM;
	kref_init(&pd->ref);
	mutex_init(&pd->lock);
	init_waitqueue_head(&pd->wq);
	pd->pdev = pci_dev_get(pdev);
	pd->id = -1;
	ret = ida_alloc(&perir_ida, GFP_KERNEL);
	if (ret < 0)
		goto fail_free;
	pd->id = ret;
	snprintf(pd->name, sizeof(pd->name), "perir%d", pd->id);

	ret = pci_enable_device(pdev);
	if (ret)
		goto fail_ida;
	ret = pci_request_regions(pdev, DRV_NAME);
	if (ret)
		goto fail_disable;
	if (pci_resource_len(pdev, 0) < PERIR_WINDOW_BYTES ||
	    pci_resource_len(pdev, 1) < PERIR_XDMA_MSIX_TABLE) {
		dev_err(&pdev->dev, "BAR sizes do not match the PeriR XDMA configuration\n");
		ret = -ENODEV;
		goto fail_regions;
	}
	pd->bar0 = pci_iomap(pdev, 0, 0);
	pd->bar1 = pci_iomap(pdev, 1, 0);
	if (!pd->bar0 || !pd->bar1) {
		ret = -ENOMEM;
		goto fail_iomap;
	}
	ret = perir_check_xdma(pd);
	if (ret)
		goto fail_iomap;
	fpga_id = win_rd(pd, PERIR_REG_ID);
	if (fpga_id != PERIR_ID_VALUE) {
		dev_err(&pdev->dev, "register window ID 0x%08x, expected 0x%08x\n",
			fpga_id, PERIR_ID_VALUE);
		ret = -ENODEV;
		goto fail_iomap;
	}

	pci_set_master(pdev);
	ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(64));
	if (ret)
		ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	if (ret) {
		dev_err(&pdev->dev, "no usable DMA mask\n");
		goto fail_master;
	}

	ret = ring_alloc(pd, &pd->rx, true);
	if (ret)
		goto fail_master;
	ret = ring_alloc(pd, &pd->tx, false);
	if (ret)
		goto fail_rx;
	ret = perir_setup_irqs(pd);
	if (ret)
		goto fail_tx;

	pcie_capability_read_word(pdev, PCI_EXP_LNKSTA, &lnksta);
	pd->link_speed = lnksta & PCI_EXP_LNKSTA_CLS;
	pd->link_width = (lnksta & PCI_EXP_LNKSTA_NLW) >> PCI_EXP_LNKSTA_NLW_SHIFT;

	pci_set_drvdata(pdev, pd);
	pd->misc.minor = MISC_DYNAMIC_MINOR;
	pd->misc.name = pd->name;
	pd->misc.fops = &perir_fops;
	pd->misc.parent = &pdev->dev;
	ret = misc_register(&pd->misc);
	if (ret)
		goto fail_irq;

	dev_info(&pdev->dev, "%s: PeriR build 0x%08x, link x%u gen%u, %s, %u blocks per ring\n",
		 pd->name, win_rd(pd, PERIR_REG_BUILD_ID), pd->link_width, pd->link_speed,
		 pd->irq_mode == PERIR_IRQ_MODE_MSIX ? "MSI-X" : "MSI", nblk);
	return 0;

fail_irq:
	perir_free_irqs(pd);
fail_tx:
	ring_free(pd, &pd->tx);
fail_rx:
	ring_free(pd, &pd->rx);
fail_master:
	pci_clear_master(pdev);
fail_iomap:
	if (pd->bar1)
		pci_iounmap(pdev, pd->bar1);
	if (pd->bar0)
		pci_iounmap(pdev, pd->bar0);
fail_regions:
	pci_release_regions(pdev);
fail_disable:
	pci_disable_device(pdev);
fail_ida:
fail_free:
	/* perir_dev_free releases the ID (if any) and the pci_dev reference */
	kref_put(&pd->ref, perir_dev_free);
	return ret;
}

static void perir_teardown(struct pci_dev *pdev, bool device_present)
{
	struct perir_dev *pd = pci_get_drvdata(pdev);

	misc_deregister(&pd->misc);
	mutex_lock(&pd->lock);
	if (!device_present)
		pd->gone = true;	/* surprise removal: no MMIO beyond this point */
	if (pd->owner)
		perir_release_owner(pd);
	ring_stop(pd, &pd->rx);
	ring_stop(pd, &pd->tx);
	if (!pd->gone) {
		dma_wr(pd->bar1, PERIR_XDMA_IRQ_BASE + PERIR_XDMA_IRQ_CHANNEL_INT_EN, 0);
		dma_wr(pd->bar1, PERIR_XDMA_IRQ_BASE + PERIR_XDMA_IRQ_USER_INT_EN, 0);
	}
	pd->gone = true;
	mutex_unlock(&pd->lock);
	wake_up_interruptible_all(&pd->wq);

	perir_free_irqs(pd);
	pci_clear_master(pdev);
	ring_free(pd, &pd->tx);
	ring_free(pd, &pd->rx);
	pci_iounmap(pdev, pd->bar1);
	pci_iounmap(pdev, pd->bar0);
	pci_release_regions(pdev);
	pci_disable_device(pdev);
	pci_set_drvdata(pdev, NULL);
	kref_put(&pd->ref, perir_dev_free);
}

static void perir_remove(struct pci_dev *pdev)
{
	perir_teardown(pdev, pci_device_is_present(pdev));
}

static void perir_shutdown(struct pci_dev *pdev)
{
	struct perir_dev *pd = pci_get_drvdata(pdev);

	if (!pd)
		return;
	mutex_lock(&pd->lock);
	if (pd->owner)
		perir_release_owner(pd);
	ring_stop(pd, &pd->rx);
	ring_stop(pd, &pd->tx);
	mutex_unlock(&pd->lock);
	pci_clear_master(pdev);
}

static const struct pci_device_id perir_ids[] = {
	{ PCI_DEVICE_SUB(PERIR_PCIE_VENDOR_ID, PERIR_PCIE_DEVICE_ID,
			 PERIR_PCIE_SUBSYS_VENDOR_ID, PERIR_PCIE_SUBSYS_ID) },
	{ }
};
MODULE_DEVICE_TABLE(pci, perir_ids);

static struct pci_driver perir_driver = {
	.name		= DRV_NAME,
	.id_table	= perir_ids,
	.probe		= perir_probe,
	.remove		= perir_remove,
	.shutdown	= perir_shutdown,
};
module_pci_driver(perir_driver);

MODULE_DESCRIPTION("PeriR SDR PCIe (AMD XDMA) driver");
MODULE_AUTHOR("PeriR project");
MODULE_LICENSE("GPL");

/* SPDX-License-Identifier: (GPL-2.0 WITH Linux-syscall-note) OR MIT */
/*
 * PeriR PCIe kernel module user interface (/dev/perirN).
 *
 * Register, protocol and XDMA constants come from the generated perir_regs.h
 * (scripts/gen_registers.py, single source config/perir_registers.yaml); this file only adds
 * the character-device interface. Contract: docs/architecture.md section 6.
 *
 * Model
 *   - One open file handle at a time may own the device (PERIR_IOC_ACQUIRE). Every other
 *     handle is read-only: REG_READ, INFO and STATUS work, everything else fails with EPERM.
 *     Closing the owning handle (or the process dying) stops both rings and releases
 *     ownership in the FPGA.
 *   - Each direction has a ring of `nblk` blocks of PERIR_PCIE_BLOCK_BYTES bytes, mapped
 *     into the process with mmap(): RX blocks at offset `rx_mmap_offset`, TX blocks at
 *     `tx_mmap_offset` (info.nblk * block_bytes bytes each). The RX mapping is read-only.
 *   - Blocks are used strictly in ring order. Indices returned by the WAIT calls are ring
 *     positions 0 .. nblk-1; `count` blocks starting at `first` (wrapping) are yours.
 *   - RX: RX_START arms the C2H engine with every block; then the owner sets STRM_CTRL.RX_EN
 *     through REG_WRITE. RX_WAIT returns completed (DONE) blocks, already synchronised for
 *     the CPU. RX_RELEASE gives the oldest `count` DONE blocks back to the engine.
 *   - TX: TX_START arms the H2C engine with no credits; the owner sets STRM_CTRL.TX_EN.
 *     TX_WAIT returns FREE blocks the process may fill; TX_SUBMIT queues the next `count`
 *     filled blocks; the engine reads them and they become FREE again.
 *   - poll(): POLLIN when RX blocks are DONE, POLLOUT when TX blocks are FREE, POLLPRI when
 *     the FPGA user interrupt (IRQ_STATUS & IRQ_ENABLE) fired since the last STATUS call,
 *     POLLERR after a DMA error (the ring must be stopped and restarted).
 */
#ifndef PERIR_UAPI_H
#define PERIR_UAPI_H

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/ioctl.h>
#else
#include <stdint.h>
#include <sys/ioctl.h>
typedef uint32_t __u32;
typedef uint64_t __u64;
#endif

#include "perir_regs.h"

#define PERIR_UAPI_VERSION 1u

/* Block header as it appears at the start of every block (docs/data_formats.md 2.2),
 * little-endian. */
struct perir_block_hdr {
	__u32 magic;      /* PERIR_BLOCK_MAGIC */
	__u32 ver_flags;  /* [7:0] BLK_VER, [15:8] FLAGS (PERIR_BLK_FLAG_*), [31:16] FMT */
	__u32 seq;
	__u32 nsamp;
	__u64 sample_idx;
	__u64 rsvd;
};

struct perir_info {
	__u32 uapi_version;    /* PERIR_UAPI_VERSION */
	__u32 nblk;            /* blocks per ring */
	__u32 block_bytes;     /* PERIR_PCIE_BLOCK_BYTES */
	__u32 irq_every;       /* completion interrupt every K blocks */
	__u64 rx_mmap_offset;
	__u64 tx_mmap_offset;
	__u32 irq_mode;        /* PERIR_IRQ_MODE_* */
	__u32 link_width;      /* negotiated PCIe link width (lanes) */
	__u32 link_speed;      /* negotiated PCIe link speed (1 = 2.5 GT/s, 2 = 5 GT/s) */
	__u32 rsvd;
};

#define PERIR_IRQ_MODE_MSIX 1u
#define PERIR_IRQ_MODE_MSI  2u

struct perir_reg {
	__u32 addr;            /* byte address in the PeriR window, 32-bit aligned */
	__u32 value;
};

struct perir_wait {
	__u32 min_blocks;      /* in: return once at least this many blocks are available (>= 1) */
	__u32 timeout_ms;      /* in: 0 = do not wait */
	__u32 first;           /* out: ring index of the first available block */
	__u32 count;           /* out: number of available blocks (may be 0 on timeout) */
};

#define PERIR_ACQUIRE_FORCE 1u   /* take ownership away from USB (PCIe has priority) */

#define PERIR_RING_STOPPED 0u
#define PERIR_RING_RUNNING 1u
#define PERIR_RING_ERROR   2u

struct perir_ring_status {
	__u32 state;           /* PERIR_RING_* */
	__u32 xdma_status;     /* last XDMA channel status (PG195 Channel Status 0x40) */
	__u64 completed;       /* blocks completed since the ring was started */
	__u64 handed;          /* RX: blocks released to the engine; TX: blocks submitted */
	__u32 avail;           /* RX: DONE blocks waiting; TX: FREE blocks */
	__u32 rsvd;
};

struct perir_status {
	struct perir_ring_status rx;
	struct perir_ring_status tx;
	__u64 user_irqs;       /* FPGA user interrupts seen */
	__u32 owner;           /* 1 = this handle owns the device */
	__u32 link_up;         /* PCIe link up as seen by the driver (device present) */
};

#define PERIR_IOC_MAGIC 0xB7

#define PERIR_IOC_INFO       _IOR(PERIR_IOC_MAGIC, 0x00, struct perir_info)
#define PERIR_IOC_REG_READ   _IOWR(PERIR_IOC_MAGIC, 0x01, struct perir_reg)
#define PERIR_IOC_REG_WRITE  _IOW(PERIR_IOC_MAGIC, 0x02, struct perir_reg)
#define PERIR_IOC_ACQUIRE    _IOW(PERIR_IOC_MAGIC, 0x03, __u32)
#define PERIR_IOC_RELEASE    _IO(PERIR_IOC_MAGIC, 0x04)
#define PERIR_IOC_RX_START   _IO(PERIR_IOC_MAGIC, 0x05)
#define PERIR_IOC_RX_STOP    _IO(PERIR_IOC_MAGIC, 0x06)
#define PERIR_IOC_RX_WAIT    _IOWR(PERIR_IOC_MAGIC, 0x07, struct perir_wait)
#define PERIR_IOC_RX_RELEASE _IOW(PERIR_IOC_MAGIC, 0x08, __u32)
#define PERIR_IOC_TX_START   _IO(PERIR_IOC_MAGIC, 0x09)
#define PERIR_IOC_TX_STOP    _IO(PERIR_IOC_MAGIC, 0x0A)
#define PERIR_IOC_TX_WAIT    _IOWR(PERIR_IOC_MAGIC, 0x0B, struct perir_wait)
#define PERIR_IOC_TX_SUBMIT  _IOW(PERIR_IOC_MAGIC, 0x0C, __u32)
#define PERIR_IOC_STATUS     _IOR(PERIR_IOC_MAGIC, 0x0D, struct perir_status)

#endif /* PERIR_UAPI_H */

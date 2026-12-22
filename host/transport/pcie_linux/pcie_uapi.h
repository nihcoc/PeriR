/* SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0 */
/*
 * C wrappers around the PeriR kernel module ioctls (host/driver/include/perir_uapi.h). They
 * live in a C file because the uapi's `struct perir_status` and libperir's `perir_status`
 * typedef cannot share one C++ scope (C keeps struct tags apart). Each call returns 0 or a
 * negative errno.
 */
#ifndef PERIR_PCIE_UAPI_H
#define PERIR_PCIE_UAPI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct pcie_u_info {
    uint32_t nblk, block_bytes, link_width, link_speed;
    uint64_t rx_mmap_offset, tx_mmap_offset;
};

int pcie_u_open(unsigned index, struct pcie_u_info *info);   /* fd, -ENOENT, -EPROTO (uapi version) */
int pcie_u_reg_read(int fd, uint32_t addr, uint32_t *value);
int pcie_u_reg_write(int fd, uint32_t addr, uint32_t value);
int pcie_u_acquire(int fd, int force);
int pcie_u_release(int fd);
int pcie_u_rx_start(int fd);
int pcie_u_rx_stop(int fd);
int pcie_u_rx_wait(int fd, uint32_t timeout_ms, uint32_t *first, uint32_t *count);
int pcie_u_rx_release(int fd, uint32_t count);
int pcie_u_tx_start(int fd);
int pcie_u_tx_stop(int fd);
int pcie_u_tx_wait(int fd, uint32_t timeout_ms, uint32_t *first, uint32_t *count);
int pcie_u_tx_submit(int fd, uint32_t count);
/* ring_errors: number of rings in the ERROR state; the call also re-arms the user interrupt */
int pcie_u_status(int fd, uint32_t *ring_errors);

#ifdef __cplusplus
}
#endif

#endif

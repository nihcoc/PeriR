/* SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0 */
/* Thin ioctl wrappers for the PCIe backend (see pcie_uapi.h). */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "pcie_uapi.h"
#include "perir_uapi.h"

static int ret(int r)
{
    return r ? -errno : 0;
}

int pcie_u_open(unsigned index, struct pcie_u_info *out)
{
    char path[32];
    struct perir_info info;
    int fd;
    snprintf(path, sizeof path, "/dev/perir%u", index);
    fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -errno;
    memset(&info, 0, sizeof info);
    if (ioctl(fd, PERIR_IOC_INFO, &info) || info.uapi_version != PERIR_UAPI_VERSION) {
        close(fd);
        return -EPROTO;
    }
    out->nblk = info.nblk;
    out->block_bytes = info.block_bytes;
    out->link_width = info.link_width;
    out->link_speed = info.link_speed;
    out->rx_mmap_offset = info.rx_mmap_offset;
    out->tx_mmap_offset = info.tx_mmap_offset;
    return fd;
}

int pcie_u_reg_read(int fd, uint32_t addr, uint32_t *value)
{
    struct perir_reg r = {addr, 0};
    if (ioctl(fd, PERIR_IOC_REG_READ, &r))
        return -errno;
    *value = r.value;
    return 0;
}

int pcie_u_reg_write(int fd, uint32_t addr, uint32_t value)
{
    struct perir_reg r = {addr, value};
    return ret(ioctl(fd, PERIR_IOC_REG_WRITE, &r));
}

int pcie_u_acquire(int fd, int force)
{
    __u32 flags = force ? PERIR_ACQUIRE_FORCE : 0;
    return ret(ioctl(fd, PERIR_IOC_ACQUIRE, &flags));
}

int pcie_u_release(int fd)
{
    return ret(ioctl(fd, PERIR_IOC_RELEASE));
}

int pcie_u_rx_start(int fd)
{
    return ret(ioctl(fd, PERIR_IOC_RX_START));
}

int pcie_u_rx_stop(int fd)
{
    return ret(ioctl(fd, PERIR_IOC_RX_STOP));
}

static int wait_blocks(int fd, unsigned long req, uint32_t timeout_ms, uint32_t *first, uint32_t *count)
{
    struct perir_wait w = {1, timeout_ms, 0, 0};
    if (ioctl(fd, req, &w)) {
        if (errno != EINTR)
            return -errno;
        w.count = 0;        /* a signal interrupted the wait: report "nothing yet" (timeout) */
    }
    *first = w.first;
    *count = w.count;
    return 0;
}

int pcie_u_rx_wait(int fd, uint32_t timeout_ms, uint32_t *first, uint32_t *count)
{
    return wait_blocks(fd, PERIR_IOC_RX_WAIT, timeout_ms, first, count);
}

int pcie_u_rx_release(int fd, uint32_t count)
{
    __u32 n = count;
    return ret(ioctl(fd, PERIR_IOC_RX_RELEASE, &n));
}

int pcie_u_tx_start(int fd)
{
    return ret(ioctl(fd, PERIR_IOC_TX_START));
}

int pcie_u_tx_stop(int fd)
{
    return ret(ioctl(fd, PERIR_IOC_TX_STOP));
}

int pcie_u_tx_wait(int fd, uint32_t timeout_ms, uint32_t *first, uint32_t *count)
{
    return wait_blocks(fd, PERIR_IOC_TX_WAIT, timeout_ms, first, count);
}

int pcie_u_tx_submit(int fd, uint32_t count)
{
    __u32 n = count;
    return ret(ioctl(fd, PERIR_IOC_TX_SUBMIT, &n));
}

int pcie_u_status(int fd, uint32_t *ring_errors)
{
    struct perir_status st;
    memset(&st, 0, sizeof st);
    if (ioctl(fd, PERIR_IOC_STATUS, &st))
        return -errno;
    *ring_errors = (st.rx.state == PERIR_RING_ERROR) + (st.tx.state == PERIR_RING_ERROR);
    return 0;
}

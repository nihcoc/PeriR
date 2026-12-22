/* SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0 */
/*
 * PeriR platform layer for the ADI no-OS AD9361 driver: the SPI, GPIO, delay and AXI-register
 * hooks the driver calls (no_os_spi_platform_ops, no_os_gpio_platform_ops, no_os_udelay,
 * no_os_mdelay, no_os_get_time, no_os_axi_io_read/write), mapped onto the PeriR register window:
 *
 *   SPI   AD9364 transfers become single-byte SPI_CMD words (docs/register_map.md section 5).
 *         A multi-byte access (instruction NB > 0) is split into bytes with the address
 *         counting down, the order of the AD9364's own MSB-first multi-byte transfer
 *         (ADI ad9361_spi_readm logs reg-- per byte). Writes are queued; a read, a GPIO or
 *         ADI-core access, or perir_rf_sync() flushes the queue in one FIFO_WRITE and waits for
 *         the engine to go idle, so the AD9364 sees every access in program order.
 *   DELAY no_os_udelay/mdelay become SPI DELAY commands in the same queue (at most 65535 us
 *         each), so a delay starts after the writes before it on the FPGA and costs no extra
 *         USB round trip.
 *   GPIO  number 0 = RESETB (AD_CTRL.RESETB_RELEASE), number 1 = SYNC_IN (AD_CTRL.SYNC_IN).
 *   AXI   no_os_axi_io_* address = base + offset inside the PeriR window (ADI core at 0x10000).
 *         These functions carry no device context, so the RF layer sets perir_rf_current
 *         (thread-local) while it holds the device lock.
 *   ALLOC no_os_malloc/calloc/free and the no_os_mutex_* calls are defined here instead of
 *         ADI's util/no_os_alloc.c and util/no_os_mutex.c, whose weak default definitions do
 *         not link in a MinGW DLL. Same behaviour: the C allocator, and no locking (every
 *         driver call already runs under the device lock).
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L   /* nanosleep, clock_gettime */
#endif
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#include <windows.h>
#endif

#include "no_os_alloc.h"
#include "no_os_axi_io.h"
#include "no_os_delay.h"
#include "no_os_gpio.h"
#include "no_os_mutex.h"
#include "no_os_spi.h"

#include "perir.h"
#include "perir_regs.h"
#include "perir_rf_internal.h"

_Thread_local struct perir_rf *perir_rf_current;

#define SPI_FIFO_DEPTH  (1u << PERIR_SPI_FIFO_LOG2_DEPTH)
#define SPI_ADDR_MASK   0x3FFu
#define SPI_DELAY_MAX   0xFFFFu

static uint32_t spi_cmd(uint32_t op, uint32_t addr, uint32_t arg)
{
    return (op << 30) | ((addr & SPI_ADDR_MASK) << 16) | (arg & 0xFFFFu);
}

static int32_t to_errno(int32_t perir_err)
{
    switch (perir_err) {
    case PERIR_OK: return 0;
    case PERIR_E_TIMEOUT: return -ETIMEDOUT;
    case PERIR_E_RANGE: return -EINVAL;
    case PERIR_E_NOT_OWNER: return -EPERM;
    case PERIR_E_BUSY: return -EBUSY;
    default: return -EIO;
    }
}

static void host_sleep_us(uint64_t us)
{
#if defined(_WIN32)
    Sleep((DWORD)((us + 999u) / 1000u));
#else
    struct timespec ts;
    ts.tv_sec = (time_t)(us / 1000000u);
    ts.tv_nsec = (long)((us % 1000000u) * 1000u);
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
        ;
#endif
}

static uint64_t now_us(void)
{
#if defined(_WIN32)
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint64_t)(c.QuadPart / (f.QuadPart / 1000000));
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
#endif
}

/* ---------------------------------------------------------------- SPI queue */

/* Wait until the SPI engine is idle and its command FIFO empty. The deadline covers the
 * queued delays plus a margin per command (one transfer is 24 SCLK cycles, at most a few us). */
static int32_t spi_wait_idle(struct perir_rf *rf, uint64_t budget_us)
{
    uint64_t deadline = now_us() + budget_us + 200000u;
    for (;;) {
        uint32_t st = 0;
        int32_t r = rf->io.reg_read(rf->io.ctx, PERIR_REG_SPI_STATUS, &st);
        if (r)
            return r;
        if (st & PERIR_SPI_STATUS_CMD_OVERFLOW_MASK)
            return PERIR_E_IO;
        if (!(st & PERIR_SPI_STATUS_BUSY_MASK) && (st & PERIR_SPI_STATUS_CMD_EMPTY_MASK))
            return PERIR_OK;
        if (now_us() > deadline)
            return PERIR_E_TIMEOUT;
        host_sleep_us(rf->pending_delay_us > 1000u ? 1000u : 50u);
    }
}

int32_t perir_rf_flush(struct perir_rf *rf)
{
    int32_t r;
    uint64_t budget;
    if (rf->nq == 0)
        return rf->sticky_err;
    r = rf->io.fifo_write(rf->io.ctx, PERIR_REG_SPI_CMD, rf->queue, rf->nq);
    budget = rf->pending_delay_us + (uint64_t)rf->nq * 20u;
    rf->nq = 0;
    if (!r)
        r = spi_wait_idle(rf, budget);
    rf->pending_delay_us = 0;
    if (r && !rf->sticky_err)
        rf->sticky_err = r;
    return r;
}

static int32_t spi_push(struct perir_rf *rf, uint32_t word)
{
    if (rf->nq == SPI_FIFO_DEPTH) {
        int32_t r = perir_rf_flush(rf);
        if (r)
            return r;
    }
    rf->queue[rf->nq++] = word;
    return PERIR_OK;
}

static int32_t spi_read_bytes(struct perir_rf *rf, uint32_t addr, uint8_t *out, uint32_t n)
{
    uint32_t i, rsp[8];
    int32_t r;
    /* READ results go to the 256-entry response FIFO; at most 8 here (NB <= 8), and the queue
     * is flushed with them, so the response FIFO never holds more than one access */
    for (i = 0; i < n; i++) {
        r = spi_push(rf, spi_cmd(PERIR_SPI_OP_READ, addr - i, 0));
        if (r)
            return r;
    }
    r = perir_rf_flush(rf);
    if (r)
        return r;
    r = rf->io.fifo_read(rf->io.ctx, PERIR_REG_SPI_RSP, rsp, n);
    if (r)
        return r;
    for (i = 0; i < n; i++) {
        if ((rsp[i] & PERIR_SPI_RSP_EMPTY_MASK) ||
            ((rsp[i] & PERIR_SPI_RSP_ADDR_MASK) >> PERIR_SPI_RSP_ADDR_LSB) != ((addr - i) & SPI_ADDR_MASK))
            return PERIR_E_PROTOCOL;
        out[i] = (uint8_t)(rsp[i] & PERIR_SPI_RSP_DATA_MASK);
    }
    return PERIR_OK;
}

/* no_os_spi_platform_ops.write_and_read: buf = 16-bit instruction (big-endian) + data */
static int32_t perir_spi_write_and_read(struct no_os_spi_desc *desc, uint8_t *buf, uint16_t len)
{
    struct perir_rf *rf = (struct perir_rf *)desc->extra;
    uint32_t instr, n, addr, i;
    int32_t r;
    if (!rf || len < 3)
        return -EINVAL;
    instr = ((uint32_t)buf[0] << 8) | buf[1];
    n = ((instr >> 12) & 0x7u) + 1u;
    addr = instr & SPI_ADDR_MASK;
    if (len != 2u + n)
        return -EINVAL;
    if (instr & 0x8000u) {
        for (i = 0; i < n; i++) {
            r = spi_push(rf, spi_cmd(PERIR_SPI_OP_WRITE, addr - i, buf[2 + i]));
            if (r)
                return to_errno(r);
        }
        return 0;
    }
    return to_errno(spi_read_bytes(rf, addr, &buf[2], n));
}

static int32_t perir_spi_init(struct no_os_spi_desc **desc, const struct no_os_spi_init_param *param)
{
    struct no_os_spi_desc *d = (struct no_os_spi_desc *)calloc(1, sizeof(*d));
    if (!d)
        return -ENOMEM;
    d->device_id = param->device_id;
    d->max_speed_hz = param->max_speed_hz;
    d->chip_select = param->chip_select;
    d->mode = param->mode;
    d->bit_order = param->bit_order;
    d->extra = param->extra;
    *desc = d;
    return 0;
}

static int32_t perir_spi_remove(struct no_os_spi_desc *desc)
{
    free(desc);
    return 0;
}

const struct no_os_spi_platform_ops perir_spi_ops = {
    .init = perir_spi_init,
    .write_and_read = perir_spi_write_and_read,
    .remove = perir_spi_remove,
};

/* ---------------------------------------------------------------- GPIO */

#define PERIR_GPIO_RESETB 0
#define PERIR_GPIO_SYNC   1

static int32_t gpio_get(struct no_os_gpio_desc **desc, const struct no_os_gpio_init_param *param)
{
    struct no_os_gpio_desc *d;
    if (param->number != PERIR_GPIO_RESETB && param->number != PERIR_GPIO_SYNC)
        return -EINVAL;
    d = (struct no_os_gpio_desc *)calloc(1, sizeof(*d));
    if (!d)
        return -ENOMEM;
    d->number = param->number;
    d->extra = param->extra;
    *desc = d;
    return 0;
}

static int32_t gpio_remove(struct no_os_gpio_desc *desc)
{
    free(desc);
    return 0;
}

static int32_t gpio_set(struct no_os_gpio_desc *desc, uint8_t value)
{
    struct perir_rf *rf = (struct perir_rf *)desc->extra;
    uint32_t mask = desc->number == PERIR_GPIO_RESETB ? PERIR_AD_CTRL_RESETB_RELEASE_MASK
                                                      : PERIR_AD_CTRL_SYNC_IN_MASK;
    uint32_t v = 0;
    int32_t r = perir_rf_flush(rf);
    if (!r)
        r = rf->io.reg_read(rf->io.ctx, PERIR_REG_AD_CTRL, &v);
    if (!r)
        r = rf->io.reg_write(rf->io.ctx, PERIR_REG_AD_CTRL, value ? (v | mask) : (v & ~mask));
    return to_errno(r);
}

static int32_t gpio_out(struct no_os_gpio_desc *desc, uint8_t value)
{
    return gpio_set(desc, value);
}

static int32_t gpio_value(struct no_os_gpio_desc *desc, uint8_t *value)
{
    struct perir_rf *rf = (struct perir_rf *)desc->extra;
    uint32_t mask = desc->number == PERIR_GPIO_RESETB ? PERIR_AD_CTRL_RESETB_RELEASE_MASK
                                                      : PERIR_AD_CTRL_SYNC_IN_MASK;
    uint32_t v = 0;
    int32_t r = perir_rf_flush(rf);
    if (!r)
        r = rf->io.reg_read(rf->io.ctx, PERIR_REG_AD_CTRL, &v);
    *value = (v & mask) ? 1 : 0;
    return to_errno(r);
}

static int32_t gpio_dir(struct no_os_gpio_desc *desc, uint8_t *dir)
{
    (void)desc;
    *dir = NO_OS_GPIO_OUT;
    return 0;
}

static int32_t gpio_in(struct no_os_gpio_desc *desc)
{
    (void)desc;
    return -ENOSYS;     /* both PeriR control pins are FPGA outputs */
}

const struct no_os_gpio_platform_ops perir_gpio_ops = {
    .gpio_ops_get = gpio_get,
    .gpio_ops_get_optional = gpio_get,
    .gpio_ops_remove = gpio_remove,
    .gpio_ops_direction_input = gpio_in,
    .gpio_ops_direction_output = gpio_out,
    .gpio_ops_get_direction = gpio_dir,
    .gpio_ops_set_value = gpio_set,
    .gpio_ops_get_value = gpio_value,
};

/* ---------------------------------------------------------------- delays */

void no_os_udelay(uint32_t usecs)
{
    struct perir_rf *rf = perir_rf_current;
    if (!rf || rf->sticky_err) {
        host_sleep_us(usecs);
        return;
    }
    while (usecs) {
        uint32_t d = usecs > SPI_DELAY_MAX ? SPI_DELAY_MAX : usecs;
        if (spi_push(rf, spi_cmd(PERIR_SPI_OP_DELAY, 0, d)))
            return;
        rf->pending_delay_us += d;
        usecs -= d;
    }
}

void no_os_mdelay(uint32_t msecs)
{
    while (msecs) {
        uint32_t d = msecs > 60u ? 60u : msecs;
        no_os_udelay(d * 1000u);
        msecs -= d;
    }
}

struct no_os_time no_os_get_time(void)
{
    struct no_os_time t;
    uint64_t us = now_us();
    t.s = (uint32_t)(us / 1000000u);
    t.us = (uint32_t)(us % 1000000u);
    return t;
}

/* ---------------------------------------------------------------- ADI core registers */

int32_t no_os_axi_io_read(uint32_t base, uint32_t offset, uint32_t *data)
{
    struct perir_rf *rf = perir_rf_current;
    int32_t r;
    if (!rf)
        return -ENODEV;
    r = perir_rf_flush(rf);
    if (!r)
        r = rf->io.reg_read(rf->io.ctx, base + offset, data);
    return to_errno(r);
}

int32_t no_os_axi_io_write(uint32_t base, uint32_t offset, uint32_t data)
{
    struct perir_rf *rf = perir_rf_current;
    int32_t r;
    if (!rf)
        return -ENODEV;
    r = perir_rf_flush(rf);
    if (!r)
        r = rf->io.reg_write(rf->io.ctx, base + offset, data);
    return to_errno(r);
}

/* ---------------------------------------------------------------- allocation and locking */

void *no_os_malloc(size_t size)
{
    return malloc(size);
}

void *no_os_calloc(size_t nitems, size_t size)
{
    return calloc(nitems, size);
}

void no_os_free(void *ptr)
{
    free(ptr);
}

void no_os_mutex_init(void **mutex)
{
    *mutex = NULL;
}

void no_os_mutex_lock(void *mutex)
{
    (void)mutex;
}

void no_os_mutex_unlock(void *mutex)
{
    (void)mutex;
}

void no_os_mutex_remove(void *mutex)
{
    (void)mutex;
}

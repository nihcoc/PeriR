/* SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0 */
/*
 * libperir RF layer: AD9364 control through the ADI no-OS AD9361 driver (third_party/
 * adi-no-os, branch 2023_R2, AD9364_DEVICE) over the PeriR register window. This is the only
 * code that configures the AD9364 (docs/architecture.md section 7, D2). C interface so the
 * ADI sources stay plain C; the caller (src/rf.cpp) serialises every call per device.
 *
 * Every function returns 0 or a negative PERIR_E_* code (perir.h).
 */
#ifndef PERIR_RF_H
#define PERIR_RF_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* register access supplied by the transport (perir.h status codes) */
struct perir_rf_io {
    void *ctx;
    int32_t (*reg_read)(void *ctx, uint32_t addr, uint32_t *value);
    int32_t (*reg_write)(void *ctx, uint32_t addr, uint32_t value);
    int32_t (*fifo_write)(void *ctx, uint32_t addr, const uint32_t *words, size_t n);
    int32_t (*fifo_read)(void *ctx, uint32_t addr, uint32_t *words, size_t n);
};

struct perir_rf;

/* Releases RESETB and runs ad9361_init (setup, calibrations, digital interface tune).
 * spi_bus_id must be unique among open devices (0 .. 7, ADI's SPI bus table). */
int32_t perir_rf_open(struct perir_rf **out, const struct perir_rf_io *io, uint32_t spi_bus_id);
/* Frees the driver state; leaves the AD9364 running. */
void perir_rf_close(struct perir_rf *rf);

/* Flush queued SPI work and wait until the SPI engine is idle. Called at the end of every
 * RF call so a call returns only after the AD9364 has executed it. */
int32_t perir_rf_sync(struct perir_rf *rf);

/* dir: 1 = RX, 2 = TX (perir_dir) */
int32_t perir_rf_set_lo(struct perir_rf *rf, int dir, uint64_t hz);
int32_t perir_rf_get_lo(struct perir_rf *rf, int dir, uint64_t *hz);
/* base sample rate of the AD9364 (one clock chain for RX and TX) */
int32_t perir_rf_set_rate(struct perir_rf *rf, uint32_t sps);
int32_t perir_rf_get_rate(struct perir_rf *rf, int dir, uint32_t *sps);
int32_t perir_rf_set_bw(struct perir_rf *rf, int dir, uint32_t hz);
int32_t perir_rf_get_bw(struct perir_rf *rf, int dir, uint32_t *hz);
int32_t perir_rf_set_rx_gain(struct perir_rf *rf, int32_t db);
int32_t perir_rf_get_rx_gain(struct perir_rf *rf, int32_t *db);
/* top entry of the gain table the driver has loaded for the current RX LO; no register access */
int32_t perir_rf_get_rx_gain_max(struct perir_rf *rf, int32_t *db);
int32_t perir_rf_set_tx_atten(struct perir_rf *rf, uint32_t mdb);
int32_t perir_rf_get_tx_atten(struct perir_rf *rf, uint32_t *mdb);
/* 0 manual, 1 fast attack AGC, 2 slow attack AGC, 3 hybrid AGC (ADI RF_GAIN_* order) */
int32_t perir_rf_set_gain_mode(struct perir_rf *rf, uint8_t mode);
int32_t perir_rf_get_gain_mode(struct perir_rf *rf, uint8_t *mode);

/* lowest base rate without the AD9364 FIR decimation: MIN_ADC_CLK / (HB3 x HB2 x HB1) */
#define PERIR_RF_MIN_RATE_HZ (25000000.0 / 12.0)
#define PERIR_RF_MAX_RATE_HZ 61440000.0

#ifdef __cplusplus
}
#endif

#endif

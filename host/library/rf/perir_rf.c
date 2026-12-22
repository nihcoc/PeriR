/* SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0 */
/*
 * libperir RF layer: AD9364 configuration with the ADI no-OS AD9361 driver (unmodified, in
 * third_party/adi-no-os) over the platform hooks of perir_noos_platform.c. Every entry point
 * makes the device current for the context-free hooks, clears the error state, runs the
 * driver call, then flushes the SPI queue so the call returns after the AD9364 executed it.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "ad9361_api.h"
#include "axi_dac_core.h"
#include "perir.h"
#include "perir_rf_internal.h"

extern const AD9361_InitParam perir_ad9364_default_init;
extern struct axi_dac_init perir_tx_dac_init;

static int32_t from_errno(int32_t r)
{
    if (r >= 0)
        return PERIR_OK;
    switch (r) {
    case -EINVAL: return PERIR_E_RANGE;
    case -ETIMEDOUT: return PERIR_E_TIMEOUT;
    case -EPERM: return PERIR_E_NOT_OWNER;
    case -EBUSY: return PERIR_E_BUSY;
    case -ENOMEM: return PERIR_E_IO;
    default: return PERIR_E_IO;
    }
}

static void begin(struct perir_rf *rf)
{
    perir_rf_current = rf;
    rf->sticky_err = 0;
}

/* the driver's own error wins; otherwise a transport error from the queue */
static int32_t end(struct perir_rf *rf, int32_t driver_ret)
{
    int32_t r = perir_rf_flush(rf);
    int32_t e = rf->sticky_err ? rf->sticky_err : r;
    perir_rf_current = NULL;
    if (e)
        return e;
    return from_errno(driver_ret);
}

int32_t perir_rf_open(struct perir_rf **out, const struct perir_rf_io *io, uint32_t spi_bus_id)
{
    struct perir_rf *rf;
    AD9361_InitParam p;
    uint32_t st = 0;
    int32_t r;

    rf = (struct perir_rf *)calloc(1, sizeof(*rf));
    if (!rf)
        return PERIR_E_IO;
    rf->io = *io;

    /* empty both SPI FIFOs and clear their sticky errors, then enable the engine */
    r = io->reg_write(io->ctx, PERIR_REG_SOFT_RESET, PERIR_SOFT_RESET_SPI_FLUSH_MASK);
    if (!r)
        r = io->reg_read(io->ctx, PERIR_REG_SPI_CTRL, &st);
    if (!r && !(st & PERIR_SPI_CTRL_ENABLE_MASK))
        r = io->reg_write(io->ctx, PERIR_REG_SPI_CTRL, st | PERIR_SPI_CTRL_ENABLE_MASK);
    if (r) {
        free(rf);
        return r;
    }

    p = perir_ad9364_default_init;
    p.gpio_resetb.number = 0;           /* AD_CTRL.RESETB_RELEASE */
    p.gpio_resetb.extra = rf;
    p.gpio_sync.number = -1;            /* not used: one device, no multi-chip sync */
    p.gpio_cal_sw1.number = -1;
    p.gpio_cal_sw2.number = -1;
    p.spi_param.device_id = spi_bus_id;
    p.spi_param.extra = rf;

    begin(rf);
    r = ad9361_init(&rf->phy, &p);
    r = end(rf, r);
    if (r) {
        /* ad9361_init frees its own state on failure */
        free(rf);
        return r;
    }

    /* The axi_ad9361 TX channels power up with the DDS as their data source (data select 0,
     * ADI up_dac_channel.v), and ad9361_init leaves them so: the AD9364, now in FDD, would
     * transmit the DDS tone. As in ADI's projects/ad9361/src/main.c, initialise the DAC core
     * after ad9361_init, then select the user data path (data select 2, the PeriR TX stream,
     * which sends zeros while no stream runs). */
    begin(rf);
    r = axi_dac_init(&rf->phy->tx_dac, &perir_tx_dac_init);
    if (!r)
        r = axi_dac_set_datasel(rf->phy->tx_dac, -1, AXI_DAC_DATA_SEL_DMA);
    r = end(rf, r ? -EIO : 0);
    if (r) {
        rf->phy->tx_dac = NULL;
        perir_rf_close(rf);
        return r;
    }
    *out = rf;
    return PERIR_OK;
}

void perir_rf_close(struct perir_rf *rf)
{
    if (!rf)
        return;
    begin(rf);
    if (rf->phy) {
        if (rf->phy->tx_dac)
            axi_dac_remove(rf->phy->tx_dac);
        ad9361_remove(rf->phy);
    }
    perir_rf_current = NULL;
    free(rf);
}

int32_t perir_rf_sync(struct perir_rf *rf)
{
    begin(rf);
    return end(rf, 0);
}

int32_t perir_rf_set_lo(struct perir_rf *rf, int dir, uint64_t hz)
{
    begin(rf);
    return end(rf, dir == 1 ? ad9361_set_rx_lo_freq(rf->phy, hz) : ad9361_set_tx_lo_freq(rf->phy, hz));
}

int32_t perir_rf_get_lo(struct perir_rf *rf, int dir, uint64_t *hz)
{
    begin(rf);
    return end(rf, dir == 1 ? ad9361_get_rx_lo_freq(rf->phy, hz) : ad9361_get_tx_lo_freq(rf->phy, hz));
}

int32_t perir_rf_set_rate(struct perir_rf *rf, uint32_t sps)
{
    /* ad9361_set_rx_sampling_freq computes and sets the RX and TX clock chains together */
    begin(rf);
    return end(rf, ad9361_set_rx_sampling_freq(rf->phy, sps));
}

int32_t perir_rf_get_rate(struct perir_rf *rf, int dir, uint32_t *sps)
{
    begin(rf);
    return end(rf, dir == 1 ? ad9361_get_rx_sampling_freq(rf->phy, sps)
                            : ad9361_get_tx_sampling_freq(rf->phy, sps));
}

int32_t perir_rf_set_bw(struct perir_rf *rf, int dir, uint32_t hz)
{
    begin(rf);
    return end(rf, dir == 1 ? ad9361_set_rx_rf_bandwidth(rf->phy, hz)
                            : ad9361_set_tx_rf_bandwidth(rf->phy, hz));
}

int32_t perir_rf_get_bw(struct perir_rf *rf, int dir, uint32_t *hz)
{
    begin(rf);
    return end(rf, dir == 1 ? ad9361_get_rx_rf_bandwidth(rf->phy, hz)
                            : ad9361_get_tx_rf_bandwidth(rf->phy, hz));
}

int32_t perir_rf_set_rx_gain(struct perir_rf *rf, int32_t db)
{
    begin(rf);
    return end(rf, ad9361_set_rx_rf_gain(rf->phy, 0, db));
}

int32_t perir_rf_get_rx_gain(struct perir_rf *rf, int32_t *db)
{
    begin(rf);
    return end(rf, ad9361_get_rx_rf_gain(rf->phy, 0, db));
}

int32_t perir_rf_get_rx_gain_max(struct perir_rf *rf, int32_t *db)
{
    const struct gain_table_info *t = &rf->phy->gt_info[ad9361_gt(rf->phy)];

    *db = t->abs_gain_tbl[t->max_index - 1];
    return PERIR_OK;
}

int32_t perir_rf_set_tx_atten(struct perir_rf *rf, uint32_t mdb)
{
    begin(rf);
    return end(rf, ad9361_set_tx_attenuation(rf->phy, 0, mdb));
}

int32_t perir_rf_get_tx_atten(struct perir_rf *rf, uint32_t *mdb)
{
    begin(rf);
    return end(rf, ad9361_get_tx_attenuation(rf->phy, 0, mdb));
}

int32_t perir_rf_set_gain_mode(struct perir_rf *rf, uint8_t mode)
{
    begin(rf);
    return end(rf, ad9361_set_rx_gain_control_mode(rf->phy, 0, mode));
}

int32_t perir_rf_get_gain_mode(struct perir_rf *rf, uint8_t *mode)
{
    begin(rf);
    return end(rf, ad9361_get_rx_gain_control_mode(rf->phy, 0, mode));
}

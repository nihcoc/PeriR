// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// libperir RF calls (docs/host-api.md section 5): range checks, the USB rate solver and the
// mapping of the API onto the RF layer (rf/perir_rf.c, ADI no-OS). All under the device lock.
#include <cmath>

#include "device.h"
#include "perir_regs.h"
#include "perir_rf.h"

using namespace perir;

namespace {

int32_t io_reg_read(void *ctx, uint32_t addr, uint32_t *value)
{
    return static_cast<Backend *>(ctx)->reg_read(addr, value);
}
int32_t io_reg_write(void *ctx, uint32_t addr, uint32_t value)
{
    return static_cast<Backend *>(ctx)->reg_write(addr, value);
}
int32_t io_fifo_write(void *ctx, uint32_t addr, const uint32_t *words, size_t n)
{
    return static_cast<Backend *>(ctx)->fifo_write(addr, words, n);
}
int32_t io_fifo_read(void *ctx, uint32_t addr, uint32_t *words, size_t n)
{
    return static_cast<Backend *>(ctx)->fifo_read(addr, words, n);
}

bool valid_dir(perir_dir d)
{
    return d == PERIR_DIR_RX || d == PERIR_DIR_TX;
}

// common entry checks for calls that change the AD9364
perir_status rf_ready(perir_device *dev)
{
    perir_status r = require_owner(dev);
    if (r)
        return r;
    return dev->rf ? PERIR_OK : PERIR_E_STATE;
}

bool stream_running(perir_device *dev)
{
    return (dev->rx && stream_is_running(dev->rx)) || (dev->tx && stream_is_running(dev->tx));
}

} // namespace

extern "C" PERIR_API perir_status perir_rf_init(perir_device *dev)
{
    if (!dev)
        return PERIR_E_STATE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    perir_status r = require_owner(dev);
    if (r)
        return r;
    if (stream_running(dev))
        return PERIR_E_BUSY;
    if (dev->rf) {
        perir_rf_close(dev->rf);
        dev->rf = nullptr;
    }
    perir_rf_io io{dev->be.get(), io_reg_read, io_reg_write, io_fifo_write, io_fifo_read};
    r = perir_rf_open(&dev->rf, &io, dev->spi_bus_id);
    if (r) {
        dev->rf = nullptr;
        return r;
    }
    uint32_t sps = 0;
    r = perir_rf_get_rate(dev->rf, 1, &sps);
    dev->base_rate = sps;
    uint8_t mode = 0;
    if (!r)
        r = perir_rf_get_gain_mode(dev->rf, &mode);
    dev->gain_mode = mode;
    return r;
}

extern "C" PERIR_API perir_status perir_set_frequency(perir_device *dev, perir_dir d, double hz)
{
    if (!dev || !valid_dir(d))
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    perir_status r = rf_ready(dev);
    if (r)
        return r;
    if (!(hz >= kAd9364FreqMin && hz <= kAd9364FreqMax))
        return PERIR_E_RANGE;
    return perir_rf_set_lo(dev->rf, d, (uint64_t)std::llround(hz));
}

extern "C" PERIR_API perir_status perir_get_frequency(perir_device *dev, perir_dir d, double *hz)
{
    if (!dev || !hz || !valid_dir(d))
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    if (!dev->rf)
        return PERIR_E_STATE;
    uint64_t v = 0;
    perir_status r = perir_rf_get_lo(dev->rf, d, &v);
    if (!r)
        *hz = (double)v;
    return r;
}

// USB: host rate = fs_rf / R with R = USB_RX_DECIM = USB_TX_INTERP. Picks the smallest R for
// which fs_rf is an integer number of Hz inside the AD9364 range (docs/data_formats.md 4.1).
static perir_status usb_solve(perir_device *dev, double sps, uint32_t *fs, uint32_t *R)
{
    for (uint32_t r = 1; r <= dev->r_max; r++) {
        double f = sps * r;
        if (f < PERIR_RF_MIN_RATE_HZ)
            continue;
        if (f > PERIR_RF_MAX_RATE_HZ)
            break;
        double fr = std::round(f);
        if (std::fabs(f - fr) <= 1e-6 * f) {
            *fs = (uint32_t)fr;
            *R = r;
            return PERIR_OK;
        }
    }
    return PERIR_E_RANGE;
}

extern "C" PERIR_API perir_status perir_set_sample_rate(perir_device *dev, perir_dir d, double sps,
                                                       double *applied)
{
    if (!dev || !valid_dir(d) || !(sps > 0.0))
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    perir_status r = rf_ready(dev);
    if (r)
        return r;
    if (stream_running(dev))
        return PERIR_E_BUSY;
    uint32_t fs = 0, R = 1;
    if (dev->be->transport() == PERIR_TRANSPORT_USB) {
        if (sps > kUsbBudgetBytesPerSecond / 2.0)    // even CS8 cannot carry more
            return PERIR_E_RANGE;
        r = usb_solve(dev, sps, &fs, &R);
    } else {
        if (sps < PERIR_RF_MIN_RATE_HZ * (1 - 1e-9) || sps > PERIR_RF_MAX_RATE_HZ * (1 + 1e-9))
            return PERIR_E_RANGE;
        fs = (uint32_t)std::lround(sps);
    }
    if (r)
        return r;
    r = perir_rf_set_rate(dev->rf, fs);
    uint32_t got = 0;
    if (!r)
        r = perir_rf_get_rate(dev->rf, 1, &got);
    if (r)
        return r;
    dev->base_rate = got;
    if (dev->be->transport() == PERIR_TRANSPORT_USB) {
        const uint32_t a[2] = {PERIR_REG_USB_RX_DECIM, PERIR_REG_USB_TX_INTERP};
        const uint32_t v[2] = {R, R};
        r = dev->be->reg_write_multi(a, v, 2);
        if (r)
            return r;
        dev->usb_r = R;
    }
    if (applied)
        *applied = host_rate(dev);
    return PERIR_OK;
}

extern "C" PERIR_API perir_status perir_get_sample_rate(perir_device *dev, perir_dir d, double *sps)
{
    if (!dev || !sps || !valid_dir(d))
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    if (!dev->rf)
        return PERIR_E_STATE;
    *sps = host_rate(dev);
    return PERIR_OK;
}

extern "C" PERIR_API perir_status perir_set_bandwidth(perir_device *dev, perir_dir d, double hz,
                                                     double *applied)
{
    if (!dev || !valid_dir(d))
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    perir_status r = rf_ready(dev);
    if (r)
        return r;
    if (!(hz >= kAd9364BwMin && hz <= kAd9364BwMax))
        return PERIR_E_RANGE;
    r = perir_rf_set_bw(dev->rf, d, (uint32_t)std::lround(hz));
    uint32_t got = 0;
    if (!r)
        r = perir_rf_get_bw(dev->rf, d, &got);
    if (!r && applied)
        *applied = got;
    return r;
}

extern "C" PERIR_API perir_status perir_get_bandwidth(perir_device *dev, perir_dir d, double *hz)
{
    if (!dev || !hz || !valid_dir(d))
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    if (!dev->rf)
        return PERIR_E_STATE;
    uint32_t v = 0;
    perir_status r = perir_rf_get_bw(dev->rf, d, &v);
    if (!r)
        *hz = v;
    return r;
}

// RX: gain in dB (1 dB steps, manual mode only). TX: gain = 89.75 dB - attenuation, so the
// API keeps "more is louder" in both directions (0.25 dB steps).
extern "C" PERIR_API perir_status perir_set_gain(perir_device *dev, perir_dir d, double db, double *applied)
{
    if (!dev || !valid_dir(d))
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    perir_status r = rf_ready(dev);
    if (r)
        return r;
    if (d == PERIR_DIR_RX) {
        int32_t max = 0;
        r = perir_rf_get_rx_gain_max(dev->rf, &max);
        if (r)
            return r;
        if (!(db >= 0.0 && db < max + 0.5))    // rounded to 1 dB below
            return PERIR_E_RANGE;
        if (dev->gain_mode != PERIR_GAIN_MANUAL)
            return PERIR_E_STATE;          // the AGC owns the gain
        r = perir_rf_set_rx_gain(dev->rf, (int32_t)std::lround(db));
        int32_t got = 0;
        if (!r)
            r = perir_rf_get_rx_gain(dev->rf, &got);
        if (!r && applied)
            *applied = got;
        return r;
    }
    if (!(db >= 0.0 && db <= kTxAttenMax))
        return PERIR_E_RANGE;
    uint32_t mdb = (uint32_t)std::lround((kTxAttenMax - db) * 4.0) * 250u;
    r = perir_rf_set_tx_atten(dev->rf, mdb);
    uint32_t got = 0;
    if (!r)
        r = perir_rf_get_tx_atten(dev->rf, &got);
    if (!r && applied)
        *applied = kTxAttenMax - got / 1000.0;
    return r;
}

extern "C" PERIR_API perir_status perir_get_gain(perir_device *dev, perir_dir d, double *db)
{
    if (!dev || !db || !valid_dir(d))
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    if (!dev->rf)
        return PERIR_E_STATE;
    if (d == PERIR_DIR_RX) {
        int32_t g = 0;
        perir_status r = perir_rf_get_rx_gain(dev->rf, &g);
        if (!r)
            *db = g;
        return r;
    }
    uint32_t mdb = 0;
    perir_status r = perir_rf_get_tx_atten(dev->rf, &mdb);
    if (!r)
        *db = kTxAttenMax - mdb / 1000.0;
    return r;
}

extern "C" PERIR_API perir_status perir_get_gain_range(perir_device *dev, perir_dir d, double *min,
                                                      double *max, double *step)
{
    if (!dev || !valid_dir(d))
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    if (!dev->rf)
        return PERIR_E_STATE;
    double hi = kTxAttenMax;
    if (d == PERIR_DIR_RX) {
        int32_t g = 0;
        perir_status r = perir_rf_get_rx_gain_max(dev->rf, &g);
        if (r)
            return r;
        hi = g;
    }
    if (min)
        *min = 0.0;
    if (max)
        *max = hi;
    if (step)
        *step = d == PERIR_DIR_RX ? 1.0 : 0.25;
    return PERIR_OK;
}

extern "C" PERIR_API perir_status perir_set_gain_mode(perir_device *dev, int mode)
{
    if (!dev || mode < PERIR_GAIN_MANUAL || mode > PERIR_GAIN_AGC_HYBRID)
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    // Hybrid AGC changes the gain only when CTRL_IN2 goes high (UG-673, Hybrid AGC Mode). With an
    // FPGA image that does not drive that pin the gain would never move.
    static_assert(PERIR_CAP_GAIN_UPDATE == PERIR_CAPS_GAIN_UPDATE_MASK, "perir.h and the register map differ");
    if (mode == PERIR_GAIN_AGC_HYBRID && !(dev->caps & PERIR_CAP_GAIN_UPDATE))
        return PERIR_E_UNSUPPORTED;
    perir_status r = rf_ready(dev);
    if (r)
        return r;
    r = perir_rf_set_gain_mode(dev->rf, (uint8_t)mode);
    if (!r)
        dev->gain_mode = mode;
    return r;
}

extern "C" PERIR_API perir_status perir_get_gain_mode(perir_device *dev, int *mode)
{
    if (!dev || !mode)
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    if (!dev->rf)
        return PERIR_E_STATE;
    *mode = dev->gain_mode;
    return PERIR_OK;
}

extern "C" PERIR_API perir_status perir_gain_update(perir_device *dev)
{
    if (!dev)
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    perir_status r = rf_ready(dev);
    if (r)
        return r;
    if (dev->gain_mode != PERIR_GAIN_AGC_HYBRID)
        return PERIR_E_STATE;
    uint32_t v = 0;
    r = dev->be->reg_read(PERIR_REG_AD_CTRL, &v);
    if (!r)   // self-clearing: the FPGA times the pulse
        r = dev->be->reg_write(PERIR_REG_AD_CTRL, v | PERIR_AD_CTRL_GAIN_UPDATE_MASK);
    return r;
}

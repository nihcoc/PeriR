// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// libperir device layer: enumeration, open/close with the version check, capabilities,
// ownership with the USB heartbeat, status (docs/host-api.md sections 3-5).
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "device.h"
#include "perir_regs.h"
#include "perir_rf.h"

using namespace perir;

namespace {

std::mutex g_bus_mu;
bool g_bus_used[8];   // ADI no-OS SPI bus table (SPI_MAX_BUS_NUMBER = 8)

void stop_heartbeat(perir_device *dev)
{
    {
        std::lock_guard<std::mutex> l(dev->hb_mu);
        dev->hb_stop = true;
    }
    dev->hb_cv.notify_all();
    if (dev->heartbeat.joinable())
        dev->heartbeat.join();
}

// USB lease keeper: OWNER_CTRL.HEARTBEAT every LEASE_MS / 4 (docs/host-api.md section 5)
void heartbeat_loop(perir_device *dev, uint32_t period_ms)
{
    std::unique_lock<std::mutex> l(dev->hb_mu);
    while (!dev->hb_stop) {
        dev->hb_cv.wait_for(l, std::chrono::milliseconds(period_ms));
        if (dev->hb_stop)
            break;
        l.unlock();
        uint32_t owner = 0;
        perir_status r = dev->be->reg_write(PERIR_REG_OWNER_CTRL, PERIR_OWNER_CTRL_HEARTBEAT_MASK);
        if (!r)
            r = dev->be->reg_read(PERIR_REG_OWNER, &owner);
        if (r == PERIR_OK && (owner & PERIR_OWNER_OWNER_MASK) != PERIR_OWNER_USB)
            dev->owner_lost = true;
        l.lock();
    }
}

// A new owner starts with stopped streams, empty FIFOs and the TX amplifier off. The FPGA does
// this itself when an owner releases or loses the device, but an ACQUIRE by the transport that
// still owns it (a USB program that ended without releasing, inside its lease) changes nothing.
perir_status streams_off(perir_device *dev)
{
    uint32_t v = 0;
    perir_status r = dev->be->reg_read(PERIR_REG_STRM_CTRL, &v);
    // two writes: the routing may change only while the streams are stopped
    if (!r && (v & (PERIR_STRM_CTRL_RX_EN_MASK | PERIR_STRM_CTRL_TX_EN_MASK)))
        r = dev->be->reg_write(PERIR_REG_STRM_CTRL,
                               v & (PERIR_STRM_CTRL_RX_DEST_MASK | PERIR_STRM_CTRL_TX_SRC_MASK));
    if (!r)
        r = dev->be->reg_write(PERIR_REG_STRM_CTRL, PERIR_STRM_CTRL_RX_FLUSH_MASK | PERIR_STRM_CTRL_TX_FLUSH_MASK);
    if (!r)
        r = dev->be->reg_read(PERIR_REG_AD_CTRL, &v);
    if (!r && (v & PERIR_AD_CTRL_TX_PA_EN_MASK))
        r = dev->be->reg_write(PERIR_REG_AD_CTRL, v & ~PERIR_AD_CTRL_TX_PA_EN_MASK);
    dev->strm_ctrl = 0;
    return r;
}

} // namespace

namespace perir {

perir_status require_owner(perir_device *dev)
{
    if (!dev->owner || dev->owner_lost)
        return PERIR_E_NOT_OWNER;
    return PERIR_OK;
}

double host_rate(perir_device *dev)
{
    if (dev->base_rate <= 0.0)
        return 0.0;
    if (dev->be->transport() == PERIR_TRANSPORT_USB)
        return dev->base_rate / dev->usb_r;
    return dev->base_rate;
}

uint32_t wire_bytes(perir_device *dev, perir_format fmt)
{
    if (dev->be->transport() == PERIR_TRANSPORT_USB && fmt == PERIR_FMT_CS8)
        return 2;
    return 4;
}

perir_status strm_update(perir_device *dev, uint32_t clear_mask, uint32_t set_bits)
{
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    uint32_t v = 0;
    perir_status r = dev->be->reg_read(PERIR_REG_STRM_CTRL, &v);
    if (r)
        return r;
    v &= PERIR_STRM_CTRL_RX_EN_MASK | PERIR_STRM_CTRL_TX_EN_MASK |
         PERIR_STRM_CTRL_RX_DEST_MASK | PERIR_STRM_CTRL_TX_SRC_MASK;   // flush bits self-clear
    v = (v & ~clear_mask) | set_bits;
    r = dev->be->reg_write(PERIR_REG_STRM_CTRL, v);
    if (!r)
        dev->strm_ctrl = v & ~(PERIR_STRM_CTRL_RX_FLUSH_MASK | PERIR_STRM_CTRL_TX_FLUSH_MASK);
    return r;
}

perir_status read_u64(perir_device *dev, uint32_t lo_addr, uint32_t hi_addr, uint64_t *out)
{
    const uint32_t a[2] = {lo_addr, hi_addr};
    uint32_t v[2] = {0, 0};
    perir_status r = dev->be->reg_read_multi(a, v, 2);   // LO first: it latches HI
    if (!r)
        *out = (uint64_t)v[1] << 32 | v[0];
    return r;
}

} // namespace perir

// ---------------------------------------------------------------- enumeration and open

extern "C" PERIR_API perir_status perir_enumerate(perir_device_info *list, size_t cap, size_t *count)
{
    if (!count)
        return PERIR_E_RANGE;
    std::vector<EnumeratedDevice> all;
    pcie_enumerate(all);
    usb_enumerate(all);
    *count = all.size();
    for (size_t i = 0; i < all.size() && i < cap && list; i++)
        list[i] = all[i].info;
    return PERIR_OK;
}

extern "C" PERIR_API perir_status perir_open(const char *uri, perir_device **out)
{
    if (!uri || !out)
        return PERIR_E_RANGE;
    *out = nullptr;
    std::string u(uri);
    std::unique_ptr<Backend> be;
    perir_status r;
    if (u == "pcie" || u.rfind("pcie:", 0) == 0)
        r = pcie_open(u.size() > 5 ? u.substr(5) : "0", &be);
    else if (u == "usb" || u.rfind("usb:", 0) == 0)
        r = usb_open(u.size() > 4 ? u.substr(4) : "", &be);
    else
        return PERIR_E_NO_DEVICE;
    if (r)
        return r;

    auto dev = std::make_unique<perir_device>();
    dev->be = std::move(be);
    const uint32_t a[5] = {PERIR_REG_ID, PERIR_REG_VERSION, PERIR_REG_PROTO, PERIR_REG_CAPS, PERIR_REG_CAPS2};
    uint32_t v[5] = {0, 0, 0, 0, 0};
    r = dev->be->reg_read_multi(a, v, 5);
    if (r)
        return r;
    if (v[0] != PERIR_ID_VALUE)
        return PERIR_E_NO_DEVICE;
    if ((v[1] >> 24) != (PERIR_VERSION_VALUE >> 24) ||
        ((v[2] & PERIR_PROTO_REGMAP_MASK) >> PERIR_PROTO_REGMAP_LSB) != PERIR_REGMAP_VERSION ||
        ((v[2] & PERIR_PROTO_USB_MASK) >> PERIR_PROTO_USB_LSB) != PERIR_USB_PROTO_VERSION ||
        ((v[2] & PERIR_PROTO_BLOCK_MASK) >> PERIR_PROTO_BLOCK_LSB) != PERIR_BLOCK_VERSION)
        return PERIR_E_VERSION;
    dev->version = v[1];
    dev->proto = v[2];
    dev->caps = v[3];
    dev->caps2 = v[4];
    dev->r_max = (v[4] & PERIR_CAPS2_R_MAX_MASK) >> PERIR_CAPS2_R_MAX_LSB;
    if (dev->r_max == 0)
        dev->r_max = 1;
    if (dev->be->transport() == PERIR_TRANSPORT_USB) {
        uint32_t decim = 1;
        if (dev->be->reg_read(PERIR_REG_USB_RX_DECIM, &decim) == PERIR_OK && decim >= 1)
            dev->usb_r = decim;
    }
    {
        std::lock_guard<std::mutex> l(g_bus_mu);
        size_t i = 0;
        while (i < 8 && g_bus_used[i])
            i++;
        if (i == 8)
            return PERIR_E_BUSY;     // more than eight devices open in one process
        g_bus_used[i] = true;
        dev->spi_bus_id = (uint32_t)i;
    }
    *out = dev.release();
    return PERIR_OK;
}

extern "C" PERIR_API perir_status perir_close(perir_device *dev)
{
    if (!dev)
        return PERIR_E_STATE;
    if (dev->rx)
        perir_stream_close(dev->rx);
    if (dev->tx)
        perir_stream_close(dev->tx);
    if (dev->owner)
        perir_release(dev);
    stop_heartbeat(dev);
    if (dev->rf)
        perir_rf_close(dev->rf);
    {
        std::lock_guard<std::mutex> l(g_bus_mu);
        g_bus_used[dev->spi_bus_id] = false;
    }
    delete dev;
    return PERIR_OK;
}

// ---------------------------------------------------------------- capabilities

extern "C" PERIR_API perir_status perir_get_caps(perir_device *dev, perir_caps *out)
{
    if (!dev || !out)
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    std::memset(out, 0, sizeof(*out));
    out->transport = dev->be->transport();
    out->caps_bits = dev->caps;
    out->rx_freq_min = out->tx_freq_min = kAd9364FreqMin;
    out->rx_freq_max = out->tx_freq_max = kAd9364FreqMax;
    out->bw_min = kAd9364BwMin;
    out->bw_max = kAd9364BwMax;
    out->native_format = PERIR_FMT_CS16;
    out->native_full_scale = 32768.0;
    out->formats = (1u << PERIR_FMT_CS16) | (1u << PERIR_FMT_CF32);
    out->has_time = 0;
    if (out->transport == PERIR_TRANSPORT_PCIE) {
        // AD9364 range; the minimum is the base rate without the AD9364 FIR decimation
        out->rx_rate_min = out->tx_rate_min = PERIR_RF_MIN_RATE_HZ;
        out->rx_rate_max = out->tx_rate_max = PERIR_RF_MAX_RATE_HZ;
        out->mtu_samples = PERIR_PCIE_BLOCK_SAMPLES;
        out->full_duplex = 1;
        out->direct_buffers = dev->be->direct_rx_buffers() ? 1 : 0;
    } else {
        if (dev->caps & PERIR_CAPS_CS8_MASK)
            out->formats |= 1u << PERIR_FMT_CS8;
        uint32_t nblk = PERIR_USB_BLOCK_SAMPLES_DEFAULT;
        dev->be->reg_read(PERIR_REG_USB_BLOCK_SAMPLES, &nblk);
        out->mtu_samples = nblk;
        out->rx_rate_min = out->tx_rate_min = PERIR_RF_MIN_RATE_HZ / dev->r_max;
        // one direction alone, CS16 (the same formula perir_stream_open checks); CS8 nearly doubles it
        out->rx_rate_max = out->tx_rate_max = kUsbBudgetBytesPerSecond / usb_wire_bytes(4);
        out->full_duplex = 1;
        out->usb_budget_bytes_per_s = kUsbBudgetBytesPerSecond;
        out->usb_budget_free_bytes_per_s = kUsbBudgetBytesPerSecond - usb_budget_used(dev, nullptr);
    }
    return PERIR_OK;
}

// ---------------------------------------------------------------- ownership

extern "C" PERIR_API perir_status perir_acquire(perir_device *dev, int force)
{
    if (!dev)
        return PERIR_E_STATE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    if (dev->owner && !dev->owner_lost)
        return PERIR_OK;
    stop_heartbeat(dev);
    perir_status r = dev->be->acquire(force != 0);
    if (r)
        return r;
    dev->owner = true;
    dev->owner_lost = false;
    r = streams_off(dev);
    if (r) {
        dev->be->release();
        dev->owner = false;
        return r;
    }
    if (dev->be->needs_heartbeat()) {
        uint32_t lease = PERIR_LEASE_MS_DEFAULT;
        dev->be->reg_read(PERIR_REG_LEASE_MS, &lease);
        lease &= PERIR_LEASE_MS_MS_MASK;
        if (lease) {
            dev->hb_stop = false;
            uint32_t period = lease / 4 ? lease / 4 : 1;
            dev->heartbeat = std::thread(heartbeat_loop, dev, period);
        }
    }
    return PERIR_OK;
}

extern "C" PERIR_API perir_status perir_release(perir_device *dev)
{
    if (!dev)
        return PERIR_E_STATE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    if (!dev->owner)
        return PERIR_E_NOT_OWNER;
    if (dev->rx)
        perir_stream_stop(dev->rx);
    if (dev->tx)
        perir_stream_stop(dev->tx);
    stop_heartbeat(dev);
    perir_status r = dev->be->release();
    dev->owner = false;
    dev->owner_lost = false;
    return r;
}

extern "C" PERIR_API perir_status perir_get_owner(perir_device *dev, int *owner_is_me, int *owner_transport)
{
    if (!dev)
        return PERIR_E_STATE;
    uint32_t v = 0;
    perir_status r = dev->be->reg_read(PERIR_REG_OWNER, &v);
    if (r)
        return r;
    int t = (int)((v & PERIR_OWNER_OWNER_MASK) >> PERIR_OWNER_OWNER_LSB);
    if (owner_transport)
        *owner_transport = t;
    if (owner_is_me)
        *owner_is_me = dev->owner && !dev->owner_lost && t == (int)dev->be->transport();
    return PERIR_OK;
}

// ---------------------------------------------------------------- status and diagnostics

extern "C" PERIR_API perir_status perir_get_status(perir_device *dev, perir_dev_status *out)
{
    if (!dev || !out)
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    std::memset(out, 0, sizeof(*out));
    const uint32_t a[] = {PERIR_REG_OWNER, PERIR_REG_STATUS, PERIR_REG_STRM_STATUS, PERIR_REG_RX_BLOCKS,
                          PERIR_REG_TX_BLOCKS, PERIR_REG_TX_BAD_BLOCK, PERIR_REG_TX_SEQ_GAPS,
                          PERIR_REG_IRQ_STATUS, PERIR_REG_USB_ERR_HCRC, PERIR_REG_USB_ERR_PCRC,
                          PERIR_REG_USB_ERR_RESYNC, PERIR_REG_USB_ERR_TIMEOUT};
    uint32_t v[sizeof(a) / sizeof(a[0])] = {};
    perir_status r = dev->be->reg_read_multi(a, v, sizeof(a) / sizeof(a[0]));
    if (r)
        return r;
    out->owner_transport = (int)((v[0] & PERIR_OWNER_OWNER_MASK) >> PERIR_OWNER_OWNER_LSB);
    out->owner_is_me = dev->owner && !dev->owner_lost && out->owner_transport == (int)dev->be->transport();
    out->status_bits = v[1];
    out->rf_initialised = dev->rf != nullptr;
    out->rx_running = (v[2] & PERIR_STRM_STATUS_RX_RUNNING_MASK) != 0;
    out->tx_running = (v[2] & PERIR_STRM_STATUS_TX_RUNNING_MASK) != 0;
    out->rx_blocks = v[3];
    out->tx_blocks = v[4];
    out->tx_bad_blocks = v[5];
    out->tx_seq_gaps = v[6];
    out->irq_status = v[7];
    out->usb_err_hcrc = v[8];
    out->usb_err_pcrc = v[9];
    out->usb_err_resync = v[10];
    out->usb_err_timeout = v[11];
    r = read_u64(dev, PERIR_REG_RX_DROPPED_LO, PERIR_REG_RX_DROPPED_HI, &out->rx_dropped);
    if (!r)
        r = read_u64(dev, PERIR_REG_TX_UNDERRUN_LO, PERIR_REG_TX_UNDERRUN_HI, &out->tx_underrun);
    dev->be->counters(&out->host_frames_bad, &out->host_rsp_stale, &out->dma_errors);
    return r;
}

extern "C" PERIR_API perir_status perir_reg_read(perir_device *dev, uint32_t addr, uint32_t *value)
{
    if (!dev || !value)
        return PERIR_E_RANGE;
    if ((addr & 3u) || addr >= PERIR_WINDOW_BYTES)
        return PERIR_E_RANGE;
    return dev->be->reg_read(addr, value);
}

extern "C" PERIR_API perir_status perir_reg_write(perir_device *dev, uint32_t addr, uint32_t value)
{
    if (!dev)
        return PERIR_E_STATE;
    if ((addr & 3u) || addr >= PERIR_WINDOW_BYTES)
        return PERIR_E_RANGE;
    std::lock_guard<std::recursive_mutex> l(dev->mu);
    perir_status r = require_owner(dev);
    if (r)
        return r;
    return dev->be->reg_write(addr, value);
}

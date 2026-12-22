// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// libperir internal device state shared by device.cpp, rf.cpp and stream.cpp.
#ifndef PERIR_DEVICE_H
#define PERIR_DEVICE_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

#include "backend.h"
#include "perir.h"

struct perir_rf;

struct perir_device {
    std::unique_ptr<perir::Backend> be;
    std::recursive_mutex mu;          // control calls; the RF layer runs under it

    uint32_t version = 0, proto = 0, caps = 0, caps2 = 0;
    uint32_t r_max = 1;               // CAPS2.R_MAX (USB)
    uint32_t spi_bus_id = 0;          // slot in ADI's SPI bus table

    bool owner = false;
    std::thread heartbeat;
    std::mutex hb_mu;
    std::condition_variable hb_cv;
    bool hb_stop = false;
    std::atomic<bool> owner_lost{false};

    perir_rf *rf = nullptr;           // after perir_rf_init
    double base_rate = 0.0;           // AD9364 rate (after RF init or a rate change)
    uint32_t usb_r = 1;               // USB_RX_DECIM = USB_TX_INTERP (one host rate on USB)
    int gain_mode = PERIR_GAIN_MANUAL;

    perir_stream *rx = nullptr;       // at most one RX and one TX stream (1R1T)
    perir_stream *tx = nullptr;
    uint32_t strm_ctrl = 0;           // last value written to STRM_CTRL
};

namespace perir {

// PERIR_E_NOT_OWNER unless this handle owns the device (and the USB lease was not lost)
perir_status require_owner(perir_device *dev);
// host-visible sample rate of the open transport
double host_rate(perir_device *dev);
// bytes per sample on the wire for a stream format
uint32_t wire_bytes(perir_device *dev, perir_format fmt);
// read-modify-write of STRM_CTRL bits under the device lock
perir_status strm_update(perir_device *dev, uint32_t clear_mask, uint32_t set_bits);
// 64-bit counter read with the LO-latches-HI rule
perir_status read_u64(perir_device *dev, uint32_t lo_addr, uint32_t hi_addr, uint64_t *out);
// true while the stream is started (stream.cpp)
bool stream_is_running(const perir_stream *s);
// bytes per host-visible sample on the FT245 bus for a stream with wbytes per sample: the samples
// plus the 32-byte block header and the 14-byte frame overhead per USB_BLOCK_SAMPLES_DEFAULT block
double usb_wire_bytes(uint32_t wbytes);
// USB budget used by the open streams, in bytes per second
double usb_budget_used(perir_device *dev, const perir_stream *except);

constexpr double kUsbBudgetBytesPerSecond = 8.0e6;   // FT2232H "up to 8 Mbyte/Sec", shared
constexpr double kAd9364FreqMin = 70.0e6;
constexpr double kAd9364FreqMax = 6000.0e6;
constexpr double kAd9364BwMin = 200.0e3;
constexpr double kAd9364BwMax = 56.0e6;
constexpr double kTxAttenMax = 89.75;

} // namespace perir

#endif

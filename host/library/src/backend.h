// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// libperir internal transport interface (docs/host-api.md section 8). Every backend implements
// this class; the device, RF and stream layers call only these operations, and no backend
// contains RF logic.
#ifndef PERIR_BACKEND_H
#define PERIR_BACKEND_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "perir.h"

namespace perir {

// One stream block as the transport delivers it: the 32-byte header followed by the samples
// in the wire format (docs/data_formats.md 2.2).
struct BlockView {
    const uint8_t *data = nullptr;
    size_t bytes = 0;
};

class Backend {
public:
    virtual ~Backend() = default;

    virtual perir_transport transport() const = 0;
    virtual std::string description() const = 0;

    // register window (byte addresses, 32-bit aligned)
    virtual perir_status reg_read(uint32_t addr, uint32_t *value) = 0;
    virtual perir_status reg_write(uint32_t addr, uint32_t value) = 0;
    // several writes in order; USB sends them in one REG_WRITE frame
    virtual perir_status reg_write_multi(const uint32_t *addr, const uint32_t *value, size_t n);
    // several reads; USB sends them in one REG_READ frame
    virtual perir_status reg_read_multi(const uint32_t *addr, uint32_t *value, size_t n);
    // FIFO ports (SPI_CMD / SPI_RSP): n words to or from one address
    virtual perir_status fifo_write(uint32_t addr, const uint32_t *words, size_t n);
    virtual perir_status fifo_read(uint32_t addr, uint32_t *words, size_t n);

    // ownership
    virtual perir_status acquire(bool force) = 0;
    virtual perir_status release() = 0;
    virtual bool needs_heartbeat() const { return false; }

    // streams: the backend moves whole blocks; the stream layer parses and converts
    virtual perir_status rx_prepare() = 0;      // before RX_EN is set
    virtual perir_status rx_finish() = 0;       // after RX_EN is cleared
    // the oldest received block, or PERIR_E_TIMEOUT
    virtual perir_status rx_get(int64_t timeout_us, BlockView *out) = 0;
    virtual perir_status rx_put() = 0;          // hand that block back
    virtual perir_status tx_prepare() = 0;
    virtual perir_status tx_finish() = 0;
    // a buffer for one block of at most *capacity bytes
    virtual perir_status tx_get(int64_t timeout_us, uint8_t **buf, size_t *capacity) = 0;
    virtual perir_status tx_submit(size_t bytes) = 0;
    virtual bool direct_rx_buffers() const { return false; }

    // events: true when the FPGA signalled an interrupt or owner change since the last call
    virtual bool take_event() { return false; }
    // transport error counters for perir_get_status
    virtual void counters(uint64_t *frames_bad, uint64_t *rsp_stale, uint32_t *dma_errors) const
    {
        *frames_bad = 0;
        *rsp_stale = 0;
        *dma_errors = 0;
    }
};

struct EnumeratedDevice {
    perir_device_info info;
};

// backend factories (each defined in its transport directory)
perir_status pcie_enumerate(std::vector<EnumeratedDevice> &out);
perir_status pcie_open(const std::string &index, std::unique_ptr<Backend> *out);
perir_status usb_enumerate(std::vector<EnumeratedDevice> &out);
perir_status usb_open(const std::string &serial, std::unique_ptr<Backend> *out);

} // namespace perir

#endif

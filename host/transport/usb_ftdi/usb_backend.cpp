// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// USB backend (docs/host-api.md section 8, docs/data_formats.md section 3). One I/O thread
// reads the FT245 byte stream, parses frames and routes them: RSP to the waiting command,
// RX_DATA to the RX block queue, EVT to the event flag. Commands follow 3.7: one outstanding
// command, matched by SEQ and OPCODE, 500 ms default timeout; read-only commands are retried
// once; a state-changing command is never resent blindly: after its timeout a PING with a
// fresh SEQ decides between PERIR_E_TIMEOUT (device alive) and PERIR_E_IO (gone).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#include "backend.h"
#include "ftdi_io.h"
#include "perir_regs.h"
#include "usb_proto.h"

namespace perir {

namespace {

uint16_t env_hex(const char *name, uint16_t def)
{
    const char *v = std::getenv(name);
    if (!v || !*v)
        return def;
    char *end = nullptr;
    unsigned long x = std::strtoul(v, &end, 16);
    return (end && *end == 0 && x <= 0xFFFFu) ? (uint16_t)x : def;
}

perir_status map_status16(uint16_t st)
{
    switch (st) {
    case PERIR_USB_ST_OK: return PERIR_OK;
    case PERIR_USB_ST_UNSUPPORTED: return PERIR_E_UNSUPPORTED;
    case PERIR_USB_ST_BAD_ARG: return PERIR_E_RANGE;
    case PERIR_USB_ST_NOT_OWNER: return PERIR_E_NOT_OWNER;
    case PERIR_USB_ST_BUSY: return PERIR_E_BUSY;
    case PERIR_USB_ST_TIMEOUT: return PERIR_E_TIMEOUT;
    case PERIR_USB_ST_FRAMING: return PERIR_E_PROTOCOL;
    default: return PERIR_E_IO;
    }
}

void put32(std::vector<uint8_t> &v, uint32_t x)
{
    for (int i = 0; i < 4; i++)
        v.push_back((uint8_t)(x >> (8 * i)));
}

uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

constexpr unsigned kCmdTimeoutMs = 500;
constexpr unsigned kWriteTimeoutMs = 1000;
constexpr size_t kRxQueueBlocks = 512;   // about 0.5 MB of blocks buffered on the host

class UsbBackend : public Backend {
public:
    UsbBackend(std::unique_ptr<FtdiIo> io, FtdiDeviceInfo info) : io_(std::move(io)), info_(std::move(info))
    {
        reader_ = std::thread([this] { reader_loop(); });
    }

    ~UsbBackend() override
    {
        stop_ = true;
        if (reader_.joinable())
            reader_.join();
    }

    perir_transport transport() const override { return PERIR_TRANSPORT_USB; }
    std::string description() const override { return info_.description; }
    bool needs_heartbeat() const override { return true; }

    perir_status reg_read(uint32_t addr, uint32_t *value) override { return reg_read_multi(&addr, value, 1); }
    perir_status reg_write(uint32_t addr, uint32_t value) override { return reg_write_multi(&addr, &value, 1); }

    perir_status reg_read_multi(const uint32_t *addr, uint32_t *value, size_t n) override
    {
        while (n) {
            size_t k = std::min<size_t>(n, PERIR_USB_REG_READ_MAX);
            std::vector<uint8_t> req, rsp;
            bool pops = false;
            for (size_t i = 0; i < k; i++) {
                put32(req, addr[i]);
                pops |= addr[i] == PERIR_REG_SPI_RSP;   // a FIFO pop: never retried
            }
            perir_status r = command(PERIR_USB_OP_REG_READ, req, &rsp, !pops);
            if (r)
                return r;
            if (rsp.size() != 2 + 4 * k)
                return PERIR_E_PROTOCOL;
            for (size_t i = 0; i < k; i++)
                value[i] = get32(rsp.data() + 2 + 4 * i);
            addr += k;
            value += k;
            n -= k;
        }
        return PERIR_OK;
    }

    perir_status reg_write_multi(const uint32_t *addr, const uint32_t *value, size_t n) override
    {
        while (n) {
            size_t k = std::min<size_t>(n, PERIR_USB_REG_WRITE_MAX);
            std::vector<uint8_t> req, rsp;
            for (size_t i = 0; i < k; i++) {
                put32(req, addr[i]);
                put32(req, value[i]);
            }
            perir_status r = command(PERIR_USB_OP_REG_WRITE, req, &rsp, false);
            if (r)
                return r;
            addr += k;
            value += k;
            n -= k;
        }
        return PERIR_OK;
    }

    perir_status fifo_write(uint32_t addr, const uint32_t *words, size_t n) override
    {
        while (n) {
            size_t k = std::min<size_t>(n, PERIR_USB_FIFO_MAX);
            std::vector<uint8_t> req, rsp;
            put32(req, addr);
            for (size_t i = 0; i < k; i++)
                put32(req, words[i]);
            perir_status r = command(PERIR_USB_OP_FIFO_WRITE, req, &rsp, false);
            if (r)
                return r;
            words += k;
            n -= k;
        }
        return PERIR_OK;
    }

    perir_status fifo_read(uint32_t addr, uint32_t *words, size_t n) override
    {
        while (n) {
            size_t k = std::min<size_t>(n, PERIR_USB_FIFO_MAX);
            std::vector<uint8_t> req, rsp;
            put32(req, addr);
            req.push_back((uint8_t)k);
            req.push_back((uint8_t)(k >> 8));
            req.push_back(0);
            req.push_back(0);
            perir_status r = command(PERIR_USB_OP_FIFO_READ, req, &rsp, false);
            if (r)
                return r;
            if (rsp.size() != 2 + 4 * k)
                return PERIR_E_PROTOCOL;
            for (size_t i = 0; i < k; i++)
                words[i] = get32(rsp.data() + 2 + 4 * i);
            words += k;
            n -= k;
        }
        return PERIR_OK;
    }

    // USB cannot force; FORCE is a PCIe-only right (docs/architecture.md section 5)
    perir_status acquire(bool) override
    {
        perir_status r = reg_write(PERIR_REG_OWNER_CTRL, PERIR_OWNER_CTRL_ACQUIRE_MASK);
        uint32_t res = 0;
        if (!r)
            r = reg_read(PERIR_REG_OWNER_RESULT, &res);
        if (r)
            return r;
        switch ((res & PERIR_OWNER_RESULT_RESULT_MASK) >> PERIR_OWNER_RESULT_RESULT_LSB) {
        case 0: return PERIR_OK;
        case 1: return PERIR_E_BUSY;     // another transport owns the device
        default: return PERIR_E_IO;
        }
    }

    perir_status release() override
    {
        return reg_write(PERIR_REG_OWNER_CTRL, PERIR_OWNER_CTRL_RELEASE_MASK);
    }

    perir_status rx_prepare() override
    {
        std::lock_guard<std::mutex> l(m_);
        rxq_.clear();
        rx_held_ = false;
        rx_on_ = true;
        return err_;
    }

    perir_status rx_finish() override
    {
        // the final (LAST) block may still be in flight; it is dropped with the queue
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        std::lock_guard<std::mutex> l(m_);
        rx_on_ = false;
        rxq_.clear();
        rx_held_ = false;
        return PERIR_OK;
    }

    perir_status rx_get(int64_t timeout_us, BlockView *out) override
    {
        std::unique_lock<std::mutex> l(m_);
        if (rx_held_)
            return PERIR_E_STATE;
        auto pred = [this] { return !rxq_.empty() || err_ != PERIR_OK; };
        if (!cv_.wait_for(l, std::chrono::microseconds(timeout_us > 0 ? timeout_us : 0), pred))
            return PERIR_E_TIMEOUT;
        if (rxq_.empty())
            return err_;
        rx_cur_ = std::move(rxq_.front());
        rxq_.pop_front();
        rx_held_ = true;
        out->data = rx_cur_.data();
        out->bytes = rx_cur_.size();
        return PERIR_OK;
    }

    perir_status rx_put() override
    {
        std::lock_guard<std::mutex> l(m_);
        rx_held_ = false;
        return PERIR_OK;
    }

    perir_status tx_prepare() override { return err_; }
    perir_status tx_finish() override { return PERIR_OK; }

    perir_status tx_get(int64_t, uint8_t **buf, size_t *capacity) override
    {
        if (err_)
            return err_;
        txbuf_.resize(PERIR_USB_MAX_PAYLOAD);
        *buf = txbuf_.data();
        *capacity = txbuf_.size();
        return PERIR_OK;
    }

    // one TX_DATA frame; the FPGA stops reading while its TX FIFO is full, so this blocks
    perir_status tx_submit(size_t bytes) override
    {
        std::vector<uint8_t> f;
        encode_frame(f, PERIR_USB_TYPE_TX_DATA, 0, data_seq_++, txbuf_.data(), bytes);
        return send(f, false);
    }

    bool take_event() override { return event_.exchange(false); }

    void counters(uint64_t *frames_bad, uint64_t *rsp_stale, uint32_t *dma_errors) const override
    {
        *frames_bad = bad_frames_.load();
        *rsp_stale = stale_.load();
        *dma_errors = 0;
    }

private:
    // One frame on the wire at a time. A waiting command goes before the next TX_DATA frame:
    // the TX thread otherwise takes the wire again at once, and a heartbeat could wait longer
    // than the ownership lease.
    perir_status send(const std::vector<uint8_t> &f, bool is_command)
    {
        {
            std::unique_lock<std::mutex> l(wr_);
            if (is_command) {
                wr_cmds_++;
                wr_cv_.wait(l, [this] { return !wr_busy_; });
                wr_cmds_--;
            } else {
                wr_cv_.wait(l, [this] { return !wr_busy_ && !wr_cmds_; });
            }
            wr_busy_ = true;
        }
        perir_status r = err_;
        if (!r) {
            r = io_->write(f.data(), f.size(), kWriteTimeoutMs);
            if (r == PERIR_E_IO)
                fail();
        }
        {
            std::lock_guard<std::mutex> l(wr_);
            wr_busy_ = false;
        }
        wr_cv_.notify_all();
        return r;
    }

    void fail()
    {
        std::lock_guard<std::mutex> l(m_);
        err_ = PERIR_E_IO;
        cv_.notify_all();
    }

    // one request/response exchange, no retry. *answered tells a missing response apart from
    // an RSP that carries STATUS16 E_TIMEOUT (the FPGA's ADI-window timeout).
    perir_status exchange(uint16_t op, const std::vector<uint8_t> &req, std::vector<uint8_t> *rsp, unsigned timeout_ms,
                          bool *answered)
    {
        *answered = false;
        uint16_t seq;
        {
            std::lock_guard<std::mutex> l(m_);
            seq = ++seq_;
            want_seq_ = seq;
            want_op_ = op;
            waiting_ = true;
            got_ = false;
        }
        std::vector<uint8_t> f;
        encode_frame(f, PERIR_USB_TYPE_CMD, op, seq, req.data(), req.size());
        perir_status r = send(f, true);
        std::unique_lock<std::mutex> l(m_);
        if (!r && !cv_.wait_for(l, std::chrono::milliseconds(timeout_ms), [this] { return got_ || err_; }))
            r = PERIR_E_TIMEOUT;
        waiting_ = false;
        if (r)
            return r;
        if (err_)
            return err_;
        *answered = true;
        if (rsp_.size() < 2)
            return PERIR_E_PROTOCOL;
        *rsp = std::move(rsp_);
        return map_status16((uint16_t)((*rsp)[0] | (*rsp)[1] << 8));
    }

    perir_status command(uint16_t op, const std::vector<uint8_t> &req, std::vector<uint8_t> *rsp, bool read_only)
    {
        std::lock_guard<std::mutex> one(cmd_mu_);
        bool answered = false;
        perir_status r = exchange(op, req, rsp, kCmdTimeoutMs, &answered);
        if (answered || r != PERIR_E_TIMEOUT || err_)
            return r;
        if (read_only) {
            r = exchange(op, req, rsp, kCmdTimeoutMs, &answered);
            if (answered || r != PERIR_E_TIMEOUT || err_)
                return r;
        }
        // no response: slow or gone? (data_formats.md 3.7)
        std::vector<uint8_t> ping_rsp;
        exchange(PERIR_USB_OP_PING, {}, &ping_rsp, kCmdTimeoutMs, &answered);
        if (!answered) {
            fail();
            return PERIR_E_IO;
        }
        return PERIR_E_TIMEOUT;
    }

    void reader_loop()
    {
        std::vector<uint8_t> buf(65536);
        std::vector<Frame> frames;
        while (!stop_) {
            size_t got = 0;
            if (io_->read(buf.data(), buf.size(), 20, &got)) {
                fail();
                return;
            }
            if (!got)
                continue;
            frames.clear();
            parser_.feed(buf.data(), got, frames);
            bad_frames_ = parser_.bad_frames();
            for (Frame &f : frames)
                route(f);
        }
    }

    void route(Frame &f)
    {
        if (f.pver != PERIR_USB_PROTO_VERSION)
            return;
        std::lock_guard<std::mutex> l(m_);
        switch (f.type) {
        case PERIR_USB_TYPE_RSP:
            if (waiting_ && !got_ && f.seq == want_seq_ && f.opcode == want_op_) {
                rsp_ = std::move(f.payload);
                got_ = true;
                cv_.notify_all();
            } else {
                stale_++;          // late answer after a timeout
            }
            break;
        case PERIR_USB_TYPE_EVT:
            event_ = true;
            break;
        case PERIR_USB_TYPE_RX_DATA:
            if (!rx_on_)
                break;
            if (rxq_.size() >= kRxQueueBlocks)
                rxq_.pop_front();  // the sample-index gap reports the loss
            rxq_.push_back(std::move(f.payload));
            cv_.notify_all();
            break;
        default:
            break;                 // unknown FPGA->host frames are ignored
        }
    }

    std::unique_ptr<FtdiIo> io_;
    FtdiDeviceInfo info_;
    std::thread reader_;
    std::atomic<bool> stop_{false};
    FrameParser parser_;

    std::mutex m_;                 // state below, shared with the reader
    std::condition_variable cv_;
    std::atomic<perir_status> err_{PERIR_OK};   // sticky PERIR_E_IO after a USB failure
    bool waiting_ = false, got_ = false;
    uint16_t seq_ = 0, want_seq_ = 0, want_op_ = 0;
    std::vector<uint8_t> rsp_;
    std::deque<std::vector<uint8_t>> rxq_;
    std::vector<uint8_t> rx_cur_;
    bool rx_held_ = false, rx_on_ = false;

    std::mutex wr_;                // guards the three below (send)
    std::condition_variable wr_cv_;
    bool wr_busy_ = false;         // a frame is being written
    int wr_cmds_ = 0;              // commands waiting for the wire
    std::mutex cmd_mu_;            // one outstanding command
    uint16_t data_seq_ = 0;
    std::vector<uint8_t> txbuf_;
    std::atomic<bool> event_{false};
    std::atomic<uint64_t> bad_frames_{0}, stale_{0};
};

} // namespace

uint16_t ftdi_vid()
{
    return env_hex("PERIR_USB_VID", kFtdiVid);
}

uint16_t ftdi_pid()
{
    return env_hex("PERIR_USB_PID", kFtdiPid);
}

perir_status usb_enumerate(std::vector<EnumeratedDevice> &out)
{
    std::vector<FtdiDeviceInfo> devs;
    perir_status r = ftdi_enumerate(devs);
    for (const FtdiDeviceInfo &d : devs) {
        EnumeratedDevice e{};
        e.info.transport = PERIR_TRANSPORT_USB;
        std::snprintf(e.info.uri, sizeof e.info.uri, "usb:%s", d.serial.c_str());
        std::snprintf(e.info.description, sizeof e.info.description, "%s", d.description.c_str());
        std::snprintf(e.info.serial, sizeof e.info.serial, "%s", d.serial.c_str());
        e.info.fpga_version = 0;
        out.push_back(e);
    }
    return r;
}

perir_status usb_open(const std::string &serial, std::unique_ptr<Backend> *out)
{
    std::unique_ptr<FtdiIo> io;
    FtdiDeviceInfo info;
    perir_status r = ftdi_open(serial, &io, &info);
    if (r)
        return r;
    *out = std::make_unique<UsbBackend>(std::move(io), std::move(info));
    return PERIR_OK;
}

} // namespace perir

// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// PCIe backend: the PeriR kernel module's character device /dev/perirN (uapi contract in
// host/driver/include/perir_uapi.h, docs/architecture.md section 6). Register access and
// ownership by ioctl; sample blocks through the mmapped DMA rings (RX_WAIT/RX_RELEASE,
// TX_WAIT/TX_SUBMIT); events through poll() POLLPRI. Ring mappings are made only while this
// handle owns the device and are removed before ownership is released, because the module
// unmaps them from a former owner.
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

#include "backend.h"
#include "pcie_uapi.h"
#include "perir_regs.h"

namespace perir {

namespace {

constexpr unsigned kMaxDevices = 8;
constexpr uint32_t kReleaseBatch = 16;   // RX blocks handed back per RX_RELEASE

// e is a negative errno from pcie_uapi.c (0 = success)
perir_status from_errno(int e)
{
    switch (-e) {
    case 0: return PERIR_OK;
    case EPERM:
    case EACCES: return PERIR_E_NOT_OWNER;
    case EBUSY: return PERIR_E_BUSY;
    case ETIMEDOUT: return PERIR_E_TIMEOUT;
    case EINVAL: return PERIR_E_RANGE;
    case EOPNOTSUPP: return PERIR_E_UNSUPPORTED;
    default: return PERIR_E_IO;
    }
}

uint32_t to_ms(int64_t us)
{
    if (us <= 0)
        return 0;
    int64_t ms = (us + 999) / 1000;
    return ms > 0xFFFFFFFF ? 0xFFFFFFFFu : (uint32_t)ms;
}

class PcieBackend : public Backend {
public:
    PcieBackend(int fd, unsigned index, const pcie_u_info &info) : fd_(fd), index_(index), info_(info) {}

    ~PcieBackend() override
    {
        unmap();
        close(fd_);
    }

    perir_transport transport() const override { return PERIR_TRANSPORT_PCIE; }
    std::string description() const override { return "PeriR PCIe /dev/perir" + std::to_string(index_); }
    bool direct_rx_buffers() const override { return true; }

    perir_status reg_read(uint32_t addr, uint32_t *value) override
    {
        return from_errno(pcie_u_reg_read(fd_, addr, value));
    }

    perir_status reg_write(uint32_t addr, uint32_t value) override
    {
        return from_errno(pcie_u_reg_write(fd_, addr, value));
    }

    perir_status acquire(bool force) override
    {
        return from_errno(pcie_u_acquire(fd_, force));
    }

    perir_status release() override
    {
        unmap();
        return from_errno(pcie_u_release(fd_));
    }

    // ---------------------------------------------------------------- RX
    perir_status rx_prepare() override
    {
        perir_status r = map();
        if (r)
            return r;
        rx_first_ = rx_count_ = rx_used_ = rx_unreleased_ = 0;
        rx_held_ = false;
        return from_errno(pcie_u_rx_start(fd_));
    }

    perir_status rx_finish() override
    {
        flush_release();
        rx_used_ = rx_count_ = 0;
        rx_held_ = false;
        return from_errno(pcie_u_rx_stop(fd_));
    }

    perir_status rx_get(int64_t timeout_us, BlockView *out) override
    {
        if (rx_held_)
            return PERIR_E_STATE;
        if (rx_used_ == rx_count_) {
            perir_status r = flush_release();
            if (r)
                return r;
            uint32_t first = 0, count = 0;
            r = from_errno(pcie_u_rx_wait(fd_, to_ms(timeout_us), &first, &count));
            if (r)
                return r;
            if (count == 0)
                return PERIR_E_TIMEOUT;
            rx_first_ = first;
            rx_count_ = count;
            rx_used_ = 0;
        }
        uint32_t idx = (rx_first_ + rx_used_) % info_.nblk;
        out->data = static_cast<const uint8_t *>(rx_map_) + (size_t)idx * info_.block_bytes;
        out->bytes = info_.block_bytes;
        rx_held_ = true;
        return PERIR_OK;
    }

    perir_status rx_put() override
    {
        if (!rx_held_)
            return PERIR_E_STATE;
        rx_held_ = false;
        rx_used_++;
        rx_unreleased_++;
        return rx_unreleased_ >= kReleaseBatch ? flush_release() : PERIR_OK;
    }

    // ---------------------------------------------------------------- TX
    perir_status tx_prepare() override
    {
        perir_status r = map();
        if (r)
            return r;
        tx_first_ = tx_count_ = tx_used_ = 0;
        return from_errno(pcie_u_tx_start(fd_));
    }

    perir_status tx_finish() override
    {
        return from_errno(pcie_u_tx_stop(fd_));
    }

    perir_status tx_get(int64_t timeout_us, uint8_t **buf, size_t *capacity) override
    {
        if (tx_used_ == tx_count_) {
            uint32_t first = 0, count = 0;
            perir_status r = from_errno(pcie_u_tx_wait(fd_, to_ms(timeout_us), &first, &count));
            if (r)
                return r;
            if (count == 0)
                return PERIR_E_TIMEOUT;
            tx_first_ = first;
            tx_count_ = count;
            tx_used_ = 0;
        }
        uint32_t idx = (tx_first_ + tx_used_) % info_.nblk;
        *buf = static_cast<uint8_t *>(tx_map_) + (size_t)idx * info_.block_bytes;
        *capacity = info_.block_bytes;
        return PERIR_OK;
    }

    // a PCIe block is always one full 4096-byte descriptor; NSAMP in the header says how
    // many samples are valid (docs/data_formats.md 2.1)
    perir_status tx_submit(size_t) override
    {
        perir_status r = from_errno(pcie_u_tx_submit(fd_, 1));
        if (!r)
            tx_used_++;
        return r;
    }

    bool take_event() override
    {
        pollfd p{fd_, POLLPRI, 0};
        if (poll(&p, 1, 0) <= 0 || !(p.revents & POLLPRI))
            return false;
        uint32_t errors = 0;
        pcie_u_status(fd_, &errors);   // re-arms the user interrupt in the module
        return true;
    }

    void counters(uint64_t *frames_bad, uint64_t *rsp_stale, uint32_t *dma_errors) const override
    {
        *frames_bad = 0;
        *rsp_stale = 0;
        *dma_errors = 0;
        pcie_u_status(fd_, dma_errors);
    }

private:
    perir_status map()
    {
        size_t len = (size_t)info_.nblk * info_.block_bytes;
        if (!rx_map_) {
            void *p = mmap(nullptr, len, PROT_READ, MAP_SHARED, fd_, (off_t)info_.rx_mmap_offset);
            if (p == MAP_FAILED)
                return from_errno(-errno);
            rx_map_ = p;
        }
        if (!tx_map_) {
            void *p = mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, (off_t)info_.tx_mmap_offset);
            if (p == MAP_FAILED)
                return from_errno(-errno);
            tx_map_ = p;
        }
        return PERIR_OK;
    }

    void unmap()
    {
        size_t len = (size_t)info_.nblk * info_.block_bytes;
        if (rx_map_)
            munmap(rx_map_, len);
        if (tx_map_)
            munmap(tx_map_, len);
        rx_map_ = tx_map_ = nullptr;
    }

    perir_status flush_release()
    {
        if (!rx_unreleased_)
            return PERIR_OK;
        uint32_t n = rx_unreleased_;
        rx_unreleased_ = 0;
        return from_errno(pcie_u_rx_release(fd_, n));
    }

    int fd_;
    unsigned index_;
    pcie_u_info info_;
    void *rx_map_ = nullptr, *tx_map_ = nullptr;
    uint32_t rx_first_ = 0, rx_count_ = 0, rx_used_ = 0, rx_unreleased_ = 0;
    bool rx_held_ = false;
    uint32_t tx_first_ = 0, tx_count_ = 0, tx_used_ = 0;
};

} // namespace

perir_status pcie_enumerate(std::vector<EnumeratedDevice> &out)
{
    for (unsigned i = 0; i < kMaxDevices; i++) {
        pcie_u_info info;
        int fd = pcie_u_open(i, &info);
        if (fd < 0)
            continue;
        uint32_t ver = 0;
        EnumeratedDevice e{};
        e.info.transport = PERIR_TRANSPORT_PCIE;
        std::snprintf(e.info.uri, sizeof e.info.uri, "pcie:%u", i);
        std::snprintf(e.info.description, sizeof e.info.description, "PeriR PCIe Gen%u x%u", info.link_speed,
                      info.link_width);
        std::snprintf(e.info.serial, sizeof e.info.serial, "pcie%u", i);
        e.info.fpga_version = pcie_u_reg_read(fd, PERIR_REG_VERSION, &ver) ? 0 : ver;
        close(fd);
        out.push_back(e);
    }
    return PERIR_OK;
}

perir_status pcie_open(const std::string &index, std::unique_ptr<Backend> *out)
{
    char *end = nullptr;
    unsigned long i = std::strtoul(index.c_str(), &end, 10);
    if (index.empty() || *end || i >= kMaxDevices)
        return PERIR_E_NO_DEVICE;
    pcie_u_info info;
    int fd = pcie_u_open((unsigned)i, &info);
    if (fd == -ENOENT)
        return PERIR_E_NO_DEVICE;
    if (fd == -EPROTO)
        return PERIR_E_VERSION;
    if (fd < 0)
        return from_errno(fd);
    *out = std::make_unique<PcieBackend>(fd, (unsigned)i, info);
    return PERIR_OK;
}

} // namespace perir

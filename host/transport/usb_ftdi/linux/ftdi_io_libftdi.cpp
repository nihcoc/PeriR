// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// FT2232HL channel A over libftdi1 (LGPL-2.1, linked dynamically; owner decision H4,
// docs/host-api.md). libftdi detaches the kernel's ftdi_sio from the interface it opens.
// The 245 FIFO mode itself comes from the EEPROM (BITMODE_RESET keeps that mode, Q54).
#include <libftdi1/ftdi.h>
#include <libusb.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ftdi_io.h"

namespace perir {

namespace {

class LibftdiIo : public FtdiIo {
public:
    explicit LibftdiIo(ftdi_context *c) : c_(c) {}
    ~LibftdiIo() override
    {
        ftdi_usb_close(c_);
        ftdi_free(c_);
    }

    // One bulk transfer, without ftdi_read_data: that returns an error and discards what has
    // arrived when the timeout ends a transfer whose buffer is not full, which is normal for a
    // stream slower than the buffer. Here a timeout keeps the received packets.
    perir_status read(uint8_t *buf, size_t cap, unsigned timeout_ms, size_t *got) override
    {
        *got = 0;
        const size_t pkt = c_->max_packet_size;          // 512 at high speed, 64 at full speed
        if (pkt <= 2 || cap < pkt - 2)
            return PERIR_E_IO;
        size_t want = std::min(raw_.size() / pkt, cap / (pkt - 2)) * pkt;
        int n = 0;
        int r = libusb_bulk_transfer(c_->usb_dev, (unsigned char)c_->out_ep, raw_.data(), (int)want, &n,
                                     timeout_ms ? timeout_ms : 1);   // out_ep: libftdi's name for the IN pipe
        if (r != 0 && r != LIBUSB_ERROR_TIMEOUT)
            return PERIR_E_IO;
        // every USB packet starts with two modem status bytes
        for (size_t at = 0; at + 2 < (size_t)n; at += pkt) {
            size_t k = std::min(pkt, (size_t)n - at) - 2;
            std::memcpy(buf + *got, raw_.data() + at + 2, k);
            *got += k;
        }
        return PERIR_OK;
    }

    perir_status write(const uint8_t *buf, size_t len, unsigned timeout_ms) override
    {
        c_->usb_write_timeout = (int)timeout_ms;
        size_t done = 0;
        while (done < len) {
            int n = ftdi_write_data(c_, buf + done, (int)(len - done));
            if (n <= 0)
                return n == 0 ? PERIR_E_TIMEOUT : PERIR_E_IO;
            done += (size_t)n;
        }
        return PERIR_OK;
    }

    perir_status purge() override
    {
        return ftdi_tcioflush(c_) < 0 ? PERIR_E_IO : PERIR_OK;
    }

private:
    ftdi_context *c_;
    std::vector<uint8_t> raw_ = std::vector<uint8_t>(16384);   // one read transfer
};

} // namespace

perir_status ftdi_enumerate(std::vector<FtdiDeviceInfo> &out)
{
    ftdi_context *c = ftdi_new();
    if (!c)
        return PERIR_E_IO;
    ftdi_device_list *list = nullptr;
    int n = ftdi_usb_find_all(c, &list, ftdi_vid(), ftdi_pid());
    for (ftdi_device_list *d = list; n > 0 && d; d = d->next) {
        char manu[128] = "", desc[128] = "", serial[64] = "";
        if (ftdi_usb_get_strings(c, d->dev, manu, sizeof manu, desc, sizeof desc, serial, sizeof serial) < 0)
            continue;     // no access (udev rule missing) or no strings
        out.push_back({serial, desc});
    }
    if (list)
        ftdi_list_free(&list);
    ftdi_free(c);
    return n < 0 ? PERIR_E_IO : PERIR_OK;
}

perir_status ftdi_open(const std::string &serial, std::unique_ptr<FtdiIo> *out, FtdiDeviceInfo *info)
{
    ftdi_context *c = ftdi_new();
    if (!c)
        return PERIR_E_IO;
    if (ftdi_set_interface(c, INTERFACE_A) < 0 ||
        ftdi_usb_open_desc(c, ftdi_vid(), ftdi_pid(), nullptr, serial.empty() ? nullptr : serial.c_str()) < 0) {
        ftdi_free(c);
        return PERIR_E_NO_DEVICE;
    }
    if (ftdi_set_bitmode(c, 0xFF, BITMODE_RESET) < 0 || ftdi_set_latency_timer(c, kLatencyMs) < 0 ||
        ftdi_write_data_set_chunksize(c, 65536) < 0 ||
        ftdi_tcioflush(c) < 0) {
        ftdi_usb_close(c);
        ftdi_free(c);
        return PERIR_E_IO;
    }
    info->serial = serial;
    info->description = "FT2232HL channel A";
    *out = std::make_unique<LibftdiIo>(c);
    return PERIR_OK;
}

} // namespace perir

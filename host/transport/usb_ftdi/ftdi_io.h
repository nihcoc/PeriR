// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// Byte pipe to FT2232HL channel A in 245 FIFO mode (the mode is selected by the EEPROM, Q54).
// Implemented with libftdi1 on Linux (linux/ftdi_io_libftdi.cpp) and with FTDI D2XX, loaded at
// run time, on Windows (windows/ftdi_io_d2xx.cpp). Never a virtual COM port.
#ifndef PERIR_FTDI_IO_H
#define PERIR_FTDI_IO_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "perir.h"

namespace perir {

// FTDI's default FT2232H identity; UNCONFIRMED for PeriR until the EEPROM is programmed (Q54).
// PERIR_USB_VID / PERIR_USB_PID (hex) in the environment override them.
constexpr uint16_t kFtdiVid = 0x0403;
constexpr uint16_t kFtdiPid = 0x6010;
// latency timer: how long the FT2232H holds a short packet before sending it (1-255 ms);
// SIWU after each response makes most replies leave sooner (docs/data_formats.md 3.6)
constexpr unsigned kLatencyMs = 2;

struct FtdiDeviceInfo {
    std::string serial;        // EEPROM serial number of the device (without D2XX's A/B suffix)
    std::string description;   // EEPROM product description
};

class FtdiIo {
public:
    virtual ~FtdiIo() = default;
    // reads what is available, waiting at most timeout_ms for the first byte; *got may be 0
    virtual perir_status read(uint8_t *buf, size_t cap, unsigned timeout_ms, size_t *got) = 0;
    // writes all bytes or fails (a partial frame is resynchronised by the FPGA parser)
    virtual perir_status write(const uint8_t *buf, size_t len, unsigned timeout_ms) = 0;
    virtual perir_status purge() = 0;
};

uint16_t ftdi_vid();
uint16_t ftdi_pid();
perir_status ftdi_enumerate(std::vector<FtdiDeviceInfo> &out);
// serial "" opens the first device
perir_status ftdi_open(const std::string &serial, std::unique_ptr<FtdiIo> *out, FtdiDeviceInfo *info);

} // namespace perir

#endif

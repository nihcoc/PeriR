// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// PeriR USB byte-stream protocol, host side (docs/data_formats.md section 3): frame encoder
// and a parser that accepts arbitrary read chunks and resynchronises exactly as the FPGA does
// (on any header or payload failure one byte is discarded and the scan restarts).
#ifndef PERIR_USB_PROTO_H
#define PERIR_USB_PROTO_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace perir {

uint16_t crc16_ccitt_false(const uint8_t *p, size_t n, uint16_t crc = 0xFFFF);

struct Frame {
    uint8_t pver = 0;
    uint8_t type = 0;
    uint16_t opcode = 0;
    uint16_t seq = 0;
    std::vector<uint8_t> payload;
};

// appends one complete frame (header, HCRC, payload, PCRC) to out
void encode_frame(std::vector<uint8_t> &out, uint8_t type, uint16_t opcode, uint16_t seq,
                  const uint8_t *payload, size_t len);

class FrameParser {
public:
    // feeds bytes; complete good frames are appended to frames
    void feed(const uint8_t *p, size_t n, std::vector<Frame> &frames);
    uint64_t bad_frames() const { return bad_; }      // header or payload CRC failures
    uint64_t resync_bytes() const { return resync_; } // bytes discarded while scanning
    void reset() { buf_.clear(); pos_ = 0; }

private:
    std::vector<uint8_t> buf_;
    size_t pos_ = 0;          // start of the current candidate
    uint64_t bad_ = 0, resync_ = 0;
};

} // namespace perir

#endif

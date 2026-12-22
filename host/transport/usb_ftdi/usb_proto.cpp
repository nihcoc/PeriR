// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// USB frame codec (docs/data_formats.md 3.1): SYNC A5 5A | PVER | TYPE | OPCODE | SEQ | LEN |
// HCRC | payload | PCRC, integers little-endian, CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF)
// over bytes 2..9 and over the payload.
#include "usb_proto.h"

#include "perir_regs.h"

namespace perir {

uint16_t crc16_ccitt_false(const uint8_t *p, size_t n, uint16_t crc)
{
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint16_t)(p[i] << 8);
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ PERIR_USB_CRC_POLY) : (uint16_t)(crc << 1);
    }
    return crc;
}

void encode_frame(std::vector<uint8_t> &out, uint8_t type, uint16_t opcode, uint16_t seq,
                  const uint8_t *payload, size_t len)
{
    size_t h = out.size();
    out.resize(h + PERIR_USB_HDR_BYTES + len + 2);
    uint8_t *f = out.data() + h;
    f[0] = PERIR_USB_SYNC0;
    f[1] = PERIR_USB_SYNC1;
    f[2] = PERIR_USB_PROTO_VERSION;
    f[3] = type;
    f[4] = (uint8_t)opcode;
    f[5] = (uint8_t)(opcode >> 8);
    f[6] = (uint8_t)seq;
    f[7] = (uint8_t)(seq >> 8);
    f[8] = (uint8_t)len;
    f[9] = (uint8_t)(len >> 8);
    uint16_t hc = crc16_ccitt_false(f + 2, 8);
    f[10] = (uint8_t)hc;
    f[11] = (uint8_t)(hc >> 8);
    for (size_t i = 0; i < len; i++)
        f[12 + i] = payload[i];
    uint16_t pc = crc16_ccitt_false(payload, len);
    f[12 + len] = (uint8_t)pc;
    f[13 + len] = (uint8_t)(pc >> 8);
}

void FrameParser::feed(const uint8_t *p, size_t n, std::vector<Frame> &frames)
{
    buf_.insert(buf_.end(), p, p + n);
    for (;;) {
        size_t avail = buf_.size() - pos_;
        if (avail < 2)
            break;
        const uint8_t *c = buf_.data() + pos_;
        if (c[0] != PERIR_USB_SYNC0 || c[1] != PERIR_USB_SYNC1) {
            pos_++;
            resync_++;
            continue;
        }
        if (avail < PERIR_USB_HDR_BYTES)
            break;
        uint16_t len = (uint16_t)(c[8] | c[9] << 8);
        uint16_t hcrc = (uint16_t)(c[10] | c[11] << 8);
        if (crc16_ccitt_false(c + 2, 8) != hcrc || len > PERIR_USB_MAX_PAYLOAD) {
            pos_++;
            bad_++;
            continue;
        }
        if (avail < PERIR_USB_HDR_BYTES + len + 2u)
            break;
        uint16_t pcrc = (uint16_t)(c[12 + len] | c[13 + len] << 8);
        if (crc16_ccitt_false(c + 12, len) != pcrc) {
            pos_++;
            bad_++;
            continue;
        }
        Frame f;
        f.pver = c[2];
        f.type = c[3];
        f.opcode = (uint16_t)(c[4] | c[5] << 8);
        f.seq = (uint16_t)(c[6] | c[7] << 8);
        f.payload.assign(c + 12, c + 12 + len);
        frames.push_back(std::move(f));
        pos_ += PERIR_USB_HDR_BYTES + len + 2u;
    }
    // drop consumed bytes now and then, keeping the current candidate
    if (pos_ > 65536 || pos_ == buf_.size()) {
        buf_.erase(buf_.begin(), buf_.begin() + (std::ptrdiff_t)pos_);
        pos_ = 0;
    }
}

} // namespace perir

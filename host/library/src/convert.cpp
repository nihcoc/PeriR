// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// Sample conversion (docs/data_formats.md 1.2). CS16 -> CS8 uses the FPGA's rule: divide by
// 256, round half to even, saturate to -128..127. CF32 -> CS16 rounds to nearest and
// saturates. Samples are interleaved I, Q, little-endian on the wire.
#include <cmath>
#include <cstring>

#include "convert.h"

static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "libperir assumes a little-endian host");

namespace perir {

namespace {

int8_t cs16_to_cs8(int16_t x)
{
    int32_t q = x >> 8;                 // arithmetic shift: floor(x / 256)
    uint32_t frac = (uint16_t)x & 0xFFu;
    if (frac > 0x80u || (frac == 0x80u && (q & 1)))
        q++;
    if (q > 127)
        q = 127;
    return (int8_t)q;
}

int16_t f32_to_cs16(float v)
{
    float s = std::nearbyint(v * 32768.0f);
    if (s > 32767.0f)
        return 32767;
    if (s < -32768.0f)
        return -32768;
    return (int16_t)s;
}

} // namespace

size_t host_sample_bytes(perir_format f)
{
    switch (f) {
    case PERIR_FMT_CS8: return 2;
    case PERIR_FMT_CS16: return 4;
    case PERIR_FMT_CF32: return 8;
    }
    return 0;
}

void wire_to_host(const uint8_t *src, perir_format wire, void *dst, perir_format host, size_t n)
{
    size_t c = 2 * n;   // components
    if (wire == PERIR_FMT_CS16) {
        const int16_t *s = reinterpret_cast<const int16_t *>(src);
        if (host == PERIR_FMT_CS16) {
            std::memcpy(dst, src, c * 2);
        } else if (host == PERIR_FMT_CF32) {
            float *d = static_cast<float *>(dst);
            for (size_t i = 0; i < c; i++)
                d[i] = s[i] * (1.0f / 32768.0f);
        } else {
            int8_t *d = static_cast<int8_t *>(dst);
            for (size_t i = 0; i < c; i++)
                d[i] = cs16_to_cs8(s[i]);
        }
        return;
    }
    const int8_t *s = reinterpret_cast<const int8_t *>(src);
    if (host == PERIR_FMT_CS8) {
        std::memcpy(dst, src, c);
    } else if (host == PERIR_FMT_CS16) {
        int16_t *d = static_cast<int16_t *>(dst);
        for (size_t i = 0; i < c; i++)
            d[i] = (int16_t)(s[i] * 256);
    } else {
        float *d = static_cast<float *>(dst);
        for (size_t i = 0; i < c; i++)
            d[i] = s[i] * (1.0f / 128.0f);
    }
}

void host_to_wire(const void *src, perir_format host, uint8_t *dst, perir_format wire, size_t n)
{
    size_t c = 2 * n;
    if (wire == PERIR_FMT_CS16) {
        int16_t *d = reinterpret_cast<int16_t *>(dst);
        if (host == PERIR_FMT_CS16) {
            std::memcpy(dst, src, c * 2);
        } else if (host == PERIR_FMT_CF32) {
            const float *s = static_cast<const float *>(src);
            for (size_t i = 0; i < c; i++)
                d[i] = f32_to_cs16(s[i]);
        } else {
            const int8_t *s = static_cast<const int8_t *>(src);
            for (size_t i = 0; i < c; i++)
                d[i] = (int16_t)(s[i] * 256);
        }
        return;
    }
    int8_t *d = reinterpret_cast<int8_t *>(dst);
    if (host == PERIR_FMT_CS8) {
        std::memcpy(dst, src, c);
    } else if (host == PERIR_FMT_CS16) {
        const int16_t *s = static_cast<const int16_t *>(src);
        for (size_t i = 0; i < c; i++)
            d[i] = cs16_to_cs8(s[i]);
    } else {
        const float *s = static_cast<const float *>(src);
        for (size_t i = 0; i < c; i++)
            d[i] = cs16_to_cs8(f32_to_cs16(s[i]));
    }
}

} // namespace perir

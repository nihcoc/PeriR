// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// Sample conversion between the wire formats (CS16, CS8) and the host formats (CS8, CS16,
// CF32): docs/data_formats.md 1.2. Pure conversion, no resampling.
#ifndef PERIR_CONVERT_H
#define PERIR_CONVERT_H

#include <cstddef>
#include <cstdint>

#include "perir.h"

namespace perir {

size_t host_sample_bytes(perir_format f);
// wire is PERIR_FMT_CS16 or PERIR_FMT_CS8
void wire_to_host(const uint8_t *src, perir_format wire, void *dst, perir_format host, size_t n);
void host_to_wire(const void *src, perir_format host, uint8_t *dst, perir_format wire, size_t n);

} // namespace perir

#endif

// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// Default multi-access operations: one register access per word. USB overrides them with
// batched frames.
#include "backend.h"

namespace perir {

perir_status Backend::reg_write_multi(const uint32_t *addr, const uint32_t *value, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        perir_status r = reg_write(addr[i], value[i]);
        if (r)
            return r;
    }
    return PERIR_OK;
}

perir_status Backend::reg_read_multi(const uint32_t *addr, uint32_t *value, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        perir_status r = reg_read(addr[i], &value[i]);
        if (r)
            return r;
    }
    return PERIR_OK;
}

perir_status Backend::fifo_write(uint32_t addr, const uint32_t *words, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        perir_status r = reg_write(addr, words[i]);
        if (r)
            return r;
    }
    return PERIR_OK;
}

perir_status Backend::fifo_read(uint32_t addr, uint32_t *words, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        perir_status r = reg_read(addr, &words[i]);
        if (r)
            return r;
    }
    return PERIR_OK;
}

} // namespace perir

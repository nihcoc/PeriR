// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// Stable error strings (docs/host-api.md section 7).
#include "perir.h"

extern "C" PERIR_API const char *perir_strerror(perir_status status)
{
    switch (status) {
    case PERIR_OK: return "PERIR_OK";
    case PERIR_E_UNSUPPORTED: return "PERIR_E_UNSUPPORTED: not available on this transport or device";
    case PERIR_E_RANGE: return "PERIR_E_RANGE: value outside the device's range";
    case PERIR_E_BUSY: return "PERIR_E_BUSY: resource busy (another owner, active stream)";
    case PERIR_E_NOT_OWNER: return "PERIR_E_NOT_OWNER: the call needs ownership of the device";
    case PERIR_E_TIMEOUT: return "PERIR_E_TIMEOUT: timeout expired";
    case PERIR_E_IO: return "PERIR_E_IO: transport I/O error (device removed, DMA or USB failure)";
    case PERIR_E_PROTOCOL: return "PERIR_E_PROTOCOL: framing, CRC or format error from the device";
    case PERIR_E_VERSION: return "PERIR_E_VERSION: incompatible register map, protocol or block version";
    case PERIR_E_OVERFLOW: return "PERIR_E_OVERFLOW: RX overflow";
    case PERIR_E_UNDERRUN: return "PERIR_E_UNDERRUN: TX underrun";
    case PERIR_E_NO_DEVICE: return "PERIR_E_NO_DEVICE: no such device";
    case PERIR_E_STATE: return "PERIR_E_STATE: call not valid in the current state";
    default: return "PERIR_E_UNKNOWN";
    }
}

extern "C" PERIR_API uint32_t perir_api_version(void)
{
    return PERIR_API_VERSION;
}

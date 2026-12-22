// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// Builds without the USB transport (-DPERIR_WITH_USB=OFF), for the CM4: there the board is
// reached over PCIe only, and the FT2232HL USB port serves a PC (docs/architecture.md section 9, Q13).
#include "backend.h"

namespace perir {

perir_status usb_enumerate(std::vector<EnumeratedDevice> &)
{
    return PERIR_OK;
}

perir_status usb_open(const std::string &, std::unique_ptr<Backend> *)
{
    return PERIR_E_UNSUPPORTED;
}

} // namespace perir

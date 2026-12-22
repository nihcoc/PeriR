// SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
// Builds without the PCIe transport (Windows): the PeriR PCIe link exists only on the CM4.
#include "backend.h"

namespace perir {

perir_status pcie_enumerate(std::vector<EnumeratedDevice> &)
{
    return PERIR_OK;
}

perir_status pcie_open(const std::string &, std::unique_ptr<Backend> *)
{
    return PERIR_E_UNSUPPORTED;
}

} // namespace perir

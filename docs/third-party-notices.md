# Third-party notices

Third-party code that PeriR builds with, where it comes from, and its licence. Phase 2 added the first entry, Phase 3 the XDMA IP and the driver licences. Licence decisions that belong to the owner are marked as such and are not made here.

## ADI HDL: `axi_ad9361` and its dependencies (FPGA, Phase 2)

| Item | Value |
|---|---|
| Upstream | `https://github.com/analogdevicesinc/hdl` |
| Version | tag `2023_R2_p1`, commit `d146370c10fdd55156de2bafdd9b24292c01b6e1` (`references/manifest.lock.json`) |
| How PeriR uses it | **used in place and unmodified**: the Vivado flow reads the files from `$ADI_HDL_DIR` (default `references/repositories/adi-hdl`, spec section 22.7 rule 3); nothing is copied into this repository and nothing is patched. PeriR instantiates the core only through `fpga/rtl/perir_ad9364_if.v`. |
| Files | the dependency list of `library/axi_ad9361/axi_ad9361_ip.tcl` lines 12-55 (38 Verilog files and 5 XDC files), listed in `fpga/tcl/env.tcl` (`adi_rtl`, `adi_xdc`). Not used: `library/common/ad_pps_receiver_constr.ttcl` (PPS disabled), the Intel files, the IP-packaging Tcl and Makefiles. |
| Licence, Verilog files | each `.v` header says redistribution and use "are permitted under one of the following two license terms": the GNU GPL version 2 (`LICENSE_GPL2`) or ADI's BSD-style licence (`LICENSE_ADIBSD`) (for example `library/axi_ad9361/axi_ad9361.v` lines 1-30). ADIBSD permits use only together with Analog Devices components, which the AD9364 satisfies. |
| Licence, XDC files | ADIBSD (SPDX header "ADIBSD" in each file). |
| **Licence branch elected** | **Not decided yet (owner, 2026-11-07, Q16).** Options: ADIBSD (permissive, compatible with any later PeriR licence as long as the FPGA is used with the AD9364) or GPL-2.0 (the combined FPGA design would then have to be distributable under GPL-2.0, which conflicts with the current non-commercial PeriR licence). The choice must be made before a bitstream or the combined design is distributed. |
| Notices to keep | the upstream copyright headers stay in the files (they are untouched); any redistribution of a bitstream or of the ADI sources must include the elected licence text from the ADI repository. |

## AMD primitives

`MMCME2_BASE`, `BUFG`, `IBUF`, `OBUF`, `IBUFDS_GTE2` and the IDELAY/IDDR/ODDR/OBUFDS primitives inside the ADI core are Vivado library primitives (UG953), provided with Vivado 2023.2 under AMD's tool licence.

## AMD DMA/Bridge Subsystem for PCI Express (XDMA 4.1, FPGA, Phase 3)

| Item | Value |
|---|---|
| Source | Vivado 2023.2 IP catalog, `xilinx.com:ip:xdma:4.1` (PG195) |
| How PeriR uses it | generated at build time by `fpga/ip/xdma_0.tcl` into `build/ip/` (git-ignored) as module `perir_xdma`; no generated IP file is committed. PeriR instantiates it only in `fpga/rtl/perir_pcie_wrap.v`. |
| Licence | provided at no additional cost with Vivado under the AMD End User License (PG195 "Licensing and Ordering"). A bitstream that contains it may be distributed; the generated IP sources are AMD's and are not redistributed by PeriR. |

## PeriR host driver licences (Phase 3)

| File | Licence | Why |
|---|---|---|
| `host/driver/perir_pcie.c`, `Kbuild`, `Makefile` | `GPL-2.0` (`MODULE_LICENSE("GPL")`) | a Linux kernel module; keeps every kernel symbol available and matches the kernel's own licence. Written for PeriR from PG195 and the kernel documentation; no Xilinx `dma_ip_drivers` or LitePCIe code is copied |
| `host/driver/include/perir_uapi.h`, `perir_regs.h` (generated) | `(GPL-2.0 WITH Linux-syscall-note) OR MIT` | user-space programs, including the Phase 5 library under any PeriR licence, can include the interface headers |

These are PeriR's own licence choices for these files (owner-approved Phase 3 plan, 2026-11-08); the overall PeriR licence question (Q16) is unchanged.

## Reference material that is not built into PeriR

FreeSRP (GPL v3), LitePCIe, pcie-7x, core_ftdi_bridge, FT245_interface and SoapyPlutoSDR are read as references only (`docs/reference_inventory.md`); no code from them is in PeriR. The Phase 4 USB bridge (`fpga/rtl/perir_ft245.v`, `perir_usb_*.v`, `perir_cic_*.v`) is PeriR-authored from the FT2232H datasheet and TN_167.

## ADI no-OS AD9361 driver (host library, Phase 5)

| Item | Value |
|---|---|
| Source | `analogdevicesinc/no-OS`, branch `2023_R2`, commit `b2bf5aed6930` (fetched 2026-11-08) |
| Copied to | `third_party/adi-no-os/` (list in its `SOURCE.md`), unmodified |
| Licence | ADI BSD (`LICENSE_ADI_BSD`): BSD-style with the condition that the software runs on or is directly connected to an Analog Devices component (PeriR: AD9364); no GPL file in the set |
| PeriR derivative | `host/library/rf/perir_ad9364_init.c` (ADI's default parameter block with PeriR changes, keeps ADI's header) |

## libftdi1 (Linux USB, Phase 5)

LGPL-2.1, from the distribution (`libftdi1-dev`), linked dynamically, not shipped with PeriR.
libusb-1.0 (LGPL-2.1, a dependency of `libftdi1-dev`) is linked the same way: libperir reads the
bulk pipe through it.

## FTDI D2XX (Windows USB, Phase 5)

`ftd2xx.dll` is part of FTDI's driver package, which the user installs; `perir.dll` loads it at run time. PeriR redistributes no FTDI binary or header (the declarations in `host/transport/usb_ftdi/windows/ftdi_io_d2xx.cpp` are PeriR's own, written from the D2XX Programmer's Guide).

## PeriR host library licence (Phase 5)

The new PeriR files (`host/library`, `host/transport`, `host/udev`, `python/`) carry `LicenseRef-PeriR-NonCommercial-1.0` (the `LICENSE` file of this repository); the overall PeriR licence question (Q16) is unchanged.

## Phase 6: SoapySDR, Qt 5, GNU Radio (linked or used, not shipped)

| Component | Licence | How PeriR uses it |
|---|---|---|
| SoapySDR 0.8.1 (Ubuntu `libsoapysdr-dev`) | BSL-1.0 | `soapy/SoapyPeriR` links the system library and installs a module into its module directory |
| Qt 5.15 Widgets (Ubuntu `qtbase5-dev`) | LGPL-3.0 (open-source option) | `software/` links Qt dynamically; nothing from Qt is copied |
| GNU Radio 3.10.1 with gr-soapy, gr-osmosdr 0.2.3 | GPL-3.0 | only the example flowgraph in `examples/gnuradio/` uses them; it is a separate program, not part of libperir or the module; the generated `perir_rx_fft.py` keeps the `GPL-3.0` header that GNU Radio's `grcc` writes |

The new Phase 6 files (`soapy/`, `host/tools/`, `software/`, `examples/`) carry the same `LicenseRef-PeriR-NonCommercial-1.0` header as the other host files (Q16).

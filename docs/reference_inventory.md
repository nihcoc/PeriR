# Reference inventory

Sources are listed in `REFERENCE_INDEX.md` and Section 22 of `PeriR_Claude_Master_Prompt.md`. What may be fetched is defined in `references/manifest.json`; what was actually fetched (commit SHA, retrieval date, checksums) is recorded in `references/manifest.lock.json` and in the generated tables below, which `scripts/fetch_references.py` rewrites after every fetch.

Add the human-maintained parts **outside** the generated markers: for each reference you use, the licence decision, toolchain, target FPGA/device, and the exact files used. Reference repositories stay read-only; reused code goes to `third_party/` with its notices.

## Files actually used (maintain by hand)

| Reference ID | Files used | Licence decision | Toolchain / target | Notes |
|---|---|---|---|---|
| `adi-hdl` (`2023_R2_p1`) | `library/axi_ad9361/*.v`, `library/common/*`, `library/xilinx/common/*` (list: `docs/implementation_plan.md` B.1), read in place by `fpga/tcl/build.tcl`, not copied | GPL-2.0 OR ADIBSD per file; branch election still the owner's (Q16), `docs/third-party-notices.md` | Vivado 2023.2, XC7A50T | Phase 2 |
| `adi-no-os` (branch `2023_R2`) | `drivers/rf-transceiver/ad9361/*`, `drivers/axi_core/axi_adc_core`, `axi_dac_core`, `include/no_os_*.h` copied unmodified to `third_party/adi-no-os/` (`SOURCE.md`); `projects/ad9361/src/main.c` parameter block adapted in `host/library/rf/perir_ad9364_init.c` | ADI BSD (`LICENSE_ADI_BSD`, the AD9361 files carry it), Q40 | host C11, `AD9364_DEVICE` | Phase 5 |

## Phase 0 reading priorities (maintain by hand)

Files inspected in Phase 0, with the licence observed in the files (not a reuse decision; reuse needs a review recorded in `docs/third-party-notices.md`). Priority 1 = needed to start Phase 1/2.

| Pri | ID | Files inspected (relative to `references/repositories/<id>/`) | Licence observed | Toolchain / target | Notes |
|---|---|---|---|---|---|
| 1 | `perir-main` (now in the manifest; commit `47f740affc5db430763bd8c1d8741165a873f805`) | `HARDWARE/*.kicad_sch`, `HARDWARE/PeriSDR.kicad_pcb`, `periR_BOM.csv`, `FPGA_DESIGN/perir_top.v`, `SOFTWARE/*`, `README.md`, `perir-journal.md`, `LICENSE` | Custom "PeriR Non-Commercial Hardware License v1.0" (`LICENSE:1`) | KiCad; XC7A50T-2CSG325I | Hardware baseline. |
| 1 | `adi-hdl` (tag `2023_R2_p1`, sparse) | `library/axi_ad9361/axi_ad9361.v`, `xilinx/axi_ad9361_lvds_if.v`, `library/xilinx/common/ad_data_in.v`, `ad_data_out.v`, `ad_data_clk.v`, `library/axi_ad9361/Makefile`, `axi_ad9361_ip.tcl`, `docs/library/axi_ad9361/index.rst`, `projects/fmcomms2/common/fmcomms2_bd.tcl`, `projects/common/kc705/kc705_system_bd.tcl`, `library/scripts/adi_ip_xilinx.tcl` | Per-file: `.v` RTL is dual "GPL-2.0 OR ADIBSD" (e.g. `axi_ad9361.v:17-31`); Tcl/XDC/ttcl ADIBSD; Makefiles BSD-1-Clause. ADIBSD restricts use to "on or directly connected to an Analog Devices component" (`LICENSE_ADIBSD:20-21`). Top-level `LICENSE` says each module has its own licence. | Vivado 2023.2 (the IP flow hard-fails on other versions unless `ADI_IGNORE_VERSION_CHECK`, `adi_ip_xilinx.tcl:271-276`); 7-series | Missing from the sparse checkout: `/scripts/` (`adi_env.tcl`) and `/quiet.mk`, needed by `axi_ad9361_ip.tcl:7` and `library.mk:9`. Add with `fetch --id adi-hdl --sparse-add /scripts/` and `--sparse-add /quiet.mk` when Phase 2 starts. `library/axi_ad9361/bd/bd.tcl` is referenced at `axi_ad9361_ip.tcl:61` but is absent from the tag (UNCONFIRMED effect). No AD9364-specific files exist in this tree. |
| 1 | `pcie-7x` (regymm) | `README.md`, `Artix_7_PCIe.md`, `MSI_Interrupt.md`, `src/aximm-minimal/*` | CERN-OHL-P v2 (repo and 21 files with SPDX); 6 files (`pcie_axi_rx.v`, `pcie_axi_tx.v`, `pcie_block.v`, `pipe_wrapper*.v`, `pcie_tx_thrtl_ctl.v`) carry the Vivado 2019.1 Webpack EULA header | PCIE_2_1 hard block + GTP, Artix-7/Kintex-7 | Raw TLP AXIS, BAR to AXI-Lite and MSI; no DMA engine. Tested hosts: PC and Raspberry Pi 5; CM4 not listed. |
| 1 | `litepcie` | `litepcie/phy/s7pciephy.py`, `litepcie/frontend/dma.py`, `examples/ac701.yml`, `software/kernel/*`, `software/user/liblitepcie/*` | BSD-2-Clause; kernel `main.c` SPDX BSD-2-Clause but `MODULE_LICENSE("GPL")`; `litex.h`, `liteuart.c` GPL-2.0 | Migen/LiteX generator (not Verilog-2001 source); creates AMD `pcie_7x` IP | DMA with scatter-gather and a Linux driver. Generated Verilog is not hand-written Verilog-2001. |
| 1 | `pincushion` | `pcb/*.SchDoc`, release BOM CSV | no licence file found | XC7A35T (not transferable) | Hardware schematics and PCB only, no RTL. Pins must not be copied. |
| 2 | `ft245-interface` | `ft245_async_fifo.v` and README | CC0 1.0 | Verilog, Async 245 | `generate-if` without a block and a declaration-after-use (`:27,44,57,60`) may need cleanup for a strict Verilog-2001 flow. Timing assumptions unchecked against FTDI tables. |
| 2 | `core-ftdi-bridge` | `ftdi_async.v`, `ftdi_bridge.v`, README | GPL v2 or later per file header (`ftdi_async.v:9-18`); author offers a commercial licence | Verilog; async tested on FT2232HL | AXI4 master/GPIO bridge, not a plain byte stream. `ftdi_oen_o` is the FPGA data-bus enable, not FTDI OE#. |
| 2 | `soapysdr` | `include/SoapySDR/Device.hpp`, `Version.h`, `Registry.hpp`, `lib/Modules.in.cpp`, `cmake/Modules/SoapySDRUtil.cmake` | BSL-1.0 (`LICENSE_1_0.txt`) | C++11, CMake | Release 0.9.0 per `Changelog.txt:3`, ABI "0.9" (`Version.h:39`). Upstream tags 0.8.1/0.9.0 not present in the shallow clone. |
| 2 | `soapy-plutosdr` | `PlutoSDR_Settings.cpp`, `PlutoSDR_Streaming.cpp`, `PlutoSDR_Registration.cpp` | LGPL-2.1 (per README, not re-read as licence text) | libiio (not used by PeriR) | Behavioural AD936x precedent only. |
| 2 | `libfreesrp` | `include/freesrp.hpp` (API, command enum `:87-115`, transfer sizes `:51-55`), `src/freesrp_impl.cpp` (async libusb transfers, SPSC sample queues) | GPL v3 (`freesrp.hpp:1-18`) | libusb, FX3 | Reference for the host streaming design (deep transfer queue, worker thread, lock-free queues) and for the RF API surface. No code copied (GPL v3 vs PeriR licence choice). |
| 2 | `freesrp-gw` (AD9364 software side) | `src/microblaze/src/freesrp.c:34-220` (`AD9361_InitParam` for AD9364: 40 MHz reference, `two_rx_two_tx_mode_enable=0`, `one_rx_one_tx_mode_use_rx/tx_num=1`, FDD, CMOS settings `lvds_mode_enable=0`), `freesrp.c:413` (`spi_init(SPI_DEVICE_ID, 1, 0)`), `src/microblaze/src/ad9364/platform.c:86-208` (no-OS platform hooks: `spi_init`, `spi_read`, `spi_write_then_read`; MicroBlaze AXI SPI with `XSP_CLK_PHASE_1_OPTION`, i.e. CPHA=1, CPOL=0), `ad9364/ad9361.h:2821-2827` (BBPLL/ADC clock limits), `src/microblaze/src/ad9364cmds.c:11-39` (command list: LO frequency, sample rate, RF bandwidth, TX attenuation, FIR enable, RX gain-control mode, RX gain, datapath enable, loopback) | The `ad9364/` driver files carry ADI's BSD-style licence with the "must be run on or directly connected to an Analog Devices component" clause (`platform.c:1-38`); the rest of the repository is GPL v3 (`COPYING`) | MicroBlaze, Vivado 2016.3, AD9364 1R1T | **Most useful FreeSRP material for PeriR**: shows exactly which platform hooks the ADI driver needs (our host-library shim implements them over the SPI bridge), a working AD9364 1R1T init parameter set to adapt to LVDS, ADI's SPI mode, and the RF command surface. The driver copy is old (2014-era no-OS); PeriR takes the driver from current ADI no-OS (question 40) and uses FreeSRP as a cross-check. |
| 3 | `freesrp-gw` (FPGA side) | `src/rtl/ad9364_dev_if.v` (CMOS DDR capture, BUFG on DATA_CLK, frame-pattern valid decode `:136-145`), `src/bd/fifo_subsystem.tcl:163-194` (AMD FIFO Generator `Independent_Clocks_Block_RAM`, 24-bit, for the AD9364 clock to USB clock crossing), `src/constraints/timing_1.xdc:1-8` (DATA_CLK/FB_CLK clocks at 16.276 ns, asynchronous clock groups; IO delays left commented out), `src/rtl/spi_if.v` | GPL v3 (`COPYING`) | Vivado 2016.3, XC7A50T-1FTG256C, USB 3.0 FX3, **CMOS** AD9364 | Familiarity only, **not transferable**: CMOS not LVDS, no `axi_ad9361`, different package and pins (never copy `io_1.xdc*`). Useful precedents: vendor independent-clock FIFO for the RF-to-transport crossing (supports option F3 in `docs/fpga-design.md`), clock-group constraint style. `spi_if.v` belongs to the unused FX3-router path (README "none of this is currently in use") and shifts bits LSB-first: **not** a reference for the AD9364 SPI bridge. |
| doc | `ds180-7series-overview`, `ug470`, `ug472`, `ug477`, `ug482`, `pg054`, `ug-570`, `ug-673`, `tn167`, `d2xx` (supplied manually) | DS180 Table 5; UG470 Table 1-1, Table 2-1, Design Considerations; UG472 clock-routing overview; UG482 Ch.2 reference clock termination; PG054 pp.18-19 and 427-435; UG-673 RESETB, VDD_INTERFACE, reference clock, DATA_CLK limit; FT2232H Table 4.2 | AMD / ADI / FTDI documents | XC7A50T, AD9364, FT2232H | Facts and effects are in `docs/hardware_facts.md` ("documents added") and `docs/known_open_questions.md`. |
| doc | `cm4-datasheet` | Section 2.3 PCIe (pp.6-7), Pinout (pp.19-20), Table 8 (p.24) | Raspberry Pi datasheet | CM4 | Read via a stdlib text extractor; Table 8 unit not stated in the extract. |
| doc | `ug475-pkg-pinout` | table of contents, legends, chapter 3 package diagrams | AMD document | 7-series | Contains NO ball-level pin tables (separate ASCII package files). |
| 1 | doc `xc7a50tcsg325-package-file` | whole file (324 pins) | AMD package file | XC7A50T-CSG325 | Authoritative ball-name source; matches the schematic symbol 324/324. |
| 1 | doc `ft2232h-datasheet` (`DS_FT2232H.pdf`, supplied manually) | EEPROM Interface text, Table 3.4, Table 3.6 (sync FIFO), Table 3.7 (Async 245), pin-function mode table | FTDI datasheet v2.9 | FT2232H | Resolves ACBUS5/6 role in Async 245 and the EEPROM voltage requirement. Async timing Table 4.2 read from the text extract (min/max columns to re-check in the PDF in Phase 4). |

### Downloads that failed (2026-10-31; reported, nothing guessed)

| ID | Failure | Where the fact is needed |
|---|---|---|
| `ad9364-datasheet` | connection reset (`WinError 10054`); `WebFetch` timed out | sample-rate and bandwidth limits, LVDS levels, reference clock range |
| `ug570-ad9361-ref-manual` | connection reset | AD936x interface timing |
| `ft2232h-datasheet` | HTTP 403 from the manifest URL; the 2024/09 URL redirects to a Cloudflare browser check in the in-app browser (not bypassed). RESOLVED: the user placed `references/docs/DS_FT2232H.pdf` (v2.9, FT_000061, 1,996,089 bytes); the script now reports it as present. Used for the Async 245 pin table and EEPROM requirement (`docs/hardware_facts.md`). | |
| `tn167-fifo-basics` | HTTP 403 (both URLs) | async FIFO timing |
| `d2xx-programmers-guide` | HTTP 403 | host API |
| `ug482-gtp` | HTTP 404 / HTML response, not a PDF | GTP REFCLK, line rate limits |
| `ds180-7series-overview` | HTML response, not a PDF; `docs.amd.com/r/...` slug returns 404 via WebFetch | CSG325 GTP count, device/package table |

After the "fix blockers" request the `docs-amd` group was retried: `ds181-artix7-datasheet`, `ug471-selectio`, `ug953-7series-libraries` and `ug477-pcie-block` all return an HTML page instead of a PDF (same failure as `ug482-gtp` and `ds180`), and `WebFetch` of the `docs.amd.com/r/...` pages returned 404. The AD9364 datasheet failed again (connection reset; `WebFetch` timed out). Later the same day the user placed these PDFs in `references/docs/` by hand (file names differ from the manifest for some, so the script's status still lists a few as "missing"; they are present): `AD9361_Reference_Manual_UG-570.pdf`, `ad9364_reference_manual_ug-673 (1).pdf` (the AD9364 reference manual, UG-673 Rev 0), `D2XX_Programmers_Guide.pdf`, `TN_167_FIFO_Basics.pdf`, `ds180_7Series_Overview.pdf` (v2.6.1), `ug482_7Series_GTP_Transceivers.pdf` (v1.9), `ug477_7Series_IntBlock_PCIe.pdf`, `PG054.pdf` (888 pages), `ug470_7Series_Config (1).pdf` (v1.17), `ug472_7Series_Clocking.pdf`, and a duplicate of the CM4 datasheet (`RP-008168-DS-4-cm4-datasheet.pdf`, same size as `cm4-datasheet.pdf`). All were read with stdlib text extraction (see `docs/hardware_facts.md`, "documents added" section). A further batch arrived after that: `ds181_Artix_7_Data_Sheet.pdf` (v1.27.1), `ad9364.pdf` (the AD9364 data sheet), `ug471_7Series_SelectIO.pdf`, `UG953.pdf`, `AD9364_Register_Map_Reference_Manual_UG-672.pdf`, and `AD9364_Reference_Manual_UG-673.pdf` (same size as the "(1)" copy). DS181, the data sheet and UG471 were read; UG953 and UG-672 are present but not yet read. `PG194.pdf` (AXI Bridge for PCI Express Gen3, 406 pages; UltraScale/Gen3, not applicable) and `PG195.pdf` (DMA/Bridge Subsystem for PCI Express, 286 pages; applicable to 7-series Gen2) were added afterwards and read for device support. Still missing: the ECS TCXO and Epson oscillator datasheets. PG194/PG195 (XDMA/AXI bridge) and UG483 are not in any manifest group, and not supplied.

Added to the manifest with `add-doc` / `add-repo` (this is the only edit to `references/manifest.json`):

| ID | What | Result |
|---|---|---|
| `xc7a50tcsg325-package-file` | AMD ball-level package file, `https://download.amd.com/adaptive-socs-and-fpgas/developer/adaptive-socs-and-fpgas/package-pinout-files/a7packages/xc7a50tcsg325pkg.txt` (redirect target of the `xilinx.com` URL), group `docs-core` | Downloaded, 35,594 bytes, sha256 `c6b31e556d77...`. All 324 U2 pad names in the KiCad PCB match it. |
| `perir-main` | `https://github.com/nihcoc/PeriR`, ref `main`, group `core` | Registered; existing clone kept, pinned at `47f740affc5db430763bd8c1d8741165a873f805` |

Web fetches made without saving: raspberrypi/linux `pcie-brcmstb.c`, `bcm2711.dtsi`, overlays README (via `WebFetch`, host audit; summariser output, line numbers approximate).

Fetched later: `rpi-linux` (Phase 3), `adi-no-os` (Phase 5), the `soapy` and `sdr-apps` groups (Phase 6). Not fetched (not needed by the implementation): dma-ip-drivers, nitefury, adi-linux, libiio, libad9361-iio, pyadi-iio, proto245, libftdi, libusb (libftdi1 is used from the distribution), whiteshark, the `freesrp` docs and FX3 repositories.

<!-- BEGIN GENERATED: scripts/fetch_references.py (do not edit between markers) -->

### Fetched repositories (generated)

| ID | Source | Ref requested | Commit (pinned) | Retrieved | Sparse | License-type files at top level |
|---|---|---|---|---|---|---|
| `adi-hdl` | https://github.com/analogdevicesinc/hdl | 2023_R2_p1 | `d146370c10fd` | 2026-10-31 | yes | LICENSE, LICENSE_ADIBSD, LICENSE_ADIJESD204, LICENSE_BSD-1-Clause, LICENSE_GPL2, LICENSE_LGPL |
| `adi-no-os` | https://github.com/analogdevicesinc/no-OS | 2023_R2 | `b2bf5aed6930` | 2026-11-08 | yes | LICENSE, LICENSE_ADI_BSD |
| `core-ftdi-bridge` | https://github.com/ultraembedded/core_ftdi_bridge | master | `d099493a9a2d` | 2026-10-31 | no | LICENSE |
| `cubicsdr` | https://github.com/cjcliffe/CubicSDR | master | `fd82cd9ff834` | 2026-11-08 | no | LICENSE |
| `freesrp-gw` | https://github.com/myriadrf/FreeSRP_GW | master | `dc7e258eb8f4` | 2026-10-31 | no | COPYING |
| `ft245-interface` | https://github.com/6thimage/FT245_interface | master | `a5d538af8b27` | 2026-10-31 | no | LICENSE |
| `gnuradio-soapy` | https://github.com/gnuradio/gnuradio | main | `8fa69737e2e2` | 2026-11-08 | yes | COPYING |
| `gqrx` | https://github.com/gqrx-sdr/gqrx | master | `716f57858e64` | 2026-11-08 | no | COPYING, LICENSE-CTK |
| `gr-osmosdr` | https://github.com/osmocom/gr-osmosdr | master | `2f230c42d2e7` | 2026-11-08 | no | COPYING |
| `libfreesrp` | https://github.com/myriadrf/libfreesrp | master | `541e7bbfeff0` | 2026-10-31 | no | COPYING |
| `litepcie` | https://github.com/enjoy-digital/litepcie | master | `cd950007151d` | 2026-10-31 | no | LICENSE |
| `pcie-7x` | https://github.com/regymm/pcie_7x | default branch | `cd1c33f53401` | 2026-10-31 | no | LICENSE |
| `perir-main` | https://github.com/nihcoc/PeriR | main | `47f740affc5d` | 2026-10-31 | no | LICENSE |
| `pincushion` | https://github.com/Blinkinlabs/RaspberryPincushion | default branch | `59389fbbdf0e` | 2026-10-31 | no | none seen (check upstream) |
| `rpi-linux` | https://github.com/raspberrypi/linux | default branch | `31a348853888` | 2026-11-07 | yes | COPYING |
| `rpi-linux-src` | https://github.com/raspberrypi/linux | rpi-6.18.y | `31a348853888` | 2026-11-08 | no | COPYING |
| `sdrangel` | https://github.com/f4exb/sdrangel | master | `596a3ac9389d` | 2026-11-08 | yes | LICENSE |
| `sdrpp` | https://github.com/AlexandreRouma/SDRPlusPlus | master | `ea6f755ac9f7` | 2026-11-08 | yes | none seen (check upstream) |
| `soapy-plutosdr` | https://github.com/pothosware/SoapyPlutoSDR | master | `0046115838a3` | 2026-10-31 | no | LICENSE |
| `soapy-remote` | https://github.com/pothosware/SoapyRemote | master | `baa92793181c` | 2026-11-08 | no | LICENSE_1_0.txt |
| `soapysdr` | https://github.com/pothosware/SoapySDR | master | `cf0c0eb5279a` | 2026-10-31 | no | LICENSE_1_0.txt |

### Fetched documents (generated)

| ID | URL used | SHA-256 (first 12) | Bytes | Retrieved |
|---|---|---|---|---|
| `cm4-datasheet` | https://datasheets.raspberrypi.com/cm4/cm4-datasheet.pdf | `d6946f8bb3e0` | 11057926 | 2026-10-31 |
| `ecs-txo-32csmv` | https://ecsxtal.com/store/pdf/ECS-TXO-32CSMV.pdf | `c37046ada66d` | 472513 | 2026-11-11 |
| `pga-102` | https://www.minicircuits.com/pdfs/PGA-102+.pdf | `901da415ecb5` | 441738 | 2026-11-11 |
| `tcm1-63ax` | https://www.minicircuits.com/pdfs/TCM1-63AX+.pdf | `158414570e6f` | 495392 | 2026-11-11 |
| `tpd2e2u06` | https://www.ti.com/lit/ds/symlink/tpd2e2u06.pdf | `a133b86ea3d3` | 785929 | 2026-11-11 |
| `tps2553` | https://www.ti.com/lit/ds/symlink/tps2553.pdf | `edd76d150b07` | 2472498 | 2026-11-11 |
| `tps25947` | https://www.ti.com/lit/ds/symlink/tps25947.pdf | `8f96de389903` | 5316794 | 2026-11-11 |
| `tps62130a` | https://www.ti.com/lit/ds/symlink/tps62130a.pdf | `f9b1af285622` | 2536822 | 2026-11-11 |
| `ug475-pkg-pinout` | https://docs.amd.com/api/khub/documents/kHyYQ6XzXnQwR2O~gaV~MQ/content | `8ad92ec9cc50` | 30180229 | 2026-10-31 |
| `xc7a50tcsg325-package-file` | https://download.amd.com/adaptive-socs-and-fpgas/developer/adaptive-socs-and-fpgas/package-pinout-files/a7packages/xc7a50tcsg325pkg.txt | `c6b31e556d77` | 35594 | 2026-10-31 |

Licenses are NOT determined by this table. Inspect each LICENSE/SPDX header before reuse and record the decision in docs/third-party-notices.md.

<!-- END GENERATED -->

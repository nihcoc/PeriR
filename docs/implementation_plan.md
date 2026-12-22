# Implementation plan

Status: current plan after Phase 0 (discovery) and Phase 1 (architecture contracts, written 2026-11-01; review items Q39-Q42 settled with the owner 2026-11-01; Phase 1 **approved by the owner 2026-11-07** after the final review, Q51; Phase 2 Built 2026-11-07 and **approved by the owner 2026-11-08**; Phase 3 Built 2026-11-08, review fixes 2026-11-08, **approved by the owner 2026-11-08**; Phase 4 Built 2026-11-08, review fixes 2026-11-08, **approved by the owner 2026-11-08**; Phase 5 Built 2026-11-08, review fixes 2026-11-08, **approved by the owner 2026-11-08**; Phase 6 Built 2026-11-08, review fixes 2026-11-08, **approved by the owner 2026-11-08**; Phase 7 done 2026-11-08, review fixes 2026-11-08, **approved by the owner 2026-11-08**). Phases 2-7 are Implemented/Built; nothing has run on hardware (AGENTS.md rule 13). Cross-references: `docs/architecture.md` (decisions D1-D9), `docs/fpga-design.md`, `docs/register_map.md`, `docs/data_formats.md`, `docs/host-api.md`, `docs/hardware_facts.md`, `docs/interface_map.md`, `docs/known_open_questions.md` (QN = question N), `docs/reference_inventory.md`.

**Board revision (owner 2026-11-01).** The board will be revised to rev B using `docs/board_revision_review.md`. Owner 2026-11-07: design work proceeds as if rev B were done. Phase 2 XDC targets the rev B pinout in `docs/interface_map.md` section 8 (in particular `DATA_CLK` on P4/P3 MRCC and `RX_D0` on N1/P1, Q18), which stays ASSUMED until the rev B files exist (Q50; the PCB exists since December 2026 and its step 26 has `DATA_CLK` on R2/R1, `RX_D0` on P4/P3 and `TX_D5` on N1/P1); `docs/interface_map.md` sections 1-7 and `docs/hardware_facts.md` describe rev A.

## A. Phase status

| Phase | State | Output |
|---|---|---|
| 0 Discovery | done | `repository_inventory.md`, `hardware_facts.md`, `interface_map.md`, `reference_inventory.md`, `known_open_questions.md`, this plan |
| 1 Architecture contracts | **approved 2026-11-07** (Q39-Q42, Q51) | `architecture.md`, `fpga-design.md`, `register_map.md`, `data_formats.md`, `host-api.md`; review items Q39-Q47 |
| 2 AD9364 + ADI core | **implemented and Built 2026-11-07** (bitstream, timing met; `fpga-design.md` section 9); self-review fixes rebuilt (commit fede2ad); **approved by the owner 2026-11-08** | RTL, XDC, Tcl, register generator |
| 3 PCIe + DMA | **implemented and Built 2026-11-08** (bitstream with XDMA, timing met; kernel module compiled for x86_64 6.8 as a check, CM4 build Designed-for; `fpga-design.md` section 10); review fixes rebuilt 2026-11-08; **approved by the owner 2026-11-08** | XDMA Tcl, PCIe RTL, `perir_pcie.xdc`, `host/driver/` |
| 4 FT2232HL Async 245 | **implemented and Built 2026-11-08** (FT245 master, protocol, USB stream path with CIC and CS8; `fpga-design.md` section 11; review fixes rebuilt the same day, commit 285601d); **approved by the owner 2026-11-08** | `fpga/rtl/perir_ft245.v`, `perir_usb_*.v`, `perir_cic_*.v`, `perir_usb.xdc` |
| 5 Host software | **implemented and Built 2026-11-08** (`libperir` for Linux, cross-compiled `perir.dll`, Python binding; `host-api.md` section 11); review fixes rebuilt the same day (commit f1a5104); **approved by the owner 2026-11-08** | `host/library/`, `host/transport/`, `third_party/adi-no-os/`, `python/perir/` |
| 6 SoapyPeriR, apps, UI | **implemented and Built 2026-11-08** (SoapyPeriR module, `perir` tool, examples incl. GNU Radio flowgraph, Qt 5 handheld UI; `host-api.md` 9.1, `architecture.md` 9); review fixes rebuilt the same day (commit c1e631f); **approved by the owner 2026-11-08** | `soapy/SoapyPeriR/`, `host/tools/`, `examples/`, `software/` |
| 7 Integration + docs | **done 2026-11-08**: clean rebuild of everything buildable here, CM4 arm64 cross-builds (kernel module, `libperir`, `perir` tool), README and `docs/guides/`, `docs/final_report.md`; review fixes the same day (commit feeb12b); **approved by the owner 2026-11-08** | `README.md`, `docs/guides/*`, `docs/final_report.md` |

Decisions fixed so far (details in `architecture.md` section 1):

| Topic | Decision | Source |
|---|---|---|
| PCIe/DMA | AMD XDMA (PG195), AXI4-Stream, H2C0 + C2H0, own kernel module | owner, Phase 1 |
| RF control | host library is the single AD9364 owner, through the FPGA SPI bridge (no soft CPU) | owner, Phase 1 |
| USB rate | FPGA decimation/interpolation on the USB branch only; PCIe keeps the full AD9364 rate | owner, Phase 1 |
| Topology | CM4 = standalone master over PCIe; USB = PC only; no CM4-to-PC bridge | owner, 2026-10-31 |
| Licence | PeriR licence may change; ADI driver/HDL licences recorded per file | owner, 2026-10-31 |
| Existing repo code | `FPGA_DESIGN/` and `SOFTWARE/` may be replaced | owner, 2026-10-31 |
| Vivado host | Vivado 2023.2 on Ubuntu 22.04 | owner, 2026-10-31 |

## B. Third-party building blocks

### B.1 ADI HDL (`adi-hdl` tag `2023_R2_p1`, commit `d146370c10fd`, sparse)

Top module `library/axi_ad9361/axi_ad9361.v`; parameters lines 42-73, ports 78-193 (`docs/fpga-design.md` section 4 for the PeriR parameter set). No SPI inside the core. Dependencies (all present in the sparse checkout):

| Group | Files |
|---|---|
| Generic (`library/common/`) | ad_addsub, ad_datafmt, ad_dds, ad_dds_1, ad_dds_2, ad_dds_cordic_pipe, ad_dds_sine, ad_dds_sine_cordic, ad_iqcor, ad_pnmon, ad_pps_receiver, ad_rst, ad_tdd_control, up_adc_channel, up_adc_common, up_axi, up_clock_mon, up_dac_channel, up_dac_common, up_delay_cntrl, up_tdd_cntrl, up_xfer_cntrl, up_xfer_status |
| Xilinx (`library/xilinx/common/`) | ad_data_clk, ad_data_in, ad_data_out, ad_dcfilter, ad_mul, `ad_rst_constr.xdc`, `up_clock_mon_constr.xdc`, `up_xfer_cntrl_constr.xdc`, `up_xfer_status_constr.xdc`; plus `common/ad_pps_receiver_constr.ttcl`, `axi_ad9361_constr.xdc`, `xilinx/axi_ad9361_{lvds,cmos}_if.v` |
| Not needed | `util_cdc`, `ad_mem` |

- Verilog-2001 source; licence dual "GPL-2.0 OR ADIBSD" per `.v` file, Tcl/XDC ADIBSD, Makefiles BSD-1-Clause.
- The ADI IP packaging flow (`make`, `library.mk:95`) needs `/scripts/` and `/quiet.mk` (not in the sparse checkout, Q27) and exactly Vivado 2023.2 (`adi_ip_xilinx.tcl:271-276`). PeriR does not use it: `fpga/tcl/build.tcl` reads the dependency sources directly (Q9, decided in Phase 2).
- (Source: fpga-architect audit; line numbers re-read by the main session for the parameter and port lists.)

### B.2 AMD IP

XDMA (PG195) on the 7-series `PCIE_2_1` block; primitives `MMCME2_BASE`, `BUFG`, `IBUFDS_GTE2`, `IBUFGDS`, `IOBUF`, `IDELAYCTRL` (UG953). The CDC FIFOs are PeriR's own `perir_afifo`, not a vendor FIFO (F3, decided in Phase 2).

### B.3 FreeSRP (reference only; CMOS, not LVDS; not transferable as hardware)

FreeSRP is used where it gives a working precedent for the same AD9364 + Artix-7 combination. Nothing is copied: the repository is GPL v3 and its hardware interface is CMOS.

| What | FreeSRP source | How PeriR uses it | Phase |
|---|---|---|---|
| ADI no-OS AD9364 port and the platform hooks the driver needs | `freesrp-gw/src/microblaze/src/ad9364/platform.c:86-208`, `ad9361_api.c` | defines the shim surface inside `libperir` (SPI, GPIO/RESETB, delays, ADI core registers) | 5 |
| AD9364 1R1T init parameters | `freesrp.c:34-220` | starting point, changed from CMOS to LVDS | 5 |
| SPI mode | `freesrp.c:413`, `platform.c:119-121` | CPOL=0/CPHA=1 for `perir_spi_bridge` | 2 |
| Driver clock limits | `ad9364/ad9361.h:2821-2827` | inputs to the API rate range (Q41) | 5 |
| RF command surface | `ad9364cmds.c:11-39`, `libfreesrp/include/freesrp.hpp:87-115` | coverage check for `host-api.md` setters | 5/6 |
| Host streaming design | `libfreesrp` (64 KiB transfers, 128-deep queue, worker thread, SPSC queues) | pattern for the USB backend's frame pump | 5 |
| RF-to-transport clock crossing | `src/bd/fifo_subsystem.tcl:163-194` (independent-clock BRAM FIFO) | supports option F3 | 2/4 |
| Clock constraints style | `src/constraints/timing_1.xdc:1-8` | clock groups pattern only | 2 |
| CMOS interface RTL, frame decode | `src/rtl/ad9364_dev_if.v` | familiarity only (PeriR uses ADI's LVDS interface) | - |
| **Not used** | `src/rtl/spi_if.v` (unused FX3-router path, LSB-first), `io_1.xdc*` (other board) | - | - |

gr-osmosdr was fetched in Phase 6 (its Soapy source shaped SoapyPeriR, Q12); `freesrp-docs` was not needed and is not fetched.

### B.4 Other references kept for later phases

`ft245-interface` (CC0) and `core-ftdi-bridge` (GPL v2+) for Phase 4; `pcie-7x` and LitePCIe as background for the Phase 3 driver (not used for RTL since D1); SoapySDR (pinned to 0.8, Q11) and SoapyPlutoSDR for Phase 6 (section F).

## C. FT2232H Async 245 summary

- Async 245 uses only D[7:0], RXF# (pin 26), TXE# (27), RD# (28), WR# (29), SIWU (30) (FT2232H v2.9 Table 3.7); `CLKOUT`/`OE#` (pins 32/33) are synchronous-FIFO functions (Table 3.6). The schematic's `CLK` (C13) and `OE` (B17) nets are FPGA inputs only (Q2 closed).
- Timing: Table 4.2 values with their min/max columns are in `hardware_facts.md` (re-read in Phase 4; as-built timing in `docs/fpga-design.md` section 11). TN_167 and the D2XX guide are present.
- EEPROM must be a 16-bit 93C46/56/66 rated for 3.0-3.6 V (e.g. 93LC46B); the BOM part is not (Q1). Wiring matches Table 3.4 (Q37). FT_PROG programs it in circuit.

## D. Dependency-ordered plan with proposed files

Paths follow spec Section 14 (`fpga/`, `host/driver`, `host/library`, `host/transport/...`, `python/perir`, `soapy/SoapyPeriR`) and the module names of `docs/fpga-design.md`. Each phase touches only its own files.

| Order | Phase | Goal | Starts after | Prerequisites | Proposed files |
|---|---|---|---|---|---|
| 1 | Architecture contracts | done, approved 2026-11-07 | Phase 0 | | five contract docs |
| 2 | AD9364 + ADI core | register-definition source and generator (Verilog header + `register_map.md`), Vivado project and Tcl, clocks/resets, `axi_ad9361` wrapper (1R1T LVDS), SPI bridge, register fabric skeleton, XDC | Phase 1 approved | Vivado 2023.2 on Ubuntu 22.04 (installed, Q10); rev B pinout (Q18, Q50); ADI sparse additions only if the `make` IP flow is chosen (Q9, Q27); Q45 | `config/perir_registers.yaml` (single source), `scripts/gen_registers.py` (Verilog + Markdown outputs first), `fpga/rtl/perir_top.v`, `perir_clk_rst.v`, `perir_ad9364_if.v`, `perir_rx_path.v`, `perir_tx_path.v`, `perir_afifo.v`, `perir_spi_bridge.v`, `perir_ctl_xbar.v`, `perir_regs.v`, `fpga/constraints/perir_pins.xdc`, `perir_timing.xdc`, `fpga/tcl/create_project.tcl`, `build.tcl`, `docs/third-party-notices.md` |
| 3 | PCIe + DMA | XDMA configuration (stored), `perir_pcie_wrap`, `perir_axil_cdc`, `perir_rx_block`, `perir_tx_block`, kernel module and uapi header | Phases 1 and 2 approved | Q39, Q22, Q25, Q15, Q46; Linux host with CM4 kernel headers; fetch `rpi-linux` (group `pcie`, sparse) | `fpga/ip/xdma_0.tcl`, `fpga/rtl/perir_pcie_wrap.v`, `perir_axil_cdc.v`, `perir_rx_block.v`, `perir_tx_block.v`, `fpga/constraints/perir_pcie.xdc`, `host/driver/perir_pcie.c`, `host/driver/Makefile`, `host/driver/include/perir_uapi.h` (generated part from the register source) |
| 4 | FT2232HL Async 245 | FT245 engine, parser, framer, USB decimator/interpolator | Phases 1 and 2 approved (independent of Phase 3) | Q1 (EEPROM part), Q43; Table 4.2 re-read | `fpga/rtl/perir_usb_ft245.v`, `perir_usb_parser.v`, `perir_usb_framer.v`, `perir_usb_decim.v`, `perir_usb_interp.v`, `fpga/constraints/perir_usb.xdc`, EEPROM settings note for `docs/guides/` |
| 5 | Host software | `libperir` (C ABI, C++17), RF layer + ADI driver shim, transports `pcie_linux`, `usb_ftdi/linux`, `usb_ftdi/windows`, Python binding, generator C/Python outputs | Phases 3 **and** 4 approved | Q40, Q41, Q14, H1-H5; no-OS fetched at branch `2023_R2` (2026-11-08); `libftdi1-dev` for the Linux USB backend; `mingw-w64` to cross-compile the Windows D2XX backend on Ubuntu (owner 2026-11-08; Designed-for until it runs on Windows) | `host/library/include/perir.h`, `host/library/src/*`, `host/library/rf/*` (shim + ported ADI code under `third_party/adi-no-os/`), `host/transport/pcie_linux/*`, `host/transport/usb_ftdi/{linux,windows}/*`, `python/perir/*`, `pyproject.toml` |
| 6 | SoapyPeriR, apps, UI | Soapy module, GNU Radio/Soapy examples, handheld UI and DSP | Phase 5 approved | Q11, Q12; fetch `soapy`, `sdr-apps`, `freesrp` groups (sparse where large) | `soapy/SoapyPeriR/*` (including the PeriR SoapySDR settings), `examples/*`, `software/{core,dsp,ui}/*` (handheld UI on the CM4), `perir` command-line tool; no separate PC control GUI (`architecture.md` section 9) |
| 7 | Integration + docs | reconcile top level and interfaces, run all available builds, README and guides | Phase 6 approved | all tools installed (Q34) | `README.md`, `docs/guides/*`, final report |

Notes on the plan:
1. **Register source moved earlier.** The single machine-readable register definition and `scripts/gen_registers.py` start in Phase 2 (Verilog header and `register_map.md`), so the first RTL does not hand-copy register constants; Phase 3 adds the C uapi output and Phase 5 the Python output (spec Section 24 "one source").
2. **No host access before Phase 3/4.** Phase 2 produces RTL and constraints that can only be build-checked (Vivado elaboration/synthesis, `verilator --lint-only`); nothing can talk to the registers until the XDMA or USB bridge exists. This is expected, not a gap.
3. **Phases 3 and 4** may run in parallel on separate branches; they share no files because Phase 2 leaves stub ports and separate XDC files (workbook gap, section E).

## E. Alignment with `PeriR_Phases_1-7_updated.xlsx` and the spec

The workbook's reference cells are read-only by its own legend; corrections live here and in its "My notes" column. `PeriR_Claude_Master_Prompt.md` is not edited.

| Gap | Resolution |
|---|---|
| Workbook Phase 1 lists PCIe options as "AMD hard block + own DMA, or LitePCIe" | four options were compared; XDMA chosen (D1) |
| Workbook/spec start Phase 5 after Phase 4 only | Phase 5 also needs Phase 3 (uapi) |
| Spec Phase 5 says "Implement the Linux PCIe driver"; workbook puts the kernel module in Phase 3 | kernel module + uapi in Phase 3; Phase 5 is user space |
| Phase 3 build host | Vivado on Ubuntu 22.04 plus CM4 kernel headers (cross or native) |
| Phases 3 and 4 both touch the Phase 2 top level | stub ports and separate XDC files; Phase 7 reconciles |
| Build hosts per phase | Ubuntu 22.04: phases 2, 3, 4, 7, kernel module, Linux Soapy, Python, and the Windows D2XX backend cross-compiled with mingw-w64 (owner 2026-11-08); a Windows 11 PC only to run it and for the Windows Soapy module (Phase 6); CM4: optional native builds |
| Register generator listed only in Phase 5 | moved to Phase 2 (section D note 1) |
| USB role | PC-only, low rate allowed, control/test first, streaming supported |

## F. Do-not-start-until list

| Before | Needs |
|---|---|
| Phase 2 RF RTL | Phase 1 approved by the owner (done 2026-11-07); rev B pinout assumed (Q18 resolved by the board, Q50). Vivado 2023.2 is installed (2026-11-07) |
| Phase 2 XDC | balls from `interface_map.md` only (all 324 symbol pins match AMD's package file); LVDS level margin decision (Q31) |
| Phase 3 | Q39 remaining items (exact device/subsystem IDs, MSI-X on the CM4) and a check of the decided BAR/credit-mode/ring settings in the Vivado XDMA GUI; CM4 kernel headers |
| Phase 4 | EEPROM part (Q1); FT2232H Table 4.2 min/max re-read |
| Phase 5 | current ADI no-OS fetched at the `2023_R2`-matching release and ported untrimmed with `AD9364_DEVICE` (Q40); minimum base rate confirmed (Q41) |
| anything labelled Built | the command actually ran (Q34) |

Missing documents (Q33): the ECS TCXO and Epson oscillator datasheets (Q29, Q7), and the part data sheets behind the VERIFY items of `docs/board_revision_review.md` (PGA-102+, TPS62130A, MT25QU128, TCM1-63AX+).

## G. SDR integration notes carried forward (Phase 6)

- **SoapySDR 0.8** (pinned 2026-11-07, Q11): build against 0.8.1, ABI "0.8", module dir `modules0.8` (installed headers `/usr/include/SoapySDR`, `Version.h:30,39`). No pure virtuals; `readStream` must honour `timeoutUs` and `writeStream` must block until space is available (`Device.hpp:349-385` of 0.8.1). The 0.9.0 reference checkout's line numbers (`Device.hpp:338-342, 365-369`, `Formats.h:16-73`) are background only.
- SoapyPlutoSDR is a behaviour precedent for AD936x but ignores `timeoutUs`, batches `writeStream` and logs instead of throwing on unsupported rates (`PlutoSDR_Streaming.cpp:383-403, 830-840`; `PlutoSDR_Settings.cpp:548-611`): do not copy those patterns.
- SoapyPeriR derives rate ranges, formats, MTU, duplex and direct-buffer availability per transport from `libperir` (`host-api.md` section 9). Phase 6 inspected the app sources (Q12, `host-api.md` 9.1); labels stay Designed-for because nothing ran with hardware.

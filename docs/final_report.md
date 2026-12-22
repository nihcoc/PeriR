# PeriR final report (Phase 7, 2026-11-08)

What exists, what was built, and what is still open. Labels as everywhere: **Built** (the command
succeeded on the build host, quoted below), **Designed-for** (never run), **UNCONFIRMED**.
**Nothing has been run on hardware or inside an SDR application**, and the design targets the
rev B board, which is laid out but not made yet (Q50).

## 1. Source tree

| Area | Files | Content |
|---|---|---|
| `config/`, `scripts/` | `perir_registers.yaml`, `gen_registers.py`, `fetch_references.py` | single register/protocol/format source generating Verilog, C, Python, Tcl and the register-map table; reference fetcher |
| `fpga/rtl/` | 29 Verilog-2001 modules | clocks/resets, ADI `axi_ad9361` wrapper (1R1T LVDS), RX/TX paths, CDC FIFOs and snapshots, SPI bridge, register blocks and crossbar, XDMA wrapper with block builder/parser and AXI-Lite CDC, FT245 bridge with USB protocol, CIC decimator/interpolator, CS8 |
| `fpga/constraints/`, `fpga/ip/`, `fpga/tcl/` | 5 XDC, `xdma_0.tcl`, 5 Tcl scripts | rev B pins, timing/CDC, PCIe and USB constraints; XDMA configuration; headless Vivado flow |
| `host/driver/` | `perir_pcie.c`, `Makefile`, `Kbuild`, `include/` | CM4 PCIe kernel module and uapi |
| `host/library/` | `include/perir.h`, `src/`, `rf/`, `cmake/` | `libperir`: device, ownership, RF (ADI no-OS platform layer, AD9364 parameters), streams, conversion; toolchain files for MinGW-w64 and aarch64 |
| `host/transport/` | `usb_ftdi/`, `pcie_linux/` | USB protocol and FTDI I/O (libftdi1, D2XX at run time), PCIe backend |
| `host/tools/`, `host/udev/` | `perir_cli.cpp`, two rules | `perir` command-line tool; udev rules for USB and `/dev/perirN` |
| `python/` | `perir/`, `pyproject.toml` | ctypes binding, generated constants |
| `soapy/SoapyPeriR/` | `SoapyPeriR.cpp` | SoapySDR 0.8 module, driver `perir` |
| `software/` | `dsp/`, `core/`, `ui/` | handheld UI (Qt 5 Widgets, 720x1280 portrait) |
| `examples/` | GRC + Python, SoapySDR scripts, C++ client | application examples |
| `third_party/adi-no-os/` | 26 files | unmodified ADI no-OS `2023_R2` AD9361 driver subset |
| `docs/` | 14 documents + `guides/` | contracts, as-built notes, open questions, user guides |

About 17,600 lines of PeriR-authored source (RTL, constraints, Tcl, C/C++, Python, build files),
without `third_party/`.

## 2. Changes by phase (git history, local `main`, nothing pushed)

| Phase | Commits | What was added |
|---|---|---|
| 0-1 | `f744698`..`fdbdc79` | discovery, hardware facts, interface map, rev A review, the five contracts (architecture, FPGA design, register map, data formats, host API), decisions D1-D9 |
| 2 | `acbae3e`..`e80a561` | register generator; CDC, FIFOs, SPI bridge, registers, crossbar; RX/TX paths, ADI wrapper, clocks; XDC and Tcl flow; self-review fixes |
| 3 | `715ab4a`..`b35e6fc` | XDMA endpoint, block builder/parser, AXI-Lite CDC; kernel module and uapi; review fixes |
| 4 | `ebbea3a`..`da95b54` | FT2232HL Async 245 bridge, USB protocol, CIC and CS8; review fixes |
| 5 | `8b1d69b`..`0ab7c3f` | doc refresh; `libperir`, RF layer, USB and PCIe transports; Python binding; review fixes |
| 6 | `2170dea`..`66c1674` | SoapyPeriR, `perir` tool, handheld UI, examples; review fixes |
| 7 | `c855f2c`, `2e957e1` and the final commit | reconciliation, CM4 build option and toolchain, kernel-tree pin, module Makefile for spaces in paths, README and guides, this report |

Every phase was self-reviewed for run-time bugs and approved by the owner before the next began; Phase 7 was approved on 2026-11-08, which completes the staged plan.

## 3. Build results (Phase 7, fresh directories under `build/phase7/`, Ubuntu 22.04.5)

| Build | Command | Result |
|---|---|---|
| Register sources | `python3 scripts/gen_registers.py --check` | up to date |
| Bitstream | `cd build/phase7 && PERIR_BUILD=$PWD vivado -mode batch -nojournal -source ../../fpga/tcl/build.tcl -tclargs -stage bit` | exit 0; 0 critical warnings; WNS +0.182 ns, WHS +0.036 ns; bus skew met (3.97-4.28 ns margin); `report_cdc` critical items only the 2 inside the AMD XDMA IP, 8 FT_D CDC-1 waived; 20,957 LUTs, 26,850 FFs, 68.5 of 75 BRAM tiles, 22 DSPs |
| Flash image | `vivado -mode batch -nojournal -source ../../fpga/tcl/write_cfgmem.tcl` | exit 0; `perir.bin` (mt25qu128, SPIx4) |
| Kernel module x86_64 | `make -C host/driver` (Ubuntu 6.8.0-138 headers) | exit 0 (Kbuild notes that GCC differs from the one that built the Ubuntu kernel) |
| Kernel module arm64 | `make -C host/driver KDIR=<rpi-6.18.y tree> ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-` (Raspberry Pi kernel 6.18.60, `bcm2711_defconfig`, commit `31a348853`) | exit 0, no warnings, after a full `Image modules` build of that tree (needed for `Module.symvers`); `perir_pcie.ko` ELF aarch64, vermagic `6.18.60-v8 SMP preempt mod_unload modversions aarch64`, alias `pci:v000010EEd00007A11sv000010EEsd00005052` |
| `libperir` + `perir` tool, Linux | `cmake -S host/tools -B build/phase7/tools && cmake --build ...` | exit 0, `-Werror`; `perir list` prints "no PeriR devices found" |
| `libperir` + `perir` tool, Windows | same with `host/library/cmake/mingw-w64-x86_64.cmake` | exit 0; `perir.exe`, `perir.dll` (imports `KERNEL32.dll`, `msvcrt.dll`) |
| `libperir` + `perir` tool, CM4 arm64 | same with `-DPERIR_WITH_USB=OFF` and `host/library/cmake/aarch64-linux-gnu.cmake` (GCC 11.4) | exit 0, 0 warnings; ELF aarch64, needs only libc/libstdc++/libm/libgcc_s |
| SoapyPeriR | `cmake -S soapy/SoapyPeriR -B build/phase7/soapy && cmake --build ...` | exit 0; `SoapySDRUtil --info` lists `perir` among the factories |
| Handheld UI | `cmake -S software -B build/phase7/software && cmake --build ...` | exit 0, `-Werror` |
| Examples | `grcc examples/gnuradio/perir_rx_fft.grc`; C++ example CMake; `python3 -m compileall python/perir examples` | all exit 0; `grcc` reproduces the committed `.py` |
| Python binding | `PERIR_LIBRARY=.../libperir.so python3 -c "import perir; ..."` | imports; `enumerate()` returns `[]`, API 0x00010000 |

Not built here: SoapyPeriR and the UI for arm64 (native CM4 commands in `docs/guides/`), SoapyPeriR
for Windows, MSVC builds (not supported: GCC built-ins).

### Phase 7 review fixes (2026-11-08)
- **Python install step.** Ubuntu 22.04's setuptools 59 ignores the `[project]` table of
  `python/pyproject.toml`: `pip install -e python/` failed and a plain install produced an empty
  "UNKNOWN" package. The install guide now upgrades pip and setuptools inside the virtual
  environment first (checked: the editable install then imports `perir`); `.gitignore` covers the
  packaging leftovers.
- **Paths with spaces in guide commands.** Three commands used an unquoted `$PWD` (toolchain files,
  `SOAPY_SDR_PLUGIN_PATH`), which breaks in a checkout path with spaces; they are quoted now.
- **CM4 kernel headers.** The guide named the older `raspberrypi-kernel-headers` package; it now
  names `linux-headers-rpi-v8` (current 64-bit Raspberry Pi OS, UNCONFIRMED here) with the old name
  as an alternative.
- **Small gaps.** The Python section now builds `libperir` before pointing `PERIR_LIBRARY` at it,
  and the README's SoapyPeriR install runs `ldconfig`.

### Whole-project audit fixes (2026-11-10)
- **LVDS data inversion.** Phase 5 set the AD9364 LVDS invert registers 0x03D/0x03E to 0x00, reading
  ADI's 0xFF/0x0F as an FMCOMMS board correction. UG-672 Table 24 says the chip inverts its data
  lines by default and 0xFF/0x0F is the recommended setting that turns this off; with 0x00 every RX
  and TX data lane would have been inverted. Restored to 0xFF/0x0F (`host/library/rf/perir_ad9364_init.c`).
- **TX data source.** The `axi_ad9361` TX channels power up with the DDS selected (data select 0),
  and ADI's driver does not change it, so after `perir_rf_init` the AD9364 (in FDD) would have sent
  the DDS output, never the host's samples. `perir_rf_open` now runs `axi_dac_init` and selects data
  source 2 (the PeriR TX stream, zeros when idle), as ADI's example program does.
- **TX amplifier enable.** No host code set `AD_CTRL.TX_PA_EN` (rev B), so the TX amplifier would
  never have been powered. The stream layer now sets it when a TX stream starts and clears it when
  the stream stops; the FPGA still forces it off when it forces the streams off.
- **USB rate figures** in `architecture.md`, `data_formats.md` and `host-api.md` updated to the
  as-built 1.91 MS/s CS16 / 3.8 MS/s CS8 and the 2.083 MS/s PCIe minimum.

### Second audit fixes (December 2026)
Behaviour was reproduced in simulation or on stand-in devices, before and after each fix, unless
the line says otherwise. Nothing ran on hardware.

- **Old samples after a forced stop.** When the owner was lost (USB lease, PCIe link) or
  `STREAM_RESET` was used, queued TX samples stayed in the FIFO and went out, amplifier on, when the
  next TX stream started. Every forced stop now empties the FIFOs; `STREAM_RESET` also clears
  `TX_PA_EN`; `perir_stream_start` flushes TX before it queues anything.
- **USB read timeout on Linux.** libftdi reports an ended timeout as an error and drops what had
  arrived, so libperir gave up on a healthy device. It now does its own bulk read through libusb.
- **USB heartbeat.** At low TX rates the TX thread kept the wire and the heartbeat waited longer than
  the 2 s lease. A waiting command now goes before the next TX frame.
- **FIFO flush with a slow sample clock.** `perir_afifo` could hand out words from before a flush. The
  reader now waits until the write side has confirmed the reset.
- **PCIe block builder and parser.** A flush no longer breaks off an RX packet on the AXI stream, and a
  flush inside a TX packet no longer makes the rest of it look like a bad block.
- **Kernel module lock order.** `ioctl` copied user memory under the lock that `mmap` takes inside
  `mmap_lock`: a possible deadlock between two threads. Found and fixed by reading, never triggered.
  DMA errors are now kept per direction.
- **Library.** `perir_acquire` stops and flushes left-over streams; a failed `perir_stream_start` is
  undone; a block left over from the previous PCIe stream is skipped.
- **Counters.** `COUNTER_CLEAR` reaches the PCIe block counters; an RX flush keeps the USB drop count.
- **UI and tool.** The UI no longer freezes while TX stops and says "ready" only when the settings
  were applied. `perir` rejects malformed numbers, opens the capture file last and reports write errors.
- **GNU Radio example.** It asked for automatic DC removal, which SoapyPeriR does not have, so it
  stopped with an error on both transports.

- **Reset fanout.** `sys_rst` drove about 4000 loads from one flop and could set the worst path of a
  build (WNS +0.085 ns in one). The ADI core, the USB logic and the rest now have a registered copy
  each; they assert and release together, one cycle later than before. In three builds the copies have
  at least 1.49 ns of slack. The worst path is now on the 125 MHz PCIe clock (inside the XDMA core, or
  from the RX FIFO into `perir_rx_block`), so the total margin still moves with placement.

### Changes for the rev B PCB (22 December 2026)

Compared with board repository commits `83e02f0`, `87d8639`, `be961cb` and `11681ca`; details in `docs/interface_map.md` section 8.

- **Three LVDS pairs moved at the FPGA** (PCB step 26, `be961cb`): `DATA_CLK` to R2/R1, `RX_D0` to P4/P3,
  `TX_D5` to N1/P1. Images built before this change do not fit that board, and new images do not fit
  earlier boards: a wrong image makes the FPGA and the AD9364 drive the same pair
  (`docs/interface_map.md` section 8).
- **AD9364 `CTRL_IN2` is on FPGA pin J6** (board commit `87d8639`); `CTRL_IN0`, `1` and `3` are grounded
  on the PCB. The FPGA makes one 4 us pulse per `AD_CTRL.GAIN_UPDATE` write.
- **Hybrid AGC is available through `perir_gain_update`** (API 1.2): one call allows one gain change, and
  without calls the gain does not move. Images from `b03acd2` and `79ac72c` do not have the output, and
  libperir refuses the mode with them. Never run on hardware.
- **FT2232H EEPROM guide**: self powered and suspend on DBUS7 low, as the VBUS sense circuit needs.
- **PCB steps 28-34 (`11681ca`) need no firmware or software change:** no pin moved, and nothing in the
  code depends on the RF part values that changed. The image stays `build/delay-matched-pins/`. The
  guides now cover the CM4 Lite (microSD card, no eMMC) and warn that JTAG is 1.8 V only
  (`docs/board_revision_review.md` section 8).
- The other board changes need nothing in the firmware.

Builds with these fixes (fresh directories, same commands as above):

| Build | Result |
|---|---|
| Bitstream and flash image | exit 0; 0 critical warnings; timing met in two builds of the same RTL that differ only in the build ID: WNS +0.563 and +0.085 ns, WHS +0.033 and +0.022 ns (placement changes with every build, so the margin is small); bus skew met (3.76-4.34 ns margin); `report_cdc` critical items only the 2 inside the AMD XDMA IP, 8 FT_D CDC-1 waived; 21,015 LUTs, 26,888 FFs, 68.5 of 75 BRAM tiles |
| Bitstream after the reset change above (`f1688a8`), three builds with different placement (default, `ExtraNetDelay_high`, `Explore`) | exit 0; 0 critical warnings; WNS +0.680, +0.416, +0.580 ns; WHS +0.036, +0.027, +0.036 ns; bus skew met; `report_cdc` critical items only the 2 inside the AMD XDMA IP; 21,001 LUTs, 68.5 of 75 BRAM tiles (default build) |
| Bitstream and flash image for the rev B PCB (`b03acd2`: `CTRL_IN` outputs removed) | exit 0; 0 critical warnings; WNS +0.621 ns, WHS +0.034 ns; bus skew met (3.76-4.25 ns margin); `report_cdc` critical items only the 2 inside the AMD XDMA IP, 8 FT_D CDC-1 waived; 20,985 LUTs, 26,884 FFs, 68.5 of 75 BRAM tiles; all 70 placed pins match the PCB pads |
| Bitstream and flash image with `CTRL_IN2` on J6 (`2a78941`, `build/ctrl-in2-agc/`), for board `87d8639` only (hybrid AGC) and `83e02f0`, not from PCB step 26 on | exit 0; 0 critical warnings; WNS +0.723 ns (RX FIFO into `perir_rx_block`), WHS +0.006 ns (one path in the ADI register readback; the next is +0.036); bus skew met (3.75-4.34 ns margin); `report_cdc` critical items only the 2 inside the AMD XDMA IP, 8 FT_D CDC-1 waived; 20,967 LUTs, 26,896 FFs, 68.5 of 75 BRAM tiles; all 71 placed pins match the PCB pads. Trial runs from the same synthesis: route `Explore` +0.723/+0.006, place and route `Explore` +0.476/+0.006, place `ExtraNetDelay_high` +0.397/+0.028 ns; the default run was kept |
| Bitstream and flash image with the PCB step 26 pins (`118c9a4`, `build/delay-matched-pins/`), only for boards from `be961cb` on | exit 0; 0 critical warnings; WNS +0.401 ns (`perir_rx_block` into the XDMA core), WHS +0.025 ns (inside the XDMA core); `rf_clk` WNS +1.159 ns; `DATA_CLK` from R2/R1 (IOB_X1Y24) to BUFGCTRL_X0Y1 on the dedicated clock route, no `CLOCK_DEDICATED_ROUTE`, no clock placement DRC; bus skew met (3.84-4.24 ns margin); `report_cdc` critical items only the 2 inside the AMD XDMA IP, 8 FT_D CDC-1 waived; 21,056 LUTs, 26,895 FFs, 68.5 of 75 BRAM tiles; all 71 placed pins match the PCB pads |
| `verilator --lint-only -Wall` of `perir_top` with everything below it (stubs for the AMD and ADI IP) | no errors; warnings only for unused ADI outputs, unconnected MMCM pins and the FIFO reset register that is used both ways on purpose |
| `libperir` + `perir` tool for Linux, Windows and CM4 arm64; SoapyPeriR; UI; C++ example | exit 0, 0 warnings |
| Kernel module x86_64 (6.8.0-138) and arm64 (Raspberry Pi 6.18.60, `31a348853`, full `Image modules` build) | exit 0 with `-Werror` |

RX gain: `perir_get_gain_range` (API 1.1) reports the maximum the ADI driver accepts at the tuned
frequency, 73 dB up to 1300 MHz, 71 dB up to 4000 MHz and 62 dB above. SoapyPeriR, the UI, the
`perir` tool and the Python binding use it; before, SoapyPeriR reported 74.5 dB everywhere, which the
driver refuses at every frequency.

## 4. Versions

Vivado 2023.2 (part `xc7a50tcsg325-2`); ADI HDL `2023_R2_p1` (`d146370c10fd`); ADI no-OS `2023_R2`
(`b2bf5aed6930`); XDMA 4.1; GCC 11.4.0; MinGW-w64 GCC 10.3 (posix); aarch64 GCC 11.4.0; CMake
3.22.1; libftdi1 1.5; SoapySDR 0.8.1; GNU Radio 3.10.1.1; gr-osmosdr 0.2.3; Qt 5.15.3; Python
3.10.12; Verilator 4.038; kernel headers 6.8.0-138 (x86_64), Raspberry Pi kernel 6.18.60 (arm64).
All references are pinned in `references/manifest.lock.json` and listed in `docs/reference_inventory.md`.

## 5. Unresolved items

| Item | Where | Needed from |
|---|---|---|
| Rev B is laid out and its pads match the constraints, but no board has been made | Q50, `docs/interface_map.md` 8 | owner (board) |
| FT2232H EEPROM programming (245 FIFO, D2XX, self powered, suspend on DBUS7 low); VID:PID | Q54 | owner (programming) |
| Overall PeriR licence; ADI HDL branch (GPL-2.0 or ADIBSD); the dual licence on host files | Q16 | owner |
| LVDS_25 level margin | Q31 | owner |
| C2H engine restart after a stop with a fetched descriptor | Q53 | hardware |
| PCIe sample rates below 2.083 MS/s need a fixed AD9364 x4 FIR | `docs/host-api.md` H1 | owner choice |
| DDS could be dropped from the ADI core (not needed by the interface tune) | Q45 | optional |
| CM4 boot/PERST timing; MSI-X grant on the CM4 kernel | Q22, Q39, Q46 | hardware |
| Which SDR-application binaries ship Soapy support | Q12 | per application |
| `PeriR_Phases_1-7_updated.xlsx` not updated (no spreadsheet library on the build host) | - | optional |

Everything else in `docs/known_open_questions.md` is closed or informational.

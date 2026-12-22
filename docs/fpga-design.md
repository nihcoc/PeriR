# FPGA design contract (Phase 1)

Status: Phase 1 design contract, **implemented and Built** with Vivado 2023.2: AD9364 side in Phase 2 (section 9), PCIe/XDMA in Phase 3 (section 10), FT2232HL Async 245 bridge in Phase 4 (section 11); all three phases are owner-approved. Nothing has run on hardware, and the target is the rev B board (laid out, not made yet, Q50). Sections 2-8 are the Phase 1 plan; where the as-built design differs, sections 9-11 are authoritative. Labels: **FACT** (cited from a source file or document), **DESIGN** (PeriR decision), **OPEN**. The architecture rationale is in `docs/architecture.md`; registers in `docs/register_map.md`; formats in `docs/data_formats.md`; pins in `docs/interface_map.md`. Pin names and balls below are repeated from `interface_map.md` and are the only allowed source for `fpga/constraints/*.xdc` (no ball from any other board).

## 1. Language, tools, third-party content

| Item | Rule |
|---|---|
| PeriR RTL | Verilog-2001 `.v`, no SystemVerilog, no VHDL (AGENTS.md; spec Section 15) |
| Tools | Vivado 2023.2 on Ubuntu 22.04 (owner), Tcl batch flow + XDC (Phase 2) |
| ADI | `axi_ad9361` and its dependencies from `adi-hdl` tag `2023_R2_p1` (commit `d146370c10fd`); imported source kept identifiable with licence headers; dependency list in `docs/implementation_plan.md` section B.1 |
| AMD | XDMA (PG195) generated IP with PCIE_2_1 + GTP; `MMCME2_BASE`, `BUFG`, `IBUFDS_GTE2`, `IBUFDS`/`IBUFGDS`, `IOBUF`, `IDELAYCTRL` instantiated as library primitives (UG953, present in `references/docs/`) |
| Generated files | Vivado IP outputs are produced by the Tcl flow from stored IP configuration, never hand-edited; the stored configuration lives under `fpga/ip/` |

## 2. Top-level ports (DESIGN, names from `docs/interface_map.md`)

| Group | Ports | Direction (FPGA) | Standard / bank |
|---|---|---|---|
| Clock | `FPGA_CLK` (P14) | in | LVCMOS18, bank 14 (single-ended oscillator output, MRCC pin) |
| AD9364 LVDS RX | `AD_DATA_CLK_P/N` (N1/P1), `AD_RX_FRA_P/N` (K2/K1), `AD_RX_D0..5_P/N` | in | `LVDS_25`, `DIFF_TERM TRUE`, bank 34 (+2V5) |
| AD9364 LVDS TX | `AD_FB_CLK_P/N` (V8/V7), `AD_TX_FRA_P/N` (R7/T7), `AD_TX_D0..5_P/N` | out | `LVDS_25`, bank 34 |
| AD9364 SPI/control | `AD_SPI_SCLK` (P6), `AD_SPI_MOSI` (K3), `AD_SPI_MISO` (V6, in), `AD_SPI_EN` (U7), `AD_RESET` (M5), `AD_ENABLE` (N3), `AD_TXNRX` (L5), `AD_EN_AGC` (M4), `AD_SYNC_IN` (T5) out, `AD_CLK_OUT` (R5, in) | as noted | `LVCMOS25`, bank 34 |
| PCIe | `PCIE_CLK_P/N` (D6/D5), `PCIE_TX_CM4_P/N` = FPGA RX (E4/E3), FPGA TX pair (H2/H1, AC-coupled on board), `PCIE_nRST` (C17, in), `PCIE_nREQ` (C16, out) | | GTP Quad 216 lane 0; the two sideband pins are `LVCMOS33`, bank 15 |
| FT245 | `ADBUS[7:0]` (G15, F15, G14, F14, H17, H18, F17, E18) bidirectional; `RXF` (A12), `TXF` (A13) in; `RD` (A14), `WR` (C14), `SIWU` (B15) out; `CLK` (C13) and `OE` (B17) **inputs only, unused** | | `LVCMOS33`, bank 15 |
| Status | `STAT_LED1..4` (B9, B10, A9, A10) | out | `LVCMOS33`; rev B: active high (LEDs turned round, B3). On rev A they are wired anode-to-GND and cannot light (Q19) |
| TX amplifier enable (rev B) | `TX_PA_EN` (D9) | out | `LVCMOS33`, bank 15; from `AD_CTRL.TX_PA_EN`, external pull-down keeps it off before configuration |
| AD9364 gain update (rev B) | `AD_CI2` (J6) = `CTRL_IN2` | out | `LVCMOS25`, bank 34; 4 us pulse per `AD_CTRL.GAIN_UPDATE` write, low otherwise (`perir_regs.v`) |

Pins above are rev A. Rev B (`docs/board_revision_review.md` B1, Q18) moves `DATA_CLK` to a clock-capable pair. Since PCB step 26 (`be961cb`): `DATA_CLK` on R2/R1 (`IO_L13P/N_T2_MRCC_34`), `RX_D0` on P4/P3, `TX_D5` on N1/P1; the XDC follows that board (`docs/interface_map.md` section 8). All AD9364 signals stay in bank 34 (one clock region), so the receive data and its clock remain together.

I/O standards are DESIGN inferred from bank voltages (UG471: `LVDS_25` requires an HR bank at 2.5 V, `DIFF_TERM` for inputs; `docs/hardware_facts.md`); the XDC is written in Phase 2.

## 3. Module inventory (DESIGN)

Each PeriR module is a single Verilog-2001 file `fpga/rtl/<name>.v`. "Clock" gives the domain of the module's ports.

| Module | Clock(s) | Function | Key interfaces |
|---|---|---|---|
| `perir_top` | all | I/O buffers, clocking, instances, no logic of its own | Section 2 ports |
| `perir_clk_rst` | `FPGA_CLK` in | MMCM -> `sys_clk` 100 MHz, `dly_clk` 200 MHz; `IDELAYCTRL`; reset sequencing; `sys_rst` has one registered copy each for the USB logic (`usb_rst`) and the ADI core (`ad_rst`), which assert and release together with it | `sys_clk`, `sys_rst_n`, `dly_clk`, `dly_rdy`, `mmcm_locked` |
| `perir_ad9364_if` | `rf_clk` (out), `sys_clk` (AXI-Lite) | instance of ADI `axi_ad9361` (section 4), CMOS ports tied off | AXI-Lite slave; `rf_clk`, `rf_rst`; per-sample `adc_*`/`dac_*` channel 0 ports |
| `perir_rx_path` | `rf_clk` | left-shift by 4, pack `{Q,I}`, route to the selected branch; at each branch FIFO write port: drop counting and gap-marker insertion (`docs/architecture.md` section 3.1) | out: 32-bit sample + valid to the two branches; control from `STRM` |
| `perir_cic_dec` (planned as `perir_usb_decim`) | `rf_clk` | 4-stage CIC decimator by `R` (1-256) with gain normalisation (`perir_cic_scale`, constants from `perir_cic_gain`); CS8 conversion is done later in `perir_usb_rx_block` (sys_clk) | 32-bit sample/valid in and out, end marker |
| `perir_tx_path` | `rf_clk` | answer `dac_valid_i0`, supply FIFO samples or zeros, underrun counting | `dac_data_i0/q0` out of this module's data path |
| `perir_cic_int` (planned as `perir_usb_interp`) | `rf_clk` | 4-stage CIC interpolator by `R` for USB TX, after the TX USB FIFO; burst tail and tag | FWFT in and out |
| `perir_afifo` | two clocks | asynchronous FIFO, 33 bits wide for sample paths (bit 32 = tag: gap marker on RX, end-of-burst on TX), parameterised depth (`docs/architecture.md` section 4.1), flags in both domains. PeriR Gray-pointer FIFO (F3 decided in Phase 2) | write/read ports, `full`/`empty`, level |
| `perir_rx_block` | `pcie_clk` | build 4096-byte blocks (32-byte header + 1016 samples) for XDMA C2H; owns `SEQ` and `SAMPLE_IDX` (advanced by samples and by gap-marker counts); sets `FIRST/LAST/DISCONT/PARTIAL` | AXI4-Stream master 64 bit |
| `perir_tx_block` | `pcie_clk` | validate H2C blocks, strip header, forward samples with the end-of-burst tag on the last sample of a `LAST` block, count `TX_BAD_BLOCK`/`TX_SEQ_GAPS` | AXI4-Stream slave 64 bit |
| `perir_axil_cdc` | `pcie_clk` / `sys_clk` | single-outstanding AXI4-Lite clock-crossing bridge (toggle handshake) | AXI4-Lite slave (pcie_clk) to master (sys_clk) |
| `perir_ctl_xbar` | `sys_clk` | two-master serialiser with transport tag, owner/lease logic, address decode to `perir_regs`, `perir_spi_bridge` and the ADI slave, per-transport `LO`/`HI` counter latches, `SLVERR` for non-owner writes and unmapped addresses | AXI4-Lite x2 in, targets out |
| `perir_regs` | `sys_clk` | `SYS`, `STRM`, `USBB`, `ADCTL` register blocks (section 5 of `register_map.md` for `SPI`) | per `docs/register_map.md` |
| `perir_spi_bridge` | `sys_clk` | command FIFO + engine + response FIFO for the AD9364 SPI; DELAY op timer; SPI mode CPOL=0/CPHA=1, MSB first (as ADI no-OS configures it; `docs/architecture.md` section 7) | `SPI_*` registers; pins `AD_SPI_*` |
| `perir_ft245` (planned as `perir_usb_ft245`) | `sys_clk` | Async 245 master: handshake synchronisers, read/write cycles per FT2232H Table 3.7 / 4.2, bus turnaround, `SIWU` | byte stream in/out (FIFO-style valid/ready) |
| `perir_usb_rx_frame`, `perir_usb_cmd`, `perir_usb_tx_block` (planned as `perir_usb_parser`) | `sys_clk` | frame parser (sync scan, CRC-16, resync, timeout); command execution on `perir_ctl_xbar` port 2; `TX_DATA` unpacking into the TX USB FIFO | AXI4-Lite master, FIFO write port |
| `perir_usb_tx_frame`, `perir_usb_rx_block` (planned as `perir_usb_framer`) | `sys_clk` | build `RSP`/`EVT`/`RX_DATA` frames with CRC-16, priority of responses over data, `SIWU` request; RX block building with CS8 | byte stream out |
| `perir_usb_wrap` | `sys_clk`, `rf_clk` | USB transport top: the blocks above, both USB FIFOs, CIC configuration crossing | `perir_core` USB ports, FT245 pins |
| `perir_pcie_wrap` | `pcie_clk` | instance of the XDMA IP, `IBUFDS_GTE2`, `PCIE_nREQ` drive, `PCIE_nRST` input, user-interrupt wiring | AXI-ST x2, AXI4-Lite master, interrupt inputs |

Not created: any soft CPU, any module that interprets AD9364 register meaning, any TLP-level logic (XDMA owns TLPs, BARs, DMA descriptors and interrupts: one core, AGENTS.md rule 6/spec Section 4A).

## 4. ADI `axi_ad9361` instance (parameters and ports, FACT from the 2023_R2_p1 source)

Parameters (`library/axi_ad9361/axi_ad9361.v:42-73`) and the values PeriR intends. All values marked DESIGN must be re-checked against the source in Phase 2 before use.

| Parameter | Default in source | PeriR value | Basis |
|---|---|---|---|
| `ID` | 0 | 0 | single device |
| `MODE_1R1T` | 0 | **1** | AD9364 is 1R1T; the docs describe it as "2RX2TX (0) / 1RX1TX (1)" (`docs/library/axi_ad9361/index.rst:224-225`); sets CONFIG bit 16 and disables channels 2/3 (`axi_ad9361_rx.v:136,268,305`, `axi_ad9361_tx.v:133,299,335`) |
| `CMOS_OR_LVDS_N` | 0 | **0** (LVDS) | schematic `LVDS_25` interface |
| `FPGA_TECHNOLOGY` | 0 | **1** (7series) | ADI encoding `adi_xilinx_device_info_enc.tcl:30-35` |
| `FPGA_FAMILY` | 0 | **1** (artix) | same file, lines 37-45 |
| `SPEED_GRADE` | 0 | **20** (-2) | same file, lines 47-60 |
| `DEV_PACKAGE` | 0 | **7** (cs) | same file, lines 62-84 (the IP flow derives it from the part name by prefix `cs`) |
| `TDD_DISABLE` | 0 | 1 (TDD control disabled; `up_enable`/`up_txnrx` drive ENABLE/TXNRX) | ADI docs ports table (`up_enable`: "when HDL TDD control is DISABLED") |
| `PPS_RECEIVER_ENABLE` | 0 | 0 | no PPS input wired |
| `ADC_*_DISABLE`, `DAC_*_DISABLE` (including `DAC_DDS_DISABLE`) | 0 | 0 (keep everything) | the ADI driver's LVDS interface tuning uses the core's PN generators/monitors and delay registers (`docs/architecture.md` section 7); whether the DDS can be dropped to save resources is decided in Phase 2/5 after reading the current no-OS tuning code (question 45) |
| `IODELAY_CTRL` | 1 | 1 | instance includes the `IDELAYCTRL`; the data bits use 0 internally (`lvds_if.v:478`) |
| `DELAY_REFCLK_FREQUENCY` | 200 | 200 | `delay_clk` from the 200 MHz MMCM output |
| `USE_SSI_CLK` | 1 | 1 | `l_clk` from the AD9364 receive clock |
| `DAC_IODELAY_ENABLE` | 0 | **0 (must stay 0)** | bank 34 is an HR bank and HR banks have no ODELAYE2 (UG471 "Output Delay Resources (ODELAY) - Not Available in HR Banks"); TX timing is adjusted on the AD9364 side with its TX clock/data delay (UG-672 register 0x007) |
| `MIMO_ENABLE`, `RX_NODPA`, `DAC_*` DDS options | 0/defaults | defaults | unchanged unless Phase 2 needs a change |

Ports used (FACT, `axi_ad9361.v:78-193`): `rx_clk_in_p/n`, `rx_frame_in_p/n`, `rx_data_in_p/n[5:0]`, `tx_clk_out_p/n`, `tx_frame_out_p/n`, `tx_data_out_p/n[5:0]`, `enable`, `txnrx`, `delay_clk`, `l_clk`, `clk` (must be driven by `l_clk`), `rst`, `adc_enable_i0/q0`, `adc_valid_i0/q0`, `adc_data_i0/q0`, `adc_dovf` (input), `adc_r1_mode` (output), `dac_enable_i0/q0`, `dac_valid_i0/q0` (outputs: data request), `dac_data_i0/q0` (inputs), `dac_dunf` (input), `dac_r1_mode` (output), `s_axi_*` (16-bit address, 32-bit data), `up_enable`, `up_txnrx`. Channel-1 ports are left unconnected (outputs) or tied to 0 (inputs); CMOS ports `rx_clk_in`, `rx_frame_in`, `rx_data_in[11:0]` are tied low and `tx_*` CMOS outputs unused; `dac_sync_in`, `tdd_sync`, `gps_pps` tied low. `adc_dovf` is driven with the RX overflow flag and `dac_dunf` with the TX underflow flag so the core's own status registers also record them.

The ADI core has **no SPI** (grep of `library/axi_ad9361` finds none): the external SPI is `perir_spi_bridge`, by design (spec Section 5).

## 5. Clocking and constraints plan (Phase 2 deliverables)

| Constraint | Plan |
|---|---|
| Input clocks | `create_clock` on `FPGA_CLK` (10 ns), AD9364 `DATA_CLK` (period set from the maximum sample rate; 4.069 ns is the data-sheet LVDS limit in 2R2T, 1R1T needs half that rate), PCIe REFCLK 100 MHz (created by the XDMA IP constraints) |
| Generated clocks | MMCM outputs are derived automatically; `rf_clk` from the BUFG |
| Clock groups | `sys_clk`, `rf_clk`, `pcie_clk`, `dly_clk` declared asynchronous to each other; each CDC primitive (`perir_afifo`, handshake bridges, synchronisers) carries documented `ASYNC_REG` and max-delay constraints |
| I/O delay | ADI `axi_ad9361_constr.xdc` and `ad_*` constraint files from the pinned release; the board-specific skew/delay is set in the ADI parameters and IDELAY, not invented. RX: FPGA IDELAYE2 on every data/frame input (all bank-34 pins have one) plus AD9364 register 0x006. TX: no FPGA output delay exists in HR banks, so only AD9364 register 0x007 (`DAC_IODELAY_ENABLE = 0`) |
| LVDS | `IOSTANDARD LVDS_25`, `DIFF_TERM TRUE` on inputs (UG471), balls from `interface_map.md` |
| Config | `CFGBVS GND`, `CONFIG_VOLTAGE 1.8`, `BITSTREAM.CONFIG.SPI_BUSWIDTH 4`, `SPI_FALL_EDGE YES` (flash data captured on the falling CCLK edge; needed at 50 MHz with the +-50 % CCLK tolerance), faster `CONFIG_RATE` (PG054 configuration-time guidance), flash part `MT25QU128` (`docs/hardware_facts.md`); the Vivado configuration-memory name is OPEN (Q6) |
| `DATA_CLK` | rev B puts it on an MRCC pair (R2/R1; P4/P3 before PCB step 26), so the ADI `IBUFGDS` + `BUFG` path needs no special constraint (Q18 resolved by the board, B1). A rev A build would need `CLOCK_DEDICATED_ROUTE FALSE` and corner analysis |

## 6. Block-level behaviour that the RTL must implement

1. **No data loss without a record**: every dropped or zero-filled sample is counted and flagged (RX `DISCONT`, TX underrun); no stale data is repeated.
2. **Stream isolation**: only the stream path selected by `RX_DEST`/`TX_SRC` is clocked; the other branch is held idle and its FIFO flushed.
3. **Reset ownership**: each module has one reset input, synchronous to its own clock; async resets are synchronised in `perir_clk_rst` and in the XDMA reset conversion.
4. **No bus contention on the FT245 data bus**: the bus is driven only in write cycles when `TXE#` is asserted and `RD#` is high; a turnaround cycle separates read and write (FT2232H Table 3.7).
5. **Owner enforcement in hardware**: the register fabric, not software, rejects non-owner writes (`docs/architecture.md` section 5).
5a. **No read waits on a stopped clock**: values from `rf_clk` and `pcie_clk` reach `perir_regs` as free-running snapshots; a read returns the last snapshot at once even when `DATA_CLK` or the PCIe link is absent (`docs/architecture.md` section 4, CDC rules).
6. **Lease**: a free-running millisecond tick in `perir_ctl_xbar` implements the USB lease. The countdown is held at `LEASE_MS` while `perir_spi_bridge` reports work pending (busy, or command FIFO not empty while enabled), so a long SPI batch cannot expire the lease (`docs/architecture.md` section 5).

## 7. Build flow (Phase 2 onwards, DESIGN)

As built (Phase 2-4): a non-project flow, no `create_project.tcl`.
1. `fpga/tcl/env.tcl`: part `xc7a50tcsg325-2` (Vivado has no `-2I` name, Q52), source lists, `ADI_HDL_DIR` default `references/repositories/adi-hdl`, Vivado 2023.2 version check.
2. `fpga/tcl/build.tcl`: register-generator check, XDMA IP generation from `fpga/ip/xdma_0.tcl`, synthesis, implementation, bitstream and reports; `fpga/tcl/write_cfgmem.tcl` writes the flash image.
3. ADI's `make`-based IP packaging is not used: the dependency sources are read directly from the ADI checkout (Q9 decided in Phase 2).
4. Nothing is labelled Built until `build.tcl` actually ran (AGENTS.md rule 13).

## 8. Open items for the FPGA design

| # | Item | Phase |
|---|---|---|
| F1 | `DATA_CLK` clock path: resolved by rev B (B1); the rev B board has it on R2/R1 (MRCC) | done |
| F2 | ADI parameter set: re-verified against `axi_ad9361.v` and `adi_xilinx_device_info_enc.tcl` in Phase 2 (DONE); DDS keep/drop still Q45 | 2 |
| F3 | FIFO implementation: DECIDED in Phase 2, PeriR Gray-pointer FIFO `perir_afifo` (33-bit tagged word, first-word-fall-through, maps to block RAM) | done |
| F8 | Block-RAM budget: 68.5 of 75 tiles after Phase 4 (section 11), 6.5 left; any new FPGA block must shrink a FIFO first (Q44) | open |
| F4 | USB decimator structure, `R_MAX`, compensation: DONE (Q43, section 11) | done |
| F5 | XDMA IP settings, descriptor list type, BAR sizes, IDs: DONE (section 10, Q39) | done |
| F6 | LVDS_25 worst-case level margin (Q31): still open, an electrical decision for the rev B review | board |
| F7 | TCXO coupling at XTALN (Q29): rev B fix B6 | board, not RTL |

## 9. Phase 2 as built (2026-11-07)

### Files
| Path | Content |
|---|---|
| `config/perir_registers.yaml`, `scripts/gen_registers.py` | single register/protocol source; generates `fpga/rtl/perir_regs.vh` and the summary table in `docs/register_map.md` section 11; `--check` is run by the build |
| `fpga/rtl/perir_sync.v` | `perir_sync`, `perir_pulse_sync`, `perir_flush_sync` (pulse with a 4-cycle output, for FIFO flushes), `perir_rst_sync`, `perir_rst_leaf` (registered copy of a reset for one region) |
| `fpga/rtl/perir_snapshot.v`, `perir_afifo.v`, `perir_sfifo.v` | free-running snapshot (Q51), async and sync FIFOs |
| `fpga/rtl/perir_spi_bridge.v`, `perir_regs.v`, `perir_ctl_xbar.v` | SPI bridge, register blocks with owner/lease rules, two-master crossbar |
| `fpga/rtl/perir_rx_path.v` (`perir_gap_writer`, `perir_rx_path`), `perir_tx_path.v` | sample paths |
| `fpga/rtl/perir_ad9364_if.v`, `perir_clk_rst.v`, `perir_core.v`, `perir_top.v` | ADI wrapper, MMCM, core with PCIe/USB attach ports, rev B top |
| `fpga/constraints/perir_pins.xdc`, `perir_timing.xdc` | rev B pins and configuration settings; clocks, groups, bus skew, CDC exceptions |
| `fpga/tcl/env.tcl`, `build.tcl`, `write_cfgmem.tcl`, `program_device.tcl` | headless flow (`build/`, git-ignored) |

### Decisions taken while implementing
- **Part string** `xc7a50tcsg325-2` (Vivado has no `-2I` name, Q52).
- **`rf_clk` constrained at 8.138 ns** (122.88 MHz, the 1R1T maximum); no AD9364 I/O delays, because the interface is tuned at run time as in ADI's designs. The 25 TIMING-18 methodology warnings are exactly the AD9364 LVDS and ENABLE/TXNRX pins for that reason.
- **`STATUS.DLY_RDY`** reports the 200 MHz reference (MMCM locked); the ADI core does not export its IDELAYCTRL `RDY`, which software reads from the ADI delay-control register.
- **SPI `CLK_DIV >= 4`** (SCLK <= 10 MHz), enforced by `perir_regs`: `SPI_DO` passes a two-flop synchroniser (Vivado CDC-1 otherwise), so the pin is sampled about 20 ns before the falling edge; with the FPGA output/input delays, board and the AD9364's 8 ns DO delay (about 20 ns round trip) a 50 ns half period leaves about 10 ns margin. (Corrected from `>= 2` in the Phase 2 self-review.)
- **TX drain only while `TX_EN` is low** (or a flush is active): `perir_tx_path` leaves DISABLED as soon as `TX_EN` is high, so samples the host queues before `TX_EN` reaches `rf_clk` are not discarded. (Phase 2 self-review fix.)
- **`perir_afifo` resets as one unit**: either side's reset is registered, resets its own side and, through a `perir_rst_sync`, the other side (async assert, sync release); pointer synchronisers clear with their side and fetch/push are gated during reset. (Phase 2 self-review fix.) That was not enough when the reset starts on the read side and the write clock is slow: the write pointer is cleared only at the next `wr_clk` edge. Since December 2026 the reader also stays in reset until a toggle has made the round trip through `wr_clk`, so a flush, an `rf_clk` restart or a PCIe link reset never lets it emit words from before the reset.
- **Phase 2 build option `-keep_core`** sets `DONT_TOUCH` on `u_core` because no host master exists yet; Phases 3/4 remove the need for it.
- `sys_clk` and `dly_clk` are timed together (same MMCM); only `rf_clk` is asynchronous to them. Gray pointers have one bus-skew limit (5 ns) per FIFO and direction.
- Paths with spaces: `read_verilog`/`read_xdc` get one-element lists, and `write_cfgmem` runs inside the build directory, so the flow works in `.../Master Prompt/`.
- `perir_python` in `env.tcl` runs the generator with the system Python, because Vivado puts its own Python 3.8 (without PyYAML) first on `PATH`; `PERIR_PYTHON` overrides.

### Build result (Built 2026-11-07, Vivado v2023.2, Ubuntu 22.04.5; rebuilt after the self-review fixes; owner approved Phase 2 on 2026-11-08)
Command: `cd build && vivado -mode batch -nojournal -source ../fpga/tcl/build.tcl -tclargs -stage bit -keep_core`, then `vivado -mode batch -nojournal -source ../fpga/tcl/write_cfgmem.tcl`.

| Check | Result |
|---|---|
| `gen_registers.py --check` | up to date |
| `verilator --lint-only -Wall` (4.038) | clean for every PeriR module without Xilinx primitives, and for `perir_core` with a port-compatible stand-in for the ADI wrapper |
| Synthesis + implementation | no errors, no critical warnings |
| Timing (routed) | WNS +0.328 ns, WHS +0.041 ns, all constraints met |
| Bus skew (4 Gray-pointer constraints) | met, 3.95-4.30 ns margin |
| `report_cdc` | 0 critical; remaining warnings are the Gray pointers and quasi-static controls (constrained as above) and ADI's own handshakes |
| DRC | no errors (RTSTAT-10 "no routable loads" and DSP advisories only) |
| Clock placement (Phase 2 build; the pair is R2/R1 since PCB step 26) | `rf_clk` from `IBUFDS` at P4/P3 through `BUFGCTRL_X0Y0` on the dedicated route, no `CLOCK_DEDICATED_ROUTE` exception |
| Outputs | `build/perir.bit`, `build/perir.bin` (+`.prm`), `build/BUILD_INFO.txt`, `build/reports/` |

Utilisation (of XC7A50T): 5,466 LUTs (16.8 %), 8,576 FFs (13.2 %), 30 block-RAM tiles (40 %), 14 DSPs, 51 I/O. By block: ADI `axi_ad9361` 4,190 LUTs / 6,703 FFs / 14 DSPs / 0 BRAM; RX PCIe FIFO 16 RAMB36 + 1 RAMB18; TX PCIe FIFO 12 RAMB36 + 1 RAMB18; SPI FIFOs 2 RAMB18; crossbar 699 LUTs; register block 80 LUTs / 400 FFs.

Limits of this result: the bitstream has no host path (no PCIe or USB block yet), so it cannot be used on a board; it targets the rev B pinout (Q50); nothing was run on hardware.

## 10. Phase 3 as built (2026-11-08)

### Files
| File | Content |
|---|---|
| `fpga/ip/xdma_0.tcl` | XDMA 4.1 customisation (`docs/architecture.md` 6.1), generated at build time as `perir_xdma`; asserts BAR0 128 KiB, BAR1 64 KiB, MSI-X table BAR1+0x8000, device ID, class code |
| `fpga/tcl/perir_pcie_ids.tcl` | generated PCI identity (from `config/perir_registers.yaml`) |
| `fpga/rtl/perir_pcie_wrap.v` | `IBUFDS_GTE2`, XDMA, user IRQ (request held until `usr_irq_ack` and until the source is cleared), the three blocks below |
| `fpga/rtl/perir_axil_cdc.v` | BAR0 AXI4-Lite master (pcie_clk) -> register fabric port 1 (sys_clk), one transaction at a time, no replay after a PCIe reset; failed reads (fabric SLVERR, outside the 128 KiB window) answered OKAY with `0xFFFFFFFF`, failed writes SLVERR |
| `fpga/rtl/perir_rx_block.v` | RX FIFO words -> 4096-byte C2H blocks; ping-pong block buffer (1024 x 64 bit), header written after the samples; closes on 1016 samples, a gap marker (`PARTIAL`, next block `DISCONT`) or the end marker (`LAST`) |
| `fpga/rtl/perir_tx_block.v` | H2C blocks -> TX FIFO; header check, `TX_BAD_BLOCK`, `TX_SEQ_GAPS`, burst tag on the last sample of a `LAST` block; `tready` only while TX is enabled for PCIe |
| `fpga/rtl/perir_rx_path.v` (changed) | end-of-stream marker after the last sample when `RX_EN` (PCIe destination) falls |
| `fpga/rtl/perir_core.v` (changed) | new output `pcie_tx_flush` (the TX parser restarts on `TX_FLUSH`/`STREAM_RESET`) |
| `fpga/rtl/perir_top.v` (changed) | PCIe pins, `PCIE_CLKREQ_N` driven low, `CAPS.PCIE` = 1 (`CAPS` = `0x18D`) |
| `fpga/constraints/perir_pcie.xdc` | PCIe pins, 100 MHz REFCLK, GT LOC to `GTPE2_CHANNEL_X0Y0`, pcie_clk asynchronous to sys/rf |

### Decisions taken while implementing
- **GT site.** The IP's own XDC places lane 0 on `GTPE2_CHANNEL_X0Y3` (balls G4/B2). A placement check in Vivado mapped the four GTP channels of the package: X0Y0 = E4/H2, X0Y1 = A4/F2, X0Y2 = C4/D2, X0Y3 = G4/B2. The board uses E4/H2, so `perir_pcie.xdc` sets the LOC to X0Y0 (placed result: `GTPE2_CHANNEL_X0Y0`, `PCIE_X0Y0`, `IBUFDS_GTE2_X0Y0`).
- **Class code `118000`** instead of the IP default `070001` (16450 UART), which Linux's generic serial PCI driver matches by class.
- **The axil_cdc request/response registers** are covered by the asynchronous clock groups only; the sys side copies the request one cycle before it acts on it, so `report_cdc` sees a clock-enable-controlled crossing (CDC-15) and no unknown structure. The first build had seven CDC-1 items here because the sys FSM decided read/write straight from the pcie_clk register; fixed before the final build.
- **TX tag for an empty `LAST` block:** one tagged zero sample, so the burst still ends in `perir_tx_path`.
- **Counters vs flush:** `RX_BLOCKS`, `TX_BLOCKS`, `TX_BAD_BLOCK`, `TX_SEQ_GAPS` are cleared by the PCIe reset and by `SOFT_RESET.COUNTER_CLEAR` (since December 2026), not by a flush.
- `-keep_core` is no longer used: the PCIe master reaches the core.

### Review fixes (2026-11-08, before Phase 3 approval)
- **No error completions for reads.** The BCM2711 root complex does not suppress reply errors (`pcie-brcmstb.c` applies `PCIE_MISC_UBUS_CTRL_UBUS_PCIE_REPLY_ERR_DIS` only in the BCM2712 setup), so a read answered with SLVERR could become a CPU abort on the CM4. `perir_axil_cdc` now answers every read OKAY and returns `0xFFFFFFFF` when the access failed.
- **User interrupt hold.** `usr_irq_req` followed the synchronised level directly and could drop before `usr_irq_ack`. A latch now holds it until the ack has been seen and the source is clear (PG195 "User Interrupts").
- **Driver:** the owner's ring mappings are removed (`unmap_mapping_range`) when ownership is released or the device goes away, so a former owner cannot reach the next owner's buffers; RX blocks are synced for the device again on every `RX_START`; a stop that times out with the engine still busy is logged (Q53).

### Build result (Built 2026-11-08 after the review fixes, Vivado v2023.2, Ubuntu 22.04.5)
Command: `cd build && vivado -mode batch -nojournal -source ../fpga/tcl/build.tcl -tclargs -stage bit`, then `vivado -mode batch -nojournal -source ../fpga/tcl/write_cfgmem.tcl` (about 4 minutes in total including the XDMA out-of-context synthesis).

| Check | Result |
|---|---|
| `gen_registers.py --check` | up to date (Verilog, Markdown, C, Tcl outputs) |
| `verilator --lint-only -Wall` | clean for `perir_axil_cdc`, `perir_rx_block`, `perir_tx_block`, `perir_rx_path`, and `perir_pcie_wrap` with stand-ins for the XDMA and `IBUFDS_GTE2` |
| Synthesis + implementation | no errors, 0 critical warnings |
| Timing (routed) | WNS +0.344 ns, WHS +0.036 ns, all constraints met; pcie_clk 8.000 ns |
| Bus skew (4 PCIe FIFO pointer constraints, now pcie_clk <-> rf_clk) | met, 3.87-4.27 ns margin |
| `report_cdc` | 2 critical items, both inside the AMD IP (CDC-13: `pipe_clock_i/pclk_sel_reg` to the BUFGCTRL select of the PCIe pipe clock, which the IP constrains as a false path); no critical item in PeriR logic |
| Methodology | TIMING-18 on the 25 AD9364 pins (as Phase 2); LUTAR-1 x5, all inside the XDMA IP (its reset logic and internal FIFO Generator resets) |
| Outputs | `build/perir.bit`, `build/perir.bin`, `build/ip/perir_xdma/`, `build/BUILD_INFO.txt`, `build/reports/` |

Utilisation (of XC7A50T): 16,749 LUTs (51.4 %), 21,776 FFs (33.4 %), 53.5 block-RAM tiles (71.3 %), 14 DSPs, 53 I/O, 1 GTP, 1 PCIE_2_1. By block: XDMA 11,128 LUTs / 19 BRAM36 + 5 BRAM18; `perir_rx_block` 278 LUTs / 2 BRAM36; `perir_tx_block` 102 LUTs; `perir_axil_cdc` 107 LUTs; `perir_core` 5,102 LUTs / 28 BRAM36 + 4 BRAM18.

**Block-RAM budget for Phase 4 (Q44):** 21.5 tiles remain. The Phase 1 budget for the USB branch is 8 + 4 + 2 = 14 BRAM36 (`architecture.md` 4.1), which fits with about 7 tiles to spare; Phase 4 should keep those depths or smaller.

Limits of this result: nothing was run on hardware; the design targets the rev B board (Q50); the USB bridge (Phase 4) is still missing.

### Kernel module (`host/driver/`, Built as a compile check 2026-11-08)
- `make` against `/lib/modules/6.8.0-138-generic/build` (Ubuntu 22.04 x86_64) with `-Werror`, and again with `W=1`: 0 warnings. `scripts/checkpatch.pl --no-tree --strict -f perir_pcie.c` (from the same headers): 0 errors, 0 warnings, 0 checks.
- **CM4:** cross-built in Phase 7 against the Raspberry Pi kernel `rpi-6.18.y` (6.18.60, `bcm2711_defconfig`) with `ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-`: exit 0, no warnings (`docs/final_report.md`); never loaded. Kbuild cannot handle the space in `.../Master Prompt/`; since Phase 7 the Makefile copies the sources to `/tmp/perir_pcie-build-$USER` (newer Kbuild resolves the earlier symlink to the real path).

## 11. Phase 4 as built (2026-11-08)

### Files
| File | Content |
|---|---|
| `fpga/rtl/perir_usb_wrap.v` | USB transport: the blocks below, the two USB branch FIFOs, CIC constants into rf_clk (`perir_snapshot`, copied only while the stream is stopped) |
| `fpga/rtl/perir_ft245.v` | FT245 **asynchronous** FIFO master (sys_clk): RD#/WR#/SIWU#, RXF#/TXE# synchronisers, D in/out/tri-state registers in the I/O blocks |
| `fpga/rtl/perir_usb_rx_frame.v` | host -> FPGA frames: 4 KiB circular byte buffer, SYNC/HCRC/LEN/PCRC checks, one-byte resynchronisation, parse timeout, `USB_ACTIVE` |
| `fpga/rtl/perir_usb_cmd.v` | PING, IDENT, REG_WRITE, REG_READ, FIFO_WRITE, FIFO_READ on fabric port 2; 2 KiB response buffer; status codes from the fabric's error cause |
| `fpga/rtl/perir_usb_tx_frame.v` | FPGA -> host frames, RSP > EVT > RX_DATA, CRCs on the fly, EVT 0x0100/0x0101, SIWU request |
| `fpga/rtl/perir_usb_rx_block.v` / `perir_usb_tx_block.v` | RX FIFO -> RX_DATA payload (CS16/CS8, ping-pong 2 x 2 KiB) / TX_DATA payload -> TX FIFO (header check, SEQ gaps, burst tag) |
| `fpga/rtl/perir_cic_dec.v`, `perir_cic_int.v`, `perir_cic_scale.v`, `perir_cic_gain.v` | 4-stage CIC decimator (48 bit) and interpolator (44 bit), gain normalisation (shift + DSP48 multiply), gain constants from R (sequential division) |
| `fpga/rtl/perir_regs.v`, `perir_ctl_xbar.v` (changed) | 3-bit error cause beside SLVERR for port 2 (USB status codes); `irq_status_o` for EVT 0x0100 |
| `fpga/rtl/perir_rx_path.v`, `perir_core.v` (changed) | `usb_end` marker; USB branch ports; `RX_DROPPED`/block counters are PCIe + USB sums |
| `fpga/rtl/perir_top.v` (changed) | FT2232HL pins (IOBUF on D, IBUF on RXF#/TXE#/CLK/OE), `CAPS` = `0x1FF` |
| `fpga/constraints/perir_usb.xdc`, `perir_waivers.xdc` | pins (LVCMOS33, 8 mA, slow), IOB, false paths for the clockless interface, bus skew for the USB FIFOs; the report_cdc waiver for D (implementation only) |

### FT245 timing (FT2232H datasheet v2.9 Table 4.2; one sys_clk cycle = 10 ns)
| Item | Requirement | PeriR | Margin |
|---|---|---|---|
| RD# active pulse (t4) | >= 30 ns | 50 ns | 20 ns |
| RD# to valid data (t3) | <= 14 ns | D captured 40 ns after RD# falls, while RD# is still low | >= 26 ns |
| next read | after RXF# high (t1 1-14 ns, t2 >= 49 ns) | waits for synchronised RXF# high, then low | handshake |
| data setup to WR# fall (t8) | >= 5 ns | 20 ns | 15 ns |
| data hold after WR# fall (t9) | >= 5 ns | WR# low 50 ns + 10 ns after WR# rises | 55 ns |
| WR# active pulse (t10) | >= 30 ns | 50 ns | 20 ns |
| next write | after TXE# high (t6, t7 >= 49 ns) | waits for synchronised TXE# high, then low | handshake |
| bus turnaround | FPGA never drives D while RD# low | D released 30 ns before RD# falls | |
| SIWU# | strobe after sending stops | 80 ns low, only with no write pending | |
A byte takes about 110-130 ns including the >= 49 ns flag pulse and the synchroniser latency, i.e. roughly 8 MB/s at most, the same order as FTDI's "up to 8 Mbyte/Sec" (not measured). All FT245 output, input and tri-state registers are placed in the I/O blocks (checked in the routed design: `OLOGICE2.OUTFF`/`TFF`, `ILOGICE2.IFF`).

### Decisions taken while implementing
- **Resynchronisation from the buffer.** The parser keeps every received byte in a 4 KiB circular buffer until it is consumed, so "discard one byte and rescan" (bad HCRC or bad PCRC) rescans bytes already read without replay logic.
- **TX_DATA while TX is off** is dropped and counted as `TX_BAD_BLOCK`, not stalled (it would block the commands behind it); documented in `data_formats.md` 3.6.
- **USB error codes** come from a cause signal added beside SLVERR in `perir_regs`/`perir_ctl_xbar` (port 2 only); SLVERR behaviour on both ports is unchanged.
- **CIC gain** is normalised in the FPGA from R (no host register): `s = floor(log2 R^N)`, `m = round(2^(s+16)/R^N)`, relative gain error < 1.5e-5. The constants cross to rf_clk through `perir_snapshot`; the first build used a plain hold-gated copy, which `report_cdc` listed as 6 CDC-4 items, so it was replaced.
- **Bursts through the interpolator:** after the tagged last sample, 10 zero input periods let the filter tail out, then the tag ends the burst and the filter state is cleared.
- **Counters:** `RX_BLOCKS`, `RX_DROPPED`, `TX_BLOCKS`, `TX_BAD_BLOCK`, `TX_SEQ_GAPS` are PCIe + USB sums; both parts and all `USBB` counters clear on `COUNTER_CLEAR`. An RX flush keeps `RX_DROPPED`.
- No third-party RTL: `FT245_interface` and `core_ftdi_bridge` were not used (only FTDI's documents).

### Review fixes (2026-11-08, after the first Phase 4 build)
- **TX_DATA frame processed twice** (`perir_usb_tx_block`): the parser still shows a frame as held in the cycle of the consumer's `frm_done`, so the unpacker started the same frame again, read misplaced bytes, counted a `TX_BAD_BLOCK` for every good block, and its second `frm_done` could release the next held frame (for example a command) before it ran. The unpacker now ignores the frame in that cycle.
- **RX flush during an RX_DATA frame** (`perir_usb_rx_block`, `perir_usb_tx_frame`): a flush reset both bank pointers while the sender was still sending a bank. Its later acknowledgement left the read and write banks one apart (blocks sent in swapped pairs, the last block of a burst held back), and new samples could overwrite the bank being sent. The sender now reports `blk_busy`; a flush keeps that bank for the sender until its acknowledgement and continues filling in the other bank.
- The `perir_ft245` header comment gave 50 ns for the read capture point; it is 40 ns after RD# falls (as in the table above).

### Build result (Built 2026-11-08, Vivado v2023.2, Ubuntu 22.04.5; rebuilt with the review fixes)
Command: `cd build && vivado -mode batch -nojournal -source ../fpga/tcl/build.tcl -tclargs -stage bit`, then `vivado -mode batch -nojournal -source ../fpga/tcl/write_cfgmem.tcl`.

| Check | Result |
|---|---|
| `gen_registers.py --check` | up to date (USB protocol constants added) |
| `verilator --lint-only -Wall` | clean for `perir_usb_wrap` with all its blocks, `perir_regs`, `perir_ctl_xbar`, `perir_rx_path` |
| Synthesis + implementation | no errors, 0 critical warnings |
| Timing (routed) | WNS +0.567 ns, WHS +0.026 ns, all constraints met (first build before the review fixes: WNS +0.163 ns, worst path the `sys_rst` fanout into the ADI core) |
| Bus skew (8 FIFO pointer constraints: PCIe and USB) | met, 3.99-4.24 ns margin |
| `report_cdc` | 8 CDC-1 items on `FT_D` -> IOB capture register, waived (`perir_waivers.xdc`, reason recorded); remaining critical items: the same 2 inside the AMD XDMA IP as Phase 3 |
| Methodology | TIMING-18 on the 25 AD9364 pins (as before; the USB pins are cut by false paths); LUTAR-1 x5 inside the XDMA IP; ULMTCS-1 (control-set count, advisory) |
| Pins | FT2232HL pins placed as in `interface_map.md` section 4; `FT_CLK` (C13) and `FT_OE` (B17) are inputs only |
| Outputs | `build/perir.bit`, `build/perir.bin` |

Utilisation (of XC7A50T): 20,963 LUTs (64.3 %), 26,852 FFs (41.2 %), **68.5 of 75 block-RAM tiles (91.3 %)**, 22 DSPs, 68 I/O. USB transport: 3,565 LUTs, 4,889 FFs, 14 RAMB36 + 2 RAMB18, 8 DSPs (CIC decimator 864 LUTs, interpolator 992 LUTs).

**Block RAM is nearly full:** 6.5 tiles remain for Phases 5-7. The FPGA side is complete after Phase 4 by the implementation plan, but any later FPGA addition must shrink a FIFO first (the two PCIe branch FIFOs are 16 + 12 tiles, Q44).

Limits of this result: nothing was run on hardware; the FT2232H EEPROM must select 245 FIFO mode first (Q54); the design targets the rev B board (Q50).

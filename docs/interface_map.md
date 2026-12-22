# Interface map (Phase 0)

Schematic-derived signal map. Ball numbers are copied from the PeriR KiCad pad netlist (see evidence key in `docs/hardware_facts.md`). Every ball name of the FPGA symbol was cross-checked against AMD's `xc7a50tcsg325pkg.txt`: 324 of 324 match (open question 20, closed). The net-to-ball assignments themselves still come from the KiCad project and were not compared with the PDF drawing. Nothing here is taken from PinCushion, FreeSRP or FMCOMMS4. All entries CONFIRMED-PCB unless marked.

Sheet label lines (`sch:N`) are given as P / N for differential pairs, in FPGA.kicad_sch (the label of the net at the FPGA symbol), as reported by the hardware audit.

## 1. AD9364 LVDS data/clock (bank 34, 2.5 V, LVDS_25)

| PeriR net | ADI `axi_ad9361` port (`axi_ad9361.v:78-98`) | FPGA balls P / N | FPGA function | sch label P / N | I/O standard (to confirm) |
|---|---|---|---|---|---|
| AD_DATA_CLK | `rx_clk_in_p/n` | N1 / P1 | L9 DQS (not clock-capable) | 16285 / 15148 | LVDS_25 input |
| AD_FB_CLK | `tx_clk_out_p/n` | V8 / V7 | L24 | 16334 / 16237 | LVDS_25 output |
| AD_RX_FRAME | `rx_frame_in_p/n` | K2 / K1 | L3 DQS | 15899 / 15971 | LVDS_25 input |
| AD_TX_FRAME | `tx_frame_out_p/n` | R7 / T7 | L22 | 16092 / 16044 | LVDS_25 output |
| AD_RX_D0..D5 | `rx_data_in_p/n[5:0]` | (P4,P3) (M6,N6) (L4,L3) (M2,M1) (K6,K5) (J5,J4) | L12 MRCC, L8, L5, L7, L1, L2 | 15729/15487, 15220/15923, 15340/16648, 15316/16140, 16382/16745, 16116/15681 | LVDS_25 input |
| AD_TX_D0..D5 | `tx_data_out_p/n[5:0]` | (U4,V4) (V3,V2) (U6,U5) (U2,U1) (R3,T2) (R2,R1) | L18, L16, L20, L15 DQS, L14 SRCC, L13 MRCC | 16552/16843, 15268/15172, 16624/15559, 15292/16358, 15705/15511, 16528/15388 | LVDS_25 output |

Index mapping: net `AD_RX_Dn` goes to AD9364 pin `P1_Dn` (balls in `hardware_facts.md`), `AD_TX_Dn` to `P0_Dn`. The mapping of bit n to port index n is by net name; ADI's core defines bit order itself, so this must be re-read from `axi_ad9361_lvds_if.v` in Phase 2. IDELAYE2/IDDR/ODDR/OBUFDS usage of the Xilinx 7-series interface: `ad_data_in.v:172,193,266`, `ad_data_out.v:187,271` (adi-hdl `2023_R2_p1`, via fpga audit).

## 2. AD9364 control and SPI (all FPGA-owned; no CM4 connection)

| Net | FPGA ball (function) | AD9364 ball | Direction (FPGA) | sch label | Notes |
|---|---|---|---|---|---|
| AD_SPI_CLK | P6 (L19P) | J5 | out | 15244 | |
| AD_SPI_DI | K3 (L4P) | J4 | out (FPGA to AD9364 DI) | 15535 | |
| AD_SPI_DO | V6 (L23N) | L6 | in | 15947 | |
| AD_SPI_ENB | U7 (L23P) | K6 | out | 16819 | |
| AD_RESETB | M5 (L6N) | K5 | out | 16721 | 10 k pull-up to +2V5 (R35, pcb:39923) |
| AD_ENABLE | N3 (L11P SRCC) | G6 | out | 16068 | `enable` port of `axi_ad9361.v:108` |
| AD_TXNRX | L5 (L6P) | H4 | out | 16576 | `txnrx` port of `axi_ad9361.v:109` |
| AD_EN_AGC | M4 (L10P) | G5 | out | 15753 | |
| AD_SYNC_IN | T5 (L21N) | H5 | out | 16406 | |
| AD_CLK_OUT | R5 (L21P DQS) | J6 | in | 15657 | 40 MHz reference echo; non-clock-capable pin |
| CTRL_IN0-3 / CTRL_OUT0-7, GPO_0-3 | not connected | various | | TRX 15143-16415 | no FPGA consumer |

Direction column is the expected FPGA role from the signal names and AD9364 pin function; the AD9364 datasheet was not available, so it is INFERRED. All AD9364 control nets sit in the 2.5 V bank 34, the same rail as `VDD_INTERFACE` (+2V5, pcb:33525). Because `axi_ad9361` has no SPI (grep in `library/axi_ad9361` finds none), the SPI master must be PeriR-authored or an AMD IP (reference: ADI KC705 uses `axi_quad_spi`, `kc705_system_bd.tcl:104,277`). One RF-control owner: the FPGA SPI bridge, reached from one host path.

## 3. PCIe (Quad 216)

| Signal | FPGA ball (function) | CM4 pin | Notes |
|---|---|---|---|
| FPGA RX P / N | E4 / E3 (MGTPRXP0/N0_216) | TX 122 / 124 | net `PCIE_TX_CM4_P/N`, DC, no on-board cap (CM4 module has caps, CM4 datasheet 2.3) |
| FPGA TX P / N | H2 / H1 (MGTPTXP0/N0_216) | RX 116 / 118 | 0.1 uF series caps C39/C38 |
| REFCLK0 P / N | D6 / D5 (MGTREFCLK0P/N_216) | CLK 110 / 112 | 100 MHz from CM4, no on-board parts |
| PERST# in | C17 (bank 15, 3.3 V) | 109 (output of CM4) | no pull |
| CLKREQ# out | C16 (bank 15, 3.3 V) | 102 (input to CM4, internally pulled up) | FPGA must drive low to get the clock |
| MGTRREF | A6 | | R8 100 ohm to +1V2 (MGTAVTT), as UG482 asks (corrected 2026-11-07; earlier text said GND) |

Not connected: GTP lanes 1-3, REFCLK1. No WAKE#. Lane polarity not swapped.

## 4. FT2232HL Channel A (Async 245) and EEPROM

| FT2232HL pin | Function in project notes | Net | FPGA ball | sch label |
|---|---|---|---|---|
| ADBUS0-7 | data D[7:0] | ADBUS0-7 | G15, F15, G14, F14, H17, H18, F17, E18 | 15632, 16309, 15874, 16672, 15607, 16503, 15412, 15462 |
| ACBUS0 | RXF# | `RXF` | A12 | 16769 |
| ACBUS1 | TXE# | `TXF` | A13 | 16430 |
| ACBUS2 | RD# | `RD` | A14 | 15849 |
| ACBUS3 | WR# | `WR` | C14 | 16794 |
| ACBUS4 | SIWU# | `SIWU` | B15 | 15437 |
| ACBUS5 | "CLK" | `CLK` | C13 (SRCC) | 16019 |
| ACBUS6 | "OE" | `OE` | B17 | 16164 |
| ACBUS7 | | NC | | |
| EECS/EECLK/EEDATA | | to `93C46B_SN` CS/CLK/DI | | IF:24904, IF:24924 |

FPGA bank 15 (+3V3) matches FT VCCIO (+3V3). Channel B is unused. FT2232H datasheet v2.9 Table 3.7 lists only D[7:0], RXF#, TXE#, RD#, WR#, SIWU for Async 245; ACBUS5 (`CLKOUT`, chip output) and ACBUS6 (`OE#`, chip input) are synchronous-FIFO functions (Table 3.6). In Async 245 mode they have no defined function, so the FPGA must treat `CLK` (C13) and `OE` (B17) as inputs, never drive them and never use them as a clock. SIWU should be tied high if not used (datasheet); here it goes to FPGA B15.

## 5. Clocks, resets, configuration

| Function | Net / ball | Source |
|---|---|---|
| 100 MHz system clock | `FPGA_CLK` to P14 (`IO_L12P_T1_MRCC_14`, 1.8 V) | Y2, Epson SG-8018CA |
| 200 MHz IDELAYCTRL ref | not on board; derive from 100 MHz via MMCM (INFERRED) | |
| AD9364 reference | 40 MHz TCXO Y6 to XTALN only | |
| FT2232 clock | 12 MHz crystal Y4 | |
| Master SPI configuration | CCLK E8 (`FLS_CLK`), D00-D03 K16, L17, J15, J16, FCS_B L15, flash IC1 `MT25QU128ABA8ESF-0SIT` | M[2:0]=001 |
| JTAG | TCK F8, TMS R8, TDI T9, TDO T8 (header J1) | |
| PROGRAM_B / INIT_B / DONE | P10 / T10 / F12 | |
| General reset test point | `RESET` J14 (1.8 V) | |
| Status LEDs | `STAT_LED1..4` B9, B10, A9, A10 (3.3 V) | D1-D4 wired anode-to-GND (inoperable as drawn) |
| Spare pins | five test pads GPIO1-5 on bank 14 | |

## 6. Supplies (FPGA banks and key consumers)

| Rail | Source | Feeds |
|---|---|---|
| +1V0 | U7 | VCCINT, VCCBRAM, MGTAVCC |
| +1V2 | U9 | MGTAVTT |
| +1V8 | U8 | VCCAUX, VCCO_0, VCCO_14, flash, Y2 |
| +2V5 | U10 | VCCO_34, AD9364 VDD_INTERFACE |
| +3V3 | U12 | VCCO_15, FT2232HL, EEPROM, IC14 |
| +1V3 / +1V3SYNTH | IC11 / IC10 | AD9364 core rails |
| +3V3_TX | IC13 (always on) | PGA-102+ |

## 7. Host-side interface map (design level; FPGA side built in Phases 3-4, host library in Phase 5)

| Path | Hardware | Host software layer (proposal, Phase 1 decides) |
|---|---|---|
| CM4 PCIe | GTP Quad 216 lane 0, 100 MHz REFCLK from CM4, PCIE_2_1 block with AMD XDMA (D1) | Kernel module `perir_pcie` (BAR0 + DMA rings, Phase 3) + shared C library |
| USB 2.0 | FT2232HL ch. A Async 245, 8-bit bus with RXF/TXF/RD/WR/SIWU | D2XX (Windows) / libftdi1 (Linux, owner 2026-11-08) + same shared library |
| RF control | FPGA-resident SPI master to AD9364 | one owner; register and packet definitions generated from one source |
| SDR apps | | SoapyPeriR on the shared library only (AGENTS.md rule 12) |

## 8. Rev B pinout

Sections 1-7 above describe rev A as built; this section is the pinout the FPGA design targets. The owner asked on 2026-11-07 that design work proceed as if `docs/board_revision_review.md` B1-B14 were done. **The rev B PCB exists since December 2026** (`PeriR - BoardFiles/`, board repository; first fitting commit `be961cb`, step 26; last checked `11681ca`, step 34). On 2026-12-22 every `PACKAGE_PIN` line of `fpga/constraints/` (71 pins) was compared with the pads of that PCB: net, P/N polarity and the pin at the other end all match, and the PCB pads agree with the schematic netlist (Q50). A bitstream built from these constraints fits only boards from step 26 on: rev A and the earlier rev B layouts have three LVDS pairs on other pins (see "Which image fits which board" below).

| Change | Signal | FPGA ball(s) | FPGA function | Standard | Note |
|---|---|---|---|---|---|
| B1 | `AD_DATA_CLK_P/N` | **R2 / R1** (P4 / P3 before step 26) | `IO_L13P/N_T2_MRCC_34` | `LVDS_25`, `DIFF_TERM TRUE` | clock-capable; ADI `IBUFGDS` + `BUFG` unchanged |
| B1 | `AD_RX_D0_P/N` | **P4 / P3** (N1 / P1 before step 26; P4 / P3 is also the rev A pair) | `IO_L12P/N_T1_MRCC_34` | `LVDS_25`, `DIFF_TERM TRUE` | data pin, same bank and clock region as `DATA_CLK` |
| step 26 | `AD_TX_D5_P/N` | **N1 / P1** (R2 / R1 before step 26) | `IO_L9P/N_T1_DQS_34` | `LVDS_25` out | data pin, same bank |
| B11 | `AD_CI2` = AD9364 `CTRL_IN2` (D6) | **J6** | `IO_0_34` | `LVCMOS25` out | PCB step 25 (`87d8639`), no pull resistor. Gain-update pulse for hybrid AGC, low otherwise |
| B11 | AD9364 `CTRL_IN0`, `1`, `3` (C5, C6, D5) | none | | | tied to GND at the AD9364, not in the FPGA design. The pins first proposed (N2, N4, L2, P5) are unconnected on the PCB |
| B14 | `TX_PA_EN` (IC13 `EN`) | **D9** | `IO_L2P_T0_AD8P_15` | `LVCMOS33` out | active high; R141 (10 k to GND) keeps the TX amplifier off until the FPGA is configured (`PUDC_B` high disables internal pull-ups). Rerouted in PCB step 31, same pin |
| B3 | `STAT_LED1..4` | B9, B10, A9, A10 (unchanged) | bank 15 | `LVCMOS33` out | LEDs turned round: FPGA -> resistor -> anode, cathode -> GND, so **active high** |
| B9 | `PCIE_nREQ` | C16 (unchanged) | bank 15 | `LVCMOS33` | board pull-down added; the FPGA drives it low or leaves it high-Z, never high |

Unused bank-34 pins on rev B (no copper on the PCB): N2, N4, L2, P5, R6 (`IO_25_34`), T4/T3 (`IO_L17P/N_T2_34`, a free LVDS pair).

**`AD_CI2` before configuration.** `PUDC_B` is high, so J6 floats until the FPGA is configured, and the AD9364 is not held in reset then (`RESETB` has a pull-up). This does not matter: `CTRL_IN2` does nothing in the AD9364's default register state, and after configuration the FPGA drives it low and holds the AD9364 in reset until the host starts it. A `PULLDOWN` in the XDC would change nothing: it is not active before configuration, and the pin is driven afterwards.

**Which image fits which board.** PCB step 26 moved three LVDS pairs, so an image fits only one of the two pinouts. **Never load an image on a board of the other pinout.** `BUILD_INFO.txt` and the `BUILD_ID` register give the firmware commit of an image; the board has no revision that software can read.

| Image | Rev A | Rev B up to step 25 (`83e02f0`, `87d8639`) | Rev B from step 26 (`be961cb` to `11681ca`; also the drafts `7186f02`, `22f35ef`) |
|---|---|---|---|
| built from `delay-matched-pins` or later | **no** (N1/P1 driven from both ends) | **no** (N1/P1 driven from both ends) | **yes** |
| older rev B images, up to and including `build/ctrl-in2-agc/` | no (its `DATA_CLK` and `RX_D0` are swapped; no pin driven from both ends) | yes | **no** (R2/R1 driven from both ends) |

What a wrong image does, from the pin directions:

- New image, board before step 26: the FPGA drives `TX_D5` out on N1/P1, where the AD9364 drives `RX_D0` (`DATA_CLK` on rev A). `DATA_CLK` of the FPGA (R2/R1) is on the AD9364's `TX_D5` input, so nothing drives it and there is no receive clock.
- Older rev B image, board from step 26: the FPGA drives `TX_D5` out on R2/R1, where the AD9364 drives `DATA_CLK`. The FPGA takes its receive clock from `RX_D0`, and its `RX_D0` input (N1/P1) is on the AD9364's `TX_D5` input, which nothing drives.

In both cases one LVDS pair has two outputs against each other. The FPGA side drives from configuration on; the AD9364 side at the latest when the host releases `RESETB` and starts it. LVDS outputs are current drivers of a few mA at the same 2.5 V on both chips, so immediate damage is unlikely, but neither data sheet allows it (UNCONFIRMED). The radio cannot work: RF start-up is expected to fail in the interface tuning. The PCIe, USB, flash and power pins are the same in all rev B images, so a board with a wrong image can still be reprogrammed over JTAG.

**Hybrid AGC** also depends on the board, among images and boards with matching pins:

| Image | Board | Result |
|---|---|---|
| with `CAPS.GAIN_UPDATE` | from `87d8639` on | hybrid AGC as designed |
| `build/ctrl-in2-agc/` | `83e02f0` (J6 open, `CTRL_IN2` grounded) | no conflict on any pin; hybrid AGC is accepted but the gain never moves. The software cannot detect this |
| older (`79ac72c`, `b03acd2`) | `87d8639` | J6 is an unused pin, which Vivado's default setting pulls down weakly, so `CTRL_IN2` stays low; hybrid AGC is refused (`PERIR_E_UNSUPPORTED`) |

Rev B changes with **no FPGA pin impact**: B2 (FT2232H TEST to GND), B4 (QSPI D02/D03 pull-ups), B5 (TX amplifier DC blocking), B6 (TCXO AC coupling), B7 (FT2232H channel B as FPGA JTAG: uses the dedicated JTAG pins, adds an FPGA programming path for the USB guide and a channel-B EEPROM setting), B8 (standard JTAG header), B10 (AUXADC to GND), B12 (input protection), B13 (FSW fixed). B15-B20 are minor and are assumed done where they are board-only; B19 (`CLK_OUT` to a clock-capable pin) is **not** assumed, because the design does not use `CLK_OUT` as a clock.

## Interface points that block XDC creation

1. AD_DATA_CLK is on a non-clock-capable pair, confirmed by AMD's package file (`IO_L9P/N_T1_DQS_34`, see open question 18).
2. LVDS_25 worst-case level margin between the FPGA outputs (DS181 Table 11) and the AD9364 LVDS input range (data sheet), question 31. The I/O standard itself is settled: `LVDS_25` in HR bank 34 at 2.5 V, `DIFF_TERM TRUE` on the AD9364-to-FPGA pairs (UG471).
3. (Closed) Package-file check of every ball: done, 324 of 324 match. (Closed) ACBUS5/6 in Async 245: no defined function, treat as inputs (open question 2).

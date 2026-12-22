# Hardware facts (Phase 0)

Status: Phase 0 discovery, read-only. Nothing here was built or run on hardware.

This file describes **rev A**. What rev B changes at the FPGA and the AD9364 is in `docs/interface_map.md` section 8 and `docs/board_revision_review.md` section 8.

## Evidence key and limits

| Tag | Meaning |
|---|---|
| `HW` | `references/repositories/perir-main/HARDWARE/` (clone of `github.com/nihcoc/PeriR`, branch `main`, commit `47f740affc5db430763bd8c1d8741165a873f805`). |
| `sch:N` | Line N of a `.kicad_sch` sheet. `FPGA`, `TRX` (Transceiver), `IF` (Interfaces), `PWR` (power), `TOP` (PeriSDR.kicad_sch). |
| `pcb:N` | Line N of `HW/PeriSDR.kicad_pcb` (pad-to-net list). |
| `BOM:N` | Line N of `perir-main/periR_BOM.csv`. |
| CONFIRMED-PCB | Net and ball read from the pad netlist of the PCB, which is derived from the same KiCad project. PCB and schematic sync was not independently proven. |
| VERIFIED | Re-read by the main session against the source file after the subagent reported it. |
| UNCONFIRMED | Not established from a primary document. |

Limits of this pass:

1. `references/perisder.pdf` opens in the in-app browser (5 pages). Its text cannot be extracted here, so pin-level reading of the PDF itself was not done. Page 1 was seen visually: it carries the red boxes "verify RX-TX SWITCHING" and "verify POWER LABELING". All pin and net data below comes from the KiCad sources of the same project. Tying the PDF to those sources is UNCONFIRMED apart from one geometric spot check by the hardware audit (`AD_DATA_CLK_N` label vs ball P1) and the page-1 note.
2. Ball names were cross-checked against AMD's own package file `xc7a50tcsg325pkg.txt` (`references/docs/xc7a50tcsg325pkg.txt`, from `download.amd.com/.../package-pinout-files/a7packages/`, header "Device/Package xc7a50tcsg325 12/3/2013", 35,594 bytes, sha256 `c6b31e556d77...`). All 324 pad-to-pin-name pairs of the schematic's U2 symbol in `PeriSDR.kicad_pcb` match the AMD file with 0 mismatches (scratchpad script, main session). This validates the symbol against the package; it does not prove the nets themselves match the PDF. The table of 20 key balls in the AMD file was also read directly (E4/E3/H2/H1 `MGTPRXP0/RXN0/TXP0/TXN0_216`, D6/D5 `MGTREFCLK0P/N_216`, N1/P1 `IO_L9P/N_T1_DQS_34`, P14 `IO_L12P_T1_MRCC_14`, C13 `IO_L11N_T1_SRCC_15`, A6 `MGTRREF_216`, etc.). Quad 216 balls exist on this package (CONFIRMED against the AMD package file).
3. Document still NOT available: the Epson oscillator datasheet (Y2). PG194, PG195 and the ECS TCXO datasheet were added after Phase 0. Available and read (supplied manually unless noted): CM4 datasheet, UG475, FT2232H datasheet v2.9 (FT_000061), TN_167, D2XX guide, DS180, UG470, UG472, UG477, UG482, PG054, UG-570, UG-673 (AD9364 reference manual), and the AMD package file (fetched by script). See the "documents added" section below.
4. Vivado was not installed on the Phase 0 machine (see `docs/repository_inventory.md`). Update 2026-11-07: the project now runs on Ubuntu 22.04.5 with Vivado 2023.2 installed; PG194 and PG195 are now in `references/docs/`. This file otherwise still records the Phase 0 state of rev A.

## Fixed project facts (spec / AGENTS.md)

| Item | Value | Source | Status |
|---|---|---|---|
| FPGA ordering code | `XC7A50T-2CSG325I` (-2 speed, industrial) | BOM:36 (LCSC C1521759); symbol `XC7A50T-CSG325` has no grade, FPGA:835, FPGA:20129 | CONFIRMED (BOM). Vivado part string: `xc7a50tcsg325-2` (Vivado 2023.2 has no `-2I` name, Q52). |
| Package vs GTP count | CSG325 has GTP; CSG324 does not | Spec Section 1 quotes DS180. DS180 download failed. UG475 table of contents lists "CS/CSG324" and "CS/CSG325" as separate packages (UG475 v1.20, extracted text) but does not state GTP counts. The schematic uses `MGTPRXP0_216` etc. on this package (see PCIe). | Package carries Quad 216 balls: CONFIRMED against AMD's `xc7a50tcsg325pkg.txt` (4 GTP lanes `MGTP*0..3_216`, 2 REFCLK pairs, MGTRREF_216, and `MGTAVCC`/`MGTAVTT` balls exist). DS180 count not re-read (document unavailable); the package file makes it unnecessary for this claim. |
| Transceiver | `AD9364BBCZ`, 1R1T | BOM:2, TRX:27, pcb:32131 | CONFIRMED |
| USB bridge | `FT2232HL-REEL` (U3) | BOM:37, IF:17739 | CONFIRMED |
| Host | Raspberry Pi CM4 | H1 pads in pcb; README | CONFIRMED |

## FPGA (U2) banks, rails, configuration

| Item | Value | Evidence | Status |
|---|---|---|---|
| Banks present | 0, 14, 15, 34 and GTP Quad 216. No bank 35. | pcb pinfunction scan | CONFIRMED-PCB |
| VCCO_0 / VCCO_14 | +1V8; CFGBVS (E12) tied to GND | pcb:2404, pcb:4204, pcb:2424 | CONFIRMED-PCB |
| VCCO_15 | +3V3 | pcb:1744 etc. | CONFIRMED-PCB |
| VCCO_34 | +2V5 (net from U10), text "for LVDS_25" | pcb:3444 etc., FPGA:8401, FPGA:8526 | CONFIRMED-PCB (rail). Bank 34 at 2.5 V matches project notes. |
| Core and GT rails | VCCINT, VCCBRAM, MGTAVCC, VCCBATT = +1V0. VCCAUX, VCCADC = +1V8. MGTAVTT = +1V2. | pcb pads | CONFIRMED-PCB |
| Config mode | M0 (R12) pull-up +1V8 (R1), M1 (R11) GND (R4), M2 (F13) GND (R6): M[2:0]=001 = Master SPI. Alternates R2, R3, R5 are DNP. | FPGA:14858, 14958, 14828; pcb:10901, 30813, 15797; text FPGA:8607 | CONFIRMED-PCB |
| PUDC | J18, R7 to +1V8 (pull-ups disabled). BOM says R7 is 0 ohm, PCB says 1 kohm. | pcb:5522, pcb:29915 | CONFIRMED-PCB; BOM mismatch noted |
| PROGRAM_B / INIT_B / DONE | P10 (R2 4.7 k), T10 (R3 4.7 k), F12 (R5 330 ohm, TP3, D10 via R37), all to +1V8 | pcb:58531, 52670, 45511 | CONFIRMED-PCB |
| JTAG | TCK F8, TMS R8, TDI T9, TDO T8. Header J1 2x05: 1 GND, 2 +1V8, 5 GND, 6 TCK, 7 TDO, 8 TMS, 10 TDI | pcb:7325-7424, FPGA:31070 | CONFIRMED-PCB. BOM lists J1 as a jumper part `69145-210LF`: mismatch. |
| SPI flash | IC1 `MT25QU128ABA8ESF-0SIT` (128 Mbit, 1.8 V), SOIC-16, VCC +1V8 | FPGA:30887, FPGA:30897, pcb:37153, BOM:60 | CONFIRMED |
| Flash wiring | x4: DQ0 K16, DQ1 L17, DQ2 J15, DQ3 J16, CS L15 (FCS_B), CLK E8 (CCLK, net `FLS_CLK`). Flash RESET# NC. | pcb:37441-37576, pcb:2384 | CONFIRMED-PCB |
| Spare bank-14 I/O | `RESET` J14; five pins to test pads GPIO1-5 | pcb:4614-4814 | CONFIRMED-PCB |

## AD9364 (U4) digital interface (bank 34, LVDS)

Rev A facts. Rev B from PCB step 26 on: `DATA_CLK` R2/R1, `RX_D0` P4/P3, `TX_D5` N1/P1 (`docs/interface_map.md` section 8).

AD9364 balls are from pcb:32591-34006. All 16 pairs are wired P to P and N to N (CONFIRMED-PCB). Verified by the main session: DATA_CLK on `IO_L9P/N_T1_DQS_34` balls N1/P1 (pcb:3755, pcb:3935), FB_CLK on `IO_L24P/N_T3_34` V8/V7 (pcb:4725, pcb:4715), RX_D0 on `IO_L12P/N_T1_MRCC_34` P4/P3 (pcb:3965, pcb:3955), ENABLE on `IO_L11P_T1_SRCC_34` N3 (pcb:3775).

| Signal | FPGA P / N ball (function) | AD9364 P / N ball | Notes |
|---|---|---|---|
| DATA_CLK | N1 / P1 (L9, DQS) | G11 / H11 | VERIFIED. Not a clock-capable pair (see conflicts). |
| FB_CLK | V8 / V7 (L24) | F10 / G10 | VERIFIED |
| RX_FRAME | K2 / K1 (L3, DQS) | G8 / G7 | |
| TX_FRAME | R7 / T7 (L22) | G9 / H9 | |
| RX_D0 | P4 / P3 (L12 MRCC) | J12 / K11 | VERIFIED |
| RX_D1 | M6 / N6 (L8) | J11 / K10 | |
| RX_D2 | L4 / L3 (L5) | J10 / K9 | |
| RX_D3 | M2 / M1 (L7) | J9 / K8 | |
| RX_D4 | K6 / K5 (L1) | J8 / K7 | |
| RX_D5 | J5 / J4 (L2) | H8 / J7 | |
| TX_D0 | U4 / V4 (L18) | D11 / E12 | |
| TX_D1 | V3 / V2 (L16) | D10 / E11 | |
| TX_D2 | U6 / U5 (L20) | D9 / E10 | |
| TX_D3 | U2 / U1 (L15, DQS) | D8 / E9 | |
| TX_D4 | R3 / T2 (L14 SRCC) | D7 / E8 | |
| TX_D5 | R2 / R1 (L13 MRCC) | E7 / F8 | |

The AD9364 side names are `P1_Dx` (net `AD_RX_Dn`) and `P0_Dx` (net `AD_TX_Dn`), i.e. the dual-port LVDS naming; six data pairs each way matches the `rx_data_in_*[5:0]` and `tx_data_out_*[5:0]` ports of `axi_ad9361` (`axi_ad9361.v:78-98`). Sheet labels for these are listed in the auditor's report; the label line numbers are in `docs/interface_map.md`.

Control and SPI (CONFIRMED-PCB). The `AD_SPI_*` nets exist only between U2 and U4; no CM4 pad carries any `AD_*` net, so AD9364 SPI is FPGA-mediated.

| Signal | FPGA ball | AD9364 ball | Notes |
|---|---|---|---|
| SPI_CLK | P6 (L19P) | J5 | |
| SPI_DI (MOSI) | K3 (L4P) | J4 | |
| SPI_DO (MISO) | V6 (L23N) | L6 | |
| SPI_ENB | U7 (L23P) | K6 | |
| RESETB | M5 (L6N) | K5 | R35 10 k pull-up to +2V5 (pcb:39923): active-low reset, held inactive by the pull-up. |
| ENABLE | N3 (L11P SRCC) | G6 | |
| TXNRX | L5 (L6P) | H4 | |
| EN_AGC | M4 (L10P) | G5 | |
| SYNC_IN | T5 (L21N) | H5 | |
| CLK_OUT | R5 (L21P, DQS) | J6 | AD9364 clock output into FPGA (non-clock-capable pin). |
| CTRL_IN0-3, CTRL_OUT0-7 | not connected to the FPGA | | Rev B: CTRL_IN2 goes to FPGA J6 (board commit `87d8639`), CTRL_IN0, 1 and 3 are tied to GND at the chip. Rev A: Labels exist only on the TRX sheet (sch 15143-16415). Inputs float. The author journal (line 278) says "global bus": not supported by the netlist. |
| GPO_0-3, AUXADC | NC | | AUXDAC1 goes to `Net-(U4B-AUXDAC1)`, destination not traced. |

- `VDD_INTERFACE` (H12) = +2V5 (pcb:33525), same rail as FPGA VCCO_34. VDD_GPO = +1V3. CONFIRMED-PCB. Absolute maximum and LVDS level compatibility: see the "documents added" table below (AD9364 data sheet Table 11 and LVDS specifications, DS181 Table 11); the worst-case margin is open question 31.
- Reference clock: Y6 `ECS-TXO-32CSMV-400-BN-TR`, 40 MHz (TRX:22859, TRX:22869, pcb:8551, BOM:24) drives AD9364 XTALN (M12) directly, XTALP (M11) NC, no series capacitor on the net (pcb:8853). U.FL IC2 can inject an external reference through C95 (DNP). Y6 supply is IC14 ADM7160-1.8. The 40 MHz does not go to the FPGA. TCXO output type (CMOS or clipped sine) and pin-1 function UNCONFIRMED (no ECS datasheet read).

## RF front end

- RX path: SMA J14, ESD diode D5, balun T6 (TCM1-63AX+), 18 pF series caps C120/C121, AD9364 RX1A_P/N (M1/M2). TX path: AD9364 TX1A_P/N (M7/M8), 330 nH bias inductors L13/L14 from `+1V3_TX` plus 18 pF C317/C318, balun T4, amplifier U11 PGA-102+, ESD diode D12, SMA J12. Connectivity CONFIRMED-PCB; roles INFERRED from topology.
- **Rev B at board commit `11681ca`** (values from the PCB file and `fab_revb/bom_parts.csv`): C120, C121, C317, C318 are 1 nF (`CC0201KRX7R9BB102`), so the low end of the tuning range is no longer attenuated by 18 pF; L11 (supply choke of U11, 43 nH on rev A), L13 and L14 are 330 nH `LQW18CNR33J00D`; C342 100 nF and C343 1 nF are added from `+1V3_TX` to GND at L14. The software does not use these values: its limits (70 MHz-6 GHz, gain) are those of the AD9364. The gain and level over frequency are not measured.
- No RF switch IC appears in the netlist. U11 has no enable net and is fed from `+3V3_TX` (IC13, always on when +5V is present). So there is no PA enable; TXNRX and ENABLE are the only AD9364 TX/RX state controls. The page-1 notes "verify RX-TX switching" and "verify POWER LABELING" are TOP:21 and TOP:34 and remain OPEN.
- BOM lists three SMA connectors (J12, J13, J14), the schematic and PCB have two (J12, J14).

## PCIe (GTP Quad 216, CONFIRMED-PCB; balls VERIFIED)

| Signal | FPGA ball (function) | Net / path | CM4 pin |
|---|---|---|---|
| RX (FPGA receives) P / N | E4 / E3 (MGTPRXP0_216 / MGTPRXN0_216) | `PCIE_TX_CM4_P/N`, direct, no capacitor on the PeriR board (pcb:2334-2345) | TX pins 122 / 124 |
| TX (FPGA transmits) P / N | H2 / H1 (MGTPTXP0_216 / MGTPTXN0_216) | 0.1 uF series caps C39 (P), C38 (N), then `PCIE_RX_CM4_P/N` (pcb:2854, 2864; pcb:831, 840) | RX pins 116 / 118 |
| REFCLK0 P / N | D6 / D5 (MGTREFCLK0P/N_216) | `PCIE_CLK_P/N`, direct from CM4, no capacitor (pcb:2174, 2184) | CLK pins 110 / 112 |
| PERST# | C17 (bank 15, 3.3 V) | `PCIE_nRST`, no on-board pull | pin 109 (CM4 output) |
| CLKREQ# | C16 (bank 15, 3.3 V) | `PCIE_nREQ`, no on-board pull | pin 102 (CM4 input, internally pulled up) |
| MGTRREF | A6 | R8 100 ohm (pcb:1644, 44200) | |

- Polarity: straight P to P, N to N in both directions. Lanes 1-3 and REFCLK1 unconnected. No WAKE# net. CM4 pin numbers are from the CM4 datasheet pinout (cm4-datasheet.pdf, "Pinout", pp.19-20, via host audit) and agree with the board's pad netlist.
- CM4 datasheet Section 2.3 (pp.6-7): PCIe Gen2 x1 host, module has AC-coupling caps on CLK and TX, RX needs external AC caps, `PCIe_CLK_nREQ` must be connected for the CM4 to output a clock, `PCIe_nRST` should be connected, 90 ohm differential pairs. This matches the board: caps only in the FPGA-to-CM4 direction, none required on CM4-to-FPGA or CLK. The REFCLK signalling standard versus the GTP REFCLK input requirement (UG482) is UNCONFIRMED. The author journal says 85 ohm for RX/TX (journal:191): a PCB-layout issue not a schematic one.
- Consequence to design: `PCIe_CLK_nREQ` is an input to the CM4 that is internally pulled up; low requests the clock. With no pull-down on the board, the FPGA must drive C16 low after configuration. See `docs/known_open_questions.md`.
- Link speed: PG054 pp.18-19 lists Gen2 x1-x4 for the -2 grade (not -2L at 0.9 V) and DS181 v1.27.1 lists PCIe Gen2 GTP jitter specifications; the exact FGTPMAX value for -2/CS is garbled in the text extract (question 24). `pcie-7x/Artix_7_PCIe.md:7-9` warns that some Artix-7 speed grades cannot reach Gen2 on GTP; that concerns -1 parts.

## FT2232HL (U3) Channel A and EEPROM (CONFIRMED-PCB)

| FT pin | Net | FPGA ball | Note |
|---|---|---|---|
| ADBUS0..7 | ADBUS0..7 | G15, F15, G14, F14, H17, H18, F17, E18 | |
| ACBUS0 | `RXF` | A12 | |
| ACBUS1 | `TXF` | A13 | net is named TXF, not TXE |
| ACBUS2 | `RD` | A14 | |
| ACBUS3 | `WR` | C14 | |
| ACBUS4 | `SIWU` | B15 | |
| ACBUS5 | `CLK` | C13 (`IO_L11N_T1_SRCC_15`) | not defined for Async 245 (datasheet, below) |
| ACBUS6 | `OE` | B17 (`IO_L16N_T2_A27_15`) | not defined for Async 245 (datasheet, below) |
| ACBUS7 | NC | | |

- Bank 15 is +3V3 and FT VCCIO and VREGIN are +3V3, so the FIFO bus is voltage-compatible (CONFIRMED-PCB). Channel B pins are all NC except BCBUS7, which is a VBUS-sense divider (R29 4.7 k to VBUS_1, R30 10 k to GND) (pcb:46178, 46187, 45181; INFERRED).
- EEPROM IC3: schematic and PCB value `93C46B_SN`, SOIC-8 footprint `SOIC127P600X175-8N`, supply and ORG on +3V3 (IF:24904, IF:24924, pcb:60898). EECS (pin 63) to CS, EECLK (62) to CLK, EEDATA (61) to DI, DO to DI through R18 2.2 k. BOM:61 lists `93C46B/P`, PDIP-8, "1Kbit 4.5V~5.5V" (VERIFIED).
- FT2232H datasheet v2.9 (`DS_FT2232H.pdf`, text extracted by the main session; section/table numbers are as printed in the extract and the page number of each was not captured):
  - EEPROM: "The EEPROM should be a 16 bit wide configuration such as a Microchip 93LC46B or equivalent capable of a 1 Mbit/s clock rate at VCC = +3.00 V to 3.6 V"; 93C46, 93C56 or 93C66 allowed; programmed in-circuit over USB with FT_PROG (EEPROM Interface text). Table 3.4 (EEPROM interface group): EEDATA is connected directly to the EEPROM data-in and to data-out through 2.2 k, and "pull Data-Out of the EEPROM to VCC via a 10 k resistor for correct operation". So the BOM part (4.5-5.5 V) is outside what FTDI requires (3.0-3.6 V) and a 3.3 V "LC"/"AA"-type 93x46B is needed. ORG (x16) tied to +3V3 matches the 16-bit requirement. The 10 k pull-up is present: R19 (value "10K", pcb:59920) sits between `+3V3` (pad 1, pcb:60040) and net `Net-(IC3-DO)` (pad 2, pcb:60049), alongside R18 (2.2 k) from DO to DI (pcb:45676, pcb:45556) and the IC3 DO pad (pcb:61239). The EEPROM wiring therefore matches Table 3.4; only the part's voltage rating and package are open (VERIFIED, main session).
  - Async 245 FIFO (section 3.1.4.3, Table 3.7 "Channel A and Channel B FT245 Style Asynchronous FIFO Configured Pin Descriptions"): the only signals listed are D[7:0] (ADBUS, pins 24..16), RXF# (pin 26, output), TXE# (27, output), RD# (28, input), WR# (29, input) and SIWU (30, input). "To enter this mode the external EEPROM must be set to make port A or B or both 245 mode. In this mode, data is written or read on the falling edge of the RD# or WR# signals." RXF# and TXE# are tri-stated with an internal 200 k pull-up to VCCIO during reset. SIWU: "Tie this pin to VCCIO if not used."
  - Synchronous 245 FIFO (Table 3.6, channel A only): pin 32 is `CLKOUT` (OUTPUT, 60 MHz clock driven from the chip) and pin 33 is `OE#` (INPUT). The pin-function mode table gives ACBUS5 = CLKOUT and ACBUS6 = OE# under the sync 245 FIFO mode only; the extract does not preserve the exact column alignment, so the entries for ACBUS5/6 in the Async 245 column were not read (shown as "**" in the extract). Conclusion supported by Table 3.7 and Table 3.6: ACBUS5/ACBUS6 have no defined function in Async 245 mode, and the schematic's net names `CLK` and `OE` are the synchronous-mode names. In sync mode pin 32 would be a chip output and pin 33 a chip input; in async mode their behaviour is not specified. Rule for the design: C13 (`CLK`) and B17 (`OE`) are FPGA inputs only, never driven, and not used for timing. The datasheet did not say whether those pins float, drive, or are pulled in async mode (UNCONFIRMED), so the FPGA must not rely on a level on them.
  - The FT2232H datasheet notes for async timing (setup/hold, pulse widths) were not extracted in Phase 0; Phase 4 re-read Table 4.2 with its min/max columns from the PDF (row below, `docs/fpga-design.md` section 11).
- Crystal Y4 12 MHz with C89/C90 27 pF. RESET# pulled to +3V3 by R26 1 k. PWREN# and SUSPEND# NC. USB D+/D- to USB-C J9.
- TN_167 (FIFO basics) and the D2XX guide could not be downloaded (ftdichip.com returns 403 and a Cloudflare check; not bypassed); the owner supplied them, they are in `references/docs/`.

## Clocks

| Part | Frequency | Destination | Evidence | Status |
|---|---|---|---|---|
| Y2 `SG-8018CA 100.0000M-TJHSA0` (Epson), 1.8 V, ST tied to VCC | 100 MHz | `FPGA_CLK` to P14 (`IO_L12P_T1_MRCC_14`, 1.8 V bank, single-ended) | FPGA:7242, FPGA:21242, pcb:21318, pcb:21661, pcb:4064, BOM:39 | CONFIRMED-PCB |
| Y6 TCXO | 40 MHz | AD9364 XTALN only | above | CONFIRMED-PCB |
| Y4 crystal | 12 MHz | FT2232HL | | CONFIRMED-PCB |
| CM4 | 100 MHz PCIe REFCLK (CM4 datasheet pin table) | GTP REFCLK0 D6/D5 | | CONFIRMED (datasheet) |

A 200 MHz IDELAYCTRL reference (`DELAY_REFCLK_FREQUENCY` default 200, `axi_ad9361.v:72`) is not present on the board. It could be derived by an MMCM from the 100 MHz `FPGA_CLK` (INFERRED; DS181 is now available but its MMCM VCO/output limits have not been read yet: Phase 2).

## Power (CONFIRMED-PCB unless noted)

| IC | Rail | Enable / PG | Consumers |
|---|---|---|---|
| U7 TPS62130A | +1V0 | EN = +5V, PG = `1V0_PG` | VCCINT, VCCBRAM, MGTAVCC, VCCBATT |
| U8 TPS62130A | +1V8 | EN = `1V0_PG`, PG = `1V8_PG` | VCCAUX, VCCADC, VCCO_0/14, flash, JTAG, Y2, pull-ups |
| U9 TPS62130A | +1V2 | EN = `1V8_PG` | MGTAVTT |
| U10 TPS62130A | +2V5 | EN = `1V8_PG` | VCCO_34, AD9364 VDD_INTERFACE |
| U12 TPS62130A | +3V3 | EN = `1V8_PG` | VCCO_15, FT2232 VCCIO/VREGIN, IC3, IC14 |
| IC10 ADP1754-1.3 | `+1V3SYNTH` | VIN/EN +1V8, PG `1V3_PG` | AD9364 synthesiser LDO pins |
| IC11 ADP1754-1.3 | `+1V3` | EN +1V8, PG `1V3_PG`, VIN not traced | AD9364 VDDA1P3 RX/TX/BB, VDDD1P3_DIG, VDD_GPO |
| IC14 ADM7160-1.8 | Y6 supply | VIN/EN +3V3 | Y6 |
| IC13 NCP700-3.3 | `+3V3_TX` | IN/EN +5V (always on) | PGA-102+ bias path (INFERRED) |

- Sequence: +1V0, then +1V8, then {+1V2, +2V5, +3V3}. The 1.3 V rails are enabled from +1V8 and are not in this chain. AD9364 symbol has no 1.8 V supply pin.
- PWR sheet text (sch:2522-2561) reads "3.3v AMP", "1.0V,1.8V,1.5V,2.5V,3.3V ZYNQ", "1.3V TRANSCEIVER", "5V". The "1.5V" and "ZYNQ" text is stale (no 1.5 V regulator exists; the +1V2 regulator U9 is not named). Consistent with the open "verify POWER LABELING" note.
- 5 V input assumed from barrel jack J10 (BOM `DC-005-A200`): INFERRED. USB-C versus barrel path not traced. Destination of `1V3_PG` not traced. Sequencing, PG thresholds, current limits need TPS62130A/ADP1754 datasheets (not fetched).

## Status LEDs

- D1-D4: `STAT_LED1..4` (FPGA B9, B10, A9, A10, bank 15 3.3 V) to R9-R12 (1 k) to LED pad 1 = cathode K. LED pad 2 (anode A) is GND. VERIFIED for D1: pad "A_2" is net GND (pcb:12662-12663). With the cathode on the driven side and the anode on GND these LEDs cannot light at any FPGA output level (INFERRED consequence; KiCad symbol sim pins "1=K 2=A", pcb:12558). The schematic orientation on the IF sheet was not read separately.
- D10: `DONE_FPGA` to R37 to anode, cathode GND: wired correctly.
- No transistor or buffer between the FPGA and D1-D4. `PI_PWR_LED` is buffered by U1 `74LVC1G17`.

## Facts from the documents added after the first Phase 0 pass

Text was extracted with small stdlib scripts, so section and page numbers below are as they appear in the extract. PG054 text is partly garbled by its font encoding (de-spaced before reading). Documents present in `references/docs/`: DS180 v2.6.1, DS181 v1.27.1, UG470 v1.17, UG471, UG472, UG475 v1.20, UG477, UG482 v1.9, UG953, PG054 (888 pages), the AD9364 data sheet (`ad9364.pdf`), UG-570, UG-672, UG-673 (Rev 0, the AD9364 reference manual), TN_167, D2XX Programmer's Guide, FT2232H v2.9, CM4 datasheet. Added later: PG194, PG195 and the ECS TCXO datasheet. NOT present: the Epson oscillator datasheet.

| Topic | Fact | Source | Effect |
|---|---|---|---|
| Package GTP count | DS180 Table 5 row for XC7A50T: CSG325 = 4 GTP and 150 HR I/O; CSG324 = 0 GTP and 210 I/O. Footnote: Artix-7 integrated blocks for PCI Express support up to x4 Gen 2. | DS180 v2.6.1, Table 5 (extract lines 490-620; row reads "XC7A50T 2106 021041500170 4250", columns CPG236/CPG238, CSG324, CSG325, FTG256, FGG484) | Closes the spec's CSG325-vs-CSG324 re-confirmation (question 5). |
| PCIe block, speed grade | The 7-series integrated block supports Gen2 x1 to x4 for speed grades -1, -2, -3 and -2L (1.0 V) in the table, and "Artix-7 devices only support x1, x2, and x4"; "Gen2 line rate is not supported for -2L (0.9V)". The column-to-family mapping of the table is not preserved in the extract, but -2 appears in every Gen2 x1-x4 column. Max payload 1024 B for x1-x4. | PG054 pp.18-19 (extract lines 930-1190 of the decoded text) | PeriR's -2 part is covered for Gen2 x1. GTP line-rate limit for -2 still to be checked in DS181 (missing). |
| FPGA configuration time vs PERST# | The endpoint must accept configuration accesses within 100 ms of the end of fundamental reset; PG054's ATX model is FPGA configuration time <= T_PWRVLD + 100 ms (T_PWRVLD 100-500 ms for ATX); multiple PERST# pulses add T_PERSTPERIOD. Their sample failure used a 2 MHz CCLK, success used 50 MHz CCLK. | PG054 pp.427-435 | The CM4 is not an ATX motherboard, so its real PERST# timing is not given (CM4 datasheet extract has none). UG470 Table 1-1: XC7A50T bitstream is 17,536,096 bits. At Master SPI x4 with CCLK 50 MHz that is about 88 ms of shifting time (INFERRED arithmetic, excludes init). The default CCLK is slower, so a `ConfigRate`/x4 setting is needed in Phase 2. |
| Master SPI mode | Master SPI is M[2:0]=001, bus widths x1, x2, x4, CCLK is an output | UG470 v1.17 Table 2-1 | Matches the board straps (M0 high, M1/M2 low). |
| CFGBVS | CFGBVS low selects 1.8/1.5 V configuration I/O in banks 0, 14, 15; VCCO_0 must then be 1.8 V or lower; any I/O pins used for configuration in banks 14 and 15 must be powered at 1.8/1.5 V | UG470 v1.17 "Design Considerations" (extract lines 745-795) | Board: CFGBVS = GND, VCCO_0 = VCCO_14 = +1V8, bank 15 = +3V3. Consistent as long as no configuration I/O sits in bank 15. The flash pins used (D00-D03, FCS_B in bank 14, CCLK in bank 0) are outside bank 15 (CONFIRMED-PCB), so this is consistent (INFERRED check, not an AMD verification). Bank-15 dual-function pins (A16, A17, A18, A24, A27, A28, FOE_B, FWE_B, RS0, RS1) carry user signals and are not used in SPI mode. |
| GTP reference clock | "The reference clock input is to be externally AC coupled." Provide AC coupling between oscillator output and the GTP Quad clock input pins; swing per DS181. | UG482 v1.9 p.25 (Reference Clock Termination) and the oscillator-selection text | CM4 datasheet says the module has AC-coupling capacitors on its PCIe CLK pair, so the board's direct connection is consistent. REFCLK swing/common-mode vs DS181 not yet checked (DS181 is present; its GTP REFCLK table is a Phase 3 read). |
| AD9364 reset | RESETB is active low; low for at least 1 us, then no SPI for at least 1 us; pull RESETB (K5) high with 10 k to VDD_INTERFACE. | UG-673 Rev 0 (RESETB pin description; Pull-up text) | Board: 10 k (R35) to +2V5 = VDD_INTERFACE. Matches. Question 4 polarity closed. |
| AD9364 digital supply | VDD_INTERFACE range 1.2 V to 2.5 V; for LVDS mode supply 1.8 V or 2.5 V. | UG-673 Rev 0 (power domains text) | Board: +2V5. Matches. Absolute maximum VDD_INTERFACE 3.0 V (data sheet, row below). |
| AD9364 reference clock | Without the DCXO, the external reference "needs to be ac-coupled to XTALN (Pin M12)", XTALP (M11) left floating; XTALN input is 10 k parallel 10 pF; the reference may be a "...wave or a CMOS signal" (preceding word cut off in the extract); best performance needs the highest slew rate. | UG-673 Rev 0 (Reference Clock Setup and Operation) | Board feeds Y6 directly to XTALN with no series capacitor (pcb:8853, auditor); the C95 DNP capacitor is on the U.FL injection branch only. DC-coupled drive of XTALN is not covered by UG-673; ECS datasheet needed (question 29). |
| AD9364 data clock | Maximum DATA_CLK rate is 61.44 MHz | UG-673 Rev 0 (data-rate table text, CMOS section) | Bounds the LVDS interface clock. 1R1T figures to be read from the LVDS timing tables in Phase 2. |
| Clock-capable pins | Each I/O bank has four clock-capable input pairs that bring user clocks onto the clock-routing resources (global clock lines, I/O clocks, regional clocks, CMTs); BUFIO/BUFR are driven from them. | UG472 "Clock Routing Resources Overview" (extract lines 1505-1535, 2890-2896) | Confirms the AMD package file: DATA_CLK on `IO_L9` DQS is not one of them. UG472 text does not describe a fabric-routed IBUF-to-BUFG fallback in the extract, so how Vivado treats it stays UNCONFIRMED (question 18). |
| FT245 async timing | Table 4.2 "Asynchronous FIFO Timings (based on standard drive level outputs)": t1 RD# inactive to RXF# 1-14 ns; t2 RXF# inactive after RD# cycle 49 ns; t3 RD# to DATA 1-14 ns; t4 RD# active pulse width 30 ns; t5 RD# active after RXF# 0 ns; t6 WR# active to TXE# inactive 1-14 ns; t7 TXE# inactive after WR# cycle 49 ns; t8 DATA to WR# active setup 5 ns; t9 DATA hold after WR# active 5 ns; t10 WR# active pulse width 30 ns; t11 WR# active after TXE# 0 ns. Phase 4 re-read the PDF: t1, t3, t6 are 1-14 ns (min-max); t2, t4, t7, t8, t9, t10 are minimums; t5, t11 are 0 ns minimums. | `DS_FT2232H.pdf` v2.9 Table 4.2 and Figures 4.5, 4.6 | Used by `perir_ft245` (Phase 4). |
| FT2232H throughput | Feature list: "USB to parallel FIFO transfer data rate up to 8 Mbyte/Sec"; single-channel synchronous FIFO up to 40 Mbytes/s. | FT2232H datasheet v2.9 features (extract lines 98-115) | Async 245 upper bound for USB streaming is about 8 MB/s (2 MS/s at 4 B/sample, 4 MS/s at 2 B/sample). |
| D2XX | Guide present for the host layer; not yet read in detail. | D2XX_Programmers_Guide.pdf | Phase 5. |
| LVDS_25 FPGA side | LVDS_25 is only available in HR banks and needs VCCO = 2.5 V for outputs and for inputs with DIFF_TERM = TRUE (internal 100 ohm termination). DIFF_TERM is inputs only. DS181 Table 11: VCCO 2.375 / 2.500 / 2.625 V; VOH 1.675 V and VOL 0.700 V (min/max column not preserved in the extract). Differential inputs for LVDS_25 may sit in banks with a different VCCO than outputs require. | UG471 "LVDS and LVDS_25" and DIFF_TERM text (extract lines 8141-8200, 16480-16515); DS181 v1.27.1 Table 11 (lines 2134-2200) | Bank 34 is an HR bank at +2V5: valid for LVDS_25 in and out. Phase 2 XDC must set `IOSTANDARD LVDS_25` and `DIFF_TERM TRUE` on the AD9364-to-FPGA pairs (RX data, RX frame, DATA_CLK). |
| AD9364 LVDS side | Absolute maximum: VDD_INTERFACE -0.3 V to +3.0 V; logic inputs/outputs to VDD_INTERFACE + 0.3 V. LVDS inputs: input voltage range 825-1575 mV, differential threshold +/-100 mV, 100 ohm internal differential input impedance. LVDS DATA_CLK period 4.069 ns (245.76 MHz), pulse width 45-55 %. | AD9364 data sheet (`ad9364.pdf`) Table 11 and "Digital Specifications (LVDS)", "Digital Data Timing (LVDS)" (extract lines 17516-17560, 2928-3010, 4255-4330) | +2V5 is within the absolute maximum. FPGA VOH 1.675 V is 100 mV above AD9364's stated input range (1.575 V); nominal LVDS levels sit well inside it. Worst-case compatibility is an engineering check left open (question 31). The AD9364's LVDS inputs (FPGA TX data/frame/FB_CLK) have a 100 ohm internal differential termination and the FPGA LVDS_25 transmitter needs no external termination (UG471); the FPGA's LVDS inputs (AD9364 RX data/frame/DATA_CLK) rely on the FPGA's internal DIFF_TERM since no external resistors were reported on the board. |
| GTP data rate | DS181 v1.27.1 "GTP Transceiver Performance" table (table number not captured in the extract) gives FGTPMAX per speed grade and package type; the digit string in the extract is "6 6.25 6.6 6.25 3.75 3.75 3.75 3.75" and the column assignment is not recoverable. The PCI Express protocol characteristics list Gen1 and Gen2 jitter for the GTP, and Table 64 lists the PCIe user/pipe clock maximum 250 MHz for -2. PG054 lists Gen2 for -2. | DS181 lines 10076-10180, 10828-10990 | Gen2 (5.0 Gb/s) on the -2 CSG325 part is supported by PG054 and DS181's PCIe tables; the exact FGTPMAX figure for -2/CS is UNCONFIRMED (extract garbled; view page 52 of the PDF). |
| UG-672 and UG953 | UG-672 (AD9364 register map) and UG953 (7-series libraries) are present. | files | Phase 1/2: SPI register definitions and primitive port lists. |
| FPGA resources | XC7A50T: 52,160 logic cells, 8,150 slices, 600 Kb distributed RAM, 120 DSP slices, 150 x 18 Kb / 75 x 36 Kb block RAM = 2,700 Kb (about 337 KB), 5 CMTs (each one MMCM + one PLL), 1 PCIe block, 4 GTP. | DS180 v2.6.1 Artix-7 device table (extract line 478) and Table 5 | Sets the FIFO/buffer budget in `docs/architecture.md` section 4.1. |
| AD9361/AD9364 clock limits (driver constants) | `MIN_BBPLL_FREQ` 715 MHz, `MAX_BBPLL_FREQ` 1430 MHz, `MIN_ADC_CLK` = 715 MHz / max BBPLL divider (comment "11.17MHz"), `MAX_ADC_CLK` 640 MHz | ADI no-OS driver as embedded in FreeSRP, `freesrp-gw/src/microblaze/src/ad9364/ad9361.h:2821-2827` (old ADI copy). **Current no-OS `2023_R2`** (`drivers/rf-transceiver/ad9361/ad9361.h:2823-2836`): same BBPLL limits, but `MIN_ADC_CLK` is 25 MHz (the 11.17 MHz formula is commented out, ADI comment: ADC output data rate 25-640 MHz), `MAX_ADC_CLK` 640 MHz, `MAX_BASEBAND_RATE` 61.44 MHz | Bounds the minimum AD9364 sample rate together with the decimation chain (question 41). |

## Conflicts, resolved by source order

| Topic | Other source says | Schematic/BOM says | Resolution |
|---|---|---|---|
| FPGA I/O banks | README: banks 14/15 are LVCMOS18 | bank 14 +1V8, bank 15 +3V3 | schematic wins. Journal says bank 15 was later changed to 3.3 V. |
| CTRL_IN/OUT | journal: "global bus" | unconnected | schematic wins |
| PCIe pair impedance | CM4 datasheet: 90 ohm | journal: 85 ohm | layout matter, not changed here. |
| EEPROM | BOM: 93C46B/P PDIP-8 4.5-5.5 V | schematic: 93C46B_SN SOIC-8 on +3V3 | OPEN, see questions. |
| BOM vs schematic misc | | J1, J13, R7, FB2/FB3, J7, DNP parts, LEDs, test points | listed in `known_open_questions.md` |

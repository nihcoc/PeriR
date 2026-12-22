# Board revision review (rev A -> rev B checklist)

Status: review of the rev A design as committed in `perir-main` (`references/repositories/perir-main/HARDWARE/`, commit pinned in `references/manifest.lock.json`), done 2026-11-01. The owner has decided to revise the board (2026-11-01); this list is the input for that revision.

**Method.** Every pad of `PeriSDR.kicad_pcb` (KiCad 10, 1,627 pads) was extracted with its net and pin function, and the connectivity was checked against the vendor documents in `references/docs/`: AMD UG470 (configuration), UG472 (clocking), UG482 (GTP), the package file `xc7a50tcsg325pkg.txt`; the AD9364 data sheet Rev. C, UG-672 and UG-673; the FT2232H data sheet v2.9; the CM4 data sheet. This is a **connectivity review only**: layout (impedance, length matching, decoupling placement, stack-up), RF matching and thermal design were not reviewed. Items marked *VERIFY* depend on a part data sheet that is not in `references/` (PGA-102+, TPS62130A, MT25QU128, TCM1-63AX+, ECS-TXO-32CSMV). Pad references below are `ref.pad`.

**Addendum 2026-11-11.** Section 7 adds an impedance and length-matching review of the newer board file `PeriR - BoardFiles/PeriSDR.kicad_pcb` (saved 2026-09-26; pad-to-net identical to the `perir-main` copy) against the JLC06161H-3313A stack-up the owner has chosen (items B21-B28).

## 1. Must fix

| # | Finding | Evidence | Fix |
|---|---|---|---|
| B1 | AD9364 `DATA_CLK` is on a non-clock-capable pair (Q18). Using it needs `CLOCK_DEDICATED_ROUTE FALSE`, which UG472 describes as "longer, uncompensated delays". | `U2.N1/P1` = `IO_L9P/N_T1_DQS_34` (package file: no MRCC/SRCC) | Swap `AD_DATA_CLK` with `AD_RX_D0` at the FPGA: N1/P1 <-> P4/P3 (`IO_L12P/N_T1_MRCC_34`). Same bank and byte group T1; data pins do not need a clock-capable pair. |
| B2 | FT2232H `TEST` (pin 13) is unconnected. | `U3.13` net `unconnected-(U3-TEST-Pad13)`; FT2232H data sheet pin table: "IC test pin - for normal operation should be connected to GND" | Connect pin 13 to GND. |
| B3 | Every LED except D10 (DONE) has its anode on GND and its cathode on the series resistor, so none can light (extends Q19). D14 additionally sits at 5 V reverse bias through 1 kOhm. | D1-D4 (FPGA `STAT_LED1-4`), D6-D9 (CM4 GPIO6/13/19/26 via R13-R16), D11 (`PI_LED_nPWR` via U1 and R23), D13 (`Pi_nLED_Activity` via R22), D14 (+5V via R36): pad `A_2` = GND in each case; D10 has `K_1` = GND | Turn the LEDs round. For the CM4 active-low outputs (`Pi_nLED_Activity`, `PI_LED_nPWR`) re-derive the topology from the CM4 data sheet (LED anode to 3.3 V through the resistor, cathode to the pin, or keep the U1 buffer with the correct sense). |
| B4 | QSPI flash D02 (`W#/DQ2`) and D03 (`DQ3/HOLD#`) have no pull-ups. | `/FPGA/FLS_DQ2` = `U2.J15`, `IC1.9` only; `/FPGA/FLS_DQ3` = `U2.J16`, `IC1.1` only. UG470 (D[00-31] pin description): "For SPI x4: Connect D02 ... and connect to an external 4.7kohm pull-up resistor to VCCO_14", same for D03 | Add 4.7 kOhm to +1V8 (VCCO_14) on both. |
| B5 | TX amplifier U11 (PGA-102+) has no DC blocking: its output and the 3.3 V bias choke L11 connect straight to the TX SMA, and its input connects straight to balun T4. *VERIFY* against the Mini-Circuits application circuit. | `Net-(D12-Pad2)` = `U11.3`, `J12.1`, `L11.2` (L11 to `+3V3_TX`), `D12.2`; `Net-(T4-Pad3)` = `T4.3`, `U11.1` | Series DC-block capacitors at the amplifier input and output, bias choke on the amplifier side of the output cap. Also check the T4/T6 pin numbering against the TCM1-63AX+ drawing: pins 1 and 5 are unconnected on both baluns. |
| B6 | TCXO Y6 drives AD9364 `XTALN` DC-coupled (Q29). The DNP C95 to the MHF connector IC2 leaves a stub on that net. | `Net-(U4B-XTALN)` = `U4.M12`, `Y6.3`, `C95.2` (DNP; `C95.1` = `Net-(IC2-SIGNAL)`); UG-673 Reference Clock Setup: an external reference needs to be AC-coupled | Series capacitor Y6 -> XTALN; make the external-reference option a proper selectable path (for example a 0 Ohm/cap pair) rather than a DNP stub. |

## 2. Should fix

| # | Finding | Evidence | Fix |
|---|---|---|---|
| B7 | The CM4 and the FPGA share only the PCIe link. If a bad bitstream is written to flash, PCIe disappears and only the J1 JTAG header can recover the board. | CM4 connector H1: no GPIO reaches the FPGA (`PCIE_*` only); FT2232H channel B (`BDBUS0-7`, `BCBUS0-6`) unconnected | Use FT2232H **channel B as JTAG** (MPSSE): BDBUS0-3 -> TCK/TDI/TDO/TMS through a 3.3 V <-> 1.8 V level shifter (JTAG is in bank 0, VCCO_0 = 1.8 V), so the same USB cable programs the FPGA (openFPGALoader). FTDI's self-powered example assumes channel B is not MPSSE because it uses BCBUS7 for VBUS sense, so keep VBUS sense compatible with that (check the FT_PROG option). Optionally add level-shifted CM4 GPIOs to `PROGRAM_B`/`INIT_B`/`DONE`. |
| B8 | J1 JTAG header pinout is not a standard one: 1 GND, 2 +1V8, 5 GND, 6 TCK, 7 TDO, 8 TMS, 10 TDI, 3/4/9 NC. It matches neither the Altera nor the ARM 10-pin layout (BOM also lists J1 as a jumper, Q30). | `J1.*` | Confirm the cable, or use a standard Xilinx/Digilent JTAG header. |
| B9 | `PCIE_nREQ` is driven only by the FPGA (Q22); the CM4 provides REFCLK only while it is low and pulls it up internally. | `PCIE_nREQ` = `U2.C16`, `H1.102`; CM4 data sheet pin 102 | Add a pull-down (or a 0 Ohm option to GND) so REFCLK does not depend on the bitstream. |
| B10 | AD9364 `AUXADC` is unconnected. | `U4.L5` unconnected; data sheet pin L5: "If this pin is unused, tie it to ground" | Tie to GND (or route to the FPGA/test point if wanted). |
| B11 | AD9364 `CTRL_IN0-3` float (Q21); `CTRL_OUT0-7` unused. | nets `AD_CI0-3` have only the U4 pad | Route `CTRL_IN0-3` to spare bank-34 pins (for example N2, the free half of the `L11` SRCC pair) so the FPGA can drive them (manual gain/attenuation pin control) or hold them at a defined level. |
| B12 | No input protection: the barrel jack feeds +5V directly, which also supplies the CM4, every regulator, USB-A VBUS and HDMI 5 V. | `+5V` = `J10.1`, `H1.77-87`, `J7.1`, `J5.18`, regulator inputs | Reverse-polarity protection, fuse or eFuse, TVS. |
| B13 | All five TPS62130A buck converters have `FSW` tied to their own `PG`. *VERIFY*: if FSW selects 2.5 MHz (low) / 1.25 MHz (high), each converter changes frequency at the moment its output reaches regulation. | `U7.7`/`U7.4` on `1V0_PG`; `U8.7`/`U8.4` on `1V8_PG`; U9, U10, U12 `FSW` = `PG` with 100 kOhm pull-ups | Tie FSW to a fixed level chosen for the 2.2 uH inductors; keep PG for sequencing only. |
| B14 | TX amplifier supply is always on and there is no RF switch (Q28). | IC13 `EN_3` = +5V | Optionally put IC13 `EN` under FPGA control. |

## 3. Minor

| # | Finding | Evidence | Fix |
|---|---|---|---|
| B15 | `VCCBATT` is on +1V0. | `U2.E11` on `+1V0`; UG470: "If the key memory is not used, the user should tie this pin to VCCAUX or GND" | Tie to GND (or VCCAUX). |
| B16 | Flash `RESET#` (pin 3) floats; `FCS_B` has no external pull-up. *VERIFY* in the MT25QU128 data sheet whether RESET# has an internal pull-up. | `IC1.3` unconnected; `/FPGA/FLS_CS` = `U2.L15`, `IC1.7` only | Pull-ups to +1V8 on both. |
| B17 | USB-C D+/D- have no ESD protection; the USB-C shell is not connected; USB-A VBUS and HDMI 5 V are not current-limited. | `/Interfaces/DP`, `/Interfaces/DN` = `J9`, `U3` only; `J9.SH` no net; `J7.1`, `J5.18` on `+5V` | ESD array on D+/D-, shell to GND through an RC or directly, load switches or polyfuses on USB-A and HDMI 5 V. |
| B18 | XADC `VP`/`VN` float. | `U2.K10`, `U2.L9` unconnected (UG480 not in `references/`) | Tie to `GNDADC` if the XADC external input is unused. |
| B19 | AD9364 `CLK_OUT` is on a non-clock-capable pin (R5, `IO_L21P_T3_DQS_34`). | `AD_CLK_OUT` | Move to a clock-capable pin if it may ever clock FPGA logic. |
| B20 | BOM vs schematic mismatches (Q30) and EEPROM part choice (Q1) remain. | `known_open_questions.md` | Resolve in the rev B BOM. |

## 4. Checked and consistent with the vendor documents

- Power sequencing: +1V0 (VCCINT, VCCBRAM, MGTAVCC) enables +1V8 (VCCAUX, VCCO_0/14) through `1V0_PG`; `1V8_PG` then enables +1V2 (MGTAVTT), +2V5 (VCCO_34, AD9364 `VDD_INTERFACE`) and +3V3 (VCCO_15).
- TPS62130A feedback dividers (0.8 V reference): +1V0 51k/200k, +1V8 200k/160k, +1V2 100k/200k, +2V5 150k/70.6k, +3V3 100k/32k all give the nominal output.
- PCIe: FPGA TX -> C38/C39 (0.1 uF) -> CM4 RX; CM4 TX and REFCLK go direct because the CM4 carries those AC-coupling capacitors (CM4 data sheet, PCIe section and pins 110-124). `MGTRREF` has 100 Ohm to MGTAVTT (R8). Unused GTP RX lanes are grounded.
- Configuration: M[2:0] = 001 (Master SPI), `CFGBVS` = GND with VCCO_0 = 1.8 V, `PUDC_B` 1 kOhm to VCCO_14 (UG470 allows <= 1 kOhm), `INIT_B` and `PROGRAM_B` 4.7 kOhm pull-ups, `DONE` 330 Ohm pull-up and LED D10 the right way round. 1.8 V flash and 1.8 V 100 MHz oscillator on bank 14.
- AD9364: RBIAS 14.3 kOhm 1% (R34); `RX_VCO_LDO_OUT`/`TX_VCO_LDO_OUT` tied to the VCO supply pins with 1 Ohm + 1 uF to ground (R31/C91, R32/C97) as the data sheet asks; unused TXB tied to 1.3 V; `TX_EXT_LO_IN`, `RX_EXT_LO_IN`, `TX_MON`, `TEST/ENABLE`, RXB, RXC grounded; `XTALP` open with an external reference; `RESETB` 10 kOhm pull-up to 2.5 V; `VDD_GPO` on 1.3 V.
- FT2232H: VCORE from its own regulator (VREGOUT), 12 kOhm REF, ferrite-filtered VPHY/VPLL, `RESET#` pulled up, VBUS sense on BCBUS7 through 4.7k/10k matching FTDI's self-powered example 1 (the EEPROM must select "suspend on DBUS7 low", to go into the USB guide), 93C46 EEPROM wiring per Q37.
- USB-C: 5.1 kOhm on CC1 and CC2; VBUS is not connected to the board's +5V (no back-feed into the PC).
- CM4: `USB_OTG_ID` grounded through 2.2 kOhm (host mode for the USB-A port); HDMI0 hot-plug, CEC and DDC go direct (5 V tolerant per CM4 data sheet); the 22-pin DSI connector J6 matches the Raspberry Pi display pinout; `EEPROM_nWP` left floating as the data sheet recommends.

## 5. Proposed pins for rev B

(B11 was solved differently on the PCB, see the December status in section 8: only `CTRL_IN2` goes to the FPGA, on J6.) B11 and B14 need new FPGA pins. The design proposes: `CTRL_IN0-3` on N2, N4, L2, P5 (bank 34, `LVCMOS25`), `TX_PA_EN` on D9 (bank 15, `LVCMOS33`, with an external pull-down). Full table: `docs/interface_map.md` section 8.

## 6. Consequences for the design documents

- With B1 fixed, Q18 needs no special clocking: ADI's `IBUFGDS` + `BUFG` path is used as is.
- The microSD slot J2 is wired to the CM4 SD pins, which only works with a **CM4 Lite** (no eMMC). The owner has one; it boots from the card in J2. For that `SD_PWR_ON` needs a pull-up (CM4 data sheet section 2.11), which is R145 since PCB step 34. Setting up the card: `docs/guides/install.md`. Flashing an eMMC CM4 through `nRPIBOOT` would need the CM4 USB port in device mode, which the USB-A host port with a grounded ID pin does not provide.
- The display is an HDMI monitor on J5 (owner 2026-12-22, Q48). Checked at `11681ca`: all four TMDS pairs with their polarity, CEC, DDC and hot-plug go straight from the CM4's HDMI0 pins to the matching connector pins; pull-ups, the hot-plug pull-down and ESD parts for the control lines are on the CM4 (data sheet pin table); 5 V comes through F1. The TMDS pairs have no ESD part, as on the Raspberry Pi 4. The DSI connector J6 stays unused.
- B7 (FT2232H channel B as JTAG) would add an FPGA programming path to the USB guide (Section 23).

## 7. Impedance and length matching (JLC06161H-3313A, added 2026-11-11)

**Scope and method.** The owner will order rev B on JLC's **JLC06161H-3313A** 6-layer, 1.6 mm stack-up and asked for (a) the impedance of the AD9364 TX lines on layer 3, (b) the correct trace widths for that stack-up and (c) length/timing matching per the manufacturers' rules. Every track, arc and via of `PeriSDR.kicad_pcb` was extracted. Lengths are track length plus via barrel height between the layers actually used (pad-internal length not included). Impedance comes from a 2-D finite-difference quasi-static field solver on the exact cross-sections (rectangular traces, no etch trapezoid; solder mask 3.8, JLC coating 1.2 mil over laminate and 0.6 mil over copper). It agrees with closed-form results to 0.5 % (stripline, Cohn) and 1.7 % (microstrip, Hammerstad-Jensen), so treat the numbers as **+/-2 %, INFERRED**, not a JLC quotation. JLC's own calculator (https://jlcpcb.com/pcb-impedance-calculator) is the final authority when ordering. JLC builds controlled impedance to +/-10 %.

### 7.1 Stack-up (FACT: JLC impedance page, JLC06161H-3313A)

| Layer (KiCad) | Copper | Dielectric below it | Use on rev A |
|---|---|---|---|
| L1 `F.Cu` | 1 oz, 0.035 mm | 3313 prepreg 0.0994 mm, Dk 4.1 | signals, ref L2 |
| L2 `In1.Cu` | 0.5 oz, 0.0152 mm | core 0.55 mm, Dk 4.6 | solid GND (no tracks) |
| L3 `In2.Cu` | 0.5 oz | 2116 prepreg 0.1088 mm, **Dk 4.16** | AD9364 TX LVDS bus, misc. |
| L4 `In3.Cu` | 0.5 oz | core 0.55 mm, Dk 4.6 | **split power plane** (12 islands) |
| L5 `In4.Cu` | 0.5 oz | 3313 prepreg 0.0994 mm, Dk 4.1 | GND, **with 22 signal nets routed on it** |
| L6 `B.Cu` | 1 oz | - | AD9364 RX LVDS bus, USB, signals, ref L5 |

KiCad Board Setup already has these thicknesses. Two corrections: `dielectric 3` (L3-L4) has epsilon_r **4.4, JLC says 4.16 for 2116**; `dielectric 4` is labelled prepreg but is a core (cosmetic). Propagation delay: L3 stripline about **6.9 ps/mm** (e_eff 4.32), L1/L6 microstrip about **5.8 ps/mm** (e_eff 3.06).

### 7.2 Vendor rules used (FACT)

| Interface | Target | Matching rule | Source |
|---|---|---|---|
| AD9364 LVDS (TX, RX, clocks, frames) | 100 Ohm differential (ADI eval board: 100 Ohm +/-10 % on the inner digital layers) | "keep differential traces close together and at equal lengths", total < 12 in | UG-673 LVDS section and Fig. 81 |
| AD9364 TX bus timing | setup to FB_CLK tSTX 1 ns, hold tHTX 0 ns; DATA_CLK min period 4.069 ns (245.76 MHz) | - | AD9364 data sheet, LVDS timing |
| AD9364 RF lines | solid ground reference; "None of the critical traces should run over a section of the reference plane that is discontinuous" | P/N of a balanced line equal | UG-673 RF transmission line layout |
| PCIe (CM4) | 90 Ohm differential | P/N within 0.1 mm; no pair-to-pair matching needed | CM4 data sheet 2.x PCIe |
| USB 2.0 (CM4) | 90 Ohm differential | P/N within 0.15 mm | CM4 data sheet |
| HDMI, DSI (CM4) | 100 Ohm differential | P/N within 0.15 mm; HDMI pair-to-pair within 25 mm | CM4 data sheet 2.6, 2.8, 4.1 |

Timing budget for the TX bus (INFERRED from the data sheet numbers): at 245.76 MHz DDR one bit is 2.035 ns, and the AD9364 needs 1 ns setup + 0 ns hold, leaving about 1 ns for FPGA output skew, jitter and board skew. Artix-7 HR banks have no ODELAY, so per-bit skew cannot be trimmed in the FPGA; the AD9364 FB_CLK/data delay registers only shift the whole bus. Rule chosen for rev B: **P/N within 0.1 mm** (0.7 ps), **every TX pair within +/-0.5 mm of FB_CLK** and **every RX pair within +/-0.5 mm of DATA_CLK** (about 3.5 ps). These are tighter than the budget needs, and rev A already meets them except where listed below.

### 7.3 Measured rev A values

Impedance of the geometries actually on the board (Zdiff, JLC Dk values):

| Where | Width / gap (mm) | Zdiff | Target | Verdict |
|---|---|---|---|---|
| L3 TX LVDS, over a continuous L4 | 0.1016 / 0.2032 | 103.4 Ohm | 100 | OK (+3 %) |
| L3 TX LVDS, tight sections (2-10 mm per pair) | 0.1016 / 0.1139 | 93.4 Ohm | 100 | -7 %, inconsistent |
| L3 TX LVDS, where L4 has a gap | 0.1016 / 0.2032 | **126 Ohm** | 100 | **+26 %, fails** |
| L6 RX LVDS / L1 HDMI, DSI | 0.1148 / 0.2032 | 104.0 Ohm | 100 | OK |
| same, tight sections | 0.1148 / 0.110 | 91.5 Ohm | 100 | -9 %, inconsistent |
| L6 RX LVDS where L5 is cut | 0.1148 / 0.2032 | **137 Ohm** | 100 | **+37 %, fails** |
| L1 PCIe TX/RX/CLK | 0.1509 / 0.2032 | 92.2 Ohm | 90 | OK |
| L6 CM4 USB2 (to USB-A) | 0.1422 / 0.3103 | 99.7 Ohm | 90 | +11 %, out of tolerance |
| L1 USB-C D+/D- (FT2232H) | 0.200 / 0.250 | 82.3 Ohm | 90 | -9 %, marginal |
| L1 AD9364 TX1A RF pair | 0.1148 / 0.3352 | 110 Ohm | set by the balun match | see B25 |

Lengths (track + via, mm):

| Group | P/N skew | Pair-to-pair | Verdict |
|---|---|---|---|
| TX D0-D5, TX_FRAME (L3) | <= 0.16 | 37.48-37.76 | OK |
| **FB_CLK (L3)** | **P 37.77, N 40.58: 2.81 mm (about 19 ps)** | P within 0.3 of the bus | **fails** |
| RX D0-D5 (L6), DATA_CLK | <= 0.11 | 37.41-37.78 | OK |
| RX_FRAME | 0.20 | in range | slightly over 0.1 |
| PCIe TX (FPGA -> caps -> CM4) | 0.78 on the FPGA-to-cap stub (P 3.39, N 2.61), 0.43 end to end | n/a | **fails 0.1 mm** |
| PCIe RX (`PCIE_RX_CM4`) | 0.36 | n/a | **fails 0.1 mm** |
| PCIe CLK | 0.01 | n/a | OK |
| HDMI (4 pairs) | 0.00 | 24.84-24.91 | OK |
| DSI (5 pairs) | <= 0.09 | 30.53-30.74 | OK |
| CM4 USB2 | 0.01 | n/a | OK |
| USB-C D+/D- | **0.93** (DP 24.69, DN 25.62) | n/a | fails 0.15 mm |
| **AD9364 TX1A RF** | **P 16.45, N 13.65: 2.80 mm** | n/a | **fails** |
| AD9364 RX1A RF | 0.01 | n/a | OK |

### 7.4 Rev B items

| # | Finding | Evidence | Fix |
|---|---|---|---|
| B21 | **Must fix.** The TX LVDS bus on L3 is 0.109 mm above L4, which is a split power plane, and only 0.55 mm below the L2 ground. Each TX line runs over 5-8 different L4 islands (+1V0, +1V3, +2V5, +1V2, +1V3SYNTH, +5V and gaps) and crosses a plane edge 23-30 times in 35 mm. Over a gap the impedance jumps from 103 to 126 Ohm, and the return current has no continuous path. This is the TX impedance problem the owner suspected. | L4 fill nets sampled every 0.05 mm along each TX segment; UG-673 asks for unbroken reference planes and puts its digital layers between ground planes | Give L3 a ground reference on L4: at least a solid GND pour on L4 covering the whole U2-to-U4 TX corridor plus 1 mm each side, stitched to L2/L5 with GND vias along both edges, with the power islands moved out of that corridor. Cleaner alternative: L4 all GND, with the power islands moved to L3 copper pours outside the routing channels. |
| B22 | **Must fix.** L5 is the reference for the L6 RX LVDS bus but carries 22 signal nets (AD_SPI_*, AD_CLK_OUT, AD_ENABLE, AD_EN_AGC, AD_RESET, AD_SYNC_IN, AD_TXNRX, a +2V5 trace, JTAG, PG lines). They cut it right under the RX bus: up to 6.7 mm of RX_D5_P has no plane under it, and Zdiff there is about 137 Ohm. | L5 fill sampled along the RX segments; tracks on `In4.Cu` | No tracks on L5 under or near the RX bus. Move those nets to L3 (outside the TX corridor) or L1. |
| B23 | **Must fix.** FB_CLK P/N differ by 2.81 mm (19 ps). The TX data pairs are matched to 0.16 mm. | `AD_FB_CLK_P` 37.77 mm, `_N` 40.58 mm | Match FB_CLK P/N within 0.1 mm, then keep every TX pair within +/-0.5 mm of FB_CLK. |
| B24 | **Should fix.** Trace widths do not match the stack-up exactly, and several pairs switch between gap 0.2032 and about 0.11 mm along their length (impedance steps of 10-12 Ohm). | Tables in 7.3 | Use one geometry per net class (table 7.5); do not tighten the gap through fan-out except inside the BGA escape (keep that under 1 mm). |
| B25 | **Must fix.** AD9364 TX1A_P and TX1A_N to the balun differ by 2.80 mm. At e_eff 3.1 that is about 14 degrees of phase imbalance at 2.4 GHz and about 36 degrees at 6 GHz, which degrades output power, LO and image rejection. | `/Transceiver/TX1A_P` 16.45 mm, `_N` 13.65 mm; RX1A is matched to 0.01 mm | Route TX1A P/N symmetric and equal (within 0.1 mm) and as short as possible (UG-673). Choose the line impedance with the B5 match network: the TCM1-63AX+ balanced port and the AD9364 TX load (UG-673 Tx output section). *VERIFY* the balun data sheet. |
| B26 | **Should fix.** PCIe intra-pair skew exceeds the CM4 rule: TX end to end 0.43 mm (the FPGA-to-cap stub alone 0.78 mm), RX 0.36 mm. | `Net-(U2C-MGTPTXP0_216)` 3.39 vs `N` 2.61; `PCIE_RX_CM4_P/N` 88.77/89.12 | Match each PCIe pair within 0.1 mm, compensating near the mismatch (at the cap or pin end). |
| B27 | **Should fix.** USB-C D+/D- to the FT2232H: 82 Ohm (target 90) and 0.93 mm P/N skew. CM4 USB2 to the USB-A port: 99.7 Ohm. | widths 0.20/0.25 and 0.1422/0.3103 | 90 Ohm geometry from table 7.5; USB-C P/N within 0.15 mm. |
| B28 | **Minor.** KiCad project: the patterns `AD_TX_D4*` and `AD_TX_D5*` put those nets in the `AD_RX_D4`/`AD_RX_D5` classes, and no net class carries width or gap values (all inherit Default 0.2/0.25), so DRC cannot enforce impedance. L3-L4 Dk is 4.4 in Board Setup (JLC 4.16). | `PeriSDR.kicad_pro` net_settings | Fix the two patterns. Put table 7.5 into the net classes (track width, diff-pair width and gap). Set `dielectric 3` epsilon_r 4.16 and mark `dielectric 4` as core. Add length-tuning rules (P/N skew and group match) as KiCad custom DRC rules. |

### 7.5 Geometry for JLC06161H-3313A (INFERRED, field solver +/-2 %)

| Layer | Use | Width | Gap | Result |
|---|---|---|---|---|
| L3 (ref L2 GND + L4 GND per B21) | 100 Ohm diff (AD9364 TX LVDS) | **0.110 mm (4.33 mil)** | 0.2032 mm (8 mil) | 100.0 Ohm |
| L3 | 100 Ohm diff, tighter | 0.0775 mm (3.05 mil) | 0.1016 mm | 98.7 Ohm; below JLC 3.5 mil minimum, **do not use** |
| L3 | 50 Ohm single-ended | 0.140 mm (5.5 mil) | - | 49.9 Ohm |
| L1 / L6 | 100 Ohm diff (RX LVDS, HDMI, DSI) | **0.125 mm (4.92 mil)** | 0.2032 mm | 100.0 Ohm |
| L1 / L6 | 100 Ohm diff, tighter | 0.100 mm (3.94 mil) | 0.127 mm (5 mil) | 98.9 Ohm |
| L1 / L6 | 90 Ohm diff (PCIe, USB) | **0.160 mm (6.3 mil)** | 0.2032 mm | 89.9 Ohm |
| L1 / L6 | 90 Ohm diff, tighter | 0.130 mm (5.1 mil) | 0.127 mm | 89.9 Ohm |
| L1 / L6 | 50 Ohm single-ended (RF to SMA, TCXO) | **0.1575 mm (6.2 mil)** | - | 49.7 Ohm |

The L3 numbers assume B21 is done (GND on L4 under the bus). If L4 stays a power plane there, the width is the same while the plane is continuous, but every gap still adds the 126 Ohm step. The single-ended RF nets at J12/J14 and the balun single-ended pins have no tracks in the file (they connect through copper shapes or abutting pads), so they were not measured. Check them against the 0.1575 mm line, or a grounded coplanar line from JLC's calculator, when they are re-drawn for B5/B6.

## 8. Owner decisions for the rev B work (2026-11-11)

Rev B is edited in `PeriR - BoardFiles/` (top-level `PeriSDR.kicad_*`; its own git repository, rev A baseline commit `0c27225`). KiCad 10.0.8 `kicad-cli` is used for ERC/DRC.

| Item | Decision (owner) |
|---|---|
| Scope | The agent attempts all of it: schematic, PCB sync, placement, planes, routing and length matching, checked with DRC. The owner reviews the result in KiCad. |
| B7 | **Not done.** FT2232H channel B stays unused; the JTAG header is the only recovery path. |
| B8 | **J1 stays as it is** (2x5, current pinout). |
| B12 | **eFuse IC** on the 5 V input, sized for about **5.5 A**. |
| B6 | Keep IC2 (external reference); TCXO and IC2 each reach `XTALN` through their own 0 Ohm/capacitor position. |
| B17 | ESD array on USB-C D+/D-, USB-C shell to GND through 1 MOhm in parallel with 4.7 nF, current-limited switch on USB-A VBUS, polyfuse on HDMI 5 V. |
| Datasheets | The agent may download the missing data sheets into `references/docs/`. |

Defaults taken where the owner was not asked (change on request): B3 LED topology per the CM4 data sheet; B13 `FSW` level per the TPS62130A data sheet; B10 `AUXADC` to GND; B15 `VCCBATT` to GND; B16 pull-ups on flash `RESET#` and `FCS_B`; B18 XADC `VP`/`VN` to `GNDADC`; B19 `CLK_OUT` not moved; J13 stays removed (the PCB has two SMAs); EEPROM is a 3.3 V 93LC46B-class SOIC-8 (Q1).

**Status 2026-11-11 (evening).** The rev B **schematic** is done in `PeriR - BoardFiles/` (B1-B6, B9-B12, B14-B18, C322; B15 ties `VCCBATT` to +1V8 rather than GND; C95 joins on the TCXO side of the new series capacitor C327; B13 needs no change, the TPS62130A data sheet recommends `FSW` on `PG`). The owner then asked for `PeriSDR.kicad_pcb` to be put back to the rev A baseline, so the **PCB is rev A and does not match the rev B schematic**. The scripted PCB attempt (part placement, eFuse/USB/RF copper) is kept in the board repository history (commits `dde2ef3`..`84b5651`) and `tools/revb/`, not in the current file. The 74 pins in `fpga/constraints/perir_pins.xdc` match the rev B schematic netlist.

**Status 2026-12-22.** The rev B **PCB** is done (board repository commit `83e02f0`, steps 5-23) and matches the schematic. **B11 changed:** `CTRL_IN0-3` are tied to GND at the AD9364 instead of going to N2/N4/L2/P5, so the FPGA design no longer has these outputs. The remaining 70 constrained pins match the PCB pads. Matching on the PCB (track lengths): AD9364 receive pairs 31.8-35.4 mm, transmit pairs 36.2-36.4 mm, at most 0.11 mm within a pair. That is about 25 ps across the receive bus at most, far inside what the interface tuning at run time covers, so no I/O timing constraint changed.

**Update 2026-12-22, board commit `87d8639` (step 25).** `CTRL_IN2` is now routed to FPGA pin J6 (27.3 mm, 2 vias) for hybrid AGC; `CTRL_IN0`, `1` and `3` stay grounded. The FPGA design drives it, and all 71 constrained pins match the PCB pads. `docs/interface_map.md` section 8 says what happens when image and board do not match.

**Update 2026-12-22, board commit `be961cb` (step 26).** All AD9364 pairs are delay matched and have no extra layer changes (2 vias per line; before, 4 on `DATA_CLK` and `RX_D0`). The FPGA ends of three pairs moved: `DATA_CLK` to R2/R1 (MRCC), `RX_D0` to P4/P3, `TX_D5` to N1/P1. The table uses the track lengths in the PCB file with the delays per mm of section 7, without vias, and the FPGA package delays from Vivado's part data. The AD9364's own package delays are not known here.

| Bus | Track lengths | Board skew between pairs | FPGA package delay | Skew between pairs, board and FPGA package | Data against its clock |
|---|---|---|---|---|---|
| receive (`DATA_CLK`, frame, D0-D5; L6) | 34.4-34.6 mm (31.8-35.4 at `87d8639`) | about 1 ps | 42-72 ps | 21 ps | -21 to +1 ps |
| transmit (`FB_CLK`, frame, D0-D5; L3) | 36.3-36.4 mm | about 0.4 ps | 49-79 ps | 27 ps | -16 to +12 ps |

Within a pair, P and N differ by less than 0.2 ps on the board and by up to 13 ps with the FPGA package (`RX_D4`, `RX_D5`, pins that did not change). The remaining skew does not matter: at the highest rate, 122.88 MHz DDR, one bit is 4.07 ns, so 27 ps is 0.7 % of it, less than one FPGA `IDELAYE2` step (78 ps) and one AD9364 delay step (about 0.3 ns). **Nothing in the firmware uses a trace length or delay:** the XDC has no AD9364 I/O delays, and the ADI driver finds the interface delays when the RF part starts, so only the pins changed.

**Update 2026-12-22, board commit `11681ca` (steps 28-34).** Compared with `be961cb`, no pad of the FPGA, the AD9364, the FT2232H, the flash or the clocks changed net, and all 71 constrained pins still match. **The firmware and the host software need no change, and `build/delay-matched-pins/` remains the image for this board.**

| Step | Board change | Effect on firmware and software |
|---|---|---|
| 28 | ground cut out under the SMA, balun and L11 pads; 20 ground vias at the SMAs; C342 100 nF and C343 1 nF on `+1V3_TX` | none |
| 29 | C120, C121, C317, C318: 18 pF to 1 nF | none; better transmission at the low end of the 70 MHz-6 GHz range the software already offers |
| 30 | L11 43 nH to 330 nH; L11, L13, L14 now `LQW18CNR33J00D` | none |
| 31 | `TX_PA_EN` rerouted, still D9 to IC13 `EN`, R141 10 k to GND | none: active high, off by default, as the FPGA and libperir assume |
| 32 | shorter +1V8 link behind U2 | none; checked below |
| 33 | `PRGM_B` straight, still P10 with R2 4.7 k to +1V8 | none: configuration from the x4 flash is unchanged |
| 34 | R145 10 k from `SD_PWR_ON` to `+3.3V_CM4` | none in code; needed to boot a CM4 Lite from the card |

**+1V8 link (step 32), INFERRED by calculation: sufficient.** Balls U8 (`VCCO_14`), R10 (`VCCO_0`) and J10 (`VCCADC_0`) get +1V8 from one plane via at T11 (0.2 mm drill) and 2.4 mm of 0.23 mm wide, 35 um thick front trace. U8 is one of seven `VCCO_14` balls and R10 one of two `VCCO_0` balls; the others have their own feeds.

| Quantity | Value |
|---|---|
| Current, all on this link | 0.14 A: 30 mA `VCCADC` (Vivado, maximum process, 100 C; DS181 gives 25 mA), 41 mA each for banks 0 and 14 at power-on (DS181 Tables 5 and 6), about 28 mA allowed for switching and pull-ups |
| Shared trace and via, 80 C | 6.4 + 2.3 mOhm, 1.2 mV |
| Worst drop, at U8 | about 2.4 mV of the 90 mV that the 5 % supply limit allows |
| Capacity for 10 C rise (IPC-2221) | trace 0.82 A, via 0.53 A: more than three times the current |
| Decoupling | C43 47 uF, C44 0.1 uF and C27 0.47 uF are on the FPGA side of the link |

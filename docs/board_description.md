# PeriR board description (schematic-derived)

Source: supplied five-page `references/perisder.pdf`. This document separates what is visible in the schematic/project facts from what still requires pin-level verification.

## Overall system

PeriR is a custom handheld SDR board built around an Artix-7 FPGA, an AD9364 1R1T RF transceiver, and a Raspberry Pi Compute Module 4. The FPGA is the digital bridge between the RF transceiver and the host. The CM4 is the embedded Linux application processor and PCIe root complex. The FT2232HL provides a separate USB 2.0 High-Speed to parallel FIFO bridge for a secondary control/low-rate transport path.

### Major parts and responsibilities

| Subsystem | Board role | Implementation implications |
|---|---|---|
| XC7A50T-2CSG325I | FPGA fabric, AD9364 LVDS capture/transmit, PCIe endpoint, USB FIFO bridge, control/status and buffering | Vivado 2023.2; Verilog-2001 custom RTL; exact CSG325 pinout and GTP lane constraints |
| AD9364 | 1 RX / 1 TX agile RF transceiver | ADI `axi_ad9361` compatible HDL; LVDS DDR interface; SPI/control; exact clocks and data mapping from schematic |
| CM4 | Embedded Linux computer and PCIe root complex | Linux PCI driver, DMA mapping, user-space library and SDR application |
| FT2232HL | USB 2.0 High-Speed bridge to FPGA | Channel A FT245 Async 245; Windows D2XX and Linux libftdi1 backend (Phase 5) |
| FPGA configuration | Configuration control and external SPI flash | Preserve actual flash/JTAG/boot wiring and part configuration |
| Clocking | FPGA and RF/transceiver clocks | Use actual oscillator source, frequency and clock constraints; don't invent frequencies |
| Power | +5 V input and multiple generated rails | Trace regulator outputs and consumers; retain transceiver-specific low-noise supplies |
| RF front end | Separate transmit and receive matching/filter/conditioning paths | Preserve the exact analog path and control/switching nets; schematic contains a note to verify RX/TX switching and power labels |

## Schematic sheet-by-sheet reading guide

### Page 1: hierarchy

Top-level hierarchy divides the board into interfaces, FPGA, transceiver and power sheets. A red note says to verify RX-TX switching and power labeling. This is an unresolved schematic review note, not a confirmed completed check.

### Page 2: FPGA and PCIe

Shows FPGA I/O, configuration, SPI flash, JTAG/configuration signals, FPGA clock, PCIe/GTP connection and decoupling. The FPGA symbol is marked XC7A50T-CSG325. The BOM/project ordering code is XC7A50T-2CSG325I. The PCIe block refers to the GTP documentation; project notes identify GTP Quad 216. Intended link is CM4 root complex to FPGA endpoint, PCIe Gen 2 x1. Exact lane, REFCLK, polarity, package balls, reset and XDC constraints must be proven from this sheet and AMD's exact package documentation.

### Page 3: AD9364 and RF

Shows AD9364, transceiver power, decoupling, clock/control signals, FPGA-facing LVDS interface and RF transmit/receive networks. The FPGA interface block is explicitly labelled `FPGA INTERFACE (LVDS_25)`. Project notes identify the associated FPGA bank as 2.5 V VCCO. Integrate the ADI LVDS DDR interface and `axi_ad9361` core using its real source dependencies. Configure for AD9364 1R1T, not 2R2T. Trace the actual TX and RX analog paths and preserve their distinct components. Verify exact AD9364 clock, SPI, reset, enable and data/frame mapping from the sheet.

### Page 4: power

Shows the +5 V input and several regulator blocks for FPGA and transceiver rails. Rail classes called out include 1.0 V, 1.8 V, 1.5 V, 2.5 V and 3.3 V. Separate transceiver regulation is labelled `1.3V TRANSCEIVER`, and an amplifier-related 3.3 V rail is shown. The titles are not sufficient to infer every output or load: trace actual nets, IC part numbers, enables, power-good signals and sequencing before implementing assumptions.

### Page 5: CM4, USB and status

Shows the CM4 interface, USB 2.0 connector/path, FT2232HL, and status LEDs. The CM4 is the PCIe root complex and the FPGA is the endpoint. The FT2232HL is a USB-to-parallel-FIFO bridge, not a native USB FPGA IP block. Configure Channel A for FT245 Async 245. The project mapping notes identify ADBUS[7:0] as data, ACBUS0 RXF#, ACBUS1 TXE#, ACBUS2 RD#, ACBUS3 WR#, ACBUS4 SIWU#, with ACBUS5/6 routed to nets labelled CLK/OE. Confirm the last two nets against the actual FTDI asynchronous-mode pin table; do not treat them as synchronous-mode clock/OE automatically. The page also shows status LED circuits; inspect transistor/buffer polarity before driving them.

## System-level data flow

### RX

AD9364 -> LVDS DDR -> ADI `axi_ad9361` receive datapath -> PeriR buffering/stream logic -> PCIe endpoint DMA requester -> CM4 memory -> host library -> SDR application/SoapySDR.

### TX

SDR application -> host library -> CM4 DMA buffers -> PCIe -> FPGA TX buffering/stream logic -> ADI `axi_ad9361` transmit datapath -> LVDS DDR -> AD9364.

### USB secondary path

External Windows/Linux host -> USB 2.0 High-Speed -> FT2232HL Channel A Async 245 -> FPGA FIFO bridge -> control/status and a deliberately limited-rate data path.

### Control

Host API -> selected transport -> FPGA control/status and SPI bridge -> AD9364. Implement a single consistent owner for AD9364 configuration. The stock ADI Linux driver must not be bound to imaginary direct SPI wiring.

## Confirmed vs unresolved

Confirmed: FPGA part/package, AD9364 1R1T, LVDS_25 label, 2.5 V bank note, CM4 host, PCIe Gen2 x1 target, FT2232HL Async 245, Vivado 2023.2 baseline, Verilog-2001 custom RTL.

Unresolved until exact source inspection: every package-ball assignment, GTP pin/refclock mapping, clock frequency/jitter, AD9364 data/frame/clock mapping, SPI/reset polarity, EEPROM exact part/voltage/programming, ACBUS5/6 use, regulator outputs/sequencing, RF switch logic and analog response. Do not fill these gaps with guesses.

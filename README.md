<div align="center">

# periR

**A Linux-capable software-defined radio on a single board**

Artix-7 FPGA · AD9364 transceiver · Raspberry Pi Compute Module 4

`70 MHz – 6 GHz` &nbsp; `up to 56 MHz bandwidth` &nbsp; `TX + RX` &nbsp; `PCIe + USB`

[Hardware](#hardware) · [Status](#hardware-status-rev-b-untested) · [Software](#software) · [Schematics](#schematics) · [Layers](#board-layers) · [Parts](#bill-of-materials) · [Journal](perir-journal.md)

<img width="850" alt="3D render of the PeriR rev B board" src="IMAGES/board_angle.png" />

*3D render of rev B with every part fitted. The Compute Module 4 plugs in on the back and is not shown.*

</div>

> **Under development! Design not tested.** The rev B board has not been made yet, and none of the new firmware or software has run on hardware.

> **Use of AI**
>
> I use AI in this project, mainly [Claude](https://claude.com/claude-code) by Anthropic.
>
> - **Rev A hardware ([earlier files](https://github.com/nihcoc/PeriR/tree/a63ae45/HARDWARE)):** the schematics and PCB layout are my own work. I used AI to find datasheets and reference designs, help choose parts and clear up concepts, as noted in my [hardware journal](perir-journal.md).
> - **Rev B hardware (current files):** Claude reviewed my rev A design, then made the schematic and PCB layout changes at my direction.
> - **Firmware and software:** Claude wrote most of the FPGA design, the CM4 PCIe driver, the host library and apps, and their documentation, building on existing Analog Devices and AMD code. I made the design decisions and approved each phase. (I haven't verified any of the code as of December 2026. Consider it as a placeholder for now.)

## About

periR, short for PeriRadio, is a custom software-defined radio I designed around the Analog Devices AD9364 transceiver. A Xilinx Artix-7 FPGA handles the raw sample stream, and a Compute Module 4 runs Linux on the same board, so the radio doesn't need a separate PC. It can also plug into a PC over USB.

The goal is a powerful, compact transceiver that eventually becomes a handheld device like the HackRF Portapack.

I started from the open-source [FreeSRP](http://electronics.kitchen/misc/freesrp/) by Lukas Lao Beyer and the Analog Devices [FMCOMMS4](https://wiki.analog.com/resources/eval/user-guides/ad-fmcomms4-ebz) reference design. The whole process, including the wrong turns and about 120 hours of recordings, is in my **[hardware journal](perir-journal.md) and also here's [a 5-min timelapse of around 120 hrs of REV-A design footage](https://youtu.be/ymU1Rd3iTRc)**.

## How It Works

```mermaid
flowchart TB
    ANT(["TX / RX<br/>SMA"]) <--> RF["RF front end<br/>baluns + TX amp"]
    RF <--> AD["AD9364<br/>transceiver"]
    AD <-->|"LVDS"| FPGA["Artix-7<br/>XC7A50T"]
    FPGA <-->|"PCIe 2.0 x1"| CM4["Compute Module 4<br/>Linux"]
    FPGA <-->|"FT2232HL"| USB["USB-C<br/>to a PC"]
    CM4 --- IO["HDMI · DSI<br/>USB-A · microSD"]
```

| Feature | Detail |
|---|---|
| **Transceiver** | AD9364, 1 TX + 1 RX, 70 MHz – 6 GHz, 200 kHz – 56 MHz bandwidth |
| **FPGA** | Xilinx Artix-7 XC7A50T-2CSG325I |
| **Computer** | Raspberry Pi Compute Module 4 Lite, boots from microSD |
| **Sample rate (by design)** | Up to 61.44 MS/s over PCIe, about 1.9 MS/s (16-bit) or 3.8 MS/s (8-bit) over USB 2.0 |
| **Board** | 6 layers, about 137 × 81 mm, JLC06161H-3313A stack-up |
| **Power** | 5V barrel jack, about 5.5A limit |

## Hardware

KiCad files are in [`HARDWARE/`](HARDWARE).

### RF

- **Baluns:** TCM1-63AX+ wideband transformers (10 MHz to 6 GHz) between the AD9364 and the SMA ports.
- **TX amp:** PGA-102+ on its own clean 3.3V supply, which the FPGA switches on and off.
- **Clock:** 40 MHz TCXO, with a connector for an external reference.
- **Traces:** 50Ω coplanar lines with no solder mask, over ground planes.

### Power

| Rail | Regulator | Rated current |
|---|---|---|
| 1.0V, 1.2V, 1.8V, 2.5V, 3.3V | 5 × TPS62130A buck converters | 3A each |
| 1.3V (RF and synthesizer) | 2 × ADP1754 low-noise LDOs | 1.2A each |
| 3.3V TX amp | NCP700B LDO | 200mA |
| 5V input | TPS259472 eFuse + TVS diode | ~5.5A limit |

The rails come up in order (1.0V, then 1.8V, then the rest) by chaining each regulator's Power Good pin to the next one's Enable pin, following [DS181](https://docs.amd.com/v/u/en-US/ds181_Artix_7_Data_Sheet).

### High-Speed Interfaces

| Link | Routing | Notes |
|---|---|---|
| **AD9364 ↔ FPGA** | 100Ω LVDS, delay matched | Dual port full duplex. The FPGA bank runs at 2.5V because LVDS needs it |
| **PCIe 2.0 x1** | 90Ω differential | Uses the FPGA's GTP transceivers, the reason I picked the CSG325 package |
| **HDMI, DSI** | 100Ω differential, length matched | From the CM4 |
| **USB 2.0** | 90Ω differential | USB-C to the FPGA through an FT2232HL (async 245 FIFO), USB-A to the CM4 |
| **microSD** | 50Ω, length matched | CM4 boot drive |
| **JTAG** | 2.54mm header | FPGA programming, 1.8V |

Impedances were worked out for the JLC06161H-3313A stack-up with the [JLCPCB calculator](https://jlcpcb.com/pcb-impedance-calculator).

<details>
<summary><b>Key datasheets</b></summary>

| Part | Source |
|---|---|
| **XC7A50T** | [UG470 CONFIG/FLASH](https://docs.amd.com/v/u/en-US/ug470_7Series_Config) |
| **XC7A50T** | [DS181 POWER](https://docs.amd.com/v/u/en-US/ds181_Artix_7_Data_Sheet) |
| **XC7A50T** | [UG483 LAYOUT/CAPS](https://docs.amd.com/v/u/en-US/ug483_7Series_PCB) |
| **XC7A50T** | [UG482 GTP(PCIe)](https://docs.amd.com/v/u/en-US/ug482_7Series_GTP_Transceivers) |
| **XC7A50T** | [UG472 CLOCKING](https://docs.amd.com/v/u/en-US/ug472_7Series_Clocking) |
| **AD9364** | [Datasheet](https://www.analog.com/media/en/technical-documentation/data-sheets/AD9364.pdf) |
| **AD9364** | [UG-673 Reference Manual](https://www.scribd.com/document/271013063/AD9364-Reference-Manual-UG-673) |
| **FT2232H** | [Datasheet](https://ftdichip.com/wp-content/uploads/2024/09/DS_FT2232H.pdf) |
| **Compute Module 4** | [Datasheet](https://pip-assets.raspberrypi.com/categories/634-raspberry-pi-compute-module-4/documents/RP-008168-DS-4-cm4-datasheet.pdf)|
| **TPS62130** | [Datasheet](https://www.ti.com/lit/gpn/TPS62130A)|
| **ADP1754ACPZ-1.3-R7** | [Datasheet](https://www.analog.com/media/en/technical-documentation/data-sheets/ADP1754_1755.pdf)|
| **NCP700BSN33T1G** | [Datasheet](https://www.onsemi.com/pdf/datasheet/ncp700b-d.pdf)|
| **ADM7160AUJZ-1.8-R7** | [Datasheet](https://www.analog.com/media/en/technical-documentation/data-sheets/ADM7160.pdf)|
| **TCM1-63AX+** | [Datasheet](https://www.minicircuits.com/pdfs/TCM1-63AX+.pdf)|
| **PGA-102+** | [Datasheet](https://www.minicircuits.com/pdfs/PGA-102+.pdf)|

</details>

## Hardware Status: Rev B (untested)

Rev B is laid out but not made, and it may still change. The files in [`HARDWARE/`](HARDWARE) are rev B. The rev A files are [here](https://github.com/nihcoc/PeriR/tree/a63ae45/HARDWARE).

### Changes from Rev A

- **Clock:** AD9364 `DATA_CLK` moved to a clock-capable FPGA pair. `TX_D5` changed pins too.
- **RF:** DC blocking caps around the TX amp, wideband chokes and caps for 70 MHz to 6 GHz, ground cutouts under the SMA pads.
- **Power:** eFuse and TVS on the 5V input, stronger power-good pull-ups, cleaner power planes.
- **Ground:** ground fill added on layers 1, 3 and 6 of the digital side, with about 600 more vias.
- **USB/HDMI:** ESD protection on USB-C, current limits on USB-A and HDMI 5V, connector shells grounded.
- **Fixes:** FT2232H `TEST` pin grounded, USB-C and 12 MHz crystal pads redrawn to fit the listed parts.
- **Silkscreen:** text cleaned up.
- **3D model:** every part has a 3D body, with top markings on the chips. The models made for this board are in `HARDWARE/PeriR.3dshapes`. Models from the SamacSys library (SD and DSI connectors, flash, regulators, oscillators, inductors) are not included, so those parts show no body when you open the board from this repo.

#### Side by side

| Rev A | Rev B |
|:---:|:---:|
| **Top** | Ground fill, new input protection parts, tidier labels |
| <img alt="Top, rev A" src="IMAGES/changes/top_revA.png" /> | <img alt="Top, rev B" src="IMAGES/changes/top_revB.png" /> |
| **Bottom** | Ground fill, surge protection (D15) by the power jack|
| <img alt="Bottom, rev A" src="IMAGES/changes/bottom_revA.png" /> | <img alt="Bottom, rev B" src="IMAGES/changes/bottom_revB.png" /> |
| **5V input** | eFuse (U13) with its setting parts, and a current limit switch (U15) for USB-A |
| <img alt="5V input, rev A" src="IMAGES/changes/power_revA.jpg" /> | <img alt="5V input, rev B" src="IMAGES/changes/power_revB.jpg" /> |
| **TX output** | DC blocking caps on both sides of the amplifier (PGA1), and a higher-value choke (L11) |
| <img alt="TX output, rev A" src="IMAGES/changes/rf_revA.jpg" /> | <img alt="TX output, rev B" src="IMAGES/changes/rf_revB.jpg" /> |
| **USB-C pads** | New pads for the listed connector, now at the board edge. Shown without parts |
| <img alt="USB-C pads, rev A" src="IMAGES/changes/usbc_revA.jpg" /> | <img alt="USB-C pads, rev B" src="IMAGES/changes/usbc_revB.jpg" /> |
| **Layer 3, TX pairs** | Pairs matched by delay, ground fill around them |
| <img alt="Layer 3, TX pairs, rev A" src="IMAGES/changes/tx_revA.png" /> | <img alt="Layer 3, TX pairs, rev B" src="IMAGES/changes/tx_revB.png" /> |
| **Layer 4, power** | Cleaner plane shapes, and ground under the TX pairs |
| <img alt="Layer 4, power, rev A" src="IMAGES/changes/l4_revA.png" /> | <img alt="Layer 4, power, rev B" src="IMAGES/changes/l4_revB.png" /> |

*Rendered from the design files with the same 3D models for both. The rev A USB-C connector has no model, so it shows as bare pads.*

## Software

Everything needed to go from antenna samples to an SDR app is in this repo. It all builds, but **nothing has run on hardware yet**. The FPGA pins only match rev B, so don't load it on a rev A board.

| Folder | What's in it |
|---|---|
| [`fpga/`](fpga) | FPGA design in Verilog, with constraints and Vivado 2023.2 build scripts |
| [`host/`](host) | CM4 PCIe kernel driver, the `libperir` library and the `perir` command-line tool |
| [`python/`](python) | Python binding |
| [`soapy/`](soapy) | SoapySDR module, made for GNU Radio, GQRX, SDR++ and others |
| [`software/`](software) | Touch-friendly radio app with spectrum and waterfall (Qt 5) |
| [`examples/`](examples) | GNU Radio, SoapySDR, Python and C++ examples |
| [`docs/`](docs) | Architecture, register map, data formats, API and guides |

<p align="center">
<img width="850" alt="PeriR radio app: spectrum and waterfall on the left, tuning, gain and transmit controls on the right" src="software/doc/ui-1280x720.png" />
<br><sub>The radio app on a wide screen, fed a simulated signal. Not real reception.</sub>
</p>

<details>
<summary><b>Build it</b></summary>

```bash
# host library + command-line tool
cmake -S host/tools -B build/tools && cmake --build build/tools

# FPGA (Vivado 2023.2)
python3 scripts/fetch_references.py fetch --id adi-hdl --locked
mkdir -p build && cd build
vivado -mode batch -nojournal -source ../fpga/tcl/build.tcl -tclargs -stage bit
```

The CM4 software is written for 64-bit Raspberry Pi OS. The FPGA design uses Analog Devices' [axi_ad9361](https://github.com/analogdevicesinc/hdl/blob/main/library/axi_ad9361/axi_ad9361.v) core.

</details>

**Guides:** [Install](docs/guides/install.md) · [FPGA build](docs/guides/fpga-build.md) · [Linux drivers](docs/guides/linux-drivers.md) · [Windows USB](docs/guides/usb2-windows.md) · [SDR apps](docs/guides/sdr-apps.md) · [Open questions](docs/known_open_questions.md)

## Schematics

Rev B, four sheets. Click a sheet to open it at full size, or get them all as a [PDF](HARDWARE/PeriSDR_schematics.pdf).

**FPGA:** Artix-7 I/O, configuration, flash, clock and PCIe

<a href="IMAGES/schematics/fpga.png"><img alt="Rev B schematic, FPGA" src="IMAGES/schematics/fpga.png" /></a>

**Transceiver:** AD9364, reference clock, transmitter and receiver

<a href="IMAGES/schematics/transceiver.png"><img alt="Rev B schematic, Transceiver" src="IMAGES/schematics/transceiver.png" /></a>

**Power:** 5V input, buck converters and low-noise supplies

<a href="IMAGES/schematics/power.png"><img alt="Rev B schematic, Power" src="IMAGES/schematics/power.png" /></a>

**Interfaces:** Compute Module 4, HDMI, DSI, SD card, USB and LEDs

<a href="IMAGES/schematics/interfaces.png"><img alt="Rev B schematic, Interfaces" src="IMAGES/schematics/interfaces.png" /></a>

## Board Layers

| Top | Bottom |
|:---:|:---:|
| <img alt="3D render, top" src="IMAGES/board_top.png" /> | <img alt="3D render, bottom" src="IMAGES/board_bottom.png" /> |
| **Layer 1:** top | **Layer 2:** ground |
| <img alt="Rev B layer 1" src="IMAGES/revB_layer1.png" /> | <img alt="Rev B layer 2" src="IMAGES/revB_layer2.png" /> |
| **Layer 3:** TX LVDS and signals | **Layer 4:** power |
| <img alt="Rev B layer 3" src="IMAGES/revB_layer3.png" /> | <img alt="Rev B layer 4" src="IMAGES/revB_layer4.png" /> |
| **Layer 5:** ground and slow signals | **Layer 6:** bottom, seen through the board |
| <img alt="Rev B layer 5" src="IMAGES/revB_layer5.png" /> | <img alt="Rev B layer 6" src="IMAGES/revB_layer6.png" /> |

## Bill of Materials

About **$485** excluding shipping for the rev A parts, including the CM4 and board assembly. Parts added in rev B have no prices yet. The list is also available as a [CSV](periR_BOM.csv).

<details>
<summary><b>Show the full parts list</b></summary>

| # | LCSC# | MPN | Manufacturer | Package | Board Ref | Description | Qty | MOQ | Unit Price ($) | Ext. Price ($) | Product Link |
|---|-------|-----|--------------|---------|-----------|-------------|-----|-----|---------------|----------------|--------------|
| 1 | C444946 | AD9364BBCZ | ADI | BGA-144 | U4 | -122dBm 70MHz~6GHz 1.2V~3.3V BGA-144 RF Transceiver ICs RoHS | 1 | 1 | 96.5166 | 96.52 | [Link](https://www.lcsc.com/product-detail/C444946.html) |
| 2 | C5199907 | SMA-J-P-H-ST-EM1 | Samtec | SMD | J12, J14 | Connector Receptacle SMA 50Ω | 3 | 1 | 4.8959 | 14.69 | [Link](https://www.lcsc.com/product-detail/C5199907.html) |
| 3 | C337502 | TPS62130ARGTR | TI | QFN-16-EP(3x3) | U7, U8, U9, U10, U12 | 2.5MHz Step-down type Adjustable 900mV~6V 3A QFN-16-EP(3x3) Voltage Regulators - DC DC Switching Regulators RoHS | 5 | 1 | 0.7910 | 3.96 | [Link](https://www.lcsc.com/product-detail/C337502.html) |
| 4 | C9002 | X322512MSB4SI | YXC Crystal Oscillators | SMD3225-4P | Y4 | Crystal 12MHz ±10ppm 20pF SMD3225-4P | 5 | 5 | 0.1012 | 0.51 | [Link](https://www.lcsc.com/product-detail/C9002.html) |
| 5 | C55061480 | PUBFA-R23A-003 | YUWENFA | Through Hole | J7 | USB 2.0 Through Hole USB, DVI, HDMI Connector Adapters RoHS | 5 | 5 | 0.0583 | 0.29 | [Link](https://www.lcsc.com/product-detail/C55061480.html) |
| 6 | C720616 | HDMI-001S | XUNPU | SMD | J5 | HDMI-A Receptacle Connector 19 Position Surface Mount, Right Angle | 5 | 5 | 0.2424 | 1.21 | [Link](https://www.lcsc.com/product-detail/C720616.html) |
| 7 | C2765186 | TYPE-C 16PIN 2MD(073) | SHOU HAN | SMD | J9 | USB-C (USB TYPE-C) Receptacle Connector 16 Position Surface Mount, Right Angle | 20 | 20 | 0.0707 | 1.41 | [Link](https://www.lcsc.com/product-detail/C2765186.html) |
| 8 | C7529389 | TF-CARD H1.8 | SHOU HAN | SMD | J2 | Micro SD card (TF card) Connector and Ejector Push-Push Surface Mount | 10 | 10 | 0.0608 | 0.61 | [Link](https://www.lcsc.com/product-detail/C7529389.html) |
| 9 | --- | PJ-063AH | CUI | Through Hole | J10 | Power barrel jack, 5V input | 1 | --- | --- | --- | --- |
| 10 | C85837 | BLM21AG601SN1D | muRata | 0805 | FB4 | 600Ω@100MHz 1 Line Ferrite Bead 0805 700mA 210mΩ | 20 | 20 | 0.0618 | 1.24 | [Link](https://www.lcsc.com/product-detail/C85837.html) |
| 11 | C424649 | DF40HC(3.0)-100DS-0.4V(51) | HRS | SMD, P=0.4mm | H1 | High-Density Board-to-Board Connector 100-pos 0.4mm pitch | 2 | 1 | 1.8918 | 3.78 | [Link](https://www.lcsc.com/product-detail/C424649.html) |
| 12 | C25120 | 0402WGF499JTCE | UNI-ROYAL | 0402 | R33 | 49.9Ω ±1% 62.5mW 0402 Thick Film Resistor | 100 | 100 | 0.0011 | 0.11 | [Link](https://www.lcsc.com/product-detail/C25120.html) |
| 13 | C2906901 | FRC0402J1R0 TS | FOJAN | 0402 | R31, R32 | 1Ω ±5% 62.5mW 0402 Thick Film Resistor | 100 | 100 | 0.0016 | 0.16 | [Link](https://www.lcsc.com/product-detail/C2906901.html) |
| 14 | C852856 | RT0402BRD075K1L | YAGEO | 0402 | R27, R28 | 5.1kΩ 62.5mW 50V Thin Film Resistor ±25ppm/℃ ±0.1% 0402 Chip Resistor - Surface Mount RoHS | 50 | 50 | 0.0216 | 1.08 | [Link](https://www.lcsc.com/product-detail/C852856.html) |
| 15 | C2909316 | FRC0402F1202TS | FOJAN | 0402 | R25 | 12kΩ ±1% 62.5mW 0402 Thick Film Resistor | 100 | 100 | 0.0014 | 0.14 | [Link](https://www.lcsc.com/product-detail/C2909316.html) |
| 16 | C190095 | RT0402BRD0710KL | YAGEO | 0402 | R19, R20, R24, R30, R35, R141, R145 | 62.5mW 10kΩ 50V Thin Film Resistor ±25ppm/℃ ±0.1% 0402 Chip Resistor - Surface Mount RoHS | 50 | 50 | 0.0207 | 1.04 | [Link](https://www.lcsc.com/product-detail/C190095.html) |
| 17 | C2906865 | FRC0402F2201TS | FOJAN | 0402 | R17, R18 | 2.2kΩ ±1% 62.5mW 0402 Thick Film Resistor | 100 | 100 | 0.0016 | 0.16 | [Link](https://www.lcsc.com/product-detail/C2906865.html) |
| 18 | C106232 | RC0402FR-07100RL | YAGEO | 0402 | R8 | 100Ω 62.5mW 50V Thick Film Resistor ±100ppm/℃ ±1% 0402 Chip Resistor - Surface Mount RoHS | 100 | 100 | 0.0013 | 0.13 | [Link](https://www.lcsc.com/product-detail/C106232.html) |
| 19 | C71626 | CRCW0402330RFKED | VISHAY | 0402 | R5 | 63mW 330Ω Thick Film Resistor ±100ppm/℃ ±1% 0402 Chip Resistor - Surface Mount RoHS | 100 | 100 | 0.0037 | 0.37 | [Link](https://www.lcsc.com/product-detail/C71626.html) |
| 20 | C1884625 | MCS04020C4701FE000 | VISHAY | 0402 | R2, R3, R29, R86, R88, R135, R136, R137, R138 | 100mW 4.7kΩ 50V Thin Film Resistor ±50ppm/℃ ±1% 0402 Chip Resistor - Surface Mount RoHS | 20 | 20 | 0.0304 | 0.61 | [Link](https://www.lcsc.com/product-detail/C1884625.html) |
| 21 | C852624 | RT0402BRD071KL | YAGEO | 0402 | R1, R4, R6, R7, R9, R10, R11, R12, R13, R14, R15, R16, R22, R23, R26, R36, R37, R139 | 1kΩ 62.5mW 50V Thin Film Resistor ±25ppm/℃ ±0.1% 0402 Chip Resistor - Surface Mount RoHS | 50 | 50 | 0.0199 | 1.00 | [Link](https://www.lcsc.com/product-detail/C852624.html) |
| 22 | C5633358 | ECS-TXO-32CSMV-400-BN-TR | ECS | SMD3225-4P | Y6 | 40MHz SMD3225-4P Oscillators RoHS | 1 | 1 | 2.6285 | 2.63 | [Link](https://www.lcsc.com/product-detail/C5633358.html) |
| 23 | C51048295 | FRC0402F1432TS | FOJAN | 0402 | R34 | 62.5mW 14.3kΩ 50V Thick Film Resistor ±1% 0402 Chip Resistor - Surface Mount RoHS | 100 | 100 | 0.0008 | 0.08 | [Link](https://www.lcsc.com/product-detail/C51048295.html) |
| 24 | C2906952 | FRC0402J513 TS | FOJAN | 0402 | R84 | 51kΩ ±5% 62.5mW 0402 Thick Film Resistor | 100 | 100 | 0.0013 | 0.13 | [Link](https://www.lcsc.com/product-detail/C2906952.html) |
| 25 | C144785 | AC0402FR-07200KL | YAGEO | 0402 | R85, R125, R128 | 62.5mW 200kΩ 50V Thick Film Resistor ±100ppm/℃ ±1% 0402 Chip Resistor - Surface Mount RoHS | 100 | 100 | 0.0018 | 0.18 | [Link](https://www.lcsc.com/product-detail/C144785.html) |
| 26 | C481918 | CRCW0402100KFKED | VISHAY | 0402 | R87, R89, R91, R127, R133 | 100kΩ 63mW 50V Thick Film Resistor ±1% ±100ppm/℃ 0402 Chip Resistor - Surface Mount RoHS | 100 | 100 | 0.0038 | 0.38 | [Link](https://www.lcsc.com/product-detail/C481918.html) |
| 27 | C7467320 | FRC0402J164 TS | FOJAN | 0402 | R126 | 62.5mW 160kΩ 50V Thick Film Resistor ±5% ±100ppm/℃ 0402 Chip Resistor - Surface Mount RoHS | 100 | 100 | 0.0011 | 0.11 | [Link](https://www.lcsc.com/product-detail/C7467320.html) |
| 28 | C494678 | TCM1-63AX+ | Mini-Circuits | SMD-6P | T4, T6 | 9.42dB 8° 10MHz~6GHz 2.5dB 50Ω:50Ω SMD-6P Balun RoHS | 2 | 1 | 17.6099 | 35.22 | [Link](https://www.lcsc.com/product-detail/C494678.html) |
| 29 | C1521759 | XC7A50T-2CSG325I | AMD/XILINX | FPGA-325(15x15) | U2 | 52160 FPGA-325(15x15) FPGAs (Field Programmable Gate Array) RoHS | 1 | 1 | 52.4575 | 52.46 | [Link](https://www.lcsc.com/product-detail/C1521759.html) |
| 30 | C27882 | FT2232HL-REEL | FTDI | LQFP-64(10x10) | U3 | 480Mbps USB 2.0 LQFP-64(10x10) Interface Controllers RoHS | 1 | 1 | 12.4162 | 12.42 | [Link](https://www.lcsc.com/product-detail/C27882.html) |
| 31 | C3193264 | PGA-102+ | Mini-Circuits | SOT-89 | U11 | 10.4dB 50MHz~6GHz 3.1V~3.5V 3.9dB 17.5dBm 83mA SOT-89 RF Amplifiers RoHS | 1 | 1 | 2.3356 | 2.34 | [Link](https://www.lcsc.com/product-detail/C3193264.html) |
| 32 | C1997058 | SG-8018CA 100.0000M-TJHSA0 | EPSON | SMD7050-4P | Y2 | 100MHz SMD7050-4P Oscillators RoHS | 1 | 1 | 1.0742 | 1.07 | [Link](https://www.lcsc.com/product-detail/C1997058.html) |
| 33 | C76941 | GRM033R71A103KA01D | muRata | 0201 | C284, C292, C305 | 10nF ±10% 10V Ceramic Capacitor X7R 0201 | 100 | 100 | 0.0050 | 0.50 | [Link](https://www.lcsc.com/product-detail/C76941.html) |
| 34 | C368809 | CL05A475KP5NRNC | Samsung Electro-Mechanics | 0402 | C1, C2, C9, C12, C13, C18, C19, C24, C25, C30, C31, C46, C85, C86, C313, C322, C333, C336 | 4.7uF ±10% 10V Ceramic Capacitor X5R 0402 | 50 | 50 | 0.0116 | 0.58 | [Link](https://www.lcsc.com/product-detail/C368809.html) |
| 35 | C6663208 | 298W107X0004M2T | VISHAY | 0603 | C3, C14 | 100uF ±20% 4V Tantalum Capacitors 0603 | 2 | 1 | 1.8719 | 3.74 | [Link](https://www.lcsc.com/product-detail/C6663208.html) |
| 36 | C92361 | CL05A474KA5NNNC | Samsung Electro-Mechanics | 0402 | C4, C5, C6, C11, C15, C16, C17, C20, C21, C22, C23, C26, C27, C28, C29, C32, C33, C34, C35 | 470nF ±10% 25V Ceramic Capacitor X5R 0402 | 20 | 10 | 0.0163 | 0.33 | [Link](https://www.lcsc.com/product-detail/C92361.html) |
| 37 | C60474 | CC0402KRX7R7BB104 | YAGEO | 0402 | C7, C8, C36, C37, C38, C39, C44, C45, C47, C78, C79, C80, C81, C82, C83, C84, C87, C88, C267, C271, C277, C287, C289, C291, C295, C296, C310, C320, C324, C334, C337, C342 | 100nF ±10% 16V Ceramic Capacitor X7R 0402 | 200 | 100 | 0.0072 | 1.44 | [Link](https://www.lcsc.com/product-detail/C60474.html) |
| 38 | C140782 | GRM188R60J476ME15D | muRata | 0603 | C10, C42, C43, C265, C269, C274, C281, C285, C288, C290, C293, C308 | 47uF ±20% 6.3V Ceramic Capacitor X5R 0603 | 20 | 10 | 0.1431 | 2.86 | [Link](https://www.lcsc.com/product-detail/C140782.html) |
| 39 | C51412 | CL10A335KP8NNNC | Samsung Electro-Mechanics | 0603 | C77 | 3.3uF ±10% 10V Ceramic Capacitor X5R 0603 | 10 | 10 | 0.0311 | 0.31 | [Link](https://www.lcsc.com/product-detail/C51412.html) |
| 40 | C384976 | GRM0335C1H270GA01D | muRata | 0201 | C89, C90 | 27pF ±2% 50V Ceramic Capacitor C0G 0201 | 100 | 100 | 0.0048 | 0.48 | [Link](https://www.lcsc.com/product-detail/C384976.html) |
| 41 | C29266 | CL05A105KO5NNNC | Samsung Electro-Mechanics | 0402 | C91, C97, C304, C306, C307, C314, C330, C335 | 1uF ±10% 16V Ceramic Capacitor X5R 0402 | 100 | 100 | 0.0072 | 0.72 | [Link](https://www.lcsc.com/product-detail/C29266.html) |
| 42 | C307380 | CL03A104KO3NNNC | Samsung Electro-Mechanics | 0201 | C99, C100, C101, C102, C103, C105, C106, C107, C108, C109, C111, C112, C113, C115, C117, C118, C119, C312, C327, C338, C339 | 100nF ±10% 16V Ceramic Capacitor X5R 0201 | 200 | 100 | 0.0029 | 0.58 | [Link](https://www.lcsc.com/product-detail/C307380.html) |
| 43 | C19702 | CL10A106KP8NNNC | Samsung Electro-Mechanics | 0603 | C104, C110, C114, C116, C266, C270, C275, C283, C286, C294, C309, C321, C325, C340, C341 | 10uF ±10% 10V Ceramic Capacitor X5R 0603 | 20 | 20 | 0.0822 | 1.64 | [Link](https://www.lcsc.com/product-detail/C19702.html) |
| 44 | C161488 | GRM033R71E222KA12D | muRata | 0201 | C262, C264, C272, C280, C303 | 2.2nF ±10% 25V Ceramic Capacitor X7R 0201 | 100 | 100 | 0.0052 | 0.52 | [Link](https://www.lcsc.com/product-detail/C161488.html) |
| 45 | C86295 | CL10A226MP8NUNE | Samsung Electro-Mechanics | 0603 | C263, C268, C278, C297 | 22uF ±20% 10V Ceramic Capacitor X5R 0603 | 10 | 10 | 0.0380 | 0.38 | [Link](https://www.lcsc.com/product-detail/C86295.html) |
| 46 | C122469 | XFL4020-222MEC | Coilcraft | SMD, 4x4mm | L7, L8, L9, L10, L12 | 8A 2.2uH ±20% 21.35mΩ 3.7A SMD 4x4mm Fixed Inductors RoHS | 5 | 1 | 1.3566 | 6.78 | [Link](https://www.lcsc.com/product-detail/C122469.html) |
| 47 | C602037 | CL21A226MAYNNNE | Samsung Electro-Mechanics | 0805 | C311 | 22uF ±20% 25V Ceramic Capacitor X5R 0805 | 10 | 10 | 0.1135 | 1.14 | [Link](https://www.lcsc.com/product-detail/C602037.html) |
| 48 | C17291088 | GCM033R71A122KA03D | muRata | 0201 | C315 | 1.2nF X7R ±10% 10V 0201 Ceramic Capacitors RoHS | 100 | 100 | 0.0094 | 0.94 | [Link](https://www.lcsc.com/product-detail/C17291088.html) |
| 49 | C88914 | GRM0335C1H680JA01D | muRata | 0201 | C316 | 68pF ±5% 50V Ceramic Capacitor C0G 0201 | 100 | 100 | 0.0017 | 0.17 | [Link](https://www.lcsc.com/product-detail/C88914.html) |
| 50 | C505464 | CC0201KRX7R9BB102 | YAGEO | 0201 | C120, C121, C317, C318, C319, C328, C329, C343 | 1nF ±10% 50V Ceramic Capacitor X7R 0201 | 100 | 100 | 0.0018 | 0.18 | [Link](https://www.lcsc.com/product-detail/C505464.html) |
| 51 | C133346 | ESD8472MUT5G | onsemi | X3-DFN-2(0.3x0.6) | D5, D12 | 15V Clamp 20V Clamp 3A@8/20us Ipp ESD DIODE X3-DFN-2(0.3x0.6) | 5 | 5 | 0.0826 | 0.41 | [Link](https://www.lcsc.com/product-detail/C133346.html) |
| 52 | C598848 | MT25QU128ABA8ESF-0SIT | Micron | SOIC-16-300mil | IC1 | SOIC-16-300mil NOR Flash Memory RoHS | 1 | 1 | 10.2374 | 10.24 | [Link](https://www.lcsc.com/product-detail/C598848.html) |
| 53 | C3747719 | ADP1754ACPZ-1.3-R7 | ADI | LFCSP-16(4x4) | IC10, IC11 | 1.3V Positive Fixed LFCSP-16(4x4) Voltage Regulators - Linear, Low Drop Out (LDO) Regulators RoHS | 2 | 1 | 4.6333 | 9.27 | [Link](https://www.lcsc.com/product-detail/C3747719.html) |
| 54 | C892685 | NCP700BSN33T1G | onsemi | TSOP-5-1.5mm | IC13 | 3.3V Positive Fixed TSOP-5-1.5mm Voltage Regulators - Linear, Low Drop Out (LDO) Regulators RoHS | 1 | 1 | 1.2691 | 1.27 | [Link](https://www.lcsc.com/product-detail/C892685.html) |
| 55 | C658468 | ADM7160AUJZ-1.8-R7 | ADI | TSOT-5 | IC14 | Linear Voltage Regulator IC Positive Fixed 1 Output 200mA TSOT-5 | 1 | 1 | 2.7671 | 2.77 | [Link](https://www.lcsc.com/product-detail/C658468.html) |
| 56 | C5410688 | 69145-210LF | Amphenol | — | J1 | Open-Top 2.54mm Shunts, Jumpers RoHS | 1 | 1 | 1.0308 | 1.03 | [Link](https://www.lcsc.com/product-detail/C5410688.html) |
| 57 | C3168185 | FH19SC-22S-0.5SH(09) | HRS | SMD, P=0.5mm | J6 | FFC/FPC Connector 22 Position 0.5mm Pitch Bottom Contact Surface Mount, Right Angle | 1 | 1 | 1.7125 | 1.71 | [Link](https://www.lcsc.com/product-detail/C3168185.html) |
| 58 | --- | LQW18CNR33J00D | muRata | 0603 | L11, L13, L14 | 330nH wire-wound inductor (RF chokes) | 3 | --- | --- | --- | --- |
| 59 | --- | 93LC46B-I/SN | MICROCHIP | SOIC-8 | IC3 | 1Kbit 3.3V Microwire EEPROM | 1 | --- | --- | --- | --- |
| 60 | --- | TPS259472ARPW | TI | VQFN-HR-10(2x2) | U13 | eFuse on the 5V input | 1 | --- | --- | --- | --- |
| 61 | --- | SMBJ6.0A | --- | SMB | D15 | TVS diode on the 5V input | 1 | --- | --- | --- | --- |
| 62 | --- | TPS2051CDBV | TI | SOT-23-5 | U15 | USB-A VBUS current-limit switch | 1 | --- | --- | --- | --- |
| 63 | --- | TPD2E2U06DRL | TI | SOT-553 | U14 | USB-C D+/D- ESD protection | 1 | --- | --- | --- | --- |
| 64 | --- | PTC 0.2A | --- | 0603 | F1 | Resettable fuse on HDMI 5V | 1 | --- | --- | --- | --- |
| 65 | C2149796 | TPS22919DCKR | TI | SC-70-6 | U5 | SD card power switch | 1 | --- | --- | --- | [Link](https://www.lcsc.com/product-detail/C2149796.html) |
| 66 | C52140427 | 74LVC1G17GW | --- | SOT-353 | U1 | Schmitt-trigger buffer (Pi power LED) | 1 | --- | --- | --- | [Link](https://www.lcsc.com/product-detail/C52140427.html) |
| 67 | C22442695 | CONMHF1-SMD-G-T | --- | SMD | IC2 | External reference clock connector | 1 | --- | --- | --- | [Link](https://www.lcsc.com/product-detail/C22442695.html) |
| 68 | C165980 | BL-HUB37A-AV-TRB | --- | 0402 | D1, D2, D3, D4, D6, D7, D8, D9, D10, D11, D13, D14 | LED | 12 | --- | --- | --- | [Link](https://www.lcsc.com/product-detail/C165980.html) |
| 69 | C20345 | BLM18EG601SN1D | muRata | 0603 | FB2, FB3 | 600Ω ferrite bead | 2 | --- | --- | --- | [Link](https://www.lcsc.com/product-detail/C20345.html) |
| 70 | C4290147 | RK73H1ERTTP1503F | KOA | 0402 | R129 | 150kΩ ±1% | 1 | --- | --- | --- | [Link](https://www.lcsc.com/product-detail/C4290147.html) |
| 71 | C852904 | RT0402BRD0770K6L | YAGEO | 0402 | R130 | 70.6kΩ ±0.1% | 1 | --- | --- | --- | [Link](https://www.lcsc.com/product-detail/C852904.html) |
| 72 | C2075901 | TNPW040232K0BEED | VISHAY | 0402 | R134 | 32kΩ ±0.1% | 1 | --- | --- | --- | [Link](https://www.lcsc.com/product-detail/C2075901.html) |
| 73 | --- | 1MΩ | --- | 0402 | R140 | 1MΩ resistor | 1 | --- | --- | --- | --- |
| 74 | --- | 470kΩ | --- | 0402 | R142 | 470kΩ resistor | 1 | --- | --- | --- | --- |
| 75 | --- | 180kΩ | --- | 0402 | R143 | 180kΩ resistor | 1 | --- | --- | --- | --- |
| 76 | --- | 604Ω | --- | 0402 | R144 | 604Ω ±1% resistor | 1 | --- | --- | --- | --- |
| 77 | --- | 4.7nF | --- | 0402 | C326 | 4.7nF ceramic capacitor | 1 | --- | --- | --- | --- |
| 78 | --- | 3.3nF | --- | 0402 | C331 | 3.3nF ceramic capacitor | 1 | --- | --- | --- | --- |
| 79 | --- | 2.2nF | --- | 0402 | C332 | 2.2nF ceramic capacitor | 1 | --- | --- | --- | --- |
| 80 | --- | Compute Module 4 CM4101000 WIFI Lite | RPi | --- | --- | --- | 1 | 1 | 95 | 95 | [Link](https://ar.aliexpress.com/item/1005008557413104.html?spm=a2g0o.productlist.main.2.4574vHeWvHeWo5&algo_pvid=dbca0ea5-76ce-4cef-a374-f51fa96f5d17&algo_exp_id=dbca0ea5-76ce-4cef-a374-f51fa96f5d17-1&pdp_ext_f=%7B%22order%22%3A%2256%22%2C%22eval%22%3A%221%22%2C%22fromPage%22%3A%22search%22%7D&pdp_npi=6%40dis%21AED%21291.96%21291.96%21%21%21522.94%21522.94%21%40214100f417822410718697426e529a%2112000045700124987%21sea%21AE%210%21ABX%211%210%21n_tag%3A-29910%3Bd%3Ae64a854d%3Bm03_new_user%3A-29895&curPageLogUid=OTnqg2gbWbCW&utparam-url=scene%3Asearch%7Cquery_from%3A%7Cx_object_id%3A1005008557413104%7C_p_origin_prod%3A) |
| 81 | --- | PCBA | JLCPCB | --- | --- | 6 - Layer | 1 | 1 | 100 | 100 | --- |

</details>

## Licence

PeriR is free for personal, educational and other non-commercial use under the [PeriR licence](LICENSE). The design files are public, but this is a source-available licence, not open source hardware: making or selling it commercially is not covered. The kernel driver is GPL-2.0, its shared headers are GPL-2.0 or MIT, and the generated GNU Radio example is GPL-3.0. Analog Devices code keeps its own licence. Details are in the [third-party notices](docs/third-party-notices.md).

---

<div align="center">

<img width="420" alt="Fallout Zine" src="https://github.com/user-attachments/assets/a3692e8a-0c40-4a74-8f8e-e91de8aa9a11" />

*Special thanks to Hack Club and the fabulous people at Fallout 2026!*

</div>

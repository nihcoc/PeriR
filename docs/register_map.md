# Register map (Phase 1 contract)

Status: Phase 1 design contract (approved 2026-11-07), **implemented and Built** in the FPGA (Phases 2-4); nothing has run on hardware. Labels: **FACT** (cited source), **DESIGN** (PeriR decision), **OPEN** (undecided). The machine-readable source is `config/perir_registers.yaml` (since Phase 2): `scripts/gen_registers.py` generates the Verilog header, the C headers (`host/driver/include/perir_regs.h`), the PCI identity Tcl and section 11 of this document; Phase 5 adds the Python constants (spec Section 24). The sections above section 11 are hand-written and give the full meaning of each field.

## 1. Address spaces

The host sees two kinds of register space on the PCIe endpoint, and one on USB.

| Space | Where | Defined by | Used by |
|---|---|---|---|
| XDMA DMA registers | PCIe BAR "DMA", 32-bit register bus | AMD PG195 (FACT, `PG195.pdf` Register Space, pp.76-77) | kernel driver only (Phase 3) |
| **PeriR register window** | PCIe BAR "AXI-Lite master" of XDMA (32-bit AXI4-Lite, PG195: AXI4-Lite interfaces are fixed 32-bit wide) **and** USB `REG_*` commands | this document (DESIGN) | host library (never applications) |
| ADI `axi_ad9361` registers | inside the PeriR window at `0x10000` | ADI HDL `2023_R2_p1` (FACT) | host library RF control |

BAR layout (decided 2026-11-01, Q39; accepted by XDMA 4.1 in Vivado 2023.2 in Phase 3): 32-bit non-prefetchable BARs, **BAR0 = PeriR register window** (XDMA AXI4-Lite master, 128 KiB), **BAR1 = XDMA DMA registers** (PG195 32-bit BAR table, p.16), MSI-X table at BAR1 + 0x8000; device ID `7A11`, subsystem `10EE:5052` (`docs/architecture.md` section 6.3). PG195 states register space defaults to BAR0 and may be placed in BAR0-BAR5 (`PG195` MSI-X capabilities text).

### 1.1 XDMA register-space targets (FACT, PG195 p.77)

The DMA register bus uses address bits [15:12] as the target: `0` H2C channels, `1` C2H channels, `2` IRQ block, `3` Config block, `4` H2C SGDMA, `5` C2H SGDMA, `6` SGDMA common, `8` MSI-X; bits [11:8] select the channel for the H2C, C2H, H2C SGDMA and C2H SGDMA targets; bits [7:0] are the byte offset. PeriR uses H2C channel 0 and C2H channel 0 only (section 6 of `docs/architecture.md`). Register-level definitions are PG195's and are not repeated.

## 2. PeriR register window layout (DESIGN)

Window size 128 KiB (`0x00000`-`0x1FFFF`), byte addresses, all registers 32 bits, naturally aligned. A byte address inside the window that is not listed below is **unmapped**: reads and writes return an AXI error response (`SLVERR`), which USB reports as `E_BAD_ARG`. There is no silent success for unmapped addresses. **Over PCIe** a failed read (any `SLVERR`, or an address beyond the window) is answered as a normal completion with data `0xFFFFFFFF`, because an error completion could abort the CM4 CPU (Phase 3 review, `fpga/rtl/perir_axil_cdc.v`); a PCIe write error is not reported to the host (posted writes). **Over USB** the fabric gives the reason with the error, and the response carries `E_NOT_OWNER`, `E_BUSY`, `E_TIMEOUT` or `E_BAD_ARG` (mapping in `docs/data_formats.md` section 3.4, Phase 4). `RX_BLOCKS`, `RX_DROPPED`, `TX_BLOCKS`, `TX_BAD_BLOCK` and `TX_SEQ_GAPS` are the sums of the PCIe and USB branch counters; only one branch runs per direction at a time. The build sets `CAPS` = `0x1FF` (PCIE, USB, RX, TX, USB_RX_DECIM, USB_TX_INTERP, CS8, SPI_BRIDGE, ADI_1R1T) and `CAPS2.R_MAX` = 256.

| Offset | Size | Block | Description |
|---|---|---|---|
| `0x00000` | 4 KiB | `SYS` | identity, capabilities, ownership, reset, interrupts |
| `0x01000` | 4 KiB | `SPI` | AD9364 SPI bridge (command FIFO and response FIFO) |
| `0x02000` | 4 KiB | `STRM` | stream control, counters, USB decimation |
| `0x03000` | 4 KiB | `USBB` | FT245 bridge control and counters |
| `0x04000` | 4 KiB | `ADCTL` | AD9364 control pins |
| `0x10000` | 64 KiB | `ADI` | ADI `axi_ad9361` slave: RX at `+0x0000`, TX at `+0x4000`, TDD at `+0x8000` (FACT, `adi-hdl/docs/library/axi_ad9361/index.rst:379-409`); the core's slave address is 16 bits wide (`axi_ad9361.v:168-188`) |

## 3. Access classes and ownership

| Class | Meaning |
|---|---|
| `RO` | read only; any write returns `SLVERR` |
| `RW` | read/write; **write allowed only from the current owner** (section 4) |
| `RW1C` | write-1-to-clear; owner only |
| `WO` | write only, reads return 0; owner only |
| `ANY` | write allowed from either transport regardless of ownership (only `OWNER_CTRL`) |
| `FIFO-WO` / `FIFO-RO` | a write pushes / a read pops a hardware FIFO; owner only for writes, owner only for pops |

All reads are allowed from either transport and **complete without waiting on the RF or PCIe clocks**: a value owned by a stopped clock domain reads as its last snapshot (`STATUS.RF_CLK_ALIVE`, `STATUS.PCIE_LINK_UP` say whether it is still updating; `docs/architecture.md` section 4). A write from a non-owner returns `SLVERR` and changes nothing (USB: `E_NOT_OWNER`). Reserved bits read as 0; writing them has no effect and is not an error. Every register lists its reset value; "build" means a constant fixed at synthesis.

## 4. `SYS` block (base `0x00000`)

| Offset | Name | Access | Reset | Description |
|---|---|---|---|---|
| `0x000` | `ID` | RO | `0x50455249` | ASCII "PERI" (`P`=bits 31:24) |
| `0x004` | `VERSION` | RO | build (first value 0.1.0 = `0x00010000`) | [31:24] major, [23:16] minor, [15:0] patch of the register map |
| `0x008` | `BUILD_ID` | RO | build | low 32 bits of the source revision hash |
| `0x00C` | `PROTO` | RO | `0x00010101` | [7:0] register-map version (1), [15:8] USB protocol version (1), [23:16] block-header version (1), [31:24] reserved |
| `0x010` | `CAPS` | RO | build | bit0 `PCIE` present, bit1 `USB` present, bit2 `RX`, bit3 `TX`, bit4 `USB_RX_DECIM`, bit5 `USB_TX_INTERP`, bit6 `CS8`, bit7 `SPI_BRIDGE`, bit8 `ADI_1R1T` (the ADI core is built with `MODE_1R1T=1`), bit9 `GAIN_UPDATE` (`AD_CTRL.GAIN_UPDATE` drives AD9364 `CTRL_IN2`), bits 31:10 reserved |
| `0x014` | `CAPS2` | RO | build | [15:0] `R_MAX` (largest USB decimation/interpolation ratio), [23:16] log2 depth of each SPI FIFO (target 8 = 256 words), [31:24] reserved |
| `0x018` | `STATUS` | RO | live | bit0 `MMCM_LOCKED`, bit1 `DLY_RDY` (the 200 MHz IDELAYCTRL reference is running, i.e. the MMCM is locked; the IDELAYCTRL `RDY` flag itself is inside the ADI core and is read from its delay-control register, Phase 2 finding), bit2 `RF_CLK_ALIVE` (activity seen on the ADI interface clock in the last 1 ms), bit3 `PCIE_LINK_UP`, bit4 `AD9364_RUNNING` (the FPGA has released `RESETB`), bit5 `USB_ACTIVE` (a valid USB frame was received within the last 1 s) |
| `0x01C` | `TRANSPORT` | RO | live | [1:0]: transport that issued this read: `1` PCIe, `2` USB. The register fabric inserts the value (the fabric knows which master issued the access) |
| `0x020` | `OWNER` | RO | `0` | [1:0] `OWNER`: `0` none, `1` PCIe, `2` USB; [8] `LEASE_EXPIRED` (sticky, cleared by the next `ACQUIRE`); [31:16] `LEASE_LEFT_MS` (saturates at 65535; 0 when no lease applies) |
| `0x024` | `OWNER_CTRL` | **ANY** WO | 0 | bit0 `ACQUIRE`, bit1 `RELEASE`, bit2 `FORCE` (only effective from PCIe), bit3 `HEARTBEAT`. A write acts on the **issuing transport**. Self-clearing. |
| `0x028` | `OWNER_RESULT` | RO | 0 | [3:0] result of the last `OWNER_CTRL` write: `0` ok, `1` denied (another transport owns), `2` not owner (release or heartbeat without owning), `3` force not allowed (issued from USB); [5:4] transport of that request |
| `0x02C` | `LEASE_MS` | RW | `2000` | owner lease in ms applied **only when USB is the owner**; `0` disables the lease. The countdown is paused (and `LEASE_LEFT_MS` held at `LEASE_MS`) while the SPI engine has work pending. Ownership rules are in `docs/architecture.md` section 5 |
| `0x030` | `SOFT_RESET` | WO | 0 | bit0 `STREAM_RESET`: flush all stream FIFOs, set RX/TX to idle; bit1 `COUNTER_CLEAR`: zero all counters and sticky bits in `STRM` and `USBB`; bit2 `SPI_FLUSH`: empty both SPI FIFOs. All self-clearing. |
| `0x040` | `IRQ_STATUS` | RW1C | 0 | bit0 `RX_OVERFLOW`, bit1 `TX_UNDERRUN`, bit2 `SPI_IDLE` (command FIFO became empty and the engine went idle), bit3 `OWNER_CHANGED`, bit4 `LEASE_EXPIRED`, bit5 `USB_FRAMING_ERR`, bit6 `RF_CLK_LOST` (`RF_CLK_ALIVE` fell); sticky set bits |
| `0x044` | `IRQ_ENABLE` | RW | 0 | one enable bit per `IRQ_STATUS` bit |
| `0x050` | `SCRATCH` | RW | 0 | software-visible test word (owner only) |

Interrupt delivery: `(IRQ_STATUS & IRQ_ENABLE) != 0` raises XDMA user interrupt 0 (held until the XDMA's `usr_irq_ack` and until software has cleared the source) for a PCIe owner (PG195 provides user interrupt inputs and maps them to MSI/MSI-X vectors through its IRQ block; see its "User Interrupt in MSI-X Mode" text; page not recorded) and an `EVT 0x0100` frame for a USB owner (`docs/data_formats.md` section 3.5). DMA completion interrupts are separate (section 6 of the architecture).

## 5. `SPI` block (base `0x01000`)

A small SPI master that talks only to the AD9364 (nets `AD_SPI_CLK/DI/DO/ENB`, `docs/interface_map.md`). It executes commands from a FIFO in order and pushes read results into a second FIFO so that a whole configuration batch costs one transfer on either transport.

| Offset | Name | Access | Reset | Description |
|---|---|---|---|---|
| `0x1000` | `SPI_CTRL` | RW | `0x00000901` | bit0 `ENABLE`; bit1 reserved; bit2 `CMD_RESET` and bit3 `RSP_RESET` (write 1 to empty the FIFO, self-clearing); [15:8] `CLK_DIV`: `SPI_CLK = f_sys / (2 x (CLK_DIV + 1))` with `f_sys` = 100 MHz; reset value 9 -> 5 MHz. **`CLK_DIV` must be >= 4** (SCLK <= 10 MHz): `SPI_DO` passes a two-flop synchroniser, and the pin is sampled about 20 ns before the falling edge, so the half period must cover that plus the FPGA output/input delays, the board and the AD9364's 8 ns DO delay; a write with `CLK_DIV` < 4 is rejected with SLVERR (Phase 2). The AD9364 maximum is 50 MHz (FACT, UG-673 "SPI_CLK" paragraph); Phase 2 estimated about 10 ns margin at `CLK_DIV` = 4 (`docs/fpga-design.md` section 9); a check against the UG-673 SPI timing tables is still OPEN (section 10) |
| `0x1004` | `SPI_STATUS` | RO | `0x0000000A` | bit0 `BUSY`, bit1 `CMD_EMPTY`, bit2 `CMD_FULL`, bit3 `RSP_EMPTY`, bit4 `RSP_FULL`, bit5 `CMD_OVERFLOW` (sticky: a word was written while full and dropped), bit6 `RSP_OVERFLOW` (sticky: a read result was dropped because the response FIFO was full), bit7 `RSP_UNDERFLOW` (sticky: `SPI_RSP` read while empty) |
| `0x1008` | `SPI_CMD` | FIFO-WO | | one command word (below) |
| `0x100C` | `SPI_RSP` | FIFO-RO | | pops one response word (below); an empty read returns `0x80000000` |
| `0x1010` | `SPI_LEVEL` | RO | 0 | [8:0] words in the command FIFO, [24:16] words in the response FIFO |

**Command word** (`SPI_CMD`):

| Bits | Field | Meaning |
|---|---|---|
| [31:30] | `OP` | `0` WRITE, `1` READ, `2` DELAY, `3` reserved (counted as an error: sets `CMD_OVERFLOW`, word discarded) |
| [25:16] | `ADDR` | AD9364 register address A[9:0] (WRITE, READ) |
| [15:0] | `ARG` | WRITE: `ARG[7:0]` is the data byte. DELAY: wait `ARG` microseconds. READ: ignored |

A WRITE or READ becomes one AD9364 SPI transfer of a 16-bit instruction followed by one data byte: instruction bit 15 = 1 for write (0 read), bits 14:12 = `NB[2:0]` = 000 (one byte), bits 11:10 unused, bits 9:0 = `ADDR` (FACT, UG-673 "Phase 1 Instruction Format"). `SPI_ENB` is low for the whole transfer. Multi-byte transfers are not offered in the first version (DESIGN).

**Response word** (`SPI_RSP`), one per READ command, in command order: bit31 `EMPTY` (0 for a real response), [25:16] `ADDR`, [7:0] `DATA`.

Batch limit: a batch may contain at most `2^CAPS2[23:16]` READ commands (256 with the target depth) before the host pops the responses, otherwise `RSP_OVERFLOW` is set and results are lost; the host library splits longer sequences into several batches (Phase 1 review, 2026-11-07). Execution rules: commands execute strictly in order; a READ's response is available to the host once `BUSY` falls or `RSP_EMPTY` is 0; while `ENABLE=0` commands accumulate but do not run; only the owner may write or read the FIFOs. SPI mode: CPOL=0, CPHA=1, MSB first, the mode ADI's no-OS platform code selects for this device (`spi_init(..., 1, 0)`, `freesrp-gw/src/microblaze/src/freesrp.c:413`; `ad9364/platform.c:119-121`); The comparison with the UG-673 SPI timing figure is still OPEN (section 10). Four-wire mode (the AD9364 default; the board wires `SPI_DO` separately). Multi-byte AD9364 accesses are split into single-byte commands by the host library (`docs/architecture.md` section 7).

## 6. `STRM` block (base `0x02000`)

| Offset | Name | Access | Reset | Description |
|---|---|---|---|---|
| `0x2000` | `STRM_CTRL` | RW | 0 | bit0 `RX_EN`; bit1 `TX_EN`; [3:2] `RX_DEST`: `1` PCIe, `2` USB (0 and 3 invalid); [5:4] `TX_SRC`: `1` PCIe, `2` USB; bit8 `RX_FLUSH`, bit9 `TX_FLUSH` (self-clearing). `RX_DEST` and `TX_SRC` must equal the current owner's transport code, otherwise the write is rejected with `SLVERR`. `RX_DEST`/`TX_SRC` and the `STRM` configuration registers may only be changed while the matching `*_EN` is 0; otherwise `SLVERR` (USB: `E_BUSY`). |
| `0x2004` | `STRM_STATUS` | RO | 0 | bit0 `RX_RUNNING`, bit1 `TX_RUNNING`, bit2 `RX_OVERFLOW` (sticky), bit3 `TX_UNDERRUN` (sticky); the sticky bits clear with `SOFT_RESET.COUNTER_CLEAR` |
| `0x2008` | `RX_BLOCKS` | RO | 0 | RX blocks handed to the transport |
| `0x200C` | `RX_DROPPED_LO` | RO | 0 | low word of the 64-bit count of RX samples dropped; **reading `LO` latches `HI`** so a `LO` then `HI` read pair is coherent. The latch is kept separately per transport (the fabric's transport tag), so PCIe and USB readers do not disturb each other; the same rule applies to every `_LO`/`_HI` pair |
| `0x2010` | `RX_DROPPED_HI` | RO | 0 | high word, as latched by the last `LO` read |
| `0x2014` | `TX_BLOCKS` | RO | 0 | TX blocks accepted |
| `0x2018` | `TX_BAD_BLOCK` | RO | 0 | TX blocks rejected because of a bad header |
| `0x201C` | `TX_SEQ_GAPS` | RO | 0 | detected gaps in TX block `SEQ` |
| `0x2020` | `TX_UNDERRUN_LO` | RO | 0 | low word of the 64-bit count of zero samples inserted by underruns **during a burst** (zeros sent while idle between bursts are not counted, `docs/architecture.md` section 3.2; same latch rule) |
| `0x2024` | `TX_UNDERRUN_HI` | RO | 0 | high word |
| `0x2030` | `USB_RX_DECIM` | RW | 1 | [15:0] integer decimation `R`, 1 .. `R_MAX`; 0 or above `R_MAX` is rejected |
| `0x2034` | `USB_TX_INTERP` | RW | 1 | [15:0] integer interpolation `R` for USB TX, same range |
| `0x2038` | `USB_FORMAT` | RW | 0 | bit0: `0` CS16, `1` CS8 (RX and TX); writing 1 is rejected unless `CAPS.CS8` is set, and also when the current `USB_BLOCK_SAMPLES` would not fit the new format |
| `0x203C` | `USB_BLOCK_SAMPLES` | RW | 248 | [15:0] samples per USB block; allowed range 1 to (2048 - 32) / bytes-per-sample (504 CS16, 1008 CS8) |
| `0x2040` | `PCIE_BLOCK_INFO` | RO | build | [15:0] samples per PCIe block (1016), [31:16] PCIe block size in units of 64 bytes (64, i.e. 4096 bytes) |

`RX_EN` rising starts a stream: counters of the *stream* (block `SEQ`, `SAMPLE_IDX`) restart from 0 and `FIRST` is set on the first block. `RX_EN` falling ends it with a `LAST` block. The event counters above are **not** cleared by a stream start; use `SOFT_RESET.COUNTER_CLEAR`.

## 7. `USBB` block (base `0x03000`)

| Offset | Name | Access | Reset | Description |
|---|---|---|---|---|
| `0x3000` | `USB_CTRL` | RW | `0x000A0005` | bit0 `ENABLE` (FT245 state machine runs), bit1 `FLUSH` (drop FIFO contents, self-clearing), bit2 `SIWU_AFTER_RSP` (strobe `SIWU` after each response/event/last block), [31:16] `PARSE_TIMEOUT_MS` (default 10) |
| `0x3004` | `USB_STATUS` | RO | live | bit0 `ACTIVE`, bit1 `TX_FIFO_FULL`, bit2 `RX_FIFO_EMPTY`, bit3 `RXF_ASSERTED` (synchronised `RXF#` low), bit4 `TXE_ASSERTED` (synchronised `TXE#` low) |
| `0x3008` | `USB_BYTES_RX` | RO | 0 | bytes read from the FT245 FIFO |
| `0x300C` | `USB_BYTES_TX` | RO | 0 | bytes written to the FT245 FIFO |
| `0x3010` | `USB_FRAMES_RX` | RO | 0 | valid frames received |
| `0x3014` | `USB_FRAMES_TX` | RO | 0 | frames sent |
| `0x3018` | `USB_ERR_HCRC` | RO | 0 | header CRC failures |
| `0x301C` | `USB_ERR_PCRC` | RO | 0 | payload CRC failures |
| `0x3020` | `USB_ERR_RESYNC` | RO | 0 | bytes discarded while resynchronising |
| `0x3024` | `USB_ERR_TIMEOUT` | RO | 0 | partial-frame parser timeouts |
| `0x3028` | `USB_ACBUS_RAW` | RO | live | diagnostic only: bit0 level of net `CLK` (FPGA C13), bit1 level of net `OE` (B17), both synchronised; their level has no defined meaning in Async 245 mode (FT2232H datasheet) and nothing may rely on it |

`USB_CTRL` is meaningful only for the FT245 logic; a PCIe owner may read all `USBB` registers and may write `USB_CTRL` (for example to disable the USB bridge).

## 8. `ADCTL` block (base `0x04000`)

| Offset | Name | Access | Reset | Description |
|---|---|---|---|---|
| `0x4000` | `AD_CTRL` | RW | 0 | bit0 `RESETB_RELEASE` (`0` = the FPGA drives AD9364 `RESETB` low, `1` = released; `RESETB` is active low, FACT UG-673; the pin also has a 10 k pull-up to +2V5 so the level is high-impedance-safe), bit1 `EN_AGC` (drives net `AD_EN_AGC`), bit2 `SYNC_IN` (drives `AD_SYNC_IN`), bit3 `UP_ENABLE` (drives the `up_enable` port of `axi_ad9361`), bit4 `UP_TXNRX` (drives `up_txnrx`), bit5 `TX_PA_EN` (drives `TX_PA_EN`, the enable of the TX amplifier supply IC13; rev B). bit10 `GAIN_UPDATE` (write 1 = one pulse on AD9364 `CTRL_IN2`, always reads 0, so a read-modify-write of the other bits never makes a pulse; boards from `87d8639` on). Bits 8, 9 and 11 are reserved and read 0: rev B ties `CTRL_IN0`, `1` and `3` to GND at the chip |
| `0x4004` | `AD_STATUS` | RO | live | bit0 `RF_CLK_ALIVE`, bit1 `DLY_RDY`, bit2 `RESETB_LEVEL` (what the FPGA currently drives) |

`RESETB_RELEASE` is held at 0 after configuration: the FPGA keeps the AD9364 in reset until the owner releases it. Which of the ENSM pin-control or SPI-control modes the host uses is a library decision (`docs/host-api.md`). `TX_PA_EN` exists only on rev B (`docs/interface_map.md` section 8, Q50); on rev A the bit has no pin. It is also forced to 0 by every event that forces `STRM_CTRL` to 0 (USB lease expiry, PCIe link loss or XDMA user reset while PCIe owns, `SOFT_RESET.STREAM_RESET`), so the amplifier never stays powered without an owner.

A `GAIN_UPDATE` pulse is 4 us high and is followed by at least 4 us low; a request in that time is dropped, and so is one written with `RESETB_RELEASE` = 0. The pin is low after configuration and reset, and goes low at once on every event above and when `RESETB_RELEASE` is cleared. The gain mode is in the AD9364, not in the FPGA: the pin is low except during a pulse, in every mode, and libperir asks for pulses only in hybrid AGC.

## 9. Reset and side-effect summary

| Event | Effect |
|---|---|
| FPGA configuration done / power-on | all registers at their reset value; `AD_CTRL.RESETB_RELEASE` = 0; `STRM_CTRL` = 0; no owner |
| PCIe link down or XDMA user reset while PCIe owns | `OWNER` -> 0; streams stop, stream FIFOs emptied, `AD_CTRL.TX_PA_EN` forced to 0; `OWNER_CHANGED` and `LEASE_EXPIRED` are **not** set (a link loss is reported by `PCIE_LINK_UP`) |
| USB lease expiry | `OWNER` -> 0, `LEASE_EXPIRED` and `IRQ_STATUS.LEASE_EXPIRED` set, `STRM_CTRL` forced to 0 (RX/TX stop), stream FIFOs emptied, `AD_CTRL.TX_PA_EN` forced to 0, AD9364 state otherwise left unchanged |
| `SOFT_RESET.STREAM_RESET` | FIFOs emptied, `RX_EN`/`TX_EN` and `AD_CTRL.TX_PA_EN` cleared; block/sample counters of the *stream* restart at the next start |

## 10. Open items for this map

1. CLOSED (Phase 3): device/subsystem IDs and MSI-X vectors (Q39, `docs/architecture.md` section 6.3).
2. PARTIAL: the CPOL=0/CPHA=1 mode is confirmed in current no-OS (`2023_R2` `projects/ad9361/src/main.c`: `.mode = NO_OS_SPI_MODE_1`); the SPI timing budget against the UG-673 tables is still OPEN.
3. CLOSED (Phase 4): `R_MAX` = 256, 4-stage CIC (Q43).
4. Whether a hardware revision register for the board (schematic revision) is wanted (none exists on the board).

## 11. Generated register summary

<!-- BEGIN GENERATED: register summary (scripts/gen_registers.py) -->

Summary generated from `config/perir_registers.yaml`; the sections above give the full meaning of every field. Edit the YAML and rerun `python3 scripts/gen_registers.py`, never this table.

| Address | Block | Register | Access | Reset | Fields |
|---|---|---|---|---|---|
| `0x00000` | SYS | `ID` | RO | `0x50455249` |  |
| `0x00004` | SYS | `VERSION` | RO | build | MAJOR[31:24], MINOR[23:16], PATCH[15:0] |
| `0x00008` | SYS | `BUILD_ID` | RO | build |  |
| `0x0000C` | SYS | `PROTO` | RO | `0x00010101` | REGMAP[7:0], USB[15:8], BLOCK[23:16] |
| `0x00010` | SYS | `CAPS` | RO | build | PCIE[0], USB[1], RX[2], TX[3], USB_RX_DECIM[4], USB_TX_INTERP[5], CS8[6], SPI_BRIDGE[7], ADI_1R1T[8], GAIN_UPDATE[9] |
| `0x00014` | SYS | `CAPS2` | RO | build | R_MAX[15:0], SPI_FIFO_LOG2[23:16] |
| `0x00018` | SYS | `STATUS` | RO | live | MMCM_LOCKED[0], DLY_RDY[1], RF_CLK_ALIVE[2], PCIE_LINK_UP[3], AD9364_RUNNING[4], USB_ACTIVE[5] |
| `0x0001C` | SYS | `TRANSPORT` | RO | live | CODE[1:0] |
| `0x00020` | SYS | `OWNER` | RO | `0x00000000` | OWNER[1:0], LEASE_EXPIRED[8], LEASE_LEFT_MS[31:16] |
| `0x00024` | SYS | `OWNER_CTRL` | ANY_WO | `0x00000000` | ACQUIRE[0], RELEASE[1], FORCE[2], HEARTBEAT[3] |
| `0x00028` | SYS | `OWNER_RESULT` | RO | `0x00000000` | RESULT[3:0], TRANSPORT[5:4] |
| `0x0002C` | SYS | `LEASE_MS` | RW | `0x000007D0` | MS[15:0] |
| `0x00030` | SYS | `SOFT_RESET` | WO | `0x00000000` | STREAM_RESET[0], COUNTER_CLEAR[1], SPI_FLUSH[2] |
| `0x00040` | SYS | `IRQ_STATUS` | RW1C | `0x00000000` | RX_OVERFLOW[0], TX_UNDERRUN[1], SPI_IDLE[2], OWNER_CHANGED[3], LEASE_EXPIRED[4], USB_FRAMING_ERR[5], RF_CLK_LOST[6] |
| `0x00044` | SYS | `IRQ_ENABLE` | RW | `0x00000000` | MASK[6:0] |
| `0x00050` | SYS | `SCRATCH` | RW | `0x00000000` |  |
| `0x01000` | SPI | `SPI_CTRL` | RW | `0x00000901` | ENABLE[0], CMD_RESET[2], RSP_RESET[3], CLK_DIV[15:8] |
| `0x01004` | SPI | `SPI_STATUS` | RO | `0x0000000A` | BUSY[0], CMD_EMPTY[1], CMD_FULL[2], RSP_EMPTY[3], RSP_FULL[4], CMD_OVERFLOW[5], RSP_OVERFLOW[6], RSP_UNDERFLOW[7] |
| `0x01008` | SPI | `SPI_CMD` | FIFO_WO | `0x00000000` | OP[31:30], ADDR[25:16], ARG[15:0] |
| `0x0100C` | SPI | `SPI_RSP` | FIFO_RO | `0x80000000` | EMPTY[31], ADDR[25:16], DATA[7:0] |
| `0x01010` | SPI | `SPI_LEVEL` | RO | `0x00000000` | CMD[8:0], RSP[24:16] |
| `0x02000` | STRM | `STRM_CTRL` | RW | `0x00000000` | RX_EN[0], TX_EN[1], RX_DEST[3:2], TX_SRC[5:4], RX_FLUSH[8], TX_FLUSH[9] |
| `0x02004` | STRM | `STRM_STATUS` | RO | `0x00000000` | RX_RUNNING[0], TX_RUNNING[1], RX_OVERFLOW[2], TX_UNDERRUN[3] |
| `0x02008` | STRM | `RX_BLOCKS` | RO | `0x00000000` |  |
| `0x0200C` | STRM | `RX_DROPPED_LO` | RO | `0x00000000` |  |
| `0x02010` | STRM | `RX_DROPPED_HI` | RO | `0x00000000` |  |
| `0x02014` | STRM | `TX_BLOCKS` | RO | `0x00000000` |  |
| `0x02018` | STRM | `TX_BAD_BLOCK` | RO | `0x00000000` |  |
| `0x0201C` | STRM | `TX_SEQ_GAPS` | RO | `0x00000000` |  |
| `0x02020` | STRM | `TX_UNDERRUN_LO` | RO | `0x00000000` |  |
| `0x02024` | STRM | `TX_UNDERRUN_HI` | RO | `0x00000000` |  |
| `0x02030` | STRM | `USB_RX_DECIM` | RW | `0x00000001` | R[15:0] |
| `0x02034` | STRM | `USB_TX_INTERP` | RW | `0x00000001` | R[15:0] |
| `0x02038` | STRM | `USB_FORMAT` | RW | `0x00000000` | CS8[0] |
| `0x0203C` | STRM | `USB_BLOCK_SAMPLES` | RW | `0x000000F8` | N[15:0] |
| `0x02040` | STRM | `PCIE_BLOCK_INFO` | RO | `0x004003F8` | SAMPLES[15:0], SIZE_64B[31:16] |
| `0x03000` | USBB | `USB_CTRL` | RW | `0x000A0005` | ENABLE[0], FLUSH[1], SIWU_AFTER_RSP[2], PARSE_TIMEOUT_MS[31:16] |
| `0x03004` | USBB | `USB_STATUS` | RO | live | ACTIVE[0], TX_FIFO_FULL[1], RX_FIFO_EMPTY[2], RXF_ASSERTED[3], TXE_ASSERTED[4] |
| `0x03008` | USBB | `USB_BYTES_RX` | RO | `0x00000000` |  |
| `0x0300C` | USBB | `USB_BYTES_TX` | RO | `0x00000000` |  |
| `0x03010` | USBB | `USB_FRAMES_RX` | RO | `0x00000000` |  |
| `0x03014` | USBB | `USB_FRAMES_TX` | RO | `0x00000000` |  |
| `0x03018` | USBB | `USB_ERR_HCRC` | RO | `0x00000000` |  |
| `0x0301C` | USBB | `USB_ERR_PCRC` | RO | `0x00000000` |  |
| `0x03020` | USBB | `USB_ERR_RESYNC` | RO | `0x00000000` |  |
| `0x03024` | USBB | `USB_ERR_TIMEOUT` | RO | `0x00000000` |  |
| `0x03028` | USBB | `USB_ACBUS_RAW` | RO | live | CLK[0], OE[1] |
| `0x04000` | ADCTL | `AD_CTRL` | RW | `0x00000000` | RESETB_RELEASE[0], EN_AGC[1], SYNC_IN[2], UP_ENABLE[3], UP_TXNRX[4], TX_PA_EN[5] (rev B), GAIN_UPDATE[10] (rev B) |
| `0x04004` | ADCTL | `AD_STATUS` | RO | live | RF_CLK_ALIVE[0], DLY_RDY[1], RESETB_LEVEL[2] |
| `0x10000` | ADI | window, 64 KiB | | | ADI axi_ad9361 slave (16-bit address): RX +0x0000, TX +0x4000, TDD +0x8000 |

<!-- END GENERATED: register summary -->

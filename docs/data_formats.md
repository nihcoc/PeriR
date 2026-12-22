# Data formats (Phase 1 contract)

Status: Phase 1 design contract (approved 2026-11-07). The FPGA side of every format here is **Built** (blocks in Phase 3, the USB protocol, CIC and CS8 in Phase 4); the host side is Phase 5. Nothing has run on hardware. Labels: **FACT** = taken from a cited source; **DESIGN** = a PeriR decision made in Phase 1 (to be implemented and reviewed); **OPEN** = not yet decided (see `docs/known_open_questions.md`). The register-level definitions are in `docs/register_map.md`; the architecture is in `docs/architecture.md`.

All multi-byte integers on every PeriR wire and in every PeriR register are **little-endian** (DESIGN). Bit 0 is the least significant bit.

## 1. Sample formats

### 1.1 What the ADI core delivers (FACT)

- `axi_ad9361` presents samples as 16 bits per component regardless of converter width. On receive a 12-bit converter sample is **sign-extended** (LSB-aligned); on transmit the converter uses the **most significant bits** of the 16-bit word (MSB-aligned). (`adi-hdl/docs/library/axi_ad9361/index.rst:185-202`.)
- `adc_valid_*`/`dac_valid_*` are 'reflective' of the sampling rate and the cores run at the interface clock (`index.rst:161-174`). For AD9364 in 1R1T the interface clock is twice the sample rate: the ADI reference design divides `l_clk` by 2 in 1R1T and by 4 in 2R2T (`projects/fmcomms2/common/fmcomms2_bd.tcl:70-71`). So in 1R1T one I/Q sample appears on the channel-0 ports (`adc_data_i0`, `adc_data_q0`, `adc_valid_i0`, `adc_valid_q0`) every second `l_clk` cycle.
- The core exposes `adc_r1_mode` and `dac_r1_mode` as outputs driven by its own register bits (`axi_ad9361.v:149,164`), so single-channel mode must also be set in the ADI registers by the host library (register addresses in the ADI register map, not defined here).

### 1.2 PeriR wire sample format (DESIGN)

| Property | Value |
|---|---|
| Name | `CS16` ("complex signed 16-bit") |
| Component width | 16 bits, two's complement |
| Order | interleaved **I then Q**: bytes `I[7:0], I[15:8], Q[7:0], Q[15:8]` (one sample = 4 bytes = one 32-bit little-endian word `{Q[15:0], I[15:0]}`) |
| Scaling RX | the FPGA shifts the ADI 16-bit RX word **left by 4** (the 4 LSBs are zero), so a full-scale 12-bit converter value (+/-2048) appears as +/-32768. Reason: both directions then have the same native full scale (32768) and the host library reports one full-scale value. The shift loses no information (the 4 LSBs are always zero). |
| Scaling TX | the host sends full-scale 16-bit samples; the ADI TX core takes the 12 MSBs (FACT above), so TX needs no shift. The 4 LSBs written by the host are ignored by the converter. |
| Native full scale | 32768 for RX and TX (SoapySDR `getNativeStreamFormat` -> `CS16`, `fullScale = 32768`). SoapyPlutoSDR instead reports 2048 for RX (`PlutoSDR_Streaming.cpp:29-38`); PeriR deliberately differs. |
| Second format | `CS8` (OPTIONAL, USB only): each component is the CS16 value divided by 256, **rounded half to even** (convergent rounding) and **saturated** to -128..+127; 2 bytes per sample (`I` then `Q`). Truncation (taking `[15:8]`) is not used because it always rounds down and adds a -0.5 LSB DC offset, a visible spike at the centre of an 8-bit spectrum; convergent rounding has no bias on average. Saturation is needed because values from `+0x7F80` up round to +128. |
| Host-side formats | `CF32` and `CS16` are produced by the library from `CS16` (and `CS8` -> `CS16`) by pure conversion; `CF32 = CS16 / 32768.0f`. No resampling on the host (spec Section 4B). |

Decided 2026-11-01 (Q42): `CS8` rounds (convergent) and saturates; it does not truncate.

### 1.3 Sample counter (DESIGN)

Every stream keeps a 64-bit **sample index**: the number of samples that have occurred at the stream's output since `STREAM_START`, **including samples that were dropped**. "Output" means the rate the host receives: on USB the index counts samples after the FPGA decimator, not AD9364 samples. It is carried in the block header (section 2.2). A gap between the last block's `SAMPLE_IDX + NSAMP` and the next block's `SAMPLE_IDX` is therefore exactly the number of lost samples. There is no hardware timestamp (no PPS/clock source is wired for one; HAS_TIME is not offered).

## 2. Stream blocks (common to PCIe and USB)

A **block** is the unit that crosses a transport: a header followed by samples. The same header is used on both transports and both directions (DESIGN).

### 2.1 Block sizes

| Transport | Block total size | Samples per block (CS16) | Reason |
|---|---|---|---|
| PCIe (XDMA stream) | **4096 bytes** | **1016** (32 B header + 1016 x 4 B = 4096 B) | XDMA C2H stream descriptors must be a multiple of 64 bytes (PG195 DMA C2H Stream text, pp.34-35) and 4096 aligns with a page; one block = one descriptor, so every descriptor ends with EOP. |
| USB (Async 245 frame) | header + payload <= 2048 B (`USB_MAX_PAYLOAD`) | default 248 samples in either format (1024 B in CS16, 528 B in CS8), programmable up to 504 (CS16) or 1008 (CS8) | small blocks keep latency low and fit the bounded USB frame (section 3). The count is programmable (`USB_BLOCK_SAMPLES`, `docs/register_map.md`). |

### 2.2 Block header (32 bytes, DESIGN)

The header is 32 bytes so the samples start on a 32-byte boundary of a page-aligned buffer: the host can convert `CS16` to `CF32` with aligned NEON/SSE/AVX loads, and on the 64-bit XDMA datapath the header is exactly 4 beats.

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 4 | `MAGIC` | ASCII `PRBK` = bytes `50 52 42 4B` |
| 4 | 1 | `BLK_VER` | 1 |
| 5 | 1 | `FLAGS` | bit0 `DISCONT`: samples were lost before this block (RX) or the FPGA underran before it (TX). bit1 `FIRST`: first block after `STREAM_START`. bit2 `LAST`: last block of a burst/stream (TX: ends the burst; RX: set on the final block after `STREAM_STOP`). bit3 `PARTIAL`: block holds fewer samples than the nominal size. Bits 7:4 reserved, write 0, ignore on read. |
| 6 | 2 | `FMT` | 0 = `CS16`, 1 = `CS8`. Other values reserved. |
| 8 | 4 | `SEQ` | block sequence number, increments by 1 per block per direction per stream, wraps at 2^32 |
| 12 | 4 | `NSAMP` | number of valid samples in this block (<= the nominal size) |
| 16 | 8 | `SAMPLE_IDX` | index of the first sample in this block (section 1.3) |
| 24 | 8 | `RSVD` | reserved: the sender writes 0, the receiver ignores the value (the FPGA does not reject a TX block for non-zero `RSVD`) |
| 32 | ... | samples | `NSAMP` samples in `FMT`; any remaining bytes up to the transport block size are padding (PCIe) and must be ignored |

Direction semantics:
- **RX** (FPGA -> host): blocks are produced continuously while `RX_EN` is set. A block also closes early (`PARTIAL`) when samples were dropped inside it; the next block then carries `DISCONT` and the `SAMPLE_IDX` after the gap (Phase 3 decision, `docs/architecture.md` section 3.1). A short final block (`PARTIAL`, `LAST`) is produced on stop only if `NSAMP > 0`, otherwise a header-only block with `NSAMP = 0` and `LAST` is produced.
- **TX** (host -> FPGA): the host submits blocks. The FPGA checks `MAGIC`, `BLK_VER`, `FMT`; a bad header counts as `TX_BAD_BLOCK` and the block is discarded (no samples reach the DAC). A packet shorter than its `NSAMP` also counts as `TX_BAD_BLOCK` (the samples already queued stay queued), and a `LAST` block with `NSAMP = 0` makes the FPGA send one tagged zero sample so the burst still ends (Phase 3, `perir_tx_block`; the same rule in `perir_usb_tx_block`). `SEQ` gaps are counted (`TX_SEQ_GAPS`) but do not stop the stream. If the TX FIFO runs dry **during a burst** (after the first sample of a block and before a `LAST` block has drained) the FPGA outputs zero samples and counts them as underrun; between bursts it outputs zeros without counting. It never repeats old data (DESIGN; zeros are the least harmful RF output; state machine in `docs/architecture.md` section 3.2).

- **Block left over from a stop (PCIe RX)**: a flush cannot cut an AXI4-Stream packet that has begun, so the FPGA sends it to its end. It can reach the host at the start of the next stream, without `FIRST`, or with `FIRST` and `NSAMP = 0` when only its first beat was on the bus. `libperir` skips blocks until the first one with `FIRST` and samples (or `FIRST` and `LAST`).

### 2.3 PCIe/XDMA packet mapping (DESIGN, facts from PG195)

- One block is one AXI4-Stream packet: `tlast` is asserted on the last beat of the 4096-byte block. The H2C and C2H stream interfaces are 64-bit wide in this design (PG195: 7-series Gen2 supports 64- and 128-bit datapaths).
- C2H (RX): `tkeep` all ones for the whole 4096 bytes; the host uses the XDMA writeback entry (`WB Magic 0x52B4`, `Length`, `EOP`) to learn the packet length (PG195 pp.34-35). The writeback address must not cross a 4 KB boundary (PG195 pp.34-35).
- H2C (TX): data delivered to the FPGA is packed per descriptor, with `tkeep` all ones except the last beat of a descriptor whose length is not a multiple of the datapath width; the DMA does not pack data across descriptors (PG195 pp.34-35). PeriR uses 4096-byte descriptors, so `tkeep` is always all ones.
- The PeriR DMA ring contract (ownership, descriptor counts, interrupts) is in `docs/architecture.md` section 6.

## 3. USB byte-stream protocol (DESIGN)

The FT245 asynchronous FIFO is a plain byte pipe: one write may carry several frames, one frame may span several reads, and a USB disconnect is not visible to the FPGA (no `PWREN#` or `SUSPEND#` connection, see `docs/hardware_facts.md`). The protocol therefore resynchronises on a header CRC and uses a lease for ownership (`docs/architecture.md` section 5).

### 3.1 Frame

All fields little-endian. Every frame, in both directions:

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 2 | `SYNC` | `0xA5 0x5A` (bytes in this order on the wire) |
| 2 | 1 | `PVER` | protocol major version, 1 |
| 3 | 1 | `TYPE` | frame type (section 3.2) |
| 4 | 2 | `OPCODE` | command/event code, or 0 for data frames |
| 6 | 2 | `SEQ` | sequence number; commands: chosen by the host, echoed in the response. Data frames: per-direction counter, wraps at 65536 |
| 8 | 2 | `LEN` | payload length in bytes, 0 to `USB_MAX_PAYLOAD` (2048) |
| 10 | 2 | `HCRC` | CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, no reflection, no final xor) over bytes 2..9 |
| 12 | `LEN` | payload | |
| 12+`LEN` | 2 | `PCRC` | same CRC-16 over the payload bytes (for `LEN = 0` the value is 0xFFFF) |

Total frame length = 14 + `LEN` bytes. Maximum frame = 2062 bytes.

**Resynchronisation.** A receiver scans for `SYNC`; on a hit it reads the next 10 header bytes and checks `HCRC`. On a bad `HCRC` (or `LEN > 2048`) it discards **one byte** after the failed `SYNC` start and rescans. On a good header with a bad `PCRC` it drops the frame, counts a framing error and rescans from the byte after the header's `SYNC`. The FPGA receiver also resets its parser if no byte arrives within `USB_PARSE_TIMEOUT` (default 10 ms, register-visible) while a frame is partially received.

### 3.2 Frame types

| `TYPE` | Direction | Name | Payload |
|---|---|---|---|
| 0x01 | host -> FPGA | `CMD` | opcode-specific request |
| 0x02 | FPGA -> host | `RSP` | `STATUS16` + opcode-specific data (section 3.4) |
| 0x03 | FPGA -> host | `EVT` | asynchronous event (section 3.5) |
| 0x10 | FPGA -> host | `RX_DATA` | one stream block (section 2.2), `OPCODE` = 0 |
| 0x11 | host -> FPGA | `TX_DATA` | one stream block, `OPCODE` = 0 |

Unknown `TYPE` or `OPCODE`: the FPGA answers `RSP` with `STATUS = E_UNSUPPORTED` (never silent success). The same applies to a frame with `PVER` other than 1, except a `TX_DATA` frame, which is counted as `TX_BAD_BLOCK` (Phase 4). Unknown frames in the FPGA->host direction are ignored by the host and counted.

### 3.3 Command opcodes

All register addresses are byte addresses in the PeriR register window of `docs/register_map.md`, 32-bit aligned. Reads and writes go through the same owner-checked register fabric as PCIe accesses (`docs/architecture.md` section 5).

| `OPCODE` | Name | Request payload | Response data |
|---|---|---|---|
| 0x0000 | `PING` | 0..64 bytes | the same bytes |
| 0x0001 | `IDENT` | none | the contents of `ID`, `VERSION`, `BUILD_ID`, `PROTO`, `CAPS`, `CAPS2` (24 bytes) read from the register window |
| 0x0010 | `REG_WRITE` | `N` x {`addr`:4, `data`:4}, N <= 128 | none; `STATUS` reports the first failing access |
| 0x0011 | `REG_READ` | `N` x `addr`:4, N <= 256 | `N` x `data`:4 |
| 0x0012 | `FIFO_WRITE` | `addr`:4, `N` x `data`:4 (same address for every word), N <= 256 | none |
| 0x0013 | `FIFO_READ` | `addr`:4, `count`:2 (<= 256), reserved:2 | `count` x `data`:4 (same address for every word) |

`FIFO_*` exist for the SPI command and response FIFOs (`SPI_CMD`, `SPI_RSP`) so a whole AD9364 configuration batch fits one USB round trip. There are no separate opcodes for ownership, stream start/stop or RF settings: they are register writes (DESIGN, to keep the protocol small and to give both transports one behaviour).

### 3.4 Response status

`RSP` payload starts with `STATUS16`, then data. `SEQ` and `OPCODE` echo the request.

| Code | Name | Meaning |
|---|---|---|
| 0x0000 | `OK` | |
| 0x0001 | `E_UNSUPPORTED` | unknown type/opcode or unimplemented feature |
| 0x0002 | `E_BAD_ARG` | length, alignment or count out of range |
| 0x0003 | `E_NOT_OWNER` | write attempted without owning control (register fabric returned SLVERR) |
| 0x0004 | `E_BUSY` | resource busy (for example the SPI engine) |
| 0x0005 | `E_TIMEOUT` | the register fabric did not answer within `REG_TIMEOUT` |
| 0x0006 | `E_FRAMING` | not sent by the FPGA; used by the host library for CRC/format errors |
| 0x0007 | `E_INTERNAL` | FPGA fault |

For `REG_WRITE`/`REG_READ` partial failure, the response data holds the number of completed accesses as a 16-bit count after `STATUS16`. Phase 4 applies the same rule to `FIFO_WRITE`/`FIFO_READ`; read data of a failed `REG_READ`/`FIFO_READ` is not returned. Errors found before the first access (length, count) return `STATUS16` alone.

How the FPGA chooses the code (Phase 4, `perir_usb_cmd`, `perir_regs`, `perir_ctl_xbar`): `E_NOT_OWNER` for a write that needs ownership (and a non-owner read of `SPI_RSP`), `E_BUSY` for stream configuration (`STRM_CTRL` routing, `USB_*` stream registers) while the matching stream runs, `E_TIMEOUT` when the ADI core did not answer within the fabric timeout, `E_BAD_ARG` for everything else (unmapped or read-only address, unaligned address, address beyond the 128 KiB window, invalid value). `E_INTERNAL` is reserved for an error without a cause.

### 3.5 Events (`EVT`)

| `OPCODE` | Payload | Meaning |
|---|---|---|
| 0x0100 | 4 bytes, `IRQ_STATUS` snapshot | an enabled interrupt source fired (same sources as the PCIe interrupt, `docs/register_map.md`) |
| 0x0101 | 4 bytes | owner changed (new owner code) |

Events are not queued: as built (Phase 4) each event type is one pending flag, so repeated events before the next send merge into one frame. A lost event is not an error (the host re-reads `IRQ_STATUS`).

### 3.6 Control/stream multiplexing and flow control

- Responses and events have **priority** over `RX_DATA` frames: the FPGA transmitter finishes the current frame, then sends any pending `RSP`/`EVT` before the next `RX_DATA`, so a command is never queued behind more than one block.
- After finishing a `RSP`, `EVT` or the last block of a burst the FPGA strobes `SIWU` low once to push the FT2232H transmit buffer out immediately (FT2232H datasheet, Table 3.7 SIWU description: "if this pin is strobed low any data in the device TX buffer will be sent out over USB on the next Bulk-IN request"). Latency without it is set by the FT2232H latency timer (OPEN, host-set, Phase 5).
- **RX backpressure** is the FT245 handshake: if the host does not read, `TXE#` stays high, the FPGA cannot write, its RX FIFO fills, and further samples are **dropped** and counted (`RX_DROPPED_SAMPLES`); the next block carries `DISCONT` and a `SAMPLE_IDX` gap. No block is ever sent with missing bytes.
- **TX flow control**: the host may send `TX_DATA` as fast as `RXF#` allows; the FPGA stops reading the FT245 FIFO when its USB TX FIFO is full (`RXF#` left asserted), so the host write stalls instead of losing data. A `TX_DATA` frame that arrives while TX is not enabled with `TX_SRC = USB` is dropped and counted as `TX_BAD_BLOCK` instead of stalling, because a stalled frame would block the commands behind it on the same byte stream (Phase 4). The host must therefore start TX before it sends blocks.
- **Disconnect**: with no hardware attach signal, the FPGA relies on the ownership lease (`LEASE_MS`) and on `USB_PARSE_TIMEOUT`; when the lease expires the stream stops and TX is disabled (`docs/architecture.md` section 5).

### 3.7 Host command timeout and retry rules (DESIGN)

- The host allows **one outstanding `CMD`** per device at a time (responses are matched by `SEQ` and `OPCODE`, but a single outstanding command keeps ordering trivial and bounds FPGA buffering).
- Default response timeout: **500 ms**, configurable in the library. A `FIFO_*` batch that contains `DELAY` operations extends the timeout by the sum of its delays.
- On timeout the library does **not** blindly resend a state-changing command (`REG_WRITE`, `FIFO_WRITE` are not idempotent for FIFO addresses). It sends `PING` with a fresh `SEQ`; if `PING` answers, it re-reads the affected status (for SPI: `SPI_STATUS`, `SPI_LEVEL`) to learn what happened and reports `PERIR_E_TIMEOUT` to the caller with the device state re-synchronised. If `PING` also times out the device is reported as `PERIR_E_IO` (disconnected).
- Read-only commands (`PING`, `IDENT`, and `REG_READ` of addresses that are not FIFO ports) may be retried once automatically. `FIFO_READ` and a `REG_READ` of `SPI_RSP` pop data and are never retried.
- Responses whose `SEQ` does not match the outstanding command (late answers after a timeout) are discarded and counted.
- The FPGA executes commands strictly in arrival order and answers every well-formed `CMD` exactly once.

## 4. Rate budget (engineering budget, not a promise)

| Item | Value | Source |
|---|---|---|
| FT2232H USB-to-parallel-FIFO rate, async | "up to 8 Mbyte/Sec" | `DS_FT2232H.pdf` v2.9 features |
| Async cycle time | minimum from Table 4.2: RD#/WR# active pulse >= 30 ns plus RXF#/TXE# inactive >= 49 ns -> about 79 ns per byte (about 12.7 MB/s theoretical). As built (Phase 4): about 110-130 ns per byte including the 50 ns strobes and the synchroniser latency, i.e. about 8 MB/s at most (calculated, not measured) | FT2232H Table 4.2 min/max columns (re-read in Phase 4); `docs/fpga-design.md` section 11 |
| USB `CS16` | 8 MB/s / (4 B + 46 B header per 248-sample block) = about 1.91 MS/s, **one direction alone** | arithmetic; the library uses this limit (`docs/host-api.md` 9.2) |
| USB `CS8` | 8 MB/s / (2 B + 46 B per 248-sample block) = about 3.8 MS/s, **one direction alone** | arithmetic |
| USB RX and TX at the same time | about 0.95 MS/s CS16 (1.9 MS/s CS8) **each** | the 8 MB/s is a combined figure, see below |
| PCIe sample stream at 61.44 MS/s | 61.44e6 x 4 B = 245.76 MB/s per direction | arithmetic; PCIe Gen2 x1 gives 500 MB/s raw per direction, about 400 MB/s after TLP overhead at 128-byte payloads (INFERRED). RX at this rate is the design target; TX (FPGA reads from CM4 memory) and full duplex at this rate are UNCONFIRMED (`docs/architecture.md` section 3.3) |

**The USB budget is shared.** The FT2232H Async 245 interface is one 8-bit data bus used in both directions (read and write cycles alternate on the same `D[7:0]`, FT2232H Table 3.7), so the 8 MB/s covers RX data, TX data and command traffic together. With RX and TX streaming at once each direction gets at most about half. PCIe has separate lanes per direction and is not affected.

The USB rate figures include the frame and block headers (14 B + 32 B per block: about 4.5 % of a CS16 block of 248 samples, about 8.5 % of a CS8 one). They do not include command traffic.

### 4.1 USB decimation (DESIGN, owner decision)

The AD9364 keeps its normal base rate; the FPGA decimates **only the USB stream** after the ADI core. PCIe is unaffected and receives the full AD9364 rate. Contract:
- `USB_RX_DECIM` (and `USB_TX_INTERP` for TX) are integer ratios `R`, 1 <= R <= `R_MAX` (reported in `CAPS2`; 256 as built, Q43). `R = 1` bypasses the filter.
- Phase 4 as built (owner decision Q43, 2026-11-08): a **4-stage CIC** (differential delay 1) for RX decimation and a 4-stage CIC for TX interpolation, `R_MAX` = 256, no compensation FIR. The gain (R^4 decimating, R^3 interpolating) is normalised in the FPGA from `R` alone (`perir_cic_gain`, `perir_cic_scale`; relative gain error below 1.5e-5), so the output has the CS16 full scale for every `R`. The response is close to sinc^4 of the frequency over the output rate (large R): about -0.6 dB at 0.1 x the output rate, -2.3 dB at 0.2 x and -3.6 dB at 0.25 x (calculated from the CIC formula, not measured), so applications should use the inner part of the band. TX bursts end with the filter tail: the FPGA appends 10 zero input periods after the tagged last sample, and the burst ends after them.
- The filter is a fixed CIC-type decimator followed by `CS16` re-scaling; its passband droop and alias rejection are properties of that structure and are not corrected (owner decision Q43: no compensation FIR). The host library must expose the output rate (`AD9364 rate / R`) and must not claim a flat passband.
- The USB-visible sample rate is `fs_rf / R`. The library chooses `fs_rf` (within the AD9364 range) and `R` from the requested rate and must return an error if no integer pair exists.
- The AD9364's own minimum base sample rate is UNCONFIRMED from the supplied documents: SoapyPlutoSDR applies x8 decimation below 25e6/12 (`PlutoSDR_Settings.cpp:548-611`) and reports a minimum of 25e6/384 with libad9361 (`:657-673`). UG-673 and the data sheet extracts give the 61.44 MHz upper DATA_CLK limit (CMOS) and 245.76 MHz LVDS clock but no minimum rate. ADI no-OS `2023_R2` sets the ADC clock floor `MIN_ADC_CLK` to 25 MHz (`ad9361.h:2834`, the 11.17 MHz value is commented out), which supports the provisional 520.833 kS/s minimum (Q41); Phase 5 confirms it in the driver's rate code.

# PeriR architecture (Phase 1 contract)

Status: Phase 1 design contract (approved 2026-11-07). The FPGA side is **Built** with Vivado 2023.2: AD9364 path in Phase 2, PCIe/XDMA and the kernel module in Phase 3, the FT2232HL bridge in Phase 4 (as-built notes in sections 6.3 and 8 and in `docs/fpga-design.md` sections 9-11). The host library (Phase 5) and SoapyPeriR, the `perir` tool, the examples and the handheld UI (Phase 6) are built too (`docs/host-api.md` sections 9 and 11); **nothing has run on hardware**; the design targets the rev B board (laid out, not made yet, Q50). Labels: **FACT** (cited), **DESIGN** (PeriR decision, awaiting your review), **OPEN** (undecided; tracked in `docs/known_open_questions.md`). Companion documents: `docs/fpga-design.md` (modules and ports), `docs/register_map.md`, `docs/data_formats.md` (sample/block/USB formats), `docs/host-api.md`, `docs/hardware_facts.md`, `docs/interface_map.md`.

## 1. Decisions taken in Phase 1

The three forks marked **owner choice** were put to you at the start of Phase 1 and answered; the rest follow from the specification and the Phase 0 evidence.

| # | Decision | Alternatives rejected | Why (evidence) |
|---|---|---|---|
| D1 | **PCIe/DMA = AMD DMA/Bridge Subsystem for PCIe (XDMA, PG195)** on the 7-series `PCIE_2_1` block, AXI4-Stream user interface, **owner choice**. | PG054 block + own TLP requester; pcie_7x; LitePCIe. | PG195 supports 7-series Gen2 endpoint blocks, excludes only 7A15T/7A25T, up to 2 H2C + 2 C2H channels, scatter-gather, MSI/MSI-X, no extra licence cost (PG195 Features/IP Facts/Licensing). It *is* a PCIe requester, so AGENTS.md rule 6 holds. A custom requester would be the largest unverifiable item with no Vivado and no hardware. XDMA is AMD IP, not PeriR-authored RTL, so the Verilog-2001 rule applies only to the PeriR logic around it (generated vendor wrappers are documented, spec Section 24). |
| D2 | **One RF control owner: the host library**, reaching the AD9364 through a **FPGA SPI bridge** with command/response FIFOs, **owner choice**. | MicroBlaze running ADI no-OS; stock ADI Linux IIO driver; IIO-compatible backend. | The board routes AD9364 SPI only to the FPGA (`docs/hardware_facts.md`), so the stock Linux driver cannot bind. A soft CPU adds a processor, firmware toolchain and BRAM for no capability the host does not already have, and FreeSRP's use of a MicroBlaze is a reference, not a requirement. The same library code and the same SPI FIFOs serve PCIe and USB. |
| D3 | **FPGA-side decimation/interpolation filters for the USB stream only**, **owner choice**. PCIe always carries the full AD9364 rate. | AD9364 on-chip decimation only; host resampling. | The AD9364 keeps a normal base rate shared by both transports; only the USB branch is slowed (`docs/data_formats.md` section 4.1). The host never resamples silently (spec Section 4B). |
| D4 | **Ownership**: exactly one of {PCIe, USB} owns control and the sample stream at a time; PCIe has priority; USB ownership is a lease. | arbitrated sharing | spec Section 4C. USB is a PC-only link and not a primary master (owner statement); the FT2232HL gives no attach/detach signal to the FPGA, so a lease is the only safe disconnect rule. |
| D5 | **One register fabric on a PCIe-independent clock** (`sys_clk`, 100 MHz) serves both transports. | registers in the PCIe user clock domain | USB must work with the PCIe link down or absent, and USB access must not depend on the XDMA clock (`axi_aclk` is derived from the GT TXOUTCLK and "not expected to run continuously while `axi_aresetn` is asserted", PG195 port table). |
| D6 | **Samples are `CS16`, I then Q, little-endian; RX left-justified so both directions have full scale 32768.** `CS8` is a USB-only option. | CS12/other packings | `docs/data_formats.md` section 1. Matches the ADI core's 16-bit interface (index.rst:185-202). |
| D7 | **One block format (32-byte header + samples) on both transports**, 4096 bytes on PCIe, small on USB. | per-transport formats | single place for drop/discontinuity semantics; one XDMA descriptor = one packet. |
| D8 | **Separate paths for sample data and control**; control never travels through the DMA channels. | in-band control in sample blocks | spec Section 15 ("keep high-throughput sample movement separate from RF control"). |
| D9 | Transports are **never open at the same time as the stream/RF owner**; a non-owner transport can only read status. | | D4. |

## 2. System overview

```
                           AD9364 (1R1T, LVDS_25, bank 34, +2V5)
                   RX data/frame/clk ^ | v TX data/frame/clk        SPI (4 wire)   RESETB/ENABLE/TXNRX/EN_AGC/SYNC_IN
 +-----------------------------------+-+-----------------------------------+------------------------+--------------+
 | FPGA XC7A50T-2CSG325I             |   perir_ad9364_if (ADI axi_ad9361, MODE_1R1T=1)           |  perir_spi_bridge      |
 |                                   |   rf_clk (l_clk), s_axi on sys_clk                        |  (sys_clk)             |
 |                        RX: adc_* -> perir_rx_path --+--> async FIFO --> perir_rx_block (pcie_clk) --> XDMA C2H (stream)
 |                                                      +--> CIC decimator -> async FIFO -> perir_usb_rx_block -> perir_usb_tx_frame (sys_clk)
 |                        TX: dac_* <- perir_tx_path <--+--- async FIFO <-- perir_tx_block (pcie_clk) <-- XDMA H2C (stream)
 |                                                      +--- CIC interpolator <- async FIFO <- perir_usb_tx_block (sys_clk)
 |  register fabric (sys_clk): perir_regs + owner arbiter <-- XDMA AXI4-Lite master (CDC bridge)
 |                                                        <-- perir_usb_cmd REG_*/FIFO_* commands
 |  XDMA (PCIE_2_1, GTP Quad 216 lane 0) <== PCIe Gen2 x1 ==> CM4 root complex       FT245 async bridge <== FT2232HL ch.A
 +----------------------------------------------------------------------------------------------------------------------+
```

PeriR logic is Verilog-2001; AMD provides XDMA, the MMCM/clock primitives and FIFO primitives if used; ADI provides `axi_ad9361` and its dependencies (`docs/implementation_plan.md` section B.1).

## 3. Data paths

### 3.1 RX (AD9364 -> host)

1. `axi_ad9361` (`rf_clk` = ADI `l_clk`) outputs `adc_data_i0`, `adc_data_q0` with `adc_valid_i0/q0` (1R1T: one sample every second `l_clk` cycle, FACT: `fmcomms2_bd.tcl:70-71`, ADI docs `index.rst:161-174`). Samples are 12-bit sign-extended to 16 bits (`index.rst:187-196`).
2. `perir_rx_path` shifts left by 4 (CS16 full scale 32768) and packs `{Q,I}` into a 32-bit word.
3. Two mutually exclusive branches, selected by `STRM_CTRL.RX_DEST` (a quasi-static setting changed only while `RX_EN=0`):
   - **PCIe branch**: asynchronous FIFO `rf_clk` -> `pcie_clk`; `perir_rx_block` builds 4096-byte blocks (32-byte header + 1016 samples) and drives the XDMA C2H AXI4-Stream channel 0 with `tlast` at the end of each block.
   - **USB branch** (as built, Phase 4): CIC decimator by `USB_RX_DECIM` (`perir_cic_dec`, `rf_clk`), gap writer, asynchronous FIFO `rf_clk` -> `sys_clk`; `perir_usb_rx_block` builds the block, converting to CS8 there when selected (convergent rounding with saturation), and `perir_usb_tx_frame` wraps it in a `RX_DATA` frame (`docs/data_formats.md` section 3).
4. **Where samples are counted**: the stream's sample index advances at the **FIFO write port of the active branch**, i.e. after the decimator on USB. So `SAMPLE_IDX` always counts samples at the rate the host receives (`docs/data_formats.md` section 1.3).
5. **Overflow and the gap marker**: if the branch FIFO is full when a sample arrives, the sample is dropped and counted in a write-side gap counter; `RX_DROPPED`, the sticky `RX_OVERFLOW` and `IRQ_STATUS.RX_OVERFLOW` are updated. As soon as one FIFO entry is free again, the write side inserts a **gap marker** before the next sample: the FIFO is 33 bits wide, bit 32 = 1 marks a word that carries the number of dropped samples (saturating at 2^32-1) instead of a sample. The block builder in the read domain **closes the block it is filling as `PARTIAL`** (one header can only describe contiguous samples), adds the count to its `SAMPLE_IDX` and sets `DISCONT` on the next block (Phase 3 decision, 2026-11-08; the Phase 1 text said the block was not closed early, which cannot be expressed in a header that precedes the samples). This is the only path by which the read side learns about drops; no counter is sampled across the clock boundary for this purpose. A block is never emitted with missing or reordered bytes.
6. **End of stream**: when `RX_EN` falls, the write side queues an **end marker** (tag bit set, count 0; a real gap count is never 0) after any pending gap marker. The block builder closes the final block with `LAST` (and `PARTIAL` when short), or sends a header-only `LAST` block when no samples are pending; the next sample starts a new stream (`SEQ` and `SAMPLE_IDX` restart at 0, `FIRST`). Start and stop therefore travel with the data, with no extra clock-domain crossing (Phase 3).

### 3.2 TX (host -> AD9364)

1. PCIe: XDMA H2C stream 0 delivers 4096-byte blocks; `perir_tx_block` validates the header, drops the 32 header bytes and writes samples into an async FIFO `pcie_clk` -> `rf_clk`. USB (as built, Phase 4): `perir_usb_rx_frame` checks the frame, `perir_usb_tx_block` validates the block header, expands CS8 to CS16 and writes an async FIFO `sys_clk` -> `rf_clk`, and the CIC interpolator `perir_cic_int` (`USB_TX_INTERP`, `rf_clk`) feeds `perir_tx_path`.
2. `perir_tx_path` answers each `dac_valid_i0` request from the FIFO. It never repeats stale samples. Three states:
   - **Idle** (before the first block after `TX_EN`, or after a block flagged `LAST` has drained): zero samples are sent and **nothing is counted** (a pause between bursts is not an error).
   - **Burst** (from the first sample of a block until a `LAST` block drains): an empty FIFO is an underrun; zero samples are sent, `TX_UNDERRUN` counts them, the sticky flag and `IRQ_STATUS.TX_UNDERRUN` are set.
   - **Disabled** (`TX_EN=0` or no owner): zero samples, FIFO flushed. Draining stops as soon as `TX_EN` is seen high in `rf_clk`, so blocks the host queues right after enabling are kept (Phase 2 self-review fix).
   The burst/idle boundary travels with the data: `perir_tx_block`/`perir_usb_tx_block` put a 33rd tag bit on the last sample of a `LAST` block, so the `rf_clk` side knows where a burst ends without a separate CDC signal.
3. TX samples drive `dac_data_i0/q0` as 16-bit words; the converter uses the 12 MSBs (FACT, `index.rst:187-190`).
4. TX is gated by `TX_EN` and by ownership; when ownership is lost the TX FIFO is flushed and zero samples are sent (RF output remains controlled by the AD9364 state set by the host).

### 3.3 Rate and width summary (budgets, not guarantees)

| Item | Value |
|---|---|
| Sample size | 4 B (CS16), 2 B (CS8, USB only) |
| Maximum AD9364 sample rate | 61.44 MS/s (AD9364 data sheet `DATA_CLK` timing, Q41) -> 245.76 MB/s per direction on PCIe |
| PCIe Gen2 x1 link | 5 GT/s with 8b/10b = 500 MB/s raw per direction (the link is full duplex). With 128-byte TLP payloads each packet carries about 24 bytes of header, sequence number, LCRC and framing, so about 84 % reaches the payload, roughly **400 MB/s per direction before flow-control traffic** (INFERRED arithmetic; the CM4's maximum payload and read-request sizes are UNCONFIRMED, Phase 3) |
| **RX at 61.44 MS/s** (C2H, FPGA writes into CM4 memory, posted writes) | 246 of about 400 MB/s: **design target** |
| **TX at 61.44 MS/s** (H2C, the FPGA reads from CM4 memory) | bounded by how fast the BCM2711 answers read requests and how many it keeps outstanding, not documented for the CM4: **UNCONFIRMED**. Full-duplex 61.44 MS/s is UNCONFIRMED for the same reason. `libperir` reports the TX and full-duplex limits it is built with and lowers them if Phase 3 finds a documented limit; no benchmark is part of the project (AGENTS.md rule 10) |
| LVDS DATA_CLK limit | 245.76 MHz (AD9364 data sheet, LVDS timing, period 4.069 ns); in 1R1T `l_clk` is twice the sample rate (FACT above) |
| USB stream | about 8 MB/s upper bound (FT2232H datasheet features), **shared by RX, TX and commands** (one 8-bit bus) -> about 1.91 MS/s CS16 / 3.8 MS/s CS8 in one direction after frame and block headers (as built), about half of that each with RX and TX at once |

## 4. Clock domains, CDC and resets (DESIGN)

| Domain | Source | Frequency | Contains |
|---|---|---|---|
| `sys_clk` | `FPGA_CLK` (100 MHz oscillator Y2, P14, bank 14 1.8 V) through MMCM/BUFG | 100 MHz | register fabric, owner arbiter, SPI bridge, USB bridge (FT245 FSM, parser, framer), AXI-Lite side of the ADI core (`s_axi_aclk` = `up_clk`) |
| `dly_clk` | MMCM from `sys_clk` | 200 MHz | `delay_clk` of `axi_ad9361` (IDELAYCTRL reference; 7-series requires 200 MHz, ADI docs `index.rst:305-307`, `DELAY_REFCLK_FREQUENCY` default 200, `axi_ad9361.v:72`) |
| `rf_clk` | AD9364 `DATA_CLK` pair (rev B: R2/R1 MRCC, P4/P3 MRCC before PCB step 26; rev A: N1/P1) through IBUFGDS + BUFG, output `l_clk` of `axi_ad9361` | 2 x sample rate in 1R1T, max 122.88 MHz at 61.44 MS/s | ADI core interface, `perir_rx_path`, `perir_tx_path`, USB decimator/interpolator |
| `pcie_clk` | XDMA `axi_aclk` (from GT TXOUTCLK) | 62.5, 125 or 250 MHz as selected in the IP for the lane width/speed (PG195 customization text); contract assumes 125 MHz | XDMA user interfaces, `perir_rx_block`, `perir_tx_block`, AXI-Lite CDC bridge (PCIe side) |

Open question 18 is resolved by the board: rev B moves `DATA_CLK` to a clock-capable pair (R2/R1 since PCB step 26, P4/P3 before; `docs/board_revision_review.md` B1, `docs/interface_map.md` section 8), so ADI's `IBUFGDS` + `BUFG` receive clock is used unchanged. Rev A boards would need the `CLOCK_DEDICATED_ROUTE FALSE` fallback described in Q18.

**CDC rules**
- Multi-bit data crosses only through asynchronous FIFOs with Gray-coded pointers (Verilog-2001, PeriR-authored `perir_afifo`, decided in Phase 2, F3). Single-bit level controls cross with two-flop synchronisers; multi-bit quasi-static configuration (decimation, format, destination) is latched into the destination domain only while the stream is idle and acknowledged through a handshake.
- Counters in `rf_clk`/`pcie_clk` are exported to `sys_clk` by **free-running Gray-coded snapshots** (the source domain keeps publishing; `sys_clk` keeps the last value it received), never by per-bit synchronisation and **never by a request/acknowledge exchange started by a register read**. 64-bit counters use the `LO` latches `HI` read rule (`docs/register_map.md` section 6).
- **A register read never waits on `rf_clk` or `pcie_clk`** (Phase 1 review, 2026-11-07). `rf_clk` is absent whenever the AD9364 sends no `DATA_CLK`: from FPGA configuration until the owner releases `RESETB`, and while the BBPLL is reprogrammed during a sample-rate change. `pcie_clk` is absent while the PCIe link is down. A read of a value owned by a stopped domain returns its last snapshot immediately; `STATUS.RF_CLK_ALIVE` and `STATUS.PCIE_LINK_UP` tell the host whether those values are still updating. Writes that must reach a stopped domain (stream configuration) are accepted only while the matching stream is idle and take effect when the clock returns. The same rule applies to the ADI core's own registers: they are read in `up_clk` (= `sys_clk`) and must never stall the fabric (re-check in the ADI source in Phase 2).
- The AXI-Lite crossing between XDMA (`pcie_clk`) and the register fabric (`sys_clk`) is a single-outstanding-transaction handshake bridge (`perir_axil_cdc`, built in Phase 3).
- The FT245 handshake inputs `RXF#`, `TXE#` and the data bus are asynchronous to `sys_clk`: each control input goes through a two-flop synchroniser, the data bus is sampled in the I/O block 40 ns after `RD#` falls (Table 4.2: data valid at most 14 ns after `RD#`), and the bus is never driven while `RD#` is low (rule from FT2232H Table 3.7; as built, `docs/fpga-design.md` section 11).

### 4.1 Buffer and block-RAM budget (DESIGN, to be confirmed by synthesis)

The XC7A50T has 75 x 36 Kb block RAMs = 2,700 Kb, about 337 KB (DS180 device table). XDMA and the ADI core also use block RAM; their usage is not known until the IP is generated (Phase 2/3), so PeriR keeps its own FIFOs to about half the device.

| Buffer | Width x depth | Size | BRAM36 | Absorbs |
|---|---|---|---|---|
| RX PCIe branch FIFO (`rf_clk` -> `pcie_clk`) | 33 b x 16384 | 64 KiB of samples | 16 | about 266 us of 61.44 MS/s while the host re-posts descriptors |
| TX PCIe branch FIFO (`pcie_clk` -> `rf_clk`) | 33 b x 16384 | 64 KiB | 16 | same, TX side |
| RX USB branch FIFO (`rf_clk` -> `sys_clk`) | 33 b x 8192 | 32 KiB | 8 | about 4 ms at 1.91 MS/s CS16 |
| TX USB branch FIFO | 33 b x 4096 | 16 KiB | 4 | about 2 ms at 2 MS/s |
| USB byte FIFOs in/out of the FT245 engine | 8 b x 4096 each | 8 KiB | 2 | two full frames each way |
| SPI command and response FIFOs | 32 b x 256 each | 2 KiB | 2 (or distributed RAM) | one configuration batch |
| **PeriR total** | | | **about 48 of 75** | |

As built (Phase 4 synthesis): 68.5 of 75 tiles are used in total, including XDMA (19 RAMB36 + 5 RAMB18) and the USB transport (14 RAMB36 + 2 RAMB18; its byte buffers are a 4 KiB receive buffer, a 2 KiB response buffer and a 2 x 2 KiB block ping-pong instead of the two byte FIFOs above); 6.5 tiles remain (Q44, `docs/fpga-design.md` section 11). Only one RX branch and one TX branch are active at a time, so the PCIe and USB FIFOs could share RAM; the first design keeps them separate for simplicity and revisits this if XDMA/ADI usage leaves too little. FIFO depths are parameters. Overflow beyond these buffers is handled by the drop/gap-marker rule (section 3.1), never by stalling the ADI core.

**Resets**
- Global reset sources: FPGA configuration done, `MMCM_LOCKED`, `IDELAYCTRL` ready. `sys_rst` is asserted asynchronously and released synchronously to `sys_clk`.
- `rf_rst` is the ADI core's `rst` output, or a hold that `perir_core` applies while the AD9364 is in reset (`AD_CTRL.RESETB_RELEASE` = 0).
- `pcie_rst` is XDMA `axi_aresetn`; PERST# (net `PCIE_nRST`, FPGA C17, 3.3 V) drives XDMA `sys_rst_n`. When XDMA is in reset any stream owned by PCIe stops.
- AD9364 reset: the FPGA drives `RESETB` low from configuration until the owner releases it (`AD_CTRL`); RESETB must be low for at least 1 us and the AD9364 must not be programmed for at least 1 us after release (FACT, UG-673).

## 5. Control ownership (DESIGN)

State: `OWNER` in {none, PCIe, USB} (`docs/register_map.md` section 4).

| Rule | Behaviour |
|---|---|
| Acquire | any transport may `ACQUIRE` when `OWNER = none` (or already its own); otherwise `OWNER_RESULT = denied` |
| Priority | PCIe may `FORCE` ownership away from USB; USB cannot force. A forced USB owner is notified with `EVT 0x0101`, stream and TX stop immediately, its subsequent writes return `E_NOT_OWNER`. |
| Release | explicit `RELEASE` by the owner |
| USB lease | a USB owner must write `HEARTBEAT` (or perform any owner-only register write) within `LEASE_MS` (default 2000 ms, `0` = off). On expiry the FPGA sets `OWNER=none`, `LEASE_EXPIRED`, stops RX/TX. Any owner-only write by the USB owner restarts the lease. **The lease countdown is paused while the SPI engine has work** (`SPI_STATUS.BUSY` = 1 or the command FIFO is not empty with `SPI_CTRL.ENABLE` = 1) and restarts at the full `LEASE_MS` when the engine goes idle. Reason: the library has one USB command outstanding at a time, so heartbeats wait behind a long AD9364 batch (calibration `DELAY`s can take hundreds of ms); without the pause such a batch could expire the lease mid-configuration. A USB owner that vanishes during a batch therefore keeps ownership until the batch finishes plus `LEASE_MS`, which is bounded by the SPI FIFO depth. |
| PCIe owner | no lease; released automatically on PCIe link down or XDMA user reset. The FPGA sees only "PCIe", not which CM4 process, so the **kernel module** enforces process-level ownership: only one open file handle may hold ownership (and the stream rings) at a time, other handles are read-only (status, counters); the module releases ownership and stops the rings when that handle is closed, including when the process crashes. |
| 64-bit counter reads | the "`LO` latches `HI`" rule is kept **per transport** (two latch registers selected by the fabric's transport tag), so a USB status reader cannot corrupt a PCIe owner's coherent counter read or vice versa. |
| Reads | any transport may read any register (status is public) |
| Writes | only the owner, except `OWNER_CTRL` (`ANY`) |
| Streams | `RX_DEST`/`TX_SRC` must equal the owner; a stream cannot be started for a non-owner |
| RF state | when ownership changes the FPGA does **not** touch the AD9364 or ADI core (no silent reconfiguration, spec Section 4C); the new owner reads state and must re-acquire consciously |

The owner arbiter sits at the single master port of the register fabric: two masters (XDMA AXI-Lite after CDC, USB parser) are serialised, each access is tagged with its transport code, and writes from a non-owner are completed with `SLVERR` and no side effect. The host-side counterpart is the library's `perir_acquire`/`perir_release` and its heartbeat thread (`docs/host-api.md`).

## 6. PCIe endpoint and DMA contract (D1)

### 6.1 XDMA configuration (Phase 1 design, **checked in Vivado 2023.2 in Phase 3**: every value below was accepted by XDMA 4.1 for `xc7a50tcsg325-2`, `fpga/ip/xdma_0.tcl` asserts the ones the driver depends on)

| Item | Setting | Source/fact |
|---|---|---|
| Device / block | XC7A50T-2CSG325I, `PCIE_2_1` integrated block, Gen2 x1, endpoint | PG054 pp.18-19 (Gen2 for -2); PG195 minimum device table |
| Lane/refclk | GTP Quad 216 lane 0; REFCLK0 D6/D5 100 MHz from CM4; `sys_clk` from `IBUFDS_GTE2` O output; `sys_rst_n` = PERST# | `docs/hardware_facts.md`; PG195 `sys_clk` row |
| User interface | AXI4-Stream, 64-bit datapath (7-series Gen2 supports 64 and 128 bit only) | PG195 Features |
| Channels | H2C 0 and C2H 0 enabled (hardware allows 2 + 2 on 7-series Gen2); the others stay unused | PG195 Features |
| Descriptor bypass | off (internal descriptor engine, host-memory descriptor lists) | PG195 Descriptor Bypass is optional |
| AXI4-Lite master | enabled, 128 KiB window = the PeriR register window | PG195: AXI4-Lite master is an optional bypass for PCIe traffic |
| BARs | 32-bit, non-prefetchable: **BAR0** = PCIe to AXI4-Lite master (PeriR window, 128 KiB), **BAR1** = DMA registers | PG195 32-bit BAR table (p.16): with the AXI-Lite master enabled it takes BAR0 and the DMA moves to BAR1; 32-bit non-prefetchable is the conservative choice for the BCM2711 root complex |
| IDs | vendor `0x10EE`, non-default device ID, PeriR subsystem vendor/subsystem ID | Q39; `0x10EE` is AMD's vendor ID, acceptable for a non-commercial board, a commercial product needs its own PCI-SIG vendor ID |
| Interrupts | MSI-X if the CM4 offers it (CM4 datasheet 2.3: 5.10+ kernels support MSI-X with up to 32 IRQs), MSI fallback; one vector per DMA channel plus one for `usr_irq_req[0]` | PG195 IRQ text |
| Tandem / SR-IOV | not used (Tandem is unsupported on 7-series Gen2, PG195 Unsupported Features) | PG195 |
| GT sharing | exclusive use of Quad 216; no other GT users | PG195 Unsupported Features ("exclusive use of one or more complete GT quads") |

### 6.2 DMA contract

- **RX**: C2H channel 0 in AXI4-Stream mode. One PeriR block = one AXI4-Stream packet = one 4096-byte descriptor (descriptor length must be a multiple of 64 bytes, PG195). Each completed descriptor produces a writeback entry (`WB Magic 0x52B4`, `Length`, `EOP`).
- **TX**: H2C channel 0 in AXI4-Stream mode, same block size; the FPGA reads blocks only while `TX_EN=1` and a TX source is the owner.
- **Descriptor ring (host side)**: the kernel driver allocates, for each direction, a ring of `NBLK` blocks (default **512** x 4096 B = 2 MiB, about 8.5 ms at 61.44 MS/s; module parameter, at most 1023) in coherent DMA memory and builds the XDMA descriptor list in host memory (DMA API, never CPU physical addresses). The list is **circular** (the last descriptor points back to the first) and the channel runs in **descriptor credit mode** (PG195 SGDMA Descriptor Credit Mode Enable, H2C/C2H Descriptor Credits; the credit counter is 10 bits, hence the 1023 limit): the driver adds one credit each time the library returns a block to `FREE`, so the engine can never reuse a block the host has not finished with and no descriptor is ever re-written while streaming (decided 2026-11-01, Q39).
- **Buffer ownership** (explicit state per block):

| State | Owner | Transition |
|---|---|---|
| `FREE` | host | host fills (TX) or leaves empty (RX), posts descriptor -> `POSTED` |
| `POSTED` | device | XDMA completes the descriptor and writes back -> `DONE` |
| `DONE` | host | library consumes/refills -> `FREE` |

  The library only ever touches `FREE`/`DONE` blocks; the driver exposes the DONE/FREE indices (Phase 3: `mmap` of the block areas plus `RX_WAIT`/`RX_RELEASE`/`TX_WAIT`/`TX_SUBMIT` ioctls, `host/driver/include/perir_uapi.h`) and enforces that a block is never re-posted before it has been consumed.
- **Completion** (Phase 3 as built): the `Completed` control bit is set on every `K`-th descriptor (default `K = 8`, module parameter `irq_every`) and raises the channel interrupt; the source of truth for completions is the channel's Completed Descriptor Count register (PG195 0x48), which the driver reads on every wait and at least every 2 ms while waiting, so a tail of fewer than `K` blocks is still seen. Poll-mode writeback is not used. `poll()` support in the driver.
- **Starvation (RX)**: if no valid descriptor is posted, the C2H channel does not accept data (PG195 C2H text: it accepts data only "when it is enabled and has valid descriptors"), `s_axis_c2h_tready` falls, the FPGA FIFO fills and samples are dropped with `DISCONT` (section 3.1). The driver reports `RX_OVERFLOW` through `IRQ_STATUS` and the counters.
- **Underrun (TX)**: described in section 3.2; the host sees `TX_UNDERRUN` counters.
- **Error handling**: XDMA channel errors are read from the channel status registers (PG195) by the driver, which stops the stream, returns `PERIR_E_IO` on the library handle and requires `STREAM_RESET` before restart.
- **Addresses**: XDMA uses 64-bit descriptor addresses (PG195 Features). The CM4 (BCM2711) inbound window ends at 3 GB (`bcm2711.dtsi` `dma-ranges`, web, host audit), so the driver must set its DMA mask from the host bridge (`dma_set_mask_and_coherent`) and use only the DMA API for address translation. `pcie-32bit-dma` is the fallback, OPEN question 15/25.
- **Cache coherence on arm64** (Q25, closed in Phase 3): the BCM2711 PCIe node in `bcm2711.dtsi` (rpi-6.18.y, `31a3488`) has no `dma-coherent` property, so device DMA is **not** cache-coherent and `dma_alloc_coherent` memory would be mapped uncached (slow for 246 MB/s of CPU reads). **Decision (Phase 3, owner-approved plan)**: sample blocks are non-coherent pages from `dma_alloc_pages()` mapped cached into the process; the driver calls `dma_sync_single_for_cpu` when it hands an RX block to the process and `dma_sync_single_for_device` when the process returns it (TX: before submit). Descriptors and C2H writeback words stay in `dma_alloc_coherent` memory. LitePCIe's cached-page path is not copied.
- **Bring-up ordering** (open question 22): after configuration the FPGA drives `PCIE_nREQ` (C16) low (or high-Z, never high) so the CM4 provides REFCLK; `PERST#` is an input; XDMA must be ready within the host's enumeration window. The first design must configure from the SPI flash at x4 and a fast CCLK (`docs/hardware_facts.md` PG054 configuration-time row).
- **Boot and reconfiguration ordering**: before configuration the FPGA pins are high impedance with weak pull-ups disabled (PUDC is strapped high, `docs/hardware_facts.md`), so `PCIE_nREQ` floats to the CM4's internal pull-up and no REFCLK is requested. Normal case: the FPGA configures from flash at power-up, long before the CM4 kernel probes PCIe, so the endpoint is present at enumeration (INFERRED; CM4 boot timing not measured). If the FPGA is reprogrammed while the CM4 is running (JTAG or a new flash image), the link drops: the kernel module must handle surprise removal (PCI `remove` callback, stop rings, fail pending calls with `PERIR_E_IO`), and the endpoint is brought back by a PCI rescan (`/sys/bus/pci/rescan`), documented for the user guides; no hot-plug controller exists on the CM4 side (UNCONFIRMED, Phase 3).
- **Shutdown/removal**: the module's `remove` and `shutdown` callbacks stop both XDMA channels, wait for in-flight descriptors, free the rings, and release ownership.
- **Host driver**: a PeriR kernel module (not the Xilinx XDMA driver), PCI driver for the XDMA endpoint, matching vendor `0x10EE`, a non-default device ID and a PeriR subsystem vendor/subsystem ID (exact values chosen in Phase 3, question 39) so AMD's stock XDMA driver does not bind to PeriR and the PeriR module does not bind to other AMD boards, `uapi` header generated from the register map, exporting ring access, ownership and counters. Phase 3 wrote its own module against the PG195 registers (`host/driver/perir_pcie.c`); no code from Xilinx's `dma_ip_drivers` is used. No device-tree overlay is expected for a normal enumerated endpoint (INFERRED from the host audit; confirm in Phase 3).

### 6.3 As built (Phase 3, 2026-11-08)

| Item | Value | Where |
|---|---|---|
| PCI identity | vendor `10EE`, device `7A11`, subsystem `10EE:5052`, class `118000` (signal-processing controller, other). The IP default class `070001` is a 16450 UART class, which Linux's generic serial PCI driver could try to claim | `config/perir_registers.yaml` `pcie:`, generated into `fpga/tcl/perir_pcie_ids.tcl` and `host/driver/include/perir_regs.h` |
| GT site | the XDMA IP places lane 0 on `GTPE2_CHANNEL_X0Y3` (balls G4/B2); a Vivado placement check showed the board lane E4/H2 is **`GTPE2_CHANNEL_X0Y0`**, so `perir_pcie.xdc` moves it | `fpga/constraints/perir_pcie.xdc` |
| BAR1 layout | XDMA targets at `target << 12` (H2C0 0x0000, C2H0 0x1000, IRQ 0x2000, H2C SGDMA 0x4000, C2H SGDMA 0x5000, SGDMA common 0x6000), MSI-X table at 0x8000; the driver checks each target's identifier (`0x1FC`, target) at probe | PG195 register space; `perir_check_xdma()` |
| Interrupt vectors | MSI-X: 0 = H2C0, 1 = C2H0, 2 = user interrupt 0; MSI fallback: one shared vector. The user interrupt is masked in the XDMA IRQ block after it fires and unmasked when the owner reads `PERIR_IOC_STATUS` (the FPGA raises `usr_irq_req` on `(IRQ_STATUS & IRQ_ENABLE) != 0` and drops it only after `usr_irq_ack` and once that term is 0, PG195 "User Interrupts") | PG195 IRQ block 0x04/0x08/0x0C, 0x80, 0xA0; BCM2711 MSI controller (32 vectors, `pcie-brcmstb.c`) allows MSI-X |
| Credits | circular list, `Nxt_adj = 0`, no `Stop` bit; credit mode set with the W1S register (0x24); RX starts with `nblk` credits, TX with none; one credit per released/submitted block, written in chunks of at most 1023 | PG195 0x20/0x24/0x8C |
| Stop | clear `Run`, wait for `Busy = 0` (10 ms limit), then the matching `STRM_CTRL` flush bit, so the FPGA block builder/parser restarts on a block boundary; the driver also clears `RX_EN`/`TX_EN` of that direction | `ring_stop()` |
| Ownership | one owning file; `REG_WRITE` refuses `OWNER_CTRL` (use `ACQUIRE`/`RELEASE`); close or crash stops both rings and writes `OWNER_CTRL.RELEASE` | `perir_pcie.c` |
| Not supported | kernels with pages larger than 4 KiB: one block is one page, and `mmap` returns `EOPNOTSUPP` otherwise. The CM4 kernel is fine: `bcm2711_defconfig` of `rpi-6.18.y` gives `CONFIG_ARM64_4K_PAGES=y` | `perir_mmap()` |

## 7. AD9364 control architecture (D2)

- **Owner**: the host library's `rf` layer (`docs/host-api.md`) is the only code that configures the AD9364. It issues SPI transactions through `SPI_CMD`/`SPI_RSP` on whichever transport it owns. It also configures the ADI core (`axi_ad9361` register window), including single-channel/1R1T mode registers.
- **FPGA role**: a transport-neutral SPI master with a command FIFO (WRITE, READ, DELAY) and a response FIFO; it does not interpret register meaning. The library never queues more READs in one batch than the response FIFO holds (`CAPS2` depth, 256 target) and splits longer sequences. Batching means a full ADI configuration sequence needs only a few round trips even over USB (`docs/data_formats.md` section 3.3 `FIFO_*`).
- **Software source of semantics**: the ADI AD9361 driver logic (no-OS) is the reference for the configuration sequence (initialisation parameters, rate/filter/bandwidth/gain/frequency setting). Current upstream no-OS is fetched at the release branch `2023_R2` (matching the HDL release, commit `b2bf5aed6930`, 2026-11-08); Q40 fixes the plan: port the AD9361 driver untrimmed with ADI's `AD9364_DEVICE` selection (Phase 5). FreeSRP already contains a working AD9364 port of an older no-OS release and is used as a cross-check (`docs/reference_inventory.md`, `freesrp-gw/src/microblaze/src/ad9364/`):
  - **Platform hooks** the driver needs (FreeSRP `ad9364/platform.c`): `spi_init`, `spi_read`, `spi_write_then_read`, GPIO for `RESETB`, `udelay`/`mdelay`, and read/write of the `axi_ad9361` core registers (`adc_core`/`dac_core`). PeriR implements these as a thin shim inside `libperir`: SPI calls become `SPI_CMD` words (`DELAY` for `udelay`), GPIO becomes `AD_CTRL.RESETB_RELEASE`, core register access goes to the ADI window. This keeps the ADI code unmodified apart from the shim.
  - **Licence**: the ADI driver files carry ADI's BSD-style licence with the clause "Use of the software ... must be run on or directly connected to an Analog Devices Inc. component" (`platform.c:1-38`), which PeriR satisfies (AD9364). The FreeSRP repository as a whole is GPL v3, so PeriR takes the driver from ADI's upstream no-OS rather than from FreeSRP.
  - **Init parameters**: FreeSRP's `AD9361_InitParam` for AD9364 (`freesrp.c:34-220`: 40 MHz reference clock, `two_rx_two_tx_mode_enable = 0`, `one_rx_one_tx_mode_use_rx_num/tx_num = 1`, FDD, CMOS port settings) is the starting point; PeriR changes the port configuration to LVDS (`lvds_mode_enable = 1` and the related LVDS bias/termination fields, values to be taken from ADI's FMCOMMS4/LVDS defaults in Phase 5) and the reference clock to the board's 40 MHz TCXO on XTALN.
- **SPI bus details**: ADI's no-OS platform configures the SPI master with clock phase 1 and polarity 0 (`spi_init(SPI_DEVICE_ID, 1, 0)` at `freesrp.c:413`; MicroBlaze path `XSP_CLK_PHASE_1_OPTION`, `platform.c:119-121`), MSB first. `perir_spi_bridge` uses the same mode (CPOL=0, CPHA=1), as built in Phase 2 (`docs/fpga-design.md` section 9). The driver issues multi-byte transfers (`NB` up to 8 bytes); the bridge executes single-byte transfers only, so the shim splits a multi-byte access into single-byte WRITE/READ commands in the same address order as the AD9364 multi-byte access would use (address counting down, as ADI's `ad9361_spi_readm` does; `docs/host-api.md` section 11).
- **Interface tuning**: the ADI driver tunes the LVDS interface delays at init using the ADI core's PN generators/monitors and delay registers (no-OS `ad9361_dig_tune`, to be confirmed in current no-OS in Phase 5). This is part of normal initialisation (not a calibration deliverable under AGENTS.md rule 10), so the `axi_ad9361` datapath, PN monitor and delay-control registers must stay enabled, and the DDS is kept until Phase 2/5 confirm the TX tuning does not need it (`docs/fpga-design.md` section 4).
- **Rate setting**: the library sets the AD9364 base rate; for the USB transport it additionally sets `USB_RX_DECIM`/`USB_TX_INTERP` and reports the output rate `fs_rf / R` (`docs/data_formats.md` section 4.1).
- **Pins**: `RESETB` released by the owner (`AD_CTRL`); `ENABLE`/`TXNRX` are driven by `axi_ad9361` (`up_enable`/`up_txnrx` from `AD_CTRL`); `EN_AGC` and `SYNC_IN` from `AD_CTRL`. `CTRL_IN2` gets one pulse per `AD_CTRL.GAIN_UPDATE` write, which hybrid AGC needs for every gain change (rev B from board commit `87d8639` on). `CTRL_IN0`, `1` and `3` are not wired to the FPGA (rev A: floating; rev B: tied to GND at the chip), so the library must not offer the features that need them: pin-controlled gain and attenuation, and pin-selected fast-lock profiles. The TX amplifier supply is switched by `AD_CTRL.TX_PA_EN` on rev B (forced off whenever the streams are forced off); on rev A the amplifier is always powered (Q28).
- **No stock IIO driver**: no device-tree node for the AD9364 exists or is planned. An IIO-compatible layer is not part of the core (spec Section 25).

## 8. USB architecture (summary)

FT2232HL channel A in Async 245 (EEPROM-selected), the FPGA acts as the FIFO master: it drives `RD#`, `WR#` and `SIWU`, observes `RXF#`/`TXE#`, and drives the 8-bit bus only while writing (FT2232H Table 3.7; timing Table 4.2). `CLK` (C13) and `OE` (B17) are inputs with no function in this mode and must never be driven. The framing, commands, flow control and disconnect rule are in `docs/data_formats.md` section 3; counters and control are in the `USBB` registers. The EEPROM must be a 16-bit 3.0-3.6 V 93C46-class part (open question 1); the host uses D2XX on Windows and libftdi1 on Linux (owner 2026-11-08, `docs/host-api.md` H4), never a virtual COM port.

**As built (Phase 4, 2026-11-08):** `fpga/rtl/perir_usb_wrap.v` and its blocks; strobe timing, CIC filters and build results in `docs/fpga-design.md` section 11. Everything external runs in `sys_clk`; RD#/WR# are 50 ns low pulses with the next cycle started only after RXF#/TXE# were seen inactive and active again, D is taken from the I/O-block sample 40 ns after RD# falls and driven only during write cycles. The USB stream path is CIC decimator (`rf_clk`) -> gap writer -> RX USB FIFO -> block builder (`sys_clk`) -> frame sender, and frame parser -> TX block unpacker -> TX USB FIFO -> CIC interpolator -> `perir_tx_path`.

## 9. Host layering and what runs where

| Layer | Runs on | Talks to |
|---|---|---|
| Kernel module `perir_pcie` | CM4 Linux | XDMA endpoint (BARs, DMA, MSI) |
| `libperir` (C ABI, C++17 implementation) | CM4 Linux; PC Linux; PC Windows | transport backends below |
| `pcie_linux` backend | CM4 only | kernel module uapi |
| `usb_ftdi/linux`, `usb_ftdi/windows` backends | PC (Linux/Windows) | FT2232HL via D2XX (Windows) or libftdi1 (Linux) |
| `rf` layer (AD9364 + ADI core control) | inside `libperir` | SPI FIFOs, ADI registers (through the backend's `reg_*` and `fifo_*` calls) |
| `python/perir`, `SoapyPeriR`, apps | on top of `libperir` only | `libperir` (AGENTS.md rule 12) |
| Handheld UI (`software/ui`) | CM4 | `libperir` over PCIe; owns the device while it runs |
| `perir` command-line tool | CM4; PC Linux; PC Windows | `libperir` (or `python/perir`) on either transport |

The CM4 is the standalone master head unit and uses PCIe locally; USB serves a PC and is not connected to the CM4 (owner decision, question 13). There is no CM4-to-PC bridge in scope; SoapyRemote stays optional.

**PeriR's own applications (owner decision 2026-11-01).**

| Application | Decision | Reason |
|---|---|---|
| Handheld UI on the CM4 | **Built in Phase 6** (`software/`: Qt 5 Widgets, own radix-2 FFT, layout for the Raspberry Pi Touch Display 2 at 720x1280 portrait, touch plus keyboard; owner decisions 2026-11-08; since 2026-12-22 the display is an HDMI monitor, with a side-by-side layout on wide screens; x86_64 build only, CM4 build in Phase 7). Required by spec Section 13: frequency, sample rate, bandwidth, gain, RX/TX controls, stream state, live signal display, local settings, error reporting | the CM4 is the standalone master; without it the handheld has no interface |
| `perir` command-line tool | **Built in Phase 6** (`host/tools/perir_cli.cpp`, Linux and cross-compiled Windows), both transports: enumerate, identify, ownership, status and counters (dropped samples, underruns, USB framing errors), basic RF settings, register reads for diagnostics | cheap once `libperir` exists; useful for scripting and diagnosis on the CM4 and the PC |
| Separate PC control GUI | **Not planned.** PeriR-specific options (USB decimation, `CS8`, AGC mode, TX attenuation) are exposed as SoapySDR settings so SDR applications show them in their device panels. A read-only status monitor may be added later if needed | the single-owner rule (section 5) means a second program can only read while an SDR application owns the device, so a separate PC control panel could not change settings anyway |

A control program that is not the owner is read-only by design: it can show status and counters but every write returns `PERIR_E_NOT_OWNER`/`PERIR_E_BUSY`. The UI framework for the handheld depends on the display and input hardware: the board has a Raspberry Pi 22-pin DSI connector (J6), and the UI targets the Raspberry Pi Touch Display 2 with touch and keyboard (question 48).

## 10. Error and capability semantics (summary)

- Every operation returns an explicit status; unsupported operations return `PERIR_E_UNSUPPORTED`, never success (`docs/host-api.md` section 6).
- `libperir` reports transport capabilities honestly (`perir_caps`): minimum/maximum sample rate for the open transport, supported formats, block size, duplex, and whether direct buffers exist. USB reports at most about 1.91 MS/s CS16 / 3.8 MS/s CS8 for one direction and about half of that per direction when RX and TX run together (shared bus, `docs/data_formats.md` section 4), PCIe the AD9364 range.
- Stream status is reported with each read: `DISCONT`, dropped-sample count, sequence, sample index.

## 11. Risks and open points specific to this architecture

| Risk | Mitigation / next step |
|---|---|
| XDMA AXI4-Stream behaviour on 7-series Gen2 (descriptor chaining, writeback, 64-bit width) not exercised on hardware. | Phase 3 read the PG195 sections, generated the IP in Vivado 2023.2 and wrote the driver against them (section 6.3); function is claimed only after a hardware run. |
| XDMA driver: Xilinx reference driver may not fit CM4/arm64 or the licence. | PeriR writes its own module against PG195 registers; reference code only (Phase 3). |
| `DATA_CLK` on non-clock-capable pins (Q18). | Fixed on rev B (pin swap, B1); the design targets rev B (Q50). Rev A fallback: fabric-routed clock with `CLOCK_DEDICATED_ROUTE FALSE` and a lower rate if needed. |
| FPGA configuration time vs the CM4's PERST# timing (Q22). | x4 SPI, fast CCLK, `pcie_tperst_clk_ms` CM4 option; to be quantified. |
| No hardware-attach signal for FT2232HL. | USB lease + parser timeout (D4). |
| Board errata found in the rev A review (Q19, Q29, Q49). | Fixed on rev B (`docs/board_revision_review.md`); the rev B schematic is done, its PCB is not (Q50). |
| ADI sparse checkout gaps (`/scripts/`, `/quiet.mk`, `bd/bd.tcl`) (Q27). | Not needed: Phase 2 reads ADI's sources directly without the `make` packaging flow (Q9). |

## 12. Dependencies of later phases on this document

| Phase | Consumes |
|---|---|
| 2 | sections 3, 4, 7 and `docs/fpga-design.md` for `perir_ad9364_if`, `perir_clk_rst`, `perir_spi_bridge`, `perir_regs` (SYS/SPI/STRM/ADCTL), XDC plan |
| 3 | section 6, `docs/register_map.md`, `docs/data_formats.md` section 2 |
| 4 | section 8, `docs/data_formats.md` sections 3-4, `USBB`/`STRM` registers |
| 5 | `docs/host-api.md`, section 9, register map, data formats |
| 6 | `docs/host-api.md` capabilities, `docs/data_formats.md` sample formats |

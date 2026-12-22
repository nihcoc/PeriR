# Host API contract (Phase 1)

Status: Phase 1 design contract for `libperir`, the shared host library, **implemented in Phase 5** (2026-11-08): `host/library/include/perir.h` is the authoritative header and section 11 lists where it extends or settles this contract. Built for Linux x86_64 and cross-compiled for Windows; nothing has run on hardware. Labels: **FACT** (cited), **DESIGN**, **OPEN**.

## 1. Principles (DESIGN)

1. **One library, one C ABI.** `libperir` is built with CMake on Linux (CM4 and PC) and Windows (cross-compiled with mingw-w64 on Ubuntu, owner 2026-11-08; MSVC 2019+ also supported). `python/perir` (ctypes, owner 2026-11-08), SoapyPeriR, the handheld UI and any GNU Radio or application glue call only this API. No other code touches FTDI, PCIe BARs, DMA descriptors or AD9364/SPI registers (AGENTS.md rule 12).
2. **Transport-independent control and stream API, transport-honest capabilities.** USB and PCIe behave identically at the call level; `perir_get_caps` reports what each can really do (USB about 1.91 MS/s CS16 / 3.8 MS/s CS8 in one direction after frame and block headers, about half each with RX and TX together; PCIe 2.083-61.44 MS/s).
3. **Single owner.** All state-changing calls require ownership of the device (`perir_acquire`); a second process or transport sees `PERIR_E_NOT_OWNER`/`PERIR_E_BUSY`. The library never reconfigures the RF chain because another client opened the device (spec Section 4C).
4. **Never silent.** Unsupported operations return `PERIR_E_UNSUPPORTED`; out-of-range values return `PERIR_E_RANGE` (never clamped silently, except where a call is documented as "nearest" and returns the applied value).
5. **No resampling on the host.** Format conversion (CS8/CS16/CF32) only (`docs/data_formats.md`). The USB sample rate is produced by the FPGA decimator and the AD9364 base rate.
6. **Thread safety.** A `perir_device` is thread-safe for control calls (internal mutex). A `perir_stream` is **not** thread-safe: one thread reads, one thread writes. Different streams/devices are independent. Setters may be called while streaming (applications do this), subject to section 5.
7. **Bounded blocking.** Every blocking call takes a timeout in microseconds and returns `PERIR_E_TIMEOUT` when it expires; nothing blocks indefinitely.

## 2. Types and conventions

```c
/* DESIGN: contract, not yet a header */
typedef struct perir_device  perir_device;   /* opaque */
typedef struct perir_stream  perir_stream;   /* opaque */
typedef int32_t perir_status;                /* 0 = PERIR_OK, negative = error */

#define PERIR_API_VERSION   0x00010001       /* major.minor, library API (not FPGA map) */

typedef enum { PERIR_TRANSPORT_PCIE = 1, PERIR_TRANSPORT_USB = 2 } perir_transport;
typedef enum { PERIR_FMT_CS8 = 1, PERIR_FMT_CS16 = 2, PERIR_FMT_CF32 = 3 } perir_format;
typedef enum { PERIR_DIR_RX = 1, PERIR_DIR_TX = 2 } perir_dir;
```

- Frequencies in Hz (`double`), sample rate in samples/s (`double`), bandwidth in Hz, gains in dB, timeouts in microseconds (`int64_t`, negative = poll once, 0 = non-blocking).
- Strings are UTF-8, NUL-terminated, caller-provided buffers with a length argument.

## 3. Enumeration and open

```c
typedef struct {
    perir_transport transport;
    char     uri[128];        /* "pcie:0"  or  "usb:<serial>" */
    char     description[128];
    char     serial[64];
    uint32_t fpga_version;    /* SYS.VERSION, 0 if not readable without opening */
} perir_device_info;

perir_status perir_enumerate(perir_device_info *list, size_t cap, size_t *count);
perir_status perir_open(const char *uri, perir_device **dev);   /* does NOT acquire ownership */
perir_status perir_close(perir_device *dev);                    /* releases ownership, stops streams */
```

- URIs: `pcie:<index>` (kernel module device `perir<index>`), `usb:<serial>` (open by EEPROM serial/description, never by COM-port number, spec Section 6). The same board visible on both transports appears twice; opening one does not take the other.
- `perir_open` reads `ID`/`VERSION`/`PROTO`/`CAPS` and fails with `PERIR_E_VERSION` if the register-map major version, USB protocol version or block version is not supported by the library.

## 4. Capabilities

```c
typedef struct {
    perir_transport transport;
    uint32_t caps_bits;               /* CAPS register (RX, TX, CS8, DECIM, ...) */
    double   rx_rate_min, rx_rate_max;   /* host-visible sample rate, samples/s */
    double   tx_rate_min, tx_rate_max;
    double   rx_freq_min, rx_freq_max;   /* Hz */
    double   tx_freq_min, tx_freq_max;
    double   bw_min, bw_max;             /* Hz */
    uint32_t formats;                 /* bit per perir_format natively streamable */
    perir_format native_format;       /* PERIR_FMT_CS16 */
    double   native_full_scale;       /* 32768.0 */
    uint32_t mtu_samples;             /* samples per read/write unit */
    uint32_t full_duplex;             /* 0/1 */
    uint32_t direct_buffers;          /* 0/1: zero-copy ring available (PCIe only) */
    uint32_t has_time;                /* 0 (no hardware timestamp) */
} perir_caps;

perir_status perir_get_caps(perir_device *dev, perir_caps *out);
```

Reported values (DESIGN; limits that are not yet confirmed are marked):
- PCIe `tx_rate_max` and the full-duplex limit start at the AD9364 maximum but are marked UNCONFIRMED in the documentation because H2C throughput depends on the CM4's read-completion behaviour (`docs/architecture.md` section 3.3); the library lowers them only on documented evidence.
- `rx_rate_max` for PCIe = the AD9364 maximum (61.44 MS/s is used by ADI docs, `index.rst:170-172`); for USB = the 8 MB/s **budget** divided by the bytes per sample including the frame and block headers (as built: about 1.91 MS/s CS16 / 3.8 MS/s CS8 for one direction; the FT245 bus is shared, so a second stream that would exceed the budget is refused, H5). Minimum rates as built (Phase 5): PCIe **2.083 MS/s** (25 MHz ADC clock floor / HB decimation 12; 520.833 kS/s would need an AD9364 x4 FIR, not loaded, H1, Q41); USB 2.083 MS/s / `R_MAX` (about 8.1 kS/s at `R_MAX` 256).
- `rx_freq_min/max` = 70 MHz and 6000 MHz, FACT from the AD9364 data sheet receiver "Center Frequency 70 6000 MHz" (data sheet specifications table). TX centre frequency is also 70-6000 MHz (data sheet Table 1, transmitter general). **RX gain 0 dB to 73 dB (up to 1300 MHz), 71 dB (above 1300 up to 4000 MHz) or 62 dB (above 4000 MHz)**, 1 dB step: the full gain tables of the ADI driver (`ad9361.c` `full_gain_table_abs_gain`, `ad9361_adi_gt_info`), which is what can be set. The data sheet's typical maxima are 74.5 dB at 800 MHz, 73.0 dB at 2300 MHz RXA and 65.5 dB at 5500 MHz RXA. **TX attenuation 0-89.75 dB in 0.25 dB steps** (data sheet: power control range 90 dB, resolution 0.25 dB; driver limit 89750 mdB). **RF bandwidth `bw_min/max` = 200 kHz-56 MHz** (data sheet features); the driver clamps its filters internally, so `perir_set_bandwidth` returns the applied value. (Q41, 2026-11-01.)
- `mtu_samples`: PCIe 1016 (one block, `docs/data_formats.md`); USB `USB_BLOCK_SAMPLES`.

## 5. Ownership and RF control

```c
perir_status perir_acquire(perir_device *dev, int force);   /* force honoured on PCIe only */
perir_status perir_release(perir_device *dev);
perir_status perir_get_owner(perir_device *dev, int *owner_is_me, int *owner_transport);
```

- `perir_acquire` writes `OWNER_CTRL.ACQUIRE` (and `FORCE` if requested), reads `OWNER`/`OWNER_RESULT`, and returns `PERIR_E_BUSY` when another transport owns. On PCIe the kernel module additionally grants ownership to only one open file handle; a second CM4 process gets `PERIR_E_BUSY` and stays read-only (`docs/architecture.md` section 5). For USB the library starts a heartbeat thread that keeps the lease (`HEARTBEAT` at `LEASE_MS/4`). If the owner is lost (lease expired or forced), the next call returns `PERIR_E_NOT_OWNER` and streams are stopped by the FPGA.
- A successful acquire starts from a clean state: streams left running by an earlier owner are stopped, the stream FIFOs flushed and the TX amplifier switched off. The AD9364 settings are not touched.
- Opening a device **does not** change RF state. `perir_rf_init` is explicit.

```c
perir_status perir_rf_init(perir_device *dev);              /* release RESETB, run the ADI-style init for AD9364 1R1T */
perir_status perir_set_frequency(perir_device *dev, perir_dir d, double hz);
perir_status perir_get_frequency(perir_device *dev, perir_dir d, double *hz);
perir_status perir_set_sample_rate(perir_device *dev, perir_dir d, double sps, double *applied);
perir_status perir_get_sample_rate(perir_device *dev, perir_dir d, double *sps);
perir_status perir_set_bandwidth(perir_device *dev, perir_dir d, double hz, double *applied);
perir_status perir_set_gain(perir_device *dev, perir_dir d, double db, double *applied);
perir_status perir_get_gain_range(perir_device *dev, perir_dir d, double *min, double *max, double *step);  /* RX: at the current frequency */
perir_status perir_set_gain_mode(perir_device *dev, int agc);   /* RX: 0 manual, 1 AGC (if supported) */
perir_status perir_get_status(perir_device *dev, perir_dev_status *out);
```

Rules:
- **RF API coverage check** (from FreeSRP's command set, `freesrp-gw/src/microblaze/src/ad9364cmds.c:11-39`, and `libfreesrp/include/freesrp.hpp:87-115`): RX/TX LO frequency, RX/TX sample rate, RX/TX RF bandwidth, TX attenuation, RX gain-control mode (manual, fast/slow/hybrid AGC per `ad9361.h:1351-1357`), RX gain, RX/TX FIR enable, datapath enable. PeriR covers all of these through the setters above (TX gain is expressed as attenuation internally), plus the reads. Loopback is not offered (no test features, AGENTS.md rule 10).
- **One RF owner**: `rf` code inside the library is the only AD9364 configurator. It uses ADI's AD9361 driver *semantics* (initial parameters, rate/filter/bandwidth/gain/frequency sequences, calibration triggers) implemented over SPI transactions via `SPI_CMD`/`SPI_RSP` (`docs/architecture.md` section 7). The source of those semantics (ADI no-OS driver) is fetched and its licence reviewed in Phase 5 (OPEN question 40). No IIO, no device-tree node.
- **Sample rate** is one device setting shared by RX and TX because the AD9364 has a single base rate pair; `d` selects the host-visible stream. For USB the library solves `rate = fs_rf / R` (decimation `R` from `USB_RX_DECIM`/`USB_TX_INTERP`, range 1 to `R_MAX`) and returns `PERIR_E_RANGE` if no integer pair exists (`docs/data_formats.md` section 4.1). `applied` returns the rate actually set.
- **Range validation** uses the table in section 4; an unsupported frequency/rate/bandwidth/gain returns `PERIR_E_RANGE`. Setters that are valid but cannot apply during streaming (rate, bandwidth, USB format) return `PERIR_E_BUSY` while the matching stream is active, unless documented otherwise.
- **State queries** read device state (not a stale cache) where cheap, otherwise return the last value applied by this owner.
- `perir_dev_status` carries: owner, link state (PCIe), AD9364 running, RF clock alive, RX/TX running, overflow and underrun counters, dropped-sample counts, transport error counters (USB framing, DMA errors).
- No calibration workflow, test tone or loopback test is part of the API (AGENTS.md rule 10).

## 6. Streaming

```c
typedef struct {
    uint32_t flags;           /* PERIR_STREAM_DISCONT | _FIRST | _LAST | _PARTIAL */
    uint64_t sample_index;    /* index of the first returned sample (data_formats 1.3) */
    uint64_t dropped_total;   /* dropped samples since stream start */
} perir_stream_meta;

perir_status perir_stream_open(perir_device *dev, perir_dir dir, perir_format fmt,
                               double sample_rate, perir_stream **out);
perir_status perir_stream_start(perir_stream *s);
perir_status perir_stream_stop(perir_stream *s);
perir_status perir_stream_close(perir_stream *s);
perir_status perir_stream_read (perir_stream *s, void *buf, size_t nsamples, size_t *got,
                                int64_t timeout_us, perir_stream_meta *meta);
perir_status perir_stream_write(perir_stream *s, const void *buf, size_t nsamples, size_t *put,
                                int64_t timeout_us, uint32_t flags);
perir_status perir_stream_status(perir_stream *s, perir_stream_state *out);
perir_status perir_stream_acquire_read (perir_stream *s, const void **buf, size_t *nsamples,
                                        int64_t timeout_us, perir_stream_meta *meta);   /* PCIe direct buffers */
perir_status perir_stream_release_read (perir_stream *s);
```

Semantics:
- `perir_stream_open` requires ownership, checks that `fmt` is streamable on the open transport (`CS16` and `CF32` always; `CS8` only if `CAPS.CS8` on USB) and that `sample_rate` matches the device sample rate within the transport's limits. It selects `RX_DEST`/`TX_SRC` for the owner. At most one RX and one TX stream per device (1R1T).
- Formats: the library converts between the wire format `CS16` (or `CS8`) and the requested host format (`CF32 = CS16/32768`). `CS8` host format on a USB device with `USB_FORMAT=1` is a copy; `CS8` on PCIe is rejected (`PERIR_E_UNSUPPORTED`).
- `perir_stream_read`: blocks until `nsamples` are available or `timeout_us` expires; returns `PERIR_OK` with `*got` possibly less than requested only on `PERIR_E_TIMEOUT` (with `*got` valid) or on a stream boundary (`LAST`). `meta.flags & DISCONT` reports lost samples; `meta.sample_index` allows gap measurement. Reading from an inactive stream returns `PERIR_E_TIMEOUT` after the timeout (Soapy contract: well defined when inactive).
- `perir_stream_write`: blocks until all samples are queued or the timeout expires (back-pressure; Soapy requires this), `PERIR_E_TIMEOUT` otherwise; `PERIR_STREAM_END_BURST` ends a TX burst (`LAST`). Underruns are reported through `perir_stream_status` and the event/IRQ counters.
- **Direct access** (`acquire/release`) exposes one DMA block (PCIe only); on USB it returns `PERIR_E_UNSUPPORTED` and `caps.direct_buffers = 0`.
- **Overflow/underflow** are never signalled by corrupting data: RX returns data with `DISCONT`; TX zero-fills (FPGA) and counts. `PERIR_E_OVERFLOW`/`PERIR_E_UNDERRUN` are returned by `perir_stream_status` polling and, optionally, by the next read/write when the application asked for `PERIR_STREAM_STRICT` at open (DESIGN, OPEN whether to include).
- `perir_stream_stop` leaves the AD9364 configuration untouched.
- `perir_stream_state` carries: running flag, blocks transferred, dropped samples (RX) or zero-filled samples (TX), bad/sequence-gap block counts (TX), and the last error code.

## 7. Errors

| Code | Name | Meaning |
|---|---|---|
| 0 | `PERIR_OK` | |
| -1 | `PERIR_E_UNSUPPORTED` | feature or format not available on this transport/device |
| -2 | `PERIR_E_RANGE` | value outside the device's range |
| -3 | `PERIR_E_BUSY` | resource busy (another owner, active stream, SPI busy) |
| -4 | `PERIR_E_NOT_OWNER` | operation requires ownership the caller does not hold |
| -5 | `PERIR_E_TIMEOUT` | timeout expired |
| -6 | `PERIR_E_IO` | transport I/O error (device removed, DMA or USB failure) |
| -7 | `PERIR_E_PROTOCOL` | framing/CRC/format error from the device |
| -8 | `PERIR_E_VERSION` | incompatible register-map/protocol/block version |
| -9 | `PERIR_E_OVERFLOW` | RX overflow reported (strict mode / status) |
| -10 | `PERIR_E_UNDERRUN` | TX underrun reported |
| -11 | `PERIR_E_NO_DEVICE` | no such device |
| -12 | `PERIR_E_STATE` | call not valid in the current state (not initialised, stream not open) |

`const char *perir_strerror(perir_status)` returns a stable string. Mapping from USB `STATUS16` (`data_formats.md` section 3.4): `E_UNSUPPORTED`->-1, `E_BAD_ARG`->-2, `E_NOT_OWNER`->-4, `E_BUSY`->-3, `E_TIMEOUT`->-5, `E_FRAMING`->-7, `E_INTERNAL`->-6.

## 8. Backend interface (library-internal, DESIGN)

Every transport implements the same small vtable; the `rf` layer and the stream layer call only this. Backends contain no RF logic.

| Operation | PCIe (`pcie_linux`) | USB (`usb_ftdi/windows`, `usb_ftdi/linux`) |
|---|---|---|
| `reg_read/reg_write(addr, data)` | kernel module ioctl or mmap'd BAR | `REG_READ`/`REG_WRITE` frames |
| `fifo_read/fifo_write(addr, words, n)` | repeated BAR access on one address | `FIFO_READ`/`FIFO_WRITE` frames |
| `owner_*` | `OWNER_CTRL`/`OWNER` over `reg_*`, plus kernel file-close release | same, plus heartbeat thread |
| `stream_open/start/stop/close` | kernel module DMA ring (`docs/architecture.md` section 6) | `RX_DATA`/`TX_DATA` frame pump thread |
| `stream_read/write` | consume `DONE` blocks, refill `FREE` blocks | parse `RX_DATA` into the user buffer, build `TX_DATA` frames |
| `caps` | `SYS.CAPS` + XDMA configuration | `SYS.CAPS` + `USB_*` limits |
| `events` | `poll()` + `IRQ_STATUS` | `EVT` frames |

Transport specifics: the Windows backend loads `ftd2xx.dll` at run time (no FTDI binary is redistributed) and uses D2XX with the Channel A in 245 FIFO mode (never a virtual COM port, never WinUSB through Zadig); the Linux USB backend uses libftdi1 (LGPL-2.1, owner decision 2026-11-08, H4; the kernel's `ftdi_sio` must be detached from channel A); the PCIe backend talks only to the PeriR kernel module.

## 9. How SoapyPeriR and the Python binding map onto this API (Phase 1 design; as built in section 9.1)

| SoapySDR | libperir |
|---|---|
| `find`/`make` (driver key `perir`, `transport=pcie|usb`, `serial`) | `perir_enumerate`, `perir_open` |
| `getStreamFormats`, `getNativeStreamFormat` (`CS16`, 32768) | `caps.formats`, `native_format`, `native_full_scale` |
| `setSampleRate`, `getSampleRateRange` | `perir_set_sample_rate`, `caps.rx/tx_rate_min/max` (per transport) |
| `setFrequency`, `setBandwidth`, `setGain`, `setGainMode` | corresponding setters |
| `setupStream` / `activateStream` / `readStream` / `writeStream` | `perir_stream_open/start/read/write`; timeouts honoured |
| `readStreamStatus` | `perir_stream_status` with overflow/underrun mapping to `SOAPY_SDR_OVERFLOW`/`UNDERFLOW` |
| `getStreamMTU` | `caps.mtu_samples` |
| direct buffer API | `acquire/release` (PCIe only) |
| `getSettingInfo` / `writeSetting` / `readSetting` | PeriR-specific options: USB decimation/interpolation, USB format (`CS16`/`CS8`), RX gain-control mode, TX attenuation, read-only status counters (decided 2026-11-01: these replace a separate PC control GUI, `docs/architecture.md` section 9) |

Gaps and limits are reported honestly: `getFullDuplex` from `caps.full_duplex`; antenna names and gain element names come from the library (one RX and one TX path, no RF switch on the board). Python `perir` binds the same C ABI and exposes the same calls.

### 9.1 SoapyPeriR as built (Phase 6, `soapy/SoapyPeriR/SoapyPeriR.cpp`, SoapySDR 0.8)
| Soapy call | Behaviour |
|---|---|
| `find` | `perir_enumerate`; filters `transport`, `serial`, `uri`; label `PeriR <description> [<uri>]` |
| `make` | `uri` (or `transport` + `serial`), `force=1` (PCIe force-acquire), `rf_init=0` to skip the AD9364 initialisation; opens, acquires and initialises; on USB sets 1 MS/s so a stream fits the FT245 budget (the AD9364 default 30.72 MS/s does not) |
| channels, antennas | 1 RX (`RX1A`), 1 TX (`TX1A`); another antenna name is logged and ignored |
| gains | RX element `PGA` 0 to 73, 71 or 62 dB step 1 (`perir_get_gain_range` at the current frequency; a larger request is limited with a warning), gain mode = slow-attack AGC or manual (an RX gain set while the AGC runs is logged and ignored); TX element `ATT` shown as gain 0-89.75 dB step 0.25 |
| frequency, rate, bandwidth | ranges from `perir_get_caps` (per transport); out-of-range values are clamped with a warning instead of throwing, so applications do not abort |
| `setSampleRate` | one rate for RX and TX; active streams are stopped, closed, reconfigured and restarted under their locks |
| `setupStream` / `activateStream` | format CF32, CS16, CS8 (USB with `CAPS.CS8`); the libperir stream is opened at activate (at the current rate) and closed at deactivate |
| `readStream` | `timeoutUs` honoured; a discontinuity returns `SOAPY_SDR_OVERFLOW` first and the samples after the gap on the next call; `SOAPY_SDR_END_BURST` at a `LAST` block |
| `writeStream` | `SOAPY_SDR_END_BURST` -> `PERIR_STREAM_END_BURST`; returns the samples queued or `SOAPY_SDR_TIMEOUT` |
| `readStreamStatus` | TX: `SOAPY_SDR_UNDERFLOW` when the underrun count rose; RX: `SOAPY_SDR_NOT_SUPPORTED` |
| settings | read-only `transport`, `rx_dropped`, `tx_underrun`, `usb_framing_errors`; writable `rx_gain_mode` (manual, fast, slow). USB decimation and format follow from the rate and the stream format (no separate setting: the module holds no register knowledge) |
| not supported | hardware time, clock and time sources, DC offset and IQ balance correction: SoapySDR's default implementations (nothing pretends to work) |

Thread safety: every stream has a mutex shared by `readStream`/`writeStream` and the calls that stop or restart it; other setters go straight to libperir, whose device calls are thread-safe.

### 9.2 Phase 6 review fixes (2026-11-08)
- **USB rate limit in the caps (libperir).** `perir_get_caps` reported 8 MB/s / 4 B = 2 MS/s as the USB maximum, but `perir_stream_open` also counts the 32-byte block header and 14-byte frame overhead per 248-sample block and refused 2 MS/s CS16. Both now use one formula (`usb_wire_bytes`), so the reported maximum is about 1.91 MS/s CS16 and a stream at that rate is accepted.
- **SoapyPeriR TX underflow at start.** `readStreamStatus` compared against `TX_UNDERRUN`, which counts since the last counter clear, so a new stream reported old underruns at once; it now takes the count at activation as its baseline.
- **SoapyPeriR without an address** (`make` called with no `uri`, `transport` or `serial`) opens the first enumerated device instead of assuming USB.
- **`perir` tool.** Each RF command initialises the AD9364 (libperir keeps no RF state between processes), so settings made in separate runs were lost; `set`, `rx capture` and `tx play` now take any number of settings in the same run, `--no-init` (which could not work) is removed, USB starts at 1 MS/s, and `tx play` reports only the underruns of its own burst.
- **Handheld UI.** A default or saved rate outside the open transport's range (the PCIe default 2.083 MS/s on USB) is replaced at open by one inside it, so RX can start over USB.

## 10. Open items

| # | Item | Phase |
|---|---|---|
| H1 | AD9364 ranges: decided from the data sheet 2026-11-01 (section 4, Q41). Minimum base rate as built: **2.0833 MS/s** (25 MHz / 12) on PCIe, because no-OS does not design the AD9364 FIR and the x4 FIR decimation needed for 520.833 kS/s is not loaded (section 11, owner review item); USB reaches 8.14 kS/s through the CIC | 5 |
| H2 | CLOSED (Phase 5): no-OS `2023_R2` AD9361 driver copied unmodified (`third_party/adi-no-os/`), platform layer in `host/library/rf/` (section 11) | 5 |
| H3 | CLOSED (Phase 5, approved plan): no strict mode; RX loss arrives with every read as `DISCONT` plus the sample-index gap (`meta`), counters through `perir_stream_status`/`perir_get_status` | 5 |
| H4 | CLOSED (owner 2026-11-08): Linux USB uses libftdi1 | 5 |
| H5 | CLOSED (owner 2026-11-08): a second USB `perir_stream_open` whose rate would exceed the shared FT245 budget is refused with `PERIR_E_RANGE`; `perir_get_caps` reports the remaining budget; no rate is lowered silently | 5 |

## 11. As built (Phase 5, 2026-11-08)

### Files
| Path | Content |
|---|---|
| `host/library/include/perir.h` | the public C ABI (section 2-7 prototypes) |
| `host/library/src/` | `device.cpp` (enumerate, open with the `ID`/`VERSION`/`PROTO` check, caps, ownership and the USB heartbeat thread, status), `rf.cpp` (range checks, USB rate solver), `stream.cpp` + `convert.cpp` (blocks, sample index, conversion), `backend.h` (the section 8 interface) |
| `host/library/rf/` | RF layer: `perir_rf.c` (calls into `ad9361_api`), `perir_noos_platform.c` (no-OS SPI/GPIO/delay/AXI/alloc hooks), `perir_ad9364_init.c` (ADI's default parameters with the PeriR changes), `app_config.h` |
| `host/transport/usb_ftdi/` | `usb_proto.*` (frame codec and resynchronising parser), `usb_backend.cpp` (I/O thread, command channel, RX queue, TX frames), `linux/ftdi_io_libftdi.cpp`, `windows/ftdi_io_d2xx.cpp` |
| `host/transport/pcie_linux/` | `pcie_backend.cpp` and `pcie_uapi.c` (the kernel ioctls in C: the uapi's `struct perir_status` and the `perir_status` typedef cannot share a C++ scope); `pcie_none.cpp` on Windows |
| `third_party/adi-no-os/` | unmodified no-OS `2023_R2` files, `SOURCE.md` |
| `host/udev/99-perir-ftdi.rules` | USB access on Linux (VID:PID UNCONFIRMED, Q54) |
| `python/perir/`, `python/pyproject.toml` | ctypes binding; `_regs.py` generated by `scripts/gen_registers.py` |

### Additions to the contract
- `perir_get_bandwidth`, `perir_get_gain`, `perir_get_gain_mode` (reads), `perir_reg_read`/`perir_reg_write` (diagnostics; the FPGA's owner rules apply), `perir_api_version`.
- `perir_set_gain_mode` takes `PERIR_GAIN_MANUAL`, `_AGC_FAST`, `_AGC_SLOW` or `_AGC_HYBRID`; `perir_set_gain` on RX returns `PERIR_E_STATE` while an AGC mode is active.
- **Hybrid AGC** (`PERIR_GAIN_AGC_HYBRID`) is the slow AGC with one difference: the gain changes only when AD9364 `CTRL_IN2` goes high (UG-673). `perir_gain_update` (API 1.2) makes that pulse; each call allows one gain change of the size the slow AGC would make. Nothing calls it automatically: until the application does, the gain stays where it is, also on overload. Use it to keep the gain constant during a burst or a measurement and change it in between. Calls less than about 1 ms apart may act on the same power measurement. It returns `PERIR_E_STATE` in any other gain mode. The mode is refused with `PERIR_E_UNSUPPORTED` when the FPGA image does not have `CAPS.GAIN_UPDATE`; on a board older than `87d8639` it is accepted but has no effect (`docs/interface_map.md` section 8). Tool: `perir set gainmode hybrid gainupdate 20`; SoapyPeriR: settings `rx_gain_mode=hybrid` and `rx_gain_update`; Python: `Device.gain_update()`; UI: the `Update` button.
- `perir_caps` adds `usb_budget_bytes_per_s` and `usb_budget_free_bytes_per_s` (H5).
- TX gain is `89.75 dB - attenuation`, so a larger value is louder in both directions.
- `perir_get_gain_range` (API 1.1) reports the RX maximum for the tuned frequency, read from the gain table the driver has loaded. `perir_set_gain` above it returns `PERIR_E_RANGE` and leaves the gain as it was. Tuning into a band with a lower maximum lowers a larger manual gain to that maximum (ADI `ad9361_load_gt`), and tuning back does not raise it again. An application that reads the range only once, before it tunes, keeps the range of that frequency.

### Decisions taken while implementing
- **SPI batching.** The platform layer turns each AD9364 access into single-byte `SPI_CMD` words (a multi-byte access counts the address down, as ADI's `ad9361_spi_readm` does). Writes and `udelay`/`mdelay` (as SPI `DELAY` commands) are queued; a read, a GPIO or ADI-core access, a full queue (256 words) or the end of the API call sends the queue in one `FIFO_WRITE` and waits until `SPI_STATUS` shows the engine idle, so the AD9364 sees every access in program order and every call returns after the hardware executed it.
- **USB rate.** One host rate for both directions: `fs_rf / R` with `USB_RX_DECIM = USB_TX_INTERP = R`; the smallest `R` (1-256) for which `fs_rf` is a whole number of Hz in the AD9364 range is chosen; no solution gives `PERIR_E_RANGE`.
- **USB format.** `USB_FORMAT` is shared by RX and TX: the first stream opened chooses it (CS8 if that stream is CS8), the second converts to it (CS16 to CS8 with the FPGA's round-half-even rule).
- **USB transport.** Latency timer 2 ms; one outstanding command, 500 ms timeout, read-only commands retried once, a state-changing command never resent (a PING decides between `PERIR_E_TIMEOUT` and `PERIR_E_IO`, `data_formats.md` 3.7); the host keeps up to 512 received blocks and drops the oldest beyond that (seen as a sample-index gap). On Linux the USB VID/PID default to FTDI's `0403:6010`; `PERIR_USB_VID`/`PERIR_USB_PID` override them until the EEPROM is set (Q54). On Windows the FTDI D2XX driver decides which VID/PID it binds; libperir takes every FT2232H channel A it lists.
- **Windows.** `ftd2xx.dll` is loaded with `LoadLibraryW` at run time from the FTDI driver installation; the D2XX declarations are PeriR's, written from the D2XX Programmer's Guide; channel A of serial `X` is opened as `XA`. `perir.dll` links the MinGW runtime statically and imports only `KERNEL32.dll` and `msvcrt.dll`.
- **AD9364 parameters** (from ADI's `projects/ad9361/src/main.c`, changes marked in the file): `ID_AD9364`, 1R1T, `xo_disable_use_ext_refclk_enable = 1` (40 MHz TCXO Y6 drives XTALN, `hardware_facts.md`), `lvds_invert1/2_control` kept at ADI's 0xFF/0x0F, the UG-672 Table 24 recommended setting that turns the chip's default data inversion off (every PeriR LVDS pair is P to P against the AD9364 ball list, so no further inversion is needed; corrected in the Phase 7 audit, the Phase 5 build had 0x00). ADI's example FIR tables are not loaded.
- **Minimum base rate (review item).** Without the AD9364 FIR the lowest rate is `MIN_ADC_CLK / 12` = 2.0833 MS/s (no-OS `ad9361_calculate_rf_clock_chain`); lower PCIe rates need a x4 decimating FIR, which no-OS does not design (ADI's libad9361 does). `perir_get_caps` reports 2.0833 MS/s for PCIe; on USB the CIC reaches 2.0833 MS/s / 256.
- **Digital interface tune (Q45).** `ad9361_conv.c` drives the TX side with the core's PN data source (`DAC data select 9`) and checks the RX PN monitors; it does not use the DDS. The TX channels' data source powers up as the DDS and `ad9361_init` leaves it there, so `perir_rf_open` then runs `axi_dac_init` and selects data source 2 (the PeriR TX stream), as ADI's example program does after `ad9361_init` (added in the Phase 7 audit).

### Review fixes (2026-11-08, before Phase 5 approval)
- **TX stop cut off the burst.** Clearing `TX_EN` flushes the FPGA's TX FIFO, and the stop sent the `LAST` block and cleared `TX_EN` straight away, so the end of the burst was lost. `perir_stream_stop` now waits (up to 3 s) until `TX_BLOCKS + TX_BAD_BLOCK` show every block of the stream taken and `STRM_STATUS.TX_RUNNING` is 0, then clears `TX_EN`.
- **USB: an FPGA `E_TIMEOUT` status looked like a lost response.** An RSP carrying STATUS16 `E_TIMEOUT` (the ADI-window timeout) started the no-response path (retry, PING). The command channel now tells a missing response from a received one.
- **PCIe: a signal during `RX_WAIT`/`TX_WAIT`** (`EINTR`) was reported as `PERIR_E_IO`; it is now a timeout with no blocks.
- **Windows enumeration** filtered on a VID/PID decoding of the D2XX ID word that the D2XX guide does not document; it now selects FT2232H channel A by device type and serial suffix only.

### Build result (Built 2026-11-08, Ubuntu 22.04.5; rebuilt after the review fixes)
| Check | Result |
|---|---|
| `python3 scripts/gen_registers.py --check` | up to date (now including `python/perir/_regs.py`) |
| Linux: `cmake -S host/library -B build/host && cmake --build build/host` (GCC 11.4, libftdi1 1.5) | `libperir.so.0.1.0`, `-Wall -Wextra -Werror`, 0 warnings in PeriR sources; only `perir_*` symbols exported |
| Windows: same with `-DCMAKE_TOOLCHAIN_FILE=host/library/cmake/mingw-w64-x86_64.cmake` (MinGW-w64 GCC 10.3 posix) | `perir.dll`, 0 warnings; **Built (cross-compiled), Designed-for on Windows** (never run) |
| `python3 -m compileall python/perir` (Python 3.10.12) | clean; `import perir` loads the built `libperir.so`; ctypes structure sizes equal the C sizes (328/136/104/24/48 bytes); `perir.enumerate()` returns no devices on this machine |
| `make -C host/driver` | the kernel module still builds |

Not done: nothing ran against hardware; the USB path needs the EEPROM set to 245 FIFO (Q54); the library was not built for arm64 (CM4), which is a Phase 7 build; MSVC was not used.

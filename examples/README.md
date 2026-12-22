# PeriR examples (Phase 6)

Small clients that show how an application reaches a PeriR board: through SoapySDR (the
SoapyPeriR module, driver key `perir`) or straight through `libperir` (C ABI
`host/library/include/perir.h`, Python binding `python/perir`). None of them touches FTDI, PCIe
or registers (AGENTS.md rule 12).

**Status: Designed-for.** Every example is written against the documented APIs and passes the build
checks listed at the end. None has been run against a PeriR board.

| Example | Uses | What it does |
|---|---|---|
| `gnuradio/perir_rx_fft.grc` (+ generated `perir_rx_fft.py`) | GNU Radio 3.10, gr-soapy | Soapy Source (`driver=perir`) into a QT GUI frequency sink and waterfall |
| `soapy/record.py` | SoapySDR Python | records N samples as CS16 or CF32 to a file |
| `soapy/tx_tone.py` | SoapySDR Python | transmits one tone burst that ends with `SOAPY_SDR_END_BURST` |
| `python/perir_capture.py` | `perir` ctypes binding | the `record.py` capture without SoapySDR |
| `cpp/perir_minimal.cpp` | `libperir` (C++) | open, acquire, `rf_init`, set rate and frequency, read one RX buffer, print status, close |

## Prerequisites

- `libperir` built: `cmake -S host/library -B build/host && cmake --build build/host`
  (gives `build/host/libperir.so`). On Linux the USB path needs the udev rule
  `host/udev/99-perir-ftdi.rules`; the PCIe path needs the kernel module from `host/driver`.
- For the SoapySDR and GNU Radio examples: SoapySDR 0.8 with its Python binding
  (`python3-soapysdr`) and the SoapyPeriR module (`soapy/SoapyPeriR/`) installed in the
  `modules0.8` directory. `SoapySDRUtil --find="driver=perir"` should list the board.
- For the GNU Radio example: `sudo apt install gnuradio gr-osmosdr` (GNU Radio 3.10 on
  Ubuntu 22.04; gr-soapy is part of GNU Radio 3.10).
- NumPy for the Python examples.

## Sample rates

One rate setting applies on both transports, but the transports cover different ranges
(`docs/host-api.md` sections 4 and 11):

- USB (FT2232HL, Async 245): up to about 1.91 MS/s in CS16 (8 MB/s budget shared by RX and TX, including frame and block headers).
- PCIe (CM4): from 2.0833 MS/s upwards (no AD9364 FIR is loaded, so lower base rates are not
  available).

The examples default to 1 MS/s, which suits USB. On PCIe pass `--rate 2.5e6` or higher (or the
matching positional argument / GRC variable).

## Device arguments

SoapySDR arguments: `driver=perir`, optionally `transport=usb` or `transport=pcie`, and
`serial=<serial>` to pick one board. The `perir` binding and the C++ example take a URI instead:
`usb`, `pcie` (first device), `usb:<serial>` or `pcie:<index>`.

## Running

### GNU Radio: `gnuradio/perir_rx_fft.grc`

Open it in GNU Radio Companion, or run the generated script:

```bash
python3 examples/gnuradio/perir_rx_fft.py
```

`samp_rate` (plain variable, 1 MS/s), `center_freq` (QT range, 70 MHz to 6 GHz) and `rx_gain`
(QT range, 0 to 74 dB, manual gain) are GRC variables; change `samp_rate` in GRC, or edit the
generated script, for PCIe rates. The Soapy Custom Source uses driver `perir`, antenna `RX1A`
(SoapyPeriR's only RX port) and analogue bandwidth = `samp_rate`; put `transport=usb`,
`transport=pcie` or `serial=...` in its device arguments to pick a board. To regenerate the
script after editing the flowgraph:

```bash
grcc -o examples/gnuradio examples/gnuradio/perir_rx_fft.grc
```

### SoapySDR: record

```bash
python3 examples/soapy/record.py --args driver=perir --rate 1e6 --freq 100e6 --gain 30 --count 1000000 --format CS16 capture.cs16
```

Without `--gain` the RX AGC is used. The file is raw interleaved I/Q: CS16 is int16 pairs with
full scale 32768, CF32 is float32 pairs with full scale 1.0 (both readable with
`numpy.fromfile`). Each `readStream` uses `--timeout-us`; `--max-timeouts` consecutive empty
timeouts stop the run. Overflows (samples lost before the host read them) are printed with their
position and the recording continues.

### SoapySDR: transmit a tone burst

```bash
python3 examples/soapy/tx_tone.py --args driver=perir --rate 1e6 --freq 433.92e6 --tone 100e3 --gain 40 --duration 0.5
```

The last `writeStream` carries `SOAPY_SDR_END_BURST`; underflows reported through
`readStreamStatus` are printed. TX gain is `89.75 dB - attenuation`. Transmit only where you are
licensed to.

### Python binding: capture

```bash
PYTHONPATH=python python3 examples/python/perir_capture.py --uri usb --rate 1e6 --freq 100e6 --count 1000000 --format CS16 capture.cs16
```

The binding finds `libperir` through `PERIR_LIBRARY` (full path, for example
`build/host/libperir.so`), next to the package, or the system library path. Lost samples show up
as the `DISCONT` flag and a growing `dropped_total` and are reported as overflows.

### C++: minimal client

Build it with libperir from the same tree (`add_subdirectory`):

```bash
cmake -S examples/cpp -B build/examples-cpp && cmake --build build/examples-cpp
```

or against an existing `libperir.so`:

```bash
cmake -S examples/cpp -B build/examples-cpp -DPERIR_PREBUILT="$PWD/build/host" && cmake --build build/examples-cpp
```

Run it with a URI, rate and frequency (all optional):

```bash
LD_LIBRARY_PATH=build/host build/examples-cpp/perir_minimal usb 1e6 100e6
```

## Build checks

Run 2026-11-08 on Ubuntu 22.04.5 (Python 3.10.12, GCC 11.4, GNU Radio 3.10.1.1, SoapySDR 0.8.1):

| Check | Result |
|---|---|
| `grcc -o examples/gnuradio examples/gnuradio/perir_rx_fft.grc` | generated `perir_rx_fft.py`; the module imports (`gnuradio.soapy`, `qtgui`) |
| `python3 -m compileall examples` | clean |
| `cmake -S examples/cpp ...` with `add_subdirectory` and with `-DPERIR_PREBUILT=build/host`, `-Wall -Wextra -Werror` | Built, 0 warnings; with no board attached `perir_minimal` exits with `PERIR_E_NO_DEVICE` |

The GNU Radio, `record.py` and `tx_tone.py` examples also ran through the real SoapyPeriR module on a
stand-in `libperir` that makes up samples (December 2026). Not done: no example has run against a
PeriR board.

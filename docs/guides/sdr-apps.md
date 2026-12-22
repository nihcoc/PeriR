# SDR applications

Every application reaches PeriR through **SoapyPeriR**, the SoapySDR module with driver key
`perir`, which calls only `libperir` (AGENTS.md rule 12). **Status: Designed-for** in every
application below: written against each application's Soapy usage (sources inspected, Q12), never
run with a board.

## SoapyPeriR

Built on Ubuntu 22.04 against SoapySDR 0.8.1 (ABI "0.8", Q11):

```bash
cmake -S soapy/SoapyPeriR -B build/soapy -DCMAKE_BUILD_TYPE=Release
cmake --build build/soapy
sudo cmake --install build/soapy        # installs libperir and the module where SoapySDR looks
sudo ldconfig                           # libperir goes to /usr/local/lib
SoapySDRUtil --info                     # lists the module and "perir" among the factories
SoapySDRUtil --find="driver=perir"
SoapySDRUtil --probe="driver=perir"
```

Without installing: `SOAPY_SDR_PLUGIN_PATH="$PWD/build/soapy" SoapySDRUtil --info` (with
`LD_LIBRARY_PATH="$PWD/build/soapy/libperir"`). The install directory comes from SoapySDR's own CMake
helper (`lib/SoapySDR/modules0.8` under the prefix); check `SoapySDRUtil --info` for the search path.

Device arguments: `driver=perir` plus optionally `uri=pcie:0`, `uri=usb:<serial>`,
`transport=pcie|usb`, `serial=<serial>`, `force=1` (PCIe takes ownership from USB),
`rf_init=0` (skip the AD9364 initialisation). What the module offers (details in
`docs/host-api.md` 9.1):

- 1 RX channel (antenna `RX1A`) and 1 TX channel (`TX1A`); frequency 70 MHz-6 GHz; bandwidth
  200 kHz-56 MHz.
- RX gain `PGA` 0-73 dB up to 1.3 GHz, 0-71 dB up to 4 GHz and 0-62 dB above, with a gain mode (AGC = slow attack); TX gain `ATT` 0-89.75 dB.
- Sample rate per transport: PCIe 2.083-61.44 MS/s; USB about 8.1 kS/s-1.91 MS/s (starts at 1 MS/s).
- Formats CF32, CS16 (native, full scale 32768), CS8 on USB. Overflows are reported as
  `SOAPY_SDR_OVERFLOW`, TX underruns through `readStreamStatus`.
- Settings: `transport`, `rx_dropped`, `tx_underrun`, `usb_framing_errors` (read-only),
  `rx_gain_mode` (manual, fast, slow, hybrid) and `rx_gain_update`. In hybrid mode the gain changes
  only when `rx_gain_update` is written (any value), so an application that does not write it keeps
  the gain it had.
- Not offered: hardware time, clock or time sources, host DC-offset and IQ-balance correction.

**On the CM4** (Designed-for): `sudo apt install libsoapysdr-dev soapysdr-tools cmake g++`, then the
same commands with `-DPERIR_WITH_USB=OFF` added to the first `cmake` line.

**On Windows** (Designed-for, not built here): build SoapyPeriR with MinGW-w64 against the
**same** SoapySDR 0.8 that the application loads; many Windows applications bring their own
SoapySDR runtime and only load modules from their own `SoapySDR\lib\SoapySDR\modules0.8` folder.
Put `perirSupport.dll` there and `perir.dll` next to the application's `SoapySDR.dll`; a module
built against another SoapySDR version will not load.

## GNU Radio (3.10, gr-soapy)

Soapy Custom Source/Sink with device string `driver=perir`. Example:
`examples/gnuradio/perir_rx_fft.grc` (spectrum and waterfall); regenerate its Python with
`grcc examples/gnuradio/perir_rx_fft.grc`, run with `python3 examples/gnuradio/perir_rx_fft.py`.

## GNU Radio (any version) and GQRX through gr-osmosdr

Device string `soapy=0,driver=perir` (gr-osmosdr's Soapy backend; GQRX uses gr-osmosdr). gr-osmosdr
also calls DC-offset, IQ-balance and time functions, which PeriR leaves unsupported.

## SDR++

`soapy_source` module, only in SDR++ builds that include SoapySDR support (it is off by default in
some release builds, Q12). Select the PeriR device in the source list.

## SDRangel

SoapySDR input/output plugins (`plugins/samplesource/soapysdrinput`); select the `perir` device.

## CubicSDR

Native SoapySDR support; the device appears as "PeriR ... [uri]".

## SoapyRemote

Run `SoapySDRServer --bind` on the CM4 and use `driver=remote,remote=<cm4 address>,remote:driver=perir`
on the PC. The link is unencrypted; no CM4-to-PC network setup is defined by PeriR (Q13).

## Python

- SoapySDR: `examples/soapy/record.py`, `examples/soapy/tx_tone.py` (`import SoapySDR`).
- Direct: the `perir` binding (`python/perir`, `examples/python/perir_capture.py`).

## Handheld UI on the CM4 (`software/`)

Qt 5 Widgets, shown on an HDMI monitor (Q48), with mouse and keyboard. A window wider than tall has
the spectrum and waterfall on the left and the controls on the right; a tall one has them below each
other. Rendered at 1920x1080, 1280x720 and 720x1280 with a simulated device. Built on x86_64 Ubuntu; on the CM4 (Designed-for):

```bash
sudo apt install qtbase5-dev cmake g++
cmake -S software -B build/software -DPERIR_WITH_USB=OFF && cmake --build build/software
build/software/perir-ui pcie:0 --fullscreen           # in the Raspberry Pi OS desktop
build/software/perir-ui pcie:0 -platform eglfs        # from the text console, without a desktop
```

On a desktop: `build/software/perir-ui usb:<serial>`. Keys: arrows tune, +/- gain, space starts or
stops RX, digits open the frequency keypad (Enter = MHz), F11 switches full screen, Ctrl+Q quits. Tab
goes through the other controls (yellow frame) and Esc leaves them; there, Space or Enter uses the
control and Up/Down change a list. Starting a transmission takes Ctrl+Enter on the transmit button, so
a stray key cannot do it; Space or Enter there stops it. Screenshots, with a
simulated signal: [wide](../../software/doc/ui-1280x720.png), [tall](../../software/doc/ui-720x1280.png).

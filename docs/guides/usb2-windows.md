# USB 2.0 on Windows

On a Windows PC PeriR is reached over the FT2232HL USB port with FTDI's **D2XX** driver.
**Status: Designed-for.** `perir.dll` and `perir.exe` were cross-compiled on Linux with MinGW-w64
and have never been run on Windows; MSVC builds are not yet supported (`perir.h`/`convert.cpp` use
GCC built-ins).

## 1. Driver and EEPROM

1. Install FTDI's D2XX driver package for Windows (from FTDI's D2XX drivers page). It provides
   `ftd2xx.dll` in the system directory; PeriR never ships FTDI binaries.
2. Program the board's FT2232H EEPROM once with FTDI's FT_PROG: **Port A = 245 FIFO, driver =
   D2XX Direct** (not Virtual COM Port). Details and the open EEPROM questions: `fpga-build.md`
   section "FT2232H EEPROM", Q1/Q54.
3. Do **not** replace the FTDI driver with WinUSB (for example with Zadig): D2XX then can no longer
   reach the device.

libperir opens channel A by serial number: D2XX appends the channel letter, so a board with serial
`PR0001` is opened as `PR0001A`. `perir list` shows the serials it finds (FT2232H devices only).

## 2. Building `perir.dll` and `perir.exe`

Cross-compile on Ubuntu (Built):

```bash
sudo apt install g++-mingw-w64-x86-64-posix gcc-mingw-w64-x86-64-posix
cmake -S host/tools -B build/tools-win -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE="$PWD/host/library/cmake/mingw-w64-x86_64.cmake"
cmake --build build/tools-win
# build/tools-win/perir.exe and build/tools-win/libperir/perir.dll
```

Native MinGW-w64 on Windows (for example MSYS2's `mingw-w64-x86_64-toolchain` and `cmake`) uses the
same CMake files without the toolchain argument (Designed-for). The DLL links the MinGW runtime
statically and imports only `KERNEL32.dll` and `msvcrt.dll`; `ftd2xx.dll` is loaded at run time.

## 3. Placing the files

Put `perir.dll` next to the program that uses it (`perir.exe`, or the folder given to Python):

```
C:\PeriR\perir.exe
C:\PeriR\perir.dll
```

`ftd2xx.dll` stays where FTDI's installer put it. Python (3.8+ no longer searches `PATH` for DLLs):

```bat
set PERIR_DLL_DIR=C:\PeriR
set PERIR_LIBRARY=C:\PeriR\perir.dll
python -c "import perir; print(perir.enumerate())"
```

## 4. Using it

```bat
perir list
perir -d usb:PR0001 info
perir -d usb:PR0001 rx capture rx.cs16 1M rate 1M freq rx 100M gain rx 30
```

Each RF command initialises the AD9364, so settings go in the same command line. The examples in
`examples/` (Python, SoapySDR) work the same way on Windows once SoapySDR and SoapyPeriR are there
(`sdr-apps.md`, Windows section).

## 5. Throughput limits

The FT2232H Async 245 interface moves about 8 MB/s, shared by RX, TX and commands:

| Stream | Maximum |
|---|---|
| RX or TX alone, CS16 / CF32 | about 1.91 MS/s |
| RX or TX alone, CS8 | about 3.8 MS/s |
| RX and TX together | about half each; a stream that would exceed the budget is refused |
| Lowest rate | about 8.1 kS/s (AD9364 2.083 MS/s / CIC 256) |

Rates come from the AD9364 base rate divided by the FPGA's CIC ratio (1-256), so only rates with a
whole-Hz base rate are accepted (`docs/data_formats.md` 4.1). The CIC passband droops towards the
band edge (about -2.3 dB at 0.2 x the sample rate).

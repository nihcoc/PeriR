# Installation

What to install on each machine that builds or uses PeriR. Versions are the ones the
project was built with (`docs/final_report.md`); other versions are UNCONFIRMED.

Status labels used in every guide: **Built** (the command ran successfully on the project's
build host), **Designed-for** (written against the documented interface, never run),
**UNCONFIRMED**. Nothing in PeriR has been run on a board yet; the FPGA design targets the
rev B board, which is laid out but not made yet (`docs/known_open_questions.md` Q50).

## Machines

| Machine | Builds / runs | Tested OS |
|---|---|---|
| FPGA build host | bitstream and flash image (Vivado 2023.2) | Ubuntu 22.04.5 x86_64 (Windows 10/11 is also an AMD-supported Vivado 2023.2 host, not used here) |
| Linux PC | libperir, `perir` tool, SoapyPeriR, examples, handheld UI (development), Windows cross-builds | Ubuntu 22.04.5 x86_64 |
| CM4 | kernel module, libperir (PCIe only), SoapyPeriR, handheld UI | 64-bit Raspberry Pi OS on a microSD card: Designed-for (see "CM4 Lite" below and `linux-drivers.md`) |
| Windows PC | `perir.dll`, `perir.exe`, Python binding over USB | Designed-for (cross-compiled on Linux, never run on Windows) |

## Getting the sources

```bash
git clone <your PeriR repository> PeriR && cd PeriR
python3 scripts/fetch_references.py list
python3 scripts/fetch_references.py fetch --group core
python3 scripts/fetch_references.py fetch --id adi-hdl --locked
```

The FPGA build needs the ADI HDL checkout (`references/repositories/adi-hdl`, tag `2023_R2_p1`,
commit `d146370c10fd`); `--locked` checks out exactly the commits recorded in
`references/manifest.lock.json`. The host library needs no reference download: the ADI no-OS
files it uses are already copied into `third_party/adi-no-os/`.

## FPGA build host

- Vivado **2023.2** with Artix-7 support, `vivado` on `PATH` (the flow checks the version and stops
  otherwise; it does not need `XILINX_VIVADO`).
- Python 3 with PyYAML (`sudo apt install python3-yaml`) for `scripts/gen_registers.py`; the build
  runs it in check mode. Vivado puts its own Python first on `PATH`; set `PERIR_PYTHON` to another
  interpreter if needed.
- No `make` is needed for the ADI library: the flow reads ADI's sources directly.

Then follow `fpga-build.md`.

## Linux PC (Ubuntu 22.04)

```bash
sudo apt install build-essential cmake pkg-config python3 python3-yaml libftdi1-dev \
                 libsoapysdr-dev soapysdr-tools python3-soapysdr python3-numpy \
                 qtbase5-dev gnuradio gr-osmosdr
```

| Package | Version used | For |
|---|---|---|
| GCC / CMake | 11.4.0 / 3.22.1 | everything |
| libftdi1 | 1.5 | the USB transport (LGPL-2.1, linked dynamically); it brings libusb-1.0, which libperir also calls directly |
| SoapySDR | 0.8.1 (ABI "0.8") | SoapyPeriR |
| Qt | 5.15.3 | handheld UI |
| GNU Radio | 3.10.1.1 (with gr-soapy), gr-osmosdr 0.2.3 | GNU Radio example |
| Python | 3.10.12 | binding (`python/pyproject.toml` requires >= 3.10), examples |

Optional cross-compilers on the same PC:

```bash
sudo apt install g++-mingw-w64-x86-64-posix gcc-mingw-w64-x86-64-posix   # Windows perir.dll / perir.exe
sudo apt install gcc-aarch64-linux-gnu g++-aarch64-linux-gnu bison flex libelf-dev   # CM4 (arm64)
```

USB access without root: `host/udev/99-perir-ftdi.rules` (see `linux-drivers.md`).

## Python environment

The binding is plain ctypes and needs only the built library:

```bash
python3 -m venv --system-site-packages ~/perir-venv   # system site packages: SoapySDR and GNU Radio bindings
. ~/perir-venv/bin/activate
pip install --upgrade pip setuptools    # Ubuntu 22.04's setuptools 59 ignores pyproject.toml [project]
cmake -S host/library -B build/host && cmake --build build/host   # libperir
pip install -e python/
export PERIR_LIBRARY="$PWD/build/host/libperir.so"     # or install libperir system-wide
python3 -c "import perir; print(perir.enumerate())"
```

Use the system Python that GNU Radio and `python3-soapysdr` were built for (3.10 on Ubuntu 22.04);
those bindings are not available for other interpreters from the distribution (Q14).

## CM4 Lite: operating system on the microSD card (Designed-for)

The board needs a **CM4 Lite**, the version without eMMC. It boots from the microSD card in socket J2,
which is wired to the module's SD pins. There is no eMMC to flash, so `rpiboot` and the `nRPIBOOT` pad
are not used. The steps follow Raspberry Pi's documentation (read 2026-12-22) and the CM4 data sheet;
none of them has been tried on this board.

1. On a PC, write **64-bit** Raspberry Pi OS to the card with Raspberry Pi Imager. Set the user name,
   password, Wi-Fi and SSH in its customisation step. The board has no Ethernet socket and no serial
   console (the CM4's Ethernet and GPIO14/15 pins are not connected), so without Wi-Fi the first login
   is on the HDMI monitor (J5) with a USB keyboard (J7). For a network connection the module must be a
   version with Wi-Fi, or a USB network adapter goes on J7.
2. Check `config.txt` on the card's boot partition (`/boot/firmware/config.txt` on the running system):

   | Setting | Needed for | Default |
   |---|---|---|
   | none | PCIe to the FPGA | works without a setting (Q15) |
   | none | HDMI monitor on J5 (the CM4's HDMI0) | detected by itself |
   | none | microSD power | R145 switches it on in hardware (board step 34) |
   | `otg_mode=1` | USB socket J7 | already set for the CM4 in Raspberry Pi OS |
   | `dtoverlay=vc4-kms-dsi-ili9881-7inch` or `...-5inch` | only for a Touch Display 2 on J6 (DSI1), **not for HDMI** | not set |
   | `dtparam=ant2` | external Wi-Fi antenna | internal antenna |

3. With the power off, put the card in J2, the monitor on J5 and the keyboard on J7. J7 is the only USB
   host socket, so a keyboard and a mouse together need a USB hub or one shared wireless receiver. Then
   switch on.
4. On the CM4, continue with `linux-drivers.md`.

**Bootloader EEPROM.** The boot order must include the SD card. Raspberry Pi documents SD first as the
default (`BOOT_ORDER` 0xf41), so normally nothing has to be changed; what a given module was delivered
with is UNCONFIRMED. `EEPROM_nWP` is open, so the EEPROM is not write protected. If a module does need a
new bootloader or boot order, do it on a board with a USB device port such as Raspberry Pi's CM4 IO
board: J7 here is wired as a USB host.

**Display.** The project uses an HDMI monitor (owner, 2026-12-22, Q48). A Touch Display 2 would also need
5 V from a Raspberry Pi GPIO header, which this board does not have.

**SD voltage.** Leave the `SVO1` pad (`SD_VDD_OVERRIDE`) open. Connecting it to 3.3 V forces 1.8 V
signalling, which is meant for eMMC chips.

## Windows

See `usb2-windows.md`.

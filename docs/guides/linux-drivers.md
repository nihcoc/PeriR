# Linux: the CM4 PCIe module and the USB transport

## CM4 PCIe kernel module (`host/driver/`)

`perir_pcie` drives the FPGA's XDMA endpoint (vendor 10EE, device 7A11, subsystem 10EE:5052): BAR0
register window, two DMA rings (RX and TX, 512 blocks of 4096 bytes by default), MSI-X with MSI
fallback, one owning process at a time. Licence GPL-2.0. Contract:
`host/driver/include/perir_uapi.h`, `docs/architecture.md` section 6.

**Status:** Built for x86_64 against Ubuntu's 6.8 headers and cross-built for arm64 against the
Raspberry Pi `rpi-6.18.y` kernel tree (`docs/final_report.md`); never loaded on a CM4.

### Build on the CM4 (Designed-for)

```bash
sudo apt install linux-headers-rpi-v8 build-essential   # headers for the running 64-bit kernel
# (package name from Raspberry Pi's documentation, not tried here; older releases: raspberrypi-kernel-headers)
cd host/driver
make                    # builds against /lib/modules/$(uname -r)/build
```

The module must be built for the exact kernel the CM4 runs (`uname -r`). The Makefile copies the
sources to `/tmp/perir_pcie-build-$USER` and builds there, because Kbuild cannot handle spaces in
the path; the finished `perir_pcie.ko` is copied back into `host/driver/`.

### Cross-build on a PC

Kbuild refuses kernel source and output paths that contain spaces or colons, and newer Kbuild
resolves symlinks, so keep the kernel tree and its build directory in plain paths. The module's own
Makefile copies its sources to `/tmp/perir_pcie-build-$USER` for the same reason.

```bash
python3 scripts/fetch_references.py fetch --group cm4-build     # raspberrypi/linux rpi-6.18.y
cp -a references/repositories/rpi-linux-src ~/rpi-linux        # only if your checkout path has spaces
make -C ~/rpi-linux O=$HOME/rpi-kernel ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- bcm2711_defconfig
make -C ~/rpi-linux O=$HOME/rpi-kernel ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j$(nproc) Image modules
make -C host/driver KDIR=$HOME/rpi-kernel ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
```

The full `Image modules` build provides `Module.symvers`, which the module link check (modpost)
needs; `modules_prepare` alone compiles the module but stops there. A cross-built module only loads
on a kernel built from the same tree and configuration; with Raspberry Pi OS's own kernel, build on
the CM4 instead.

### Load and use

```bash
sudo insmod perir_pcie.ko                 # optional: nblk=1023 irq_every=8
ls -l /dev/perir*                          # one node per board: /dev/perir0
sudo cp host/udev/99-perir-pcie.rules /etc/udev/rules.d/ && sudo udevadm control --reload
sudo rmmod perir_pcie                      # unload
```

The udev rule gives the `plugdev` group access to `/dev/perirN`. No `config.txt` setting or
device-tree overlay is needed for an enumerated endpoint (Phase 3 reading of the CM4 kernel
sources). The display does need one; see "CM4 Lite" in `install.md`, also for preparing the SD card. Module parameters: `nblk` (blocks per ring, 8-1023, default 512), `irq_every`
(completion interrupt every K blocks, default 8).

If the FPGA is reprogrammed while the CM4 runs, the link drops and the module stops using the
device; bring it back with `echo 1 | sudo tee /sys/bus/pci/rescan` (Q46). Booting with the FPGA
configured from flash is the normal order (Q22).

## libperir on the CM4

Built (cross-compiled, not run): PCIe only, because the FT2232HL USB port serves a PC (Q13).

```bash
# on the CM4 (Designed-for)
sudo apt install cmake g++
cmake -S host/library -B build/host -DPERIR_WITH_USB=OFF && cmake --build build/host
cmake -S host/tools -B build/tools -DPERIR_WITH_USB=OFF && cmake --build build/tools
build/tools/perir list

# or cross-compiled on an Ubuntu PC
cmake -S host/library -B build/host-arm64 -DPERIR_WITH_USB=OFF \
      -DCMAKE_TOOLCHAIN_FILE="$PWD/host/library/cmake/aarch64-linux-gnu.cmake"
cmake --build build/host-arm64
```

SoapyPeriR and the handheld UI are built natively on the CM4: `sdr-apps.md`.

## Linux USB transport (libftdi1)

On a Linux PC libperir talks to FT2232HL channel A through libftdi1 1.5 (LGPL-2.1, dynamic).

```bash
sudo apt install libftdi1-dev
sudo cp host/udev/99-perir-ftdi.rules /etc/udev/rules.d/ && sudo udevadm control --reload
# re-plug the board; your user must be in the plugdev group
build/tools/perir list
```

- **`ftdi_sio`:** the kernel binds its serial driver to FTDI devices (`/dev/ttyUSB*`). libftdi
  detaches it from channel A when libperir opens the device, so no blacklist is needed; channel B
  keeps `ftdi_sio` if the EEPROM leaves it as a UART.
- **VID:PID** 0403:6010 (FTDI default, UNCONFIRMED until the EEPROM is programmed, Q54); override with
  `PERIR_USB_VID` / `PERIR_USB_PID` (hex) and adapt the udev rule.
- The EEPROM must select 245 FIFO for channel A (`fpga-build.md`); without it the FPGA bridge cannot
  work (Q54).
- Rates: about 8 MB/s shared by RX, TX and commands: at most about 1.91 MS/s CS16 (or about
  3.8 MS/s CS8) in one direction; a second stream that would exceed the budget is refused
  (`docs/host-api.md` H5).

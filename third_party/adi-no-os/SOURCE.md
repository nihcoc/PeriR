# ADI no-OS (third-party, unmodified)

Source: https://github.com/analogdevicesinc/no-OS, release branch `2023_R2`, commit
`b2bf5aed6930` (pinned in `references/manifest.lock.json`), fetched 2026-11-08.

Licence: `LICENSE_ADI_BSD` (ADI's BSD-style licence with the clause that the software must run
on or be directly connected to an Analog Devices component; PeriR uses it with the AD9364). Each
copied file carries that header; none of the copied files is GPL. `LICENSE` is ADI's
repository-level note.

Files copied byte for byte (no edits):

| Path | Use |
|---|---|
| `drivers/rf-transceiver/ad9361/ad9361.c`, `ad9361.h`, `ad9361_api.c`, `ad9361_api.h`, `ad9361_conv.c`, `ad9361_util.c`, `ad9361_util.h`, `common.h` | the AD9361/AD9364 driver, built with `AD9364_DEVICE` (`host/library/rf/app_config.h`) |
| `drivers/axi_core/axi_adc_core/*`, `drivers/axi_core/axi_dac_core/*` | access to the `axi_ad9361` core registers (digital interface tune) |
| `drivers/api/no_os_spi.c`, `no_os_gpio.c` | ADI's SPI/GPIO dispatch to the PeriR platform hooks |
| `util/no_os_util.c` | ADI helpers |
| `include/no_os_{alloc,axi_io,delay,error,gpio,mutex,spi,util}.h` | the platform interface |

Not copied: `iio_ad9361.*`, the projects, `util/no_os_alloc.c` and `util/no_os_mutex.c` (their
weak default functions are provided by `host/library/rf/perir_noos_platform.c`). The PeriR
platform layer and the AD9364 parameters derived from `projects/ad9361/src/main.c` are in
`host/library/rf/`.

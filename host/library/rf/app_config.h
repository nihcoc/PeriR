/* SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0 */
/*
 * PeriR build configuration for the ADI no-OS AD9361 driver (it includes "app_config.h").
 * Written for PeriR; the option names are ADI's (projects/ad9361/src/app_config.h, 2023_R2).
 */
#ifndef CONFIG_H_
#define CONFIG_H_

#define HAVE_SPLIT_GAIN_TABLE 1   /* ADI default (full and split gain tables available) */
#define HAVE_TDD_SYNTH_TABLE  1   /* ADI default */
#define AD9361_DEVICE         0
#define AD9364_DEVICE         1   /* PeriR: AD9364 (1R1T); ADI's code enforces the single channel */
#define AD9363A_DEVICE        0

/* The ADI core is present (no AXI_ADC_NOT_PRESENT): the digital interface tune uses its PN
 * generators and monitors. Driver messages go to stdout only when the library is built with
 * -DPERIR_RF_VERBOSE=ON (a library should not print by default). */
#ifdef PERIR_RF_VERBOSE
#define HAVE_VERBOSE_MESSAGES
#endif

#endif

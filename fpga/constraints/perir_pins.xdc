################################################################################
## PeriR pin and configuration constraints - rev B board (Phase 2 contents).
##
## Balls: docs/interface_map.md section 8 (checked against the pads of the rev B PCB, Q50)
## and sections 1-2 (unchanged rev A pins). Every ball was checked against
## AMD's package file references/docs/xc7a50tcsg325pkg.txt in Phase 0.
## I/O standards: bank 34 = +2V5 (LVDS_25 needs an HR bank at 2.5 V; DIFF_TERM on the
## FPGA inputs, UG471), bank 14 = +1V8, bank 15 = +3V3 (docs/hardware_facts.md).
## PCIe and FT245 pins are added by Phases 3 and 4 in their own XDC files.
## For a differential pair only the P ball is placed; Vivado places the N ball.
################################################################################

# ---------------------------------------------------------------- system clock (bank 14)
set_property -dict {PACKAGE_PIN P14 IOSTANDARD LVCMOS18} [get_ports FPGA_CLK]

# ---------------------------------------------------------------- AD9364 LVDS receive (bank 34)
# rev B since PCB step 26 (board commit be961cb): DATA_CLK on the clock-capable pair L13 (R2/R1),
# RX_D0 on L12 (P4/P3), TX_D5 on L9 (N1/P1). Earlier boards have these three pairs elsewhere:
# an image must never be loaded on a board of the other pinout (docs/interface_map.md section 8).
set_property -dict {PACKAGE_PIN R2 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports AD_DATA_CLK_P]
set_property -dict {PACKAGE_PIN R1 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports AD_DATA_CLK_N]
set_property -dict {PACKAGE_PIN K2 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports AD_RX_FRA_P]
set_property -dict {PACKAGE_PIN K1 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports AD_RX_FRA_N]
set_property -dict {PACKAGE_PIN P4 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports {AD_RX_D_P[0]}]
set_property -dict {PACKAGE_PIN P3 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports {AD_RX_D_N[0]}]
set_property -dict {PACKAGE_PIN M6 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports {AD_RX_D_P[1]}]
set_property -dict {PACKAGE_PIN N6 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports {AD_RX_D_N[1]}]
set_property -dict {PACKAGE_PIN L4 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports {AD_RX_D_P[2]}]
set_property -dict {PACKAGE_PIN L3 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports {AD_RX_D_N[2]}]
set_property -dict {PACKAGE_PIN M2 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports {AD_RX_D_P[3]}]
set_property -dict {PACKAGE_PIN M1 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports {AD_RX_D_N[3]}]
set_property -dict {PACKAGE_PIN K6 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports {AD_RX_D_P[4]}]
set_property -dict {PACKAGE_PIN K5 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports {AD_RX_D_N[4]}]
set_property -dict {PACKAGE_PIN J5 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports {AD_RX_D_P[5]}]
set_property -dict {PACKAGE_PIN J4 IOSTANDARD LVDS_25 DIFF_TERM TRUE} [get_ports {AD_RX_D_N[5]}]

# ---------------------------------------------------------------- AD9364 LVDS transmit (bank 34)
# the AD9364 LVDS inputs have a 100 ohm internal termination (AD9364 data sheet)
set_property -dict {PACKAGE_PIN V8 IOSTANDARD LVDS_25} [get_ports AD_FB_CLK_P]
set_property -dict {PACKAGE_PIN V7 IOSTANDARD LVDS_25} [get_ports AD_FB_CLK_N]
set_property -dict {PACKAGE_PIN R7 IOSTANDARD LVDS_25} [get_ports AD_TX_FRA_P]
set_property -dict {PACKAGE_PIN T7 IOSTANDARD LVDS_25} [get_ports AD_TX_FRA_N]
set_property -dict {PACKAGE_PIN U4 IOSTANDARD LVDS_25} [get_ports {AD_TX_D_P[0]}]
set_property -dict {PACKAGE_PIN V4 IOSTANDARD LVDS_25} [get_ports {AD_TX_D_N[0]}]
set_property -dict {PACKAGE_PIN V3 IOSTANDARD LVDS_25} [get_ports {AD_TX_D_P[1]}]
set_property -dict {PACKAGE_PIN V2 IOSTANDARD LVDS_25} [get_ports {AD_TX_D_N[1]}]
set_property -dict {PACKAGE_PIN U6 IOSTANDARD LVDS_25} [get_ports {AD_TX_D_P[2]}]
set_property -dict {PACKAGE_PIN U5 IOSTANDARD LVDS_25} [get_ports {AD_TX_D_N[2]}]
set_property -dict {PACKAGE_PIN U2 IOSTANDARD LVDS_25} [get_ports {AD_TX_D_P[3]}]
set_property -dict {PACKAGE_PIN U1 IOSTANDARD LVDS_25} [get_ports {AD_TX_D_N[3]}]
set_property -dict {PACKAGE_PIN R3 IOSTANDARD LVDS_25} [get_ports {AD_TX_D_P[4]}]
set_property -dict {PACKAGE_PIN T2 IOSTANDARD LVDS_25} [get_ports {AD_TX_D_N[4]}]
set_property -dict {PACKAGE_PIN N1 IOSTANDARD LVDS_25} [get_ports {AD_TX_D_P[5]}]
set_property -dict {PACKAGE_PIN P1 IOSTANDARD LVDS_25} [get_ports {AD_TX_D_N[5]}]

# ---------------------------------------------------------------- AD9364 control and SPI (bank 34, 2.5 V)
set_property -dict {PACKAGE_PIN N3 IOSTANDARD LVCMOS25} [get_ports AD_ENABLE]
set_property -dict {PACKAGE_PIN L5 IOSTANDARD LVCMOS25} [get_ports AD_TXNRX]
set_property -dict {PACKAGE_PIN M5 IOSTANDARD LVCMOS25} [get_ports AD_RESET]
set_property -dict {PACKAGE_PIN M4 IOSTANDARD LVCMOS25} [get_ports AD_EN_AGC]
set_property -dict {PACKAGE_PIN T5 IOSTANDARD LVCMOS25} [get_ports AD_SYNC_IN]
set_property -dict {PACKAGE_PIN P6 IOSTANDARD LVCMOS25} [get_ports AD_SPI_SCLK]
set_property -dict {PACKAGE_PIN K3 IOSTANDARD LVCMOS25} [get_ports AD_SPI_MOSI]
set_property -dict {PACKAGE_PIN V6 IOSTANDARD LVCMOS25} [get_ports AD_SPI_MISO]
set_property -dict {PACKAGE_PIN U7 IOSTANDARD LVCMOS25} [get_ports AD_SPI_EN]
# rev B (B11, PCB step 25): AD9364 CTRL_IN2; CTRL_IN0, 1 and 3 are tied to GND at the chip. No
# PULLDOWN: the design always drives the pin, and the attribute has no effect before configuration.
set_property -dict {PACKAGE_PIN J6 IOSTANDARD LVCMOS25} [get_ports AD_CI2]

# ---------------------------------------------------------------- bank 15 (3.3 V)
# rev B (B14): TX amplifier supply enable; rev B (B3): LEDs active high
set_property -dict {PACKAGE_PIN D9  IOSTANDARD LVCMOS33} [get_ports TX_PA_EN]
set_property -dict {PACKAGE_PIN B9  IOSTANDARD LVCMOS33} [get_ports {STAT_LED[0]}]
set_property -dict {PACKAGE_PIN B10 IOSTANDARD LVCMOS33} [get_ports {STAT_LED[1]}]
set_property -dict {PACKAGE_PIN A9  IOSTANDARD LVCMOS33} [get_ports {STAT_LED[2]}]
set_property -dict {PACKAGE_PIN A10 IOSTANDARD LVCMOS33} [get_ports {STAT_LED[3]}]

# ---------------------------------------------------------------- configuration
# CFGBVS tied to GND, VCCO_0/14 = 1.8 V (UG470); Master SPI x4 from IC1 MT25QU128 (1.8 V);
# 50 MHz CCLK keeps the 17.5 Mbit bitstream near 88 ms for the PCIe start-up budget (Q22).
set_property CFGBVS GND [current_design]
set_property CONFIG_VOLTAGE 1.8 [current_design]
set_property BITSTREAM.CONFIG.SPI_BUSWIDTH 4 [current_design]
set_property BITSTREAM.CONFIG.CONFIGRATE 50 [current_design]
# Capture flash data on the falling CCLK edge. CCLK may run 50 % fast (DS181 FMCCKTOL): 13.3 ns
# per bit against 6 ns flash clock-to-out + 3 ns FPGA setup; the default half period is 6.7 ns.
set_property BITSTREAM.CONFIG.SPI_FALL_EDGE YES [current_design]
set_property BITSTREAM.GENERAL.COMPRESS TRUE [current_design]

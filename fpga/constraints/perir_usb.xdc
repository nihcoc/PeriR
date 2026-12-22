################################################################################
## PeriR USB constraints (Phase 4): FT2232HL channel A in Async 245 mode.
##
## Pins: docs/interface_map.md section 4 (rev A and rev B identical). Bank 15 is 3.3 V
## (VCCO_15 from U12 +3V3, the same rail as the FT2232H VCCIO), so LVCMOS33.
## ACBUS5 (net CLK, C13) and ACBUS6 (net OE, B17) have no function in Async 245 (FT2232H
## datasheet v2.9 section 4.5, Q2): FPGA inputs only, never driven, never used as a clock.
################################################################################

set_property -dict {PACKAGE_PIN G15 IOSTANDARD LVCMOS33} [get_ports {FT_D[0]}]
set_property -dict {PACKAGE_PIN F15 IOSTANDARD LVCMOS33} [get_ports {FT_D[1]}]
set_property -dict {PACKAGE_PIN G14 IOSTANDARD LVCMOS33} [get_ports {FT_D[2]}]
set_property -dict {PACKAGE_PIN F14 IOSTANDARD LVCMOS33} [get_ports {FT_D[3]}]
set_property -dict {PACKAGE_PIN H17 IOSTANDARD LVCMOS33} [get_ports {FT_D[4]}]
set_property -dict {PACKAGE_PIN H18 IOSTANDARD LVCMOS33} [get_ports {FT_D[5]}]
set_property -dict {PACKAGE_PIN F17 IOSTANDARD LVCMOS33} [get_ports {FT_D[6]}]
set_property -dict {PACKAGE_PIN E18 IOSTANDARD LVCMOS33} [get_ports {FT_D[7]}]
set_property -dict {PACKAGE_PIN A12 IOSTANDARD LVCMOS33} [get_ports FT_RXF_N]
set_property -dict {PACKAGE_PIN A13 IOSTANDARD LVCMOS33} [get_ports FT_TXE_N]
set_property -dict {PACKAGE_PIN A14 IOSTANDARD LVCMOS33} [get_ports FT_RD_N]
set_property -dict {PACKAGE_PIN C14 IOSTANDARD LVCMOS33} [get_ports FT_WR_N]
set_property -dict {PACKAGE_PIN B15 IOSTANDARD LVCMOS33} [get_ports FT_SIWU_N]
set_property -dict {PACKAGE_PIN C13 IOSTANDARD LVCMOS33} [get_ports FT_CLK]
set_property -dict {PACKAGE_PIN B17 IOSTANDARD LVCMOS33} [get_ports FT_OE]

# Outputs: 8 mA, slow slew. The strobes toggle at most every 50 ns, so fast edges add only
# ringing on the unterminated board traces.
set_property -dict {DRIVE 8 SLEW SLOW} [get_ports {FT_D[*] FT_RD_N FT_WR_N FT_SIWU_N}]

# The strobe, data and tri-state registers sit in the I/O blocks (IOB = TRUE in perir_ft245),
# so the pin-to-register delays are fixed and short.
set_property IOB TRUE [get_ports {FT_D[*] FT_RD_N FT_WR_N FT_SIWU_N}]

# Async 245 has no clock: the interface timing is made by the FSM cycle counts in
# perir_ft245, not by Vivado. Margins at 100 MHz against FT2232H Table 4.2: RD# and WR# low
# 50 ns (min 30), D captured 40 ns after RD# falls (max 14 ns to valid data), D driven 20 ns
# before WR# falls (min 5) and held 10 ns after WR# rises (min 5 after the fall), bus released
# 30 ns before RD# falls. RXF#/TXE#/CLK/OE are synchronised (perir_sync, two flops), so they
# are covered by the cdc_m1 false path in perir_timing.xdc; the remaining paths are cut here.
set_false_path -from [get_ports {FT_D[*]}]
set_false_path -to   [get_ports {FT_D[*] FT_RD_N FT_WR_N FT_SIWU_N}]
set_false_path -from [get_ports {FT_RXF_N FT_TXE_N FT_CLK FT_OE}]

# USB branch FIFOs (perir_usb_wrap): Gray pointers, same 5 ns limit as the PCIe FIFOs.
set_bus_skew -from [get_cells {u_usb/u_rx_usb_fifo/wgray_reg[*]}] -to [get_cells {u_usb/u_rx_usb_fifo/afifo_wgray_m1_reg[*]}] 5.000
set_bus_skew -from [get_cells {u_usb/u_rx_usb_fifo/rgray_reg[*]}] -to [get_cells {u_usb/u_rx_usb_fifo/afifo_rgray_m1_reg[*]}] 5.000
set_bus_skew -from [get_cells {u_usb/u_tx_usb_fifo/wgray_reg[*]}] -to [get_cells {u_usb/u_tx_usb_fifo/afifo_wgray_m1_reg[*]}] 5.000
set_bus_skew -from [get_cells {u_usb/u_tx_usb_fifo/rgray_reg[*]}] -to [get_cells {u_usb/u_tx_usb_fifo/afifo_rgray_m1_reg[*]}] 5.000

# The report_cdc waiver for FT_D is in perir_waivers.xdc (implementation only).

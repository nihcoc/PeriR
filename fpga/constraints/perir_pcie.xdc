################################################################################
## PeriR PCIe constraints (Phase 3).
##
## Pins: docs/interface_map.md section 2 (rev A and rev B identical): GTP Quad 216 lane 0,
## RX E4/E3 (MGTPRXP0/N0_216), TX H2/H1 (MGTPTXP0/N0_216), REFCLK0 D6/D5 (100 MHz from the
## CM4), PERST# C17 and CLKREQ# C16 in bank 15 (+3V3).
################################################################################

set_property PACKAGE_PIN D6 [get_ports PCIE_REFCLK_P]
set_property PACKAGE_PIN D5 [get_ports PCIE_REFCLK_N]
set_property PACKAGE_PIN E4 [get_ports PCIE_RX_P]
set_property PACKAGE_PIN E3 [get_ports PCIE_RX_N]
set_property PACKAGE_PIN H2 [get_ports PCIE_TX_P]
set_property PACKAGE_PIN H1 [get_ports PCIE_TX_N]

set_property PACKAGE_PIN C17 [get_ports PCIE_PERST_N]
set_property IOSTANDARD LVCMOS33 [get_ports PCIE_PERST_N]
set_property PACKAGE_PIN C16 [get_ports PCIE_CLKREQ_N]
set_property IOSTANDARD LVCMOS33 [get_ports PCIE_CLKREQ_N]

# The XDMA IP places lane 0 on GTPE2_CHANNEL_X0Y3 (G4/B2). A Vivado placement check
# (Phase 3) showed that the board's lane E4/H2 is GTPE2_CHANNEL_X0Y0, so the LOC is moved.
# User constraints are applied after the IP's, so this one wins. The design has one GTP.
set_property LOC GTPE2_CHANNEL_X0Y0 [get_cells -hier -filter {REF_NAME == GTPE2_CHANNEL}]

# 100 MHz reference clock. The IP creates txoutclk_x0y0 on the GT TXOUTCLK pin and derives
# the 125/250 MHz pipe and user clocks from it; axi_aclk (pcie_clk) is one of those.
create_clock -name pcie_refclk -period 10.000 [get_ports PCIE_REFCLK_P]

# pcie_clk is asynchronous to sys_clk/dly_clk and to rf_clk. Crossings: the RX/TX PCIe FIFOs
# (Gray pointers, bus-skew limits in perir_timing.xdc), perir_snapshot, perir_sync and
# perir_axil_cdc. The axil_cdc request/response registers (hs_p_*, hs_s_*) are held stable
# for at least two destination cycles after their toggle crosses, so they need no constraint
# beyond the clock groups.
set_clock_groups -asynchronous \
  -group [get_clocks -include_generated_clocks {pcie_refclk txoutclk_x0y0}] \
  -group [get_clocks -of_objects [get_pins {u_clk/u_mmcm/CLKOUT0 u_clk/u_mmcm/CLKOUT1}]] \
  -group [get_clocks rf_clk]

# PERST# is asynchronous (the XDMA synchronises it); CLKREQ# is a constant low.
set_false_path -from [get_ports PCIE_PERST_N]
set_false_path -to [get_ports PCIE_CLKREQ_N]

################################################################################
## PeriR timing constraints (Phase 2 contents).
##
## Clocks (docs/architecture.md section 4):
##   FPGA_CLK  100 MHz oscillator -> MMCM -> sys_clk 100 MHz, dly_clk 200 MHz (generated)
##   rf_clk    AD9364 DATA_CLK; in 1R1T it runs at twice the sample rate, at most
##             122.88 MHz for 61.44 MS/s (ADI's FMCOMMS2 designs use 4 ns because 2R2T
##             doubles it). AD9364 input/output delays are not constrained: the ADI driver
##             tunes the interface at run time (ADI's own designs do the same).
## The clock domains are asynchronous. Every crossing is a PeriR CDC primitive or an ADI
## one (ADI's constraint files are read by build.tcl): synchroniser flops carry ASYNC_REG
## in the RTL; multi-bit crossings (Gray pointers, snapshot words) get a bus-skew limit,
## which still applies across asynchronous clock groups.
################################################################################

create_clock -name fpga_clk -period 10.000 [get_ports FPGA_CLK]
create_clock -name rf_clk   -period 8.138  [get_ports AD_DATA_CLK_P]

# sys_clk and dly_clk come from the same MMCM and are timed against each other; rf_clk
# (AD9364 DATA_CLK) is asynchronous to both.
set_clock_groups -asynchronous \
  -group [get_clocks -of_objects [get_pins {u_clk/u_mmcm/CLKOUT0 u_clk/u_mmcm/CLKOUT1}]] \
  -group [get_clocks rf_clk]

# Gray-coded FIFO pointers, one constraint per FIFO and direction so each covers exactly one
# clock pair: all bits must arrive within 5 ns of each other (below the fastest destination
# period, 8.138 ns).
set_bus_skew -from [get_cells {u_core/u_rx_pcie_fifo/wgray_reg[*]}] -to [get_cells {u_core/u_rx_pcie_fifo/afifo_wgray_m1_reg[*]}] 5.000
set_bus_skew -from [get_cells {u_core/u_rx_pcie_fifo/rgray_reg[*]}] -to [get_cells {u_core/u_rx_pcie_fifo/afifo_rgray_m1_reg[*]}] 5.000
set_bus_skew -from [get_cells {u_core/u_tx_pcie_fifo/wgray_reg[*]}] -to [get_cells {u_core/u_tx_pcie_fifo/afifo_wgray_m1_reg[*]}] 5.000
set_bus_skew -from [get_cells {u_core/u_tx_pcie_fifo/rgray_reg[*]}] -to [get_cells {u_core/u_tx_pcie_fifo/afifo_rgray_m1_reg[*]}] 5.000
# Snapshot words (perir_snapshot hold -> dst_value) need no limit: the handshake keeps the
# word stable for several destination cycles before it is captured.

# Quasi-static stream configuration into rf_clk (changes only while the stream is stopped)
set_false_path -to [get_cells -hier -filter {NAME =~ */u_ctl_rf/cdc_m1_reg[*]}]
# Single-bit synchronisers and reset synchronisers
set_false_path -to [get_cells -hier -filter {NAME =~ */cdc_m1_reg*}]
set_false_path -to [get_pins -of_objects [get_cells -hier -filter {NAME =~ */rst_chain_reg[*]}] -filter {REF_PIN_NAME == PRE}]
set_false_path -to [get_pins -of_objects [get_cells -hier -filter {NAME =~ */rst_leaf_reg}] -filter {REF_PIN_NAME == PRE}]

# Static or slow outputs driven from registers: AD9364 control levels, the CTRL_IN2
# pulse (asynchronous for the AD9364, 4 us wide), TX amplifier enable, LEDs. No I/O timing.
set_false_path -to [get_ports {AD_RESET AD_EN_AGC AD_SYNC_IN AD_CI2 TX_PA_EN STAT_LED[*]}]
# AD9364 SPI: SCLK, SPI_EN and DI come from sys_clk registers in perir_spi_bridge; SPI_DO
# goes through a two-flop synchroniser (perir_spi_bridge u_do_sync) before it is sampled.
# One SCLK half period is (CLK_DIV + 1) x 10 ns; with CLK_DIV >= 4 (<= 10 MHz) it covers
# the FPGA output and input delays, the board, the AD9364's 2 ns setup / 1 ns hold, its 8 ns
# DO delay and the 20 ns synchroniser latency (data sheet SPI timing), with about 10 ns to
# spare. Not timed by Vivado.
set_false_path -to [get_ports {AD_SPI_SCLK AD_SPI_EN AD_SPI_MOSI}]
set_false_path -from [get_ports AD_SPI_MISO]

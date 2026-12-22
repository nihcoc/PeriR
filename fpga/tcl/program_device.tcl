################################################################################
## PeriR - program the FPGA over JTAG (Vivado Hardware Manager).
##
## vivado -mode batch -nojournal -nolog -source fpga/tcl/program_device.tcl -tclargs [-flash]
##   (no option)  load build/perir.bit into the FPGA (lost at power-off)
##   -flash       write build/perir.bin into the SPI flash (IC1, mt25qu128-spi-x1_x2_x4)
## Environment: PERIR_HW_SERVER (default localhost:3121), PERIR_BUILD.
## Designed-for: written against the Vivado 2023.2 Hardware Manager commands; it has not
## been run against a board (no rev B board has been made yet, Q50). Exit 1 on error.
################################################################################

source [file join [file dirname [info script]] env.tcl]

set flash [expr {[lsearch $argv -flash] >= 0}]
set server [expr {[info exists ::env(PERIR_HW_SERVER)] ? $::env(PERIR_HW_SERVER) : "localhost:3121"}]
set bit [file join $perir_build perir.bit]
set bin [file join $perir_build perir.bin]

if {[catch {
  open_hw_manager
  connect_hw_server -url $server
  open_hw_target
  set dev [lindex [get_hw_devices xc7a50t*] 0]
  if {$dev eq ""} { error "no XC7A50T found on the JTAG chain" }
  current_hw_device $dev
  refresh_hw_device -update_hw_probes false $dev

  if {!$flash} {
    if {![file exists $bit]} { error "$bit not found" }
    set_property PROGRAM.FILE $bit $dev
    program_hw_devices $dev
    puts "PeriR: FPGA programmed with $bit"
  } else {
    if {![file exists $bin]} { error "$bin not found; run fpga/tcl/write_cfgmem.tcl first" }
    set mem [create_hw_cfgmem -hw_device $dev [lindex [get_cfgmem_parts {mt25qu128-spi-x1_x2_x4}] 0]]
    set_property PROGRAM.FILES [list $bin] $mem
    set_property PROGRAM.ADDRESS_RANGE {use_file} $mem
    set_property PROGRAM.BLANK_CHECK 0 $mem
    set_property PROGRAM.ERASE 1 $mem
    set_property PROGRAM.CFG_PROGRAM 1 $mem
    set_property PROGRAM.VERIFY 1 $mem
    create_hw_bitstream -hw_device $dev [get_property PROGRAM.HW_CFGMEM_BITFILE $dev]
    program_hw_devices $dev
    program_hw_cfgmem -hw_cfgmem $mem
    puts "PeriR: SPI flash written with $bin"
  }
  close_hw_target
  disconnect_hw_server
} err]} {
  puts stderr "ERROR: $err"
  exit 1
}
exit 0

################################################################################
## PeriR - SPI flash image from the bitstream.
##
## vivado -mode batch -nojournal -nolog -source fpga/tcl/write_cfgmem.tcl
## Flash IC1: Micron MT25QU128ABA8ESF-0SIT, 128 Mbit (16 MB), 1.8 V, wired x4 to the
## FPGA's Master SPI pins (docs/hardware_facts.md). Vivado configuration-memory part
## "mt25qu128-spi-x1_x2_x4" (Vivado 2023.2 xicom_cfgmem_part_table.csv), interface SPIx4.
## Input build/perir.bit, output build/perir.bin (+ .prm). Exit 1 on error.
################################################################################

source [file join [file dirname [info script]] env.tcl]

set bit [file join $perir_build perir.bit]
set bin [file join $perir_build perir.bin]
if {![file exists $bit]} { puts stderr "ERROR: $bit not found; run fpga/tcl/build.tcl first"; exit 1 }

# -loadbit is parsed as space-separated words, so a space in the path breaks it: run inside
# the build directory and pass the bare file names
set here [pwd]
if {[catch {
  cd $perir_build
  write_cfgmem -force -format bin -size 16 -interface SPIx4 \
    -loadbit "up 0x00000000 perir.bit" -file perir.bin
  cd $here
} err]} {
  cd $here
  puts stderr "ERROR: $err"
  exit 1
}
puts "PeriR: flash image written to $bin"
exit 0

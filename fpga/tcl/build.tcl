################################################################################
## PeriR - headless non-project build: synthesis, implementation, bitstream.
##
## vivado -mode batch -nojournal -nolog -source fpga/tcl/build.tcl -tclargs [options]
##   -stage synth|impl|bit   last stage to run (default bit)
##   -keep_core              DONT_TOUCH on perir_core (Phase 2 used it while no host master
##                           existed; since Phase 3 the PCIe master reaches the core)
## Outputs in $PERIR_BUILD (default build/): perir.bit, checkpoints, BUILD_INFO.txt,
## ip/ (generated AMD IP: perir_xdma) and reports/ (utilization, timing summary, DRC, CDC,
## methodology, clock utilization, IO).
## Exit status: 0 on success; 1 on any error, a stale generated register header, failed
## routing, negative setup/hold slack or a violated bus-skew limit in the routed design.
################################################################################

source [file join [file dirname [info script]] env.tcl]

set stage bit
set keep_core 0
for {set i 0} {$i < [llength $argv]} {incr i} {
  set a [lindex $argv $i]
  switch -- $a {
    -stage     { incr i; set stage [lindex $argv $i] }
    -keep_core { set keep_core 1 }
    default    { puts stderr "ERROR: unknown argument $a"; exit 1 }
  }
}
if {[lsearch {synth impl bit} $stage] < 0} { puts stderr "ERROR: -stage must be synth, impl or bit"; exit 1 }

proc fail {msg} { puts stderr "ERROR: $msg"; exit 1 }

if {[catch {
  perir_check_files
  file mkdir $perir_reports

  # generated register header must match config/perir_registers.yaml
  if {[catch {perir_python [file join $perir_root scripts gen_registers.py] --check} out]} {
    fail "register definitions are stale: $out"
  }

  # ------------------------------------------------------------ AMD IP
  # in-memory project so create_ip/synth_ip have a part; the IP is regenerated every build
  create_project -in_memory -part $perir_part
  foreach f $perir_ip_tcl { source $f }
  set ipdir [file join $perir_build ip]
  if {[file exists [file join $ipdir perir_xdma]]} { file delete -force [file join $ipdir perir_xdma] }
  perir_build_xdma $ipdir   ;# adds perir_xdma to the in-memory project used by synth_design

  set commit [perir_git_commit]
  set build_id [expr {$commit eq "unknown" ? "00000000" : [string range $commit 0 7]}]

  # ------------------------------------------------------------ sources
  # read_verilog/read_xdc take a list of files: wrap each path so a space in it is kept
  foreach f $adi_rtl   { read_verilog [list [file join $adi_hdl_dir $f]] }
  foreach f $perir_rtl { read_verilog [list [file join $perir_rtl_dir $f]] }
  foreach f $perir_xdc { read_xdc [list $f] }
  foreach f $perir_xdc_impl {
    read_xdc [list $f]
    set_property USED_IN_SYNTHESIS false [get_files [list $f]]
  }
  foreach f $adi_xdc   { read_xdc [list [file join $adi_hdl_dir $f]] }
  if {$keep_core} {
    set kx [file join $perir_build keep_core.xdc]
    set fh [open $kx w]
    puts $fh "set_property DONT_TOUCH TRUE \[get_cells u_core\]"
    close $fh
    read_xdc [list $kx]
  }

  # ------------------------------------------------------------ synthesis
  synth_design -top $perir_top -part $perir_part -include_dirs [list $perir_rtl_dir] \
    -generic "BUILD_ID=32'h$build_id"
  write_checkpoint -force [file join $perir_build post_synth.dcp]
  report_utilization    -file [file join $perir_reports synth_utilization.rpt]
  report_timing_summary -file [file join $perir_reports synth_timing.rpt]
  if {$stage eq "synth"} { puts "PeriR: synthesis finished"; exit 0 }

  # ------------------------------------------------------------ implementation
  opt_design
  place_design
  phys_opt_design
  route_design
  write_checkpoint -force [file join $perir_build post_route.dcp]

  report_utilization       -file [file join $perir_reports utilization.rpt]
  report_utilization -hierarchical -file [file join $perir_reports utilization_hier.rpt]
  report_timing_summary -max_paths 20 -report_unconstrained -file [file join $perir_reports timing_summary.rpt]
  report_drc               -file [file join $perir_reports drc.rpt]
  report_methodology       -file [file join $perir_reports methodology.rpt]
  report_cdc -details      -file [file join $perir_reports cdc.rpt]
  report_clock_utilization -file [file join $perir_reports clock_utilization.rpt]
  report_bus_skew          -file [file join $perir_reports bus_skew.rpt]
  report_io                -file [file join $perir_reports io.rpt]

  set unrouted [llength [get_nets -hier -filter {ROUTE_STATUS == UNROUTED || ROUTE_STATUS == CONFLICTS}]]
  if {$unrouted > 0} { fail "$unrouted nets are not fully routed" }
  set wns [get_property SLACK [get_timing_paths -max_paths 1 -nworst 1 -setup]]
  set whs [get_property SLACK [get_timing_paths -max_paths 1 -nworst 1 -hold]]
  puts "PeriR: WNS = $wns ns, WHS = $whs ns"
  if {$wns ne "" && $wns < 0} { fail "setup timing not met (WNS $wns ns)" }
  if {$whs ne "" && $whs < 0} { fail "hold timing not met (WHS $whs ns)" }
  # bus-skew limits on the Gray-pointer crossings must be met too
  set skew_rpt [report_bus_skew -return_string]
  if {[regexp {VIOLATED} $skew_rpt]} { fail "bus-skew constraints not met (reports/bus_skew.rpt)" }
  if {$stage eq "impl"} { puts "PeriR: implementation finished"; exit 0 }

  # ------------------------------------------------------------ bitstream
  write_bitstream -force [file join $perir_build perir.bit]

  set fh [open [file join $perir_build BUILD_INFO.txt] w]
  puts $fh "vivado      [version -short]"
  puts $fh "part        $perir_part"
  puts $fh "perir       $commit"
  puts $fh "adi_hdl     [expr {[catch {exec git -C $adi_hdl_dir rev-parse HEAD} r] ? {unknown} : [string trim $r]}]"
  puts $fh "build_id    0x$build_id"
  puts $fh "keep_core   $keep_core"
  puts $fh "wns_ns      $wns"
  puts $fh "whs_ns      $whs"
  puts $fh "date        [clock format [clock seconds] -format {%Y-%m-%d %H:%M:%S}]"
  close $fh
  puts "PeriR: bitstream written to [file join $perir_build perir.bit]"
} err]} {
  puts stderr "ERROR: $err"
  exit 1
}
exit 0

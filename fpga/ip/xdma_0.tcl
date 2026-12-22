################################################################################
## PeriR - AMD DMA/Bridge Subsystem for PCIe (XDMA 4.1, PG195) customisation.
##
## Sourced by fpga/tcl/build.tcl (needs env.tcl and an in-memory project for $perir_part).
## perir_build_xdma <dir> creates module perir_xdma under <dir>, generates it and runs its
## out-of-context synthesis, then returns the .xci path for read_ip.
##
## Settings (docs/architecture.md section 6.1; every value was accepted by Vivado 2023.2 for
## xc7a50tcsg325-2 in the Phase 3 probe):
##   DMA mode, endpoint, Gen2 (5.0 GT/s) x1, 100 MHz reference clock, common clock
##   64-bit AXI4-Stream user interface at 125 MHz, 1 H2C + 1 C2H channel, no descriptor bypass
##   AXI4-Lite master 128 KiB = the PeriR register window -> BAR0; DMA registers -> BAR1
##   32-bit non-prefetchable BARs (BCM2711 root complex, Q39)
##   MSI-X (32-entry table in BAR1 at 0x8000) with MSI fallback; 1 user interrupt
##   PCI identity from fpga/tcl/perir_pcie_ids.tcl (generated from config/perir_registers.yaml)
## GT placement: the IP puts lane 0 on GTPE2_CHANNEL_X0Y3; the board uses X0Y0 (E4/E3 RX,
## H2/H1 TX). fpga/constraints/perir_pcie.xdc moves it.
################################################################################

proc perir_build_xdma {ipdir} {
  global perir_root
  source [file join $perir_root fpga tcl perir_pcie_ids.tcl]
  file mkdir $ipdir

  create_ip -vlnv xilinx.com:ip:xdma:4.1 -module_name perir_xdma -dir $ipdir
  set ip [get_ips perir_xdma]
  set_property -dict [list \
    CONFIG.functional_mode              DMA \
    CONFIG.mode_selection               Advanced \
    CONFIG.device_port_type             PCI_Express_Endpoint_device \
    CONFIG.pl_link_cap_max_link_width   X1 \
    CONFIG.pl_link_cap_max_link_speed   5.0_GT/s \
    CONFIG.ref_clk_freq                 100_MHz \
    CONFIG.pf0_link_status_slot_clock_config true \
    CONFIG.axi_data_width               64_bit \
    CONFIG.axisten_freq                 125 \
    CONFIG.xdma_axi_intf_mm             AXI_Stream \
    CONFIG.xdma_rnum_chnl               1 \
    CONFIG.xdma_wnum_chnl               1 \
    CONFIG.xdma_dsc_bypass              false \
    CONFIG.xdma_sts_ports               false \
    CONFIG.cfg_mgmt_if                  false \
    CONFIG.axilite_master_en            true \
    CONFIG.axilite_master_size          128 \
    CONFIG.axilite_master_scale         Kilobytes \
    CONFIG.xdma_pcie_64bit_en           false \
    CONFIG.xdma_pcie_prefetchable       false \
    CONFIG.pf0_msix_enabled             true \
    CONFIG.pf0_msi_enabled              true \
    CONFIG.xdma_num_usr_irq             1 \
    CONFIG.vendor_id                    $perir_pcie_vendor_id \
    CONFIG.pf0_device_id                $perir_pcie_device_id \
    CONFIG.pf0_subsystem_vendor_id      $perir_pcie_subsys_vendor_id \
    CONFIG.pf0_subsystem_id             $perir_pcie_subsys_id \
    CONFIG.pf0_Use_Class_Code_Lookup_Assistant false \
    CONFIG.pf0_class_code_base          [string range $perir_pcie_class_code 0 1] \
    CONFIG.pf0_class_code_sub           [string range $perir_pcie_class_code 2 3] \
    CONFIG.pf0_class_code_interface     [string range $perir_pcie_class_code 4 5] \
    CONFIG.pf0_class_code               $perir_pcie_class_code \
  ] $ip

  # check the values that the host driver depends on
  foreach {prop want} [list \
      CONFIG.pf0_bar0_size 128 CONFIG.pf0_bar0_64bit false CONFIG.pf0_bar0_prefetchable false \
      CONFIG.xdma_size 64 CONFIG.pf0_msix_cap_table_bir BAR_1 CONFIG.pf0_msix_cap_table_offset 00008000 \
      CONFIG.pf0_device_id $perir_pcie_device_id CONFIG.pf0_class_code $perir_pcie_class_code \
      CONFIG.pcie_blk_locn X0Y0] {
    set got [get_property $prop $ip]
    if {[string toupper $got] ne [string toupper $want]} {
      error "XDMA customisation: $prop is $got, expected $want"
    }
  }

  generate_target {synthesis instantiation_template} $ip
  synth_ip $ip
  return [get_property IP_FILE $ip]
}

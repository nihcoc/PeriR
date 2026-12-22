################################################################################
## PeriR report waivers (Phase 4). Read for implementation only (build.tcl sets
## USED_IN_SYNTHESIS false), because the waived cells exist only after synthesis.
################################################################################

# FT_D into its IOB capture register (u_usb/u_ft245/d_q_reg): Async 245 has no clock, so the
# capture is not a synchroniser. perir_ft245 takes the byte captured on the last cycle of a
# 50 ns RD# low pulse, at least 26 ns after the FT2232H drives valid data (t3 <= 14 ns) and
# while RD# is still low, so the sampled bits are stable. report_cdc lists this as CDC-1
# (unknown 1-bit CDC); the waiver records that it is intended.
create_waiver -type CDC -id {CDC-1} -user PeriR \
  -from [get_ports {FT_D[*]}] -to [get_pins {u_usb/u_ft245/d_q_reg[*]/D}] \
  -description "FT245 async read: D sampled while stable during RD# low (perir_ft245, FT2232H Table 4.2)"

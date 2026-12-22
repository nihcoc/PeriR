// PeriR - board clock and reset generation (Verilog-2001).
//
// FPGA_CLK: 100 MHz 1.8 V oscillator Y2 on P14 (IO_L12P_T1_MRCC_14), docs/hardware_facts.md.
// One MMCME2_BASE (UG953): VCO = 100 MHz x 10 = 1000 MHz, inside 600-1440 MHz for the -2
// grade (DS181 MMCM_FVCOMIN/MAX); CLKOUT0 /10 = 100 MHz sys_clk, CLKOUT1 /5 = 200 MHz
// dly_clk, the IDELAYCTRL reference required by the ADI core (DELAY_REFCLK_FREQUENCY = 200).
// sys_rst is asserted until the MMCM locks and released synchronously to sys_clk. usb_rst and
// ad_rst are the same reset for the USB logic and the ADI core (about 4000 loads in all): they
// assert and release together with sys_rst.

`timescale 1ns/1ps
`default_nettype none

module perir_clk_rst (
  input  wire fpga_clk,          // from the input buffer of FPGA_CLK
  output wire sys_clk,
  output wire sys_rst,           // active high, synchronous release
  output wire usb_rst,           // copy of sys_rst for perir_usb_wrap
  output wire ad_rst,            // copy of sys_rst for the ADI core
  output wire dly_clk,
  output wire dly_rst,
  output wire mmcm_locked
);
  wire clkfb, clkfb_buf, clk0, clk1;
  wire locked;

  MMCME2_BASE #(
    .BANDWIDTH        ("OPTIMIZED"),
    .CLKIN1_PERIOD    (10.000),
    .DIVCLK_DIVIDE    (1),
    .CLKFBOUT_MULT_F  (10.000),
    .CLKFBOUT_PHASE   (0.000),
    .CLKOUT0_DIVIDE_F (10.000),
    .CLKOUT1_DIVIDE   (5),
    .STARTUP_WAIT     ("FALSE")
  ) u_mmcm (
    .CLKIN1   (fpga_clk),
    .CLKFBIN  (clkfb_buf),
    .CLKFBOUT (clkfb),
    .CLKFBOUTB(),
    .CLKOUT0  (clk0), .CLKOUT0B(),
    .CLKOUT1  (clk1), .CLKOUT1B(),
    .CLKOUT2  (), .CLKOUT2B(),
    .CLKOUT3  (), .CLKOUT3B(),
    .CLKOUT4  (), .CLKOUT5(), .CLKOUT6(),
    .LOCKED   (locked),
    .PWRDWN   (1'b0),
    .RST      (1'b0)
  );

  BUFG u_fb_buf  (.I(clkfb), .O(clkfb_buf));
  BUFG u_sys_buf (.I(clk0),  .O(sys_clk));
  BUFG u_dly_buf (.I(clk1),  .O(dly_clk));

  assign mmcm_locked = locked;

  wire sys_rst_root;
  perir_rst_sync u_sys_rst  (.clk(sys_clk), .arst(~locked), .rst(sys_rst_root));
  // DONT_TOUCH on the instances: synthesis merges identical instances ("decloning")
  // whatever the attributes of the register inside
  (* DONT_TOUCH = "TRUE" *) perir_rst_leaf u_sys_leaf (.clk(sys_clk), .arst(~locked), .rst_in(sys_rst_root), .rst(sys_rst));
  (* DONT_TOUCH = "TRUE" *) perir_rst_leaf u_usb_leaf (.clk(sys_clk), .arst(~locked), .rst_in(sys_rst_root), .rst(usb_rst));
  (* DONT_TOUCH = "TRUE" *) perir_rst_leaf u_ad_leaf  (.clk(sys_clk), .arst(~locked), .rst_in(sys_rst_root), .rst(ad_rst));
  perir_rst_sync u_dly_rst (.clk(dly_clk), .arst(~locked), .rst(dly_rst));
endmodule

`default_nettype wire

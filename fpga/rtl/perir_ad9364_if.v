// PeriR - AD9364 interface: wrapper around the unmodified ADI axi_ad9361 core (Verilog-2001).
//
// ADI HDL tag 2023_R2_p1 (commit d146370c10fd), library/axi_ad9361/axi_ad9361.v, used from
// $ADI_HDL_DIR without changes (licence: GPL-2.0 OR ADIBSD per file; docs/third-party-notices.md).
// Parameter set: docs/fpga-design.md section 4.
//   * MODE_1R1T = 1, CMOS_OR_LVDS_N = 0 (LVDS), 7-series Artix -2, package "cs" (enc. 7);
//   * TDD_DISABLE = 1: ENABLE/TXNRX follow up_enable/up_txnrx (axi_ad9361.v TDD_DISABLE branch);
//   * DAC_IODELAY_ENABLE = 0: bank 34 is an HR bank without ODELAYE2 (UG471);
//   * DDS, PN monitors and delay control kept: ADI's driver uses them to tune the interface.
// clk is driven by l_clk as in ADI's FMCOMMS2 design (fmcomms2_bd.tcl: "axi_ad9361/l_clk ->
// axi_ad9361/clk"); l_clk is twice the sample rate in 1R1T, samples come with adc/dac_valid.

`timescale 1ns/1ps
`default_nettype none

module perir_ad9364_if (
  // AD9364 LVDS pins
  input  wire        rx_clk_in_p,  input  wire        rx_clk_in_n,
  input  wire        rx_frame_in_p, input wire        rx_frame_in_n,
  input  wire [5:0]  rx_data_in_p, input  wire [5:0]  rx_data_in_n,
  output wire        tx_clk_out_p, output wire        tx_clk_out_n,
  output wire        tx_frame_out_p, output wire      tx_frame_out_n,
  output wire [5:0]  tx_data_out_p, output wire [5:0] tx_data_out_n,
  output wire        enable,
  output wire        txnrx,

  input  wire        delay_clk,         // 200 MHz IDELAYCTRL reference

  // RF clock domain
  output wire        l_clk,             // rf_clk
  output wire        rf_rst,            // ADI core reset, synchronous to l_clk

  output wire        adc_valid_i0,
  output wire [15:0] adc_data_i0,
  output wire [15:0] adc_data_q0,
  input  wire        adc_dovf,
  output wire        dac_valid_i0,
  input  wire [15:0] dac_data_i0,
  input  wire [15:0] dac_data_q0,
  input  wire        dac_dunf,

  // control (sys_clk = up_clk)
  input  wire        up_enable,
  input  wire        up_txnrx,

  input  wire        s_axi_aclk,
  input  wire        s_axi_aresetn,
  input  wire        s_axi_awvalid, output wire s_axi_awready, input wire [15:0] s_axi_awaddr,
  input  wire        s_axi_wvalid,  output wire s_axi_wready,  input wire [31:0] s_axi_wdata, input wire [3:0] s_axi_wstrb,
  output wire        s_axi_bvalid,  input  wire s_axi_bready,  output wire [1:0] s_axi_bresp,
  input  wire        s_axi_arvalid, output wire s_axi_arready, input wire [15:0] s_axi_araddr,
  output wire        s_axi_rvalid,  input  wire s_axi_rready,  output wire [31:0] s_axi_rdata, output wire [1:0] s_axi_rresp
);
  // unused outputs of the core (channel 1, CMOS, sync, GPIO)
  wire        nc_adc_en_i0, nc_adc_en_q0, nc_adc_en_i1, nc_adc_en_q1;
  wire        nc_adc_valid_q0, nc_adc_valid_i1, nc_adc_valid_q1;
  wire [15:0] nc_adc_data_i1, nc_adc_data_q1;
  wire        nc_dac_en_i0, nc_dac_en_q0, nc_dac_en_i1, nc_dac_en_q1;
  wire        nc_dac_valid_q0, nc_dac_valid_i1, nc_dac_valid_q1;
  wire        nc_adc_r1, nc_dac_r1;
  wire        nc_tx_clk, nc_tx_frame;
  wire [11:0] nc_tx_data;
  wire        nc_dac_sync_out, nc_tdd_sync_cntr, nc_pps_irq;
  wire [31:0] nc_dac_gpio, nc_adc_gpio;

  axi_ad9361 #(
    .ID                     (0),
    .MODE_1R1T              (1),
    .FPGA_TECHNOLOGY        (1),      // 7series  (adi_xilinx_device_info_enc.tcl)
    .FPGA_FAMILY            (1),      // artix
    .SPEED_GRADE            (20),     // -2
    .DEV_PACKAGE            (7),      // cs
    .TDD_DISABLE            (1),
    .PPS_RECEIVER_ENABLE    (0),
    .CMOS_OR_LVDS_N         (0),
    .DAC_IODELAY_ENABLE     (0),
    .IO_DELAY_GROUP         ("dev_if_delay_group"),
    .IODELAY_CTRL           (1),
    .USE_SSI_CLK            (1),
    .DELAY_REFCLK_FREQUENCY (200)
  ) i_ad9361 (
    .rx_clk_in_p (rx_clk_in_p),   .rx_clk_in_n (rx_clk_in_n),
    .rx_frame_in_p (rx_frame_in_p), .rx_frame_in_n (rx_frame_in_n),
    .rx_data_in_p (rx_data_in_p), .rx_data_in_n (rx_data_in_n),
    .rx_clk_in (1'b0), .rx_frame_in (1'b0), .rx_data_in (12'd0),
    .tx_clk_out_p (tx_clk_out_p), .tx_clk_out_n (tx_clk_out_n),
    .tx_frame_out_p (tx_frame_out_p), .tx_frame_out_n (tx_frame_out_n),
    .tx_data_out_p (tx_data_out_p), .tx_data_out_n (tx_data_out_n),
    .tx_clk_out (nc_tx_clk), .tx_frame_out (nc_tx_frame), .tx_data_out (nc_tx_data),
    .enable (enable), .txnrx (txnrx),
    .dac_sync_in (1'b0), .dac_sync_out (nc_dac_sync_out),
    .tdd_sync (1'b0), .tdd_sync_cntr (nc_tdd_sync_cntr),
    .gps_pps (1'b0), .gps_pps_irq (nc_pps_irq),
    .delay_clk (delay_clk),
    .l_clk (l_clk), .clk (l_clk), .rst (rf_rst),

    .adc_enable_i0 (nc_adc_en_i0), .adc_valid_i0 (adc_valid_i0), .adc_data_i0 (adc_data_i0),
    .adc_enable_q0 (nc_adc_en_q0), .adc_valid_q0 (nc_adc_valid_q0), .adc_data_q0 (adc_data_q0),
    .adc_enable_i1 (nc_adc_en_i1), .adc_valid_i1 (nc_adc_valid_i1), .adc_data_i1 (nc_adc_data_i1),
    .adc_enable_q1 (nc_adc_en_q1), .adc_valid_q1 (nc_adc_valid_q1), .adc_data_q1 (nc_adc_data_q1),
    .adc_dovf (adc_dovf), .adc_r1_mode (nc_adc_r1),

    .dac_enable_i0 (nc_dac_en_i0), .dac_valid_i0 (dac_valid_i0), .dac_data_i0 (dac_data_i0),
    .dac_enable_q0 (nc_dac_en_q0), .dac_valid_q0 (nc_dac_valid_q0), .dac_data_q0 (dac_data_q0),
    .dac_enable_i1 (nc_dac_en_i1), .dac_valid_i1 (nc_dac_valid_i1), .dac_data_i1 (16'd0),
    .dac_enable_q1 (nc_dac_en_q1), .dac_valid_q1 (nc_dac_valid_q1), .dac_data_q1 (16'd0),
    .dac_dunf (dac_dunf), .dac_r1_mode (nc_dac_r1),

    .s_axi_aclk (s_axi_aclk), .s_axi_aresetn (s_axi_aresetn),
    .s_axi_awvalid (s_axi_awvalid), .s_axi_awaddr (s_axi_awaddr), .s_axi_awprot (3'd0), .s_axi_awready (s_axi_awready),
    .s_axi_wvalid (s_axi_wvalid), .s_axi_wdata (s_axi_wdata), .s_axi_wstrb (s_axi_wstrb), .s_axi_wready (s_axi_wready),
    .s_axi_bvalid (s_axi_bvalid), .s_axi_bresp (s_axi_bresp), .s_axi_bready (s_axi_bready),
    .s_axi_arvalid (s_axi_arvalid), .s_axi_araddr (s_axi_araddr), .s_axi_arprot (3'd0), .s_axi_arready (s_axi_arready),
    .s_axi_rvalid (s_axi_rvalid), .s_axi_rdata (s_axi_rdata), .s_axi_rresp (s_axi_rresp), .s_axi_rready (s_axi_rready),

    .up_enable (up_enable), .up_txnrx (up_txnrx),
    .up_dac_gpio_in (32'd0), .up_dac_gpio_out (nc_dac_gpio),
    .up_adc_gpio_in (32'd0), .up_adc_gpio_out (nc_adc_gpio)
  );
endmodule

`default_nettype wire

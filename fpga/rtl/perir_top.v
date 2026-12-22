// PeriR - FPGA top level for the rev B board (Verilog-2001). Phase 2, 3 and 4 contents.
//
// Pins: docs/interface_map.md section 8 (checked against the pads of the rev B PCB, Q50) and
// sections 1-2, 4; constraints in fpga/constraints/perir_pins.xdc, perir_pcie.xdc and
// perir_usb.xdc. Phase 3 adds the PCIe endpoint (perir_pcie_wrap) on host port 1 of perir_core,
// Phase 4 the FT2232HL Async 245 USB transport (perir_usb_wrap) on host port 2.
//
// FT2232HL channel A: D[7:0] bidirectional (IOBUF, driven only during FPGA write cycles),
// RD#/WR#/SIWU# outputs, RXF#/TXE# inputs. FT_CLK (ACBUS5, C13) and FT_OE (ACBUS6, B17) are
// inputs only: they have no function in Async 245 mode and are never driven (Q2).
//
// PCIE_CLKREQ_N (C16) is driven low once the FPGA is configured, so the CM4 supplies the
// reference clock (CM4 datasheet section 2.3, Q22). PCIE_PERST_N (C17) comes from the CM4.
//
// Status LEDs (rev B: active high, B3): 1 = MMCM locked, 2 = AD9364 data clock present,
// 3 = a host owns the device, 4 = a stream is enabled.

`timescale 1ns/1ps
`default_nettype none

module perir_top #(
  parameter [31:0] BUILD_ID = 32'h0
) (
  input  wire       FPGA_CLK,

  input  wire       AD_DATA_CLK_P, input wire AD_DATA_CLK_N,
  input  wire       AD_RX_FRA_P,   input wire AD_RX_FRA_N,
  input  wire [5:0] AD_RX_D_P,     input wire [5:0] AD_RX_D_N,
  output wire       AD_FB_CLK_P,   output wire AD_FB_CLK_N,
  output wire       AD_TX_FRA_P,   output wire AD_TX_FRA_N,
  output wire [5:0] AD_TX_D_P,     output wire [5:0] AD_TX_D_N,
  output wire       AD_ENABLE,
  output wire       AD_TXNRX,
  output wire       AD_RESET,      // AD9364 RESETB, active low
  output wire       AD_EN_AGC,
  output wire       AD_SYNC_IN,
  output wire       AD_CI2,        // AD9364 CTRL_IN2 (rev B, PCB step 25)
  output wire       AD_SPI_SCLK,
  output wire       AD_SPI_EN,
  output wire       AD_SPI_MOSI,
  input  wire       AD_SPI_MISO,

  output wire       TX_PA_EN,      // rev B; board pull-down keeps it off before configuration
  output wire [3:0] STAT_LED,

  // PCIe Gen2 x1, GTP Quad 216 lane 0 (interface_map.md section 2)
  input  wire       PCIE_REFCLK_P, input wire PCIE_REFCLK_N,
  input  wire       PCIE_RX_P,     input wire PCIE_RX_N,
  output wire       PCIE_TX_P,     output wire PCIE_TX_N,
  input  wire       PCIE_PERST_N,
  output wire       PCIE_CLKREQ_N,

  // FT2232HL channel A, Async 245 (interface_map.md section 4)
  inout  wire [7:0] FT_D,
  input  wire       FT_RXF_N,
  input  wire       FT_TXE_N,
  output wire       FT_RD_N,
  output wire       FT_WR_N,
  output wire       FT_SIWU_N,
  input  wire       FT_CLK,        // ACBUS5, no function in Async 245, input only
  input  wire       FT_OE          // ACBUS6, no function in Async 245, input only
);
  wire fpga_clk_buf;
  IBUF u_clk_ibuf (.I(FPGA_CLK), .O(fpga_clk_buf));

  wire sys_clk, sys_rst, usb_rst, ad_rst, dly_clk, dly_rst, mmcm_locked;
  perir_clk_rst u_clk (
    .fpga_clk(fpga_clk_buf), .sys_clk(sys_clk), .sys_rst(sys_rst),
    .usb_rst(usb_rst), .ad_rst(ad_rst), .dly_clk(dly_clk), .dly_rst(dly_rst), .mmcm_locked(mmcm_locked));

  wire [1:0]  owner;
  wire [31:0] strm_ctrl;
  wire        rf_clk, rf_rst, irq;

  // ---------------------------------------------------------------- PCIe
  wire perst_n;
  IBUF u_perst_ibuf (.I(PCIE_PERST_N), .O(perst_n));
  OBUF u_clkreq_obuf (.I(1'b0), .O(PCIE_CLKREQ_N));

  wire        s1_awvalid, s1_awready, s1_wvalid, s1_wready, s1_bvalid, s1_bready;
  wire        s1_arvalid, s1_arready, s1_rvalid, s1_rready;
  wire [16:0] s1_awaddr, s1_araddr;
  wire [31:0] s1_wdata, s1_rdata;
  wire [3:0]  s1_wstrb;
  wire [1:0]  s1_bresp, s1_rresp;

  wire        pcie_clk, pcie_rst, pcie_link_up;
  wire [31:0] pcie_rx_blocks, pcie_tx_blocks, pcie_tx_bad_block, pcie_tx_seq_gaps;
  wire        pcie_rx_rd, pcie_rx_valid, pcie_rx_flush, pcie_counter_clear, pcie_tx_wr, pcie_tx_full, pcie_tx_flush;
  wire [32:0] pcie_rx_data, pcie_tx_data;

  perir_pcie_wrap u_pcie (
    .refclk_p(PCIE_REFCLK_P), .refclk_n(PCIE_REFCLK_N), .perst_n(perst_n),
    .pci_rxp(PCIE_RX_P), .pci_rxn(PCIE_RX_N), .pci_txp(PCIE_TX_P), .pci_txn(PCIE_TX_N),
    .sys_clk(sys_clk), .sys_rst(sys_rst), .irq(irq), .strm_ctrl(strm_ctrl),
    .m_awvalid(s1_awvalid), .m_awready(s1_awready), .m_awaddr(s1_awaddr),
    .m_wvalid(s1_wvalid), .m_wready(s1_wready), .m_wdata(s1_wdata), .m_wstrb(s1_wstrb),
    .m_bvalid(s1_bvalid), .m_bready(s1_bready), .m_bresp(s1_bresp),
    .m_arvalid(s1_arvalid), .m_arready(s1_arready), .m_araddr(s1_araddr),
    .m_rvalid(s1_rvalid), .m_rready(s1_rready), .m_rdata(s1_rdata), .m_rresp(s1_rresp),
    .pcie_clk(pcie_clk), .pcie_rst(pcie_rst), .pcie_link_up(pcie_link_up),
    .rx_blocks(pcie_rx_blocks), .tx_blocks(pcie_tx_blocks),
    .tx_bad_block(pcie_tx_bad_block), .tx_seq_gaps(pcie_tx_seq_gaps),
    .counter_clear(pcie_counter_clear),
    .rx_rd(pcie_rx_rd), .rx_data(pcie_rx_data), .rx_valid(pcie_rx_valid), .rx_flush(pcie_rx_flush),
    .tx_wr(pcie_tx_wr), .tx_data(pcie_tx_data), .tx_full(pcie_tx_full), .tx_flush(pcie_tx_flush));

  // ---------------------------------------------------------------- USB (FT2232HL Async 245)
  wire [7:0] ft_d_i, ft_d_o, ft_d_t;
  genvar gi;
  generate
    for (gi = 0; gi < 8; gi = gi + 1) begin : g_ft_d
      IOBUF u_iobuf (.I(ft_d_o[gi]), .T(ft_d_t[gi]), .O(ft_d_i[gi]), .IO(FT_D[gi]));
    end
  endgenerate
  wire ft_rxf_n, ft_txe_n, ft_clk_in, ft_oe_in;
  IBUF u_rxf_ibuf (.I(FT_RXF_N), .O(ft_rxf_n));
  IBUF u_txe_ibuf (.I(FT_TXE_N), .O(ft_txe_n));
  IBUF u_ac5_ibuf (.I(FT_CLK),   .O(ft_clk_in));
  IBUF u_ac6_ibuf (.I(FT_OE),    .O(ft_oe_in));

  wire        s2_awvalid, s2_awready, s2_wvalid, s2_wready, s2_bvalid, s2_bready;
  wire        s2_arvalid, s2_arready, s2_rvalid, s2_rready;
  wire [16:0] s2_awaddr, s2_araddr;
  wire [31:0] s2_wdata, s2_rdata;
  wire [3:0]  s2_wstrb;
  wire [1:0]  s2_bresp, s2_rresp;
  wire [2:0]  s2_cause;
  wire [6:0]  irq_status;

  wire        usb_rx_valid, usb_rx_end, usb_rx_ovf_evt, usb_tx_valid, usb_tx_rd;
  wire [31:0] usb_rx_data;
  wire [63:0] usb_rx_dropped;
  wire [32:0] usb_tx_data;
  wire [31:0] usb_status, usb_bytes_rx, usb_bytes_tx, usb_frames_rx, usb_frames_tx;
  wire [31:0] usb_err_hcrc, usb_err_pcrc, usb_err_resync, usb_err_timeout;
  wire [31:0] usb_rx_blocks, usb_tx_blocks, usb_tx_bad_block, usb_tx_seq_gaps;
  wire [1:0]  usb_acbus_raw;
  wire        usb_framing_evt, usb_active;
  wire [15:0] usb_rx_decim, usb_tx_interp, usb_block_samples;
  wire        usb_format_cs8, usb_flush, usb_rx_flush, usb_tx_flush, usb_counter_clear;
  wire [31:0] usb_ctrl;
  wire        unused_dly_rst = dly_rst;

  perir_usb_wrap u_usb (
    .sys_clk(sys_clk), .sys_rst(usb_rst), .rf_clk(rf_clk), .rf_rst(rf_rst),
    .ft_rxf_n(ft_rxf_n), .ft_txe_n(ft_txe_n), .ft_acbus5(ft_clk_in), .ft_acbus6(ft_oe_in),
    .ft_rd_n(FT_RD_N), .ft_wr_n(FT_WR_N), .ft_siwu_n(FT_SIWU_N),
    .ft_d_i(ft_d_i), .ft_d_o(ft_d_o), .ft_d_t(ft_d_t),
    .m_awvalid(s2_awvalid), .m_awready(s2_awready), .m_awaddr(s2_awaddr),
    .m_wvalid(s2_wvalid), .m_wready(s2_wready), .m_wdata(s2_wdata), .m_wstrb(s2_wstrb),
    .m_bvalid(s2_bvalid), .m_bready(s2_bready), .m_bresp(s2_bresp),
    .m_arvalid(s2_arvalid), .m_arready(s2_arready), .m_araddr(s2_araddr),
    .m_rvalid(s2_rvalid), .m_rready(s2_rready), .m_rdata(s2_rdata), .m_rresp(s2_rresp),
    .m_cause(s2_cause),
    .usb_ctrl(usb_ctrl), .usb_flush(usb_flush), .usb_rx_decim(usb_rx_decim),
    .usb_tx_interp(usb_tx_interp), .usb_format_cs8(usb_format_cs8),
    .usb_block_samples(usb_block_samples), .strm_ctrl(strm_ctrl), .owner(owner),
    .irq(irq), .irq_status(irq_status),
    .usb_rx_flush(usb_rx_flush), .usb_tx_flush(usb_tx_flush), .counter_clear(usb_counter_clear),
    .usb_status(usb_status), .usb_bytes_rx(usb_bytes_rx), .usb_bytes_tx(usb_bytes_tx),
    .usb_frames_rx(usb_frames_rx), .usb_frames_tx(usb_frames_tx),
    .usb_err_hcrc(usb_err_hcrc), .usb_err_pcrc(usb_err_pcrc),
    .usb_err_resync(usb_err_resync), .usb_err_timeout(usb_err_timeout),
    .usb_acbus_raw(usb_acbus_raw), .usb_framing_evt(usb_framing_evt), .usb_active(usb_active),
    .usb_rx_blocks(usb_rx_blocks), .usb_tx_blocks(usb_tx_blocks),
    .usb_tx_bad_block(usb_tx_bad_block), .usb_tx_seq_gaps(usb_tx_seq_gaps),
    .usb_rx_valid(usb_rx_valid), .usb_rx_data(usb_rx_data), .usb_rx_end(usb_rx_end),
    .usb_rx_dropped(usb_rx_dropped), .usb_rx_ovf_evt(usb_rx_ovf_evt),
    .usb_tx_valid(usb_tx_valid), .usb_tx_data(usb_tx_data), .usb_tx_rd(usb_tx_rd));

  // CAPS: PCIE, USB, RX, TX, USB_RX_DECIM, USB_TX_INTERP, CS8, SPI_BRIDGE, ADI_1R1T,
  // GAIN_UPDATE
  // (docs/register_map.md section 4)
  perir_core #(.BUILD_ID(BUILD_ID), .CAPS_VALUE(32'h000003FF)) u_core (
    .sys_clk(sys_clk), .sys_rst(sys_rst), .ad_rst(ad_rst), .dly_clk(dly_clk), .mmcm_locked(mmcm_locked),

    .rx_clk_in_p(AD_DATA_CLK_P), .rx_clk_in_n(AD_DATA_CLK_N),
    .rx_frame_in_p(AD_RX_FRA_P), .rx_frame_in_n(AD_RX_FRA_N),
    .rx_data_in_p(AD_RX_D_P), .rx_data_in_n(AD_RX_D_N),
    .tx_clk_out_p(AD_FB_CLK_P), .tx_clk_out_n(AD_FB_CLK_N),
    .tx_frame_out_p(AD_TX_FRA_P), .tx_frame_out_n(AD_TX_FRA_N),
    .tx_data_out_p(AD_TX_D_P), .tx_data_out_n(AD_TX_D_N),
    .ad_enable(AD_ENABLE), .ad_txnrx(AD_TXNRX), .ad_resetb(AD_RESET),
    .ad_en_agc(AD_EN_AGC), .ad_sync_in(AD_SYNC_IN), .ad_ctrl_in2(AD_CI2),
    .ad_spi_clk(AD_SPI_SCLK), .ad_spi_enb(AD_SPI_EN), .ad_spi_di(AD_SPI_MOSI), .ad_spi_do(AD_SPI_MISO),
    .tx_pa_en(TX_PA_EN),

    .s1_awvalid(s1_awvalid), .s1_awready(s1_awready), .s1_awaddr(s1_awaddr),
    .s1_wvalid(s1_wvalid), .s1_wready(s1_wready), .s1_wdata(s1_wdata), .s1_wstrb(s1_wstrb),
    .s1_bvalid(s1_bvalid), .s1_bready(s1_bready), .s1_bresp(s1_bresp),
    .s1_arvalid(s1_arvalid), .s1_arready(s1_arready), .s1_araddr(s1_araddr),
    .s1_rvalid(s1_rvalid), .s1_rready(s1_rready), .s1_rdata(s1_rdata), .s1_rresp(s1_rresp),
    .s2_awvalid(s2_awvalid), .s2_awready(s2_awready), .s2_awaddr(s2_awaddr),
    .s2_wvalid(s2_wvalid), .s2_wready(s2_wready), .s2_wdata(s2_wdata), .s2_wstrb(s2_wstrb),
    .s2_bvalid(s2_bvalid), .s2_bready(s2_bready), .s2_bresp(s2_bresp),
    .s2_arvalid(s2_arvalid), .s2_arready(s2_arready), .s2_araddr(s2_araddr),
    .s2_rvalid(s2_rvalid), .s2_rready(s2_rready), .s2_rdata(s2_rdata), .s2_rresp(s2_rresp),
    .s2_cause(s2_cause),
    .irq(irq), .irq_status(irq_status),

    .pcie_clk(pcie_clk), .pcie_rst(pcie_rst), .pcie_link_up(pcie_link_up),
    .pcie_rx_blocks(pcie_rx_blocks), .pcie_tx_blocks(pcie_tx_blocks),
    .pcie_tx_bad_block(pcie_tx_bad_block), .pcie_tx_seq_gaps(pcie_tx_seq_gaps),
    .pcie_rx_rd(pcie_rx_rd), .pcie_rx_data(pcie_rx_data), .pcie_rx_valid(pcie_rx_valid),
    .pcie_rx_flush(pcie_rx_flush), .pcie_counter_clear(pcie_counter_clear),
    .pcie_tx_wr(pcie_tx_wr), .pcie_tx_data(pcie_tx_data), .pcie_tx_full(pcie_tx_full),
    .pcie_tx_flush(pcie_tx_flush),

    .rf_clk(rf_clk), .rf_rst(rf_rst),
    .usb_rx_valid(usb_rx_valid), .usb_rx_data(usb_rx_data), .usb_rx_end(usb_rx_end),
    .usb_rx_dropped(usb_rx_dropped), .usb_rx_ovf_evt(usb_rx_ovf_evt),
    .usb_rx_blocks(usb_rx_blocks), .usb_tx_blocks(usb_tx_blocks),
    .usb_tx_bad_block(usb_tx_bad_block), .usb_tx_seq_gaps(usb_tx_seq_gaps),
    .usb_rx_flush(usb_rx_flush), .usb_tx_flush(usb_tx_flush), .usb_counter_clear(usb_counter_clear),
    .usb_tx_valid(usb_tx_valid), .usb_tx_data(usb_tx_data), .usb_tx_rd(usb_tx_rd),
    .usb_status(usb_status), .usb_bytes_rx(usb_bytes_rx), .usb_bytes_tx(usb_bytes_tx),
    .usb_frames_rx(usb_frames_rx), .usb_frames_tx(usb_frames_tx),
    .usb_err_hcrc(usb_err_hcrc), .usb_err_pcrc(usb_err_pcrc),
    .usb_err_resync(usb_err_resync), .usb_err_timeout(usb_err_timeout),
    .usb_acbus_raw(usb_acbus_raw), .usb_framing_evt(usb_framing_evt), .usb_active(usb_active),
    .usb_rx_decim(usb_rx_decim), .usb_tx_interp(usb_tx_interp), .usb_format_cs8(usb_format_cs8),
    .usb_block_samples(usb_block_samples), .usb_ctrl(usb_ctrl), .usb_flush(usb_flush),
    .owner(owner), .strm_ctrl(strm_ctrl));

  // rf_clk presence for LED 2: a divided toggle synchronised to sys_clk
  reg [23:0] rf_div = 24'd0;
  always @(posedge rf_clk) rf_div <= rf_div + 1'b1;
  wire rf_tgl;
  perir_sync #(.WIDTH(1)) u_rf_led (.clk(sys_clk), .d(rf_div[23]), .q(rf_tgl));


  assign STAT_LED = {strm_ctrl[1] | strm_ctrl[0], owner != 2'd0, rf_tgl, mmcm_locked};
endmodule

`default_nettype wire

// PeriR - FPGA core below the pins (Verilog-2001).
//
// Contains the AD9364 interface (ADI axi_ad9361), the register fabric (perir_ctl_xbar +
// perir_regs), the SPI bridge, the RX/TX sample paths and the PCIe branch FIFOs.
// The host transports attach through ports only, so Phases 3 and 4 add them without
// editing this file's internals:
//   * s1_* / s2_*   AXI4-Lite in sys_clk: 1 = PCIe (after perir_axil_cdc), 2 = USB parser;
//   * pcie_rx_*     read side of the RX PCIe branch FIFO (pcie_clk), 33-bit words;
//   * pcie_tx_*     write side of the TX PCIe branch FIFO (pcie_clk), 33-bit words;
//   * usb_rx_*      raw CS16 samples for the USB decimator (rf_clk);
//   * usb_tx_*      FWFT read port of the USB TX FIFO (rf_clk), 33-bit words;
//   * usb_* status  USB bridge counters (sys_clk);
//   * s2_cause      USB STATUS16 code of a failed port-2 access (Phase 4);
//   * usb_rx_end, usb_rx_dropped/_ovf_evt (rf_clk), usb_rx/tx block counters (sys_clk),
//     usb_rx_flush/usb_tx_flush/usb_counter_clear (sys_clk pulses) for the USB branch.
// RX_DROPPED, RX_BLOCKS, TX_BLOCKS, TX_BAD_BLOCK and TX_SEQ_GAPS are the sums of the PCIe and
// USB branch counters (only one branch runs at a time).
// Clock domains and CDC: docs/architecture.md section 4. No register read waits on rf_clk
// or pcie_clk: those values reach perir_regs through perir_snapshot (Q51).

`timescale 1ns/1ps
`default_nettype none
`include "perir_regs.vh"

module perir_core #(
  parameter [31:0] BUILD_ID   = 32'h0,
  // CAPS (docs/register_map.md section 4): RX, TX, SPI_BRIDGE, ADI_1R1T. PCIE/USB/decimation
  // bits are set by the phases that add those blocks.
  parameter [31:0] CAPS_VALUE = 32'h0000018C,
  parameter integer PCIE_FIFO_AW = 14     // 16384 x 33 bit (docs/architecture.md section 4.1)
) (
  input  wire        sys_clk,
  input  wire        sys_rst,
  input  wire        ad_rst,         // copy of sys_rst for the ADI core (perir_clk_rst)
  input  wire        dly_clk,
  input  wire        mmcm_locked,

  // AD9364 LVDS and control pins
  input  wire        rx_clk_in_p,  input  wire        rx_clk_in_n,
  input  wire        rx_frame_in_p, input wire        rx_frame_in_n,
  input  wire [5:0]  rx_data_in_p, input  wire [5:0]  rx_data_in_n,
  output wire        tx_clk_out_p, output wire        tx_clk_out_n,
  output wire        tx_frame_out_p, output wire      tx_frame_out_n,
  output wire [5:0]  tx_data_out_p, output wire [5:0] tx_data_out_n,
  output wire        ad_enable,
  output wire        ad_txnrx,
  output wire        ad_resetb,
  output wire        ad_en_agc,
  output wire        ad_sync_in,
  output wire        ad_ctrl_in2,    // rev B
  output wire        ad_spi_clk,
  output wire        ad_spi_enb,
  output wire        ad_spi_di,
  input  wire        ad_spi_do,
  output wire        tx_pa_en,       // rev B

  // host masters (sys_clk)
  input  wire        s1_awvalid, output wire s1_awready, input wire [16:0] s1_awaddr,
  input  wire        s1_wvalid,  output wire s1_wready,  input wire [31:0] s1_wdata, input wire [3:0] s1_wstrb,
  output wire        s1_bvalid,  input  wire s1_bready,  output wire [1:0] s1_bresp,
  input  wire        s1_arvalid, output wire s1_arready, input wire [16:0] s1_araddr,
  output wire        s1_rvalid,  input  wire s1_rready,  output wire [31:0] s1_rdata, output wire [1:0] s1_rresp,
  input  wire        s2_awvalid, output wire s2_awready, input wire [16:0] s2_awaddr,
  input  wire        s2_wvalid,  output wire s2_wready,  input wire [31:0] s2_wdata, input wire [3:0] s2_wstrb,
  output wire        s2_bvalid,  input  wire s2_bready,  output wire [1:0] s2_bresp,
  input  wire        s2_arvalid, output wire s2_arready, input wire [16:0] s2_araddr,
  output wire        s2_rvalid,  input  wire s2_rready,  output wire [31:0] s2_rdata, output wire [1:0] s2_rresp,
  output wire [2:0]  s2_cause,
  output wire        irq,
  output wire [6:0]  irq_status,

  // PCIe side (Phase 3)
  input  wire        pcie_clk,
  input  wire        pcie_rst,
  input  wire        pcie_link_up,
  input  wire [31:0] pcie_rx_blocks,
  input  wire [31:0] pcie_tx_blocks,
  input  wire [31:0] pcie_tx_bad_block,
  input  wire [31:0] pcie_tx_seq_gaps,
  input  wire        pcie_rx_rd,
  output wire [32:0] pcie_rx_data,
  output wire        pcie_rx_valid,
  output wire        pcie_rx_flush,   // pulse in pcie_clk: the block builder restarts
  output wire        pcie_counter_clear, // pulse in pcie_clk: the block counters restart at 0
  input  wire        pcie_tx_wr,
  input  wire [32:0] pcie_tx_data,
  output wire        pcie_tx_full,
  output wire        pcie_tx_flush,   // pulse in pcie_clk: the block parser restarts

  // USB side (Phase 4)
  output wire        rf_clk,
  output wire        rf_rst,
  output wire        usb_rx_valid,
  output wire [31:0] usb_rx_data,
  output wire        usb_rx_end,
  input  wire [63:0] usb_rx_dropped,    // rf_clk, from the USB branch writer
  input  wire        usb_rx_ovf_evt,    // rf_clk pulse
  input  wire [31:0] usb_rx_blocks,     // sys_clk
  input  wire [31:0] usb_tx_blocks,
  input  wire [31:0] usb_tx_bad_block,
  input  wire [31:0] usb_tx_seq_gaps,
  output wire        usb_rx_flush,      // sys_clk pulses
  output wire        usb_tx_flush,
  output wire        usb_counter_clear,
  input  wire        usb_tx_valid,
  input  wire [32:0] usb_tx_data,
  output wire        usb_tx_rd,
  input  wire [31:0] usb_status,
  input  wire [31:0] usb_bytes_rx,
  input  wire [31:0] usb_bytes_tx,
  input  wire [31:0] usb_frames_rx,
  input  wire [31:0] usb_frames_tx,
  input  wire [31:0] usb_err_hcrc,
  input  wire [31:0] usb_err_pcrc,
  input  wire [31:0] usb_err_resync,
  input  wire [31:0] usb_err_timeout,
  input  wire [1:0]  usb_acbus_raw,
  input  wire        usb_framing_evt,
  input  wire        usb_active,

  // stream configuration for the USB blocks (sys_clk)
  output wire [15:0] usb_rx_decim,
  output wire [15:0] usb_tx_interp,
  output wire        usb_format_cs8,
  output wire [15:0] usb_block_samples,
  output wire [31:0] usb_ctrl,
  output wire        usb_flush,
  output wire [1:0]  owner,
  output wire [31:0] strm_ctrl
);
  // ---------------------------------------------------------------- register fabric
  wire        r_req, r_we, r_rsp_valid, r_rsp_err;
  wire [2:0]  r_rsp_cause;
  wire [16:0] r_addr;
  wire [31:0] r_wdata, r_rsp_rdata;
  wire [3:0]  r_wstrb;
  wire [1:0]  r_transport;

  wire        m_awvalid, m_awready, m_wvalid, m_wready, m_bvalid, m_bready;
  wire        m_arvalid, m_arready, m_rvalid, m_rready;
  wire [15:0] m_awaddr, m_araddr;
  wire [31:0] m_wdata, m_rdata;
  wire [3:0]  m_wstrb;
  wire [1:0]  m_bresp, m_rresp;

  perir_ctl_xbar u_xbar (
    .clk(sys_clk), .rst(sys_rst),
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
    .r_req(r_req), .r_we(r_we), .r_addr(r_addr), .r_wdata(r_wdata), .r_wstrb(r_wstrb),
    .r_transport(r_transport), .r_rsp_valid(r_rsp_valid), .r_rsp_rdata(r_rsp_rdata),
    .r_rsp_err(r_rsp_err), .r_rsp_cause(r_rsp_cause), .owner(owner),
    .m_awvalid(m_awvalid), .m_awready(m_awready), .m_awaddr(m_awaddr),
    .m_wvalid(m_wvalid), .m_wready(m_wready), .m_wdata(m_wdata), .m_wstrb(m_wstrb),
    .m_bvalid(m_bvalid), .m_bready(m_bready), .m_bresp(m_bresp),
    .m_arvalid(m_arvalid), .m_arready(m_arready), .m_araddr(m_araddr),
    .m_rvalid(m_rvalid), .m_rready(m_rready), .m_rdata(m_rdata), .m_rresp(m_rresp));

  // values that come from other clock domains (filled in below)
  wire [63:0] rx_dropped_s, tx_underrun_s;
  wire        tx_running_s, rx_running_s, rf_snap_fresh;
  wire [31:0] rx_blocks_s, tx_blocks_s, tx_bad_s, tx_gaps_s;
  wire        pcie_link_s, pcie_snap_fresh;
  wire        rx_ovf_evt_s, tx_unf_evt_s;

  // SPI bridge wiring
  wire        spi_enable, spi_cmd_reset, spi_rsp_reset, spi_cmd_wr, spi_rsp_rd;
  wire [7:0]  spi_clk_div;
  wire [31:0] spi_cmd_wdata, spi_rsp_rdata, spi_status, spi_level;
  wire        spi_pending, spi_idle_evt;

  wire        rx_flush, tx_flush, stream_reset, counter_clear;
  wire [31:0] ad_ctrl;

  perir_regs #(.BUILD_ID(BUILD_ID), .CAPS_VALUE(CAPS_VALUE)) u_regs (
    .clk(sys_clk), .rst(sys_rst),
    .req(r_req), .req_we(r_we), .req_addr(r_addr), .req_wdata(r_wdata), .req_wstrb(r_wstrb),
    .req_transport(r_transport), .rsp_valid(r_rsp_valid), .rsp_rdata(r_rsp_rdata), .rsp_err(r_rsp_err),
    .rsp_cause(r_rsp_cause), .owner(owner),
    .mmcm_locked(mmcm_locked), .dly_rdy(mmcm_locked), .rf_clk_alive(rf_snap_fresh),
    .pcie_link_up(pcie_link_s & pcie_snap_fresh), .usb_active(usb_active),
    .resetb_level(ad_ctrl[0]),
    .rx_blocks(rx_blocks_s + usb_rx_blocks), .rx_dropped(rx_dropped_s),
    .tx_blocks(tx_blocks_s + usb_tx_blocks),
    .tx_bad_block(tx_bad_s + usb_tx_bad_block), .tx_seq_gaps(tx_gaps_s + usb_tx_seq_gaps), .tx_underrun(tx_underrun_s),
    .rx_running(rx_running_s), .tx_running(tx_running_s),
    .rx_overflow_evt(rx_ovf_evt_s), .tx_underrun_evt(tx_unf_evt_s),
    .usb_status(usb_status), .usb_bytes_rx(usb_bytes_rx), .usb_bytes_tx(usb_bytes_tx),
    .usb_frames_rx(usb_frames_rx), .usb_frames_tx(usb_frames_tx),
    .usb_err_hcrc(usb_err_hcrc), .usb_err_pcrc(usb_err_pcrc),
    .usb_err_resync(usb_err_resync), .usb_err_timeout(usb_err_timeout),
    .usb_acbus_raw(usb_acbus_raw), .usb_framing_evt(usb_framing_evt),
    .spi_enable(spi_enable), .spi_clk_div(spi_clk_div), .spi_cmd_reset(spi_cmd_reset),
    .spi_rsp_reset(spi_rsp_reset), .spi_cmd_wr(spi_cmd_wr), .spi_cmd_wdata(spi_cmd_wdata),
    .spi_rsp_rd(spi_rsp_rd), .spi_rsp_rdata(spi_rsp_rdata), .spi_status(spi_status),
    .spi_level(spi_level), .spi_pending(spi_pending), .spi_idle_evt(spi_idle_evt),
    .strm_ctrl(strm_ctrl), .rx_flush(rx_flush), .tx_flush(tx_flush),
    .stream_reset(stream_reset), .counter_clear(counter_clear),
    .usb_rx_decim(usb_rx_decim), .usb_tx_interp(usb_tx_interp), .usb_format_cs8(usb_format_cs8),
    .usb_block_samples(usb_block_samples), .usb_ctrl(usb_ctrl), .usb_flush(usb_flush),
    .ad_ctrl(ad_ctrl), .gain_update(ad_ctrl_in2), .irq(irq), .irq_status_o(irq_status));

  perir_spi_bridge u_spi (
    .clk(sys_clk), .rst(sys_rst),
    .cfg_enable(spi_enable), .cfg_clk_div(spi_clk_div),
    .cmd_reset(spi_cmd_reset), .rsp_reset(spi_rsp_reset), .sticky_clear(counter_clear),
    .cmd_wr(spi_cmd_wr), .cmd_wdata(spi_cmd_wdata), .rsp_rd(spi_rsp_rd), .rsp_rdata(spi_rsp_rdata),
    .status(spi_status), .level(spi_level), .pending(spi_pending), .idle_event(spi_idle_evt),
    .spi_clk(ad_spi_clk), .spi_enb(ad_spi_enb), .spi_di(ad_spi_di), .spi_do(ad_spi_do));

  // AD9364 control pins straight from AD_CTRL (RESETB low until the owner releases it)
  assign ad_resetb  = ad_ctrl[`PERIR_AD_CTRL_RESETB_RELEASE_LSB];
  assign ad_en_agc  = ad_ctrl[`PERIR_AD_CTRL_EN_AGC_LSB];
  assign ad_sync_in = ad_ctrl[`PERIR_AD_CTRL_SYNC_IN_LSB];
  assign tx_pa_en   = ad_ctrl[`PERIR_AD_CTRL_TX_PA_EN_LSB];

  // ---------------------------------------------------------------- AD9364 / ADI core
  wire        adi_rst;
  wire        adc_valid_i0, dac_valid_i0;
  wire [15:0] adc_data_i0, adc_data_q0, dac_data_i0, dac_data_q0;
  wire        rx_dropping, tx_unf_evt;

  perir_ad9364_if u_ad (
    .rx_clk_in_p(rx_clk_in_p), .rx_clk_in_n(rx_clk_in_n),
    .rx_frame_in_p(rx_frame_in_p), .rx_frame_in_n(rx_frame_in_n),
    .rx_data_in_p(rx_data_in_p), .rx_data_in_n(rx_data_in_n),
    .tx_clk_out_p(tx_clk_out_p), .tx_clk_out_n(tx_clk_out_n),
    .tx_frame_out_p(tx_frame_out_p), .tx_frame_out_n(tx_frame_out_n),
    .tx_data_out_p(tx_data_out_p), .tx_data_out_n(tx_data_out_n),
    .enable(ad_enable), .txnrx(ad_txnrx),
    .delay_clk(dly_clk),
    .l_clk(rf_clk), .rf_rst(adi_rst),
    .adc_valid_i0(adc_valid_i0), .adc_data_i0(adc_data_i0), .adc_data_q0(adc_data_q0),
    .adc_dovf(rx_dropping),
    .dac_valid_i0(dac_valid_i0), .dac_data_i0(dac_data_i0), .dac_data_q0(dac_data_q0),
    .dac_dunf(tx_unf_evt),
    .up_enable(ad_ctrl[`PERIR_AD_CTRL_UP_ENABLE_LSB]), .up_txnrx(ad_ctrl[`PERIR_AD_CTRL_UP_TXNRX_LSB]),
    .s_axi_aclk(sys_clk), .s_axi_aresetn(~ad_rst),
    .s_axi_awvalid(m_awvalid), .s_axi_awready(m_awready), .s_axi_awaddr(m_awaddr),
    .s_axi_wvalid(m_wvalid), .s_axi_wready(m_wready), .s_axi_wdata(m_wdata), .s_axi_wstrb(m_wstrb),
    .s_axi_bvalid(m_bvalid), .s_axi_bready(m_bready), .s_axi_bresp(m_bresp),
    .s_axi_arvalid(m_arvalid), .s_axi_arready(m_arready), .s_axi_araddr(m_araddr),
    .s_axi_rvalid(m_rvalid), .s_axi_rready(m_rready), .s_axi_rdata(m_rdata), .s_axi_rresp(m_rresp));

  // rf_clk logic is held in reset while the system resets or the AD9364 is held in reset
  // (architecture.md section 4, Resets), and whenever the ADI core resets its datapath
  // the reset request is registered in sys_clk so no combinational logic drives the
  // asynchronous reset of the rf_clk synchroniser (Vivado CDC-10)
  reg rf_hold_req = 1'b1;
  always @(posedge sys_clk) rf_hold_req <= sys_rst | ~ad_ctrl[`PERIR_AD_CTRL_RESETB_RELEASE_LSB];

  wire rf_hold;
  perir_rst_sync u_rf_rst (.clk(rf_clk), .arst(rf_hold_req), .rst(rf_hold));
  assign rf_rst = rf_hold | adi_rst;

  // ---------------------------------------------------------------- control into rf_clk
  wire       rx_en_rf, tx_en_rf;
  wire [1:0] rx_dest_rf, tx_src_rf;
  // quasi-static: RX_DEST/TX_SRC only change while the matching enable is 0 (perir_regs)
  perir_sync #(.WIDTH(6)) u_ctl_rf (
    .clk(rf_clk),
    .d({strm_ctrl[`PERIR_STRM_CTRL_TX_SRC_MSB:`PERIR_STRM_CTRL_TX_SRC_LSB],
        strm_ctrl[`PERIR_STRM_CTRL_RX_DEST_MSB:`PERIR_STRM_CTRL_RX_DEST_LSB],
        strm_ctrl[`PERIR_STRM_CTRL_TX_EN_LSB], strm_ctrl[`PERIR_STRM_CTRL_RX_EN_LSB]}),
    .q({tx_src_rf, rx_dest_rf, tx_en_rf, rx_en_rf}));

  wire rx_flush_rf, tx_flush_rf, clear_rf;
  perir_flush_sync u_rxf_rf (.src_clk(sys_clk), .src_pulse(rx_flush | stream_reset), .dst_clk(rf_clk), .dst_flush(rx_flush_rf));
  perir_pulse_sync u_txf_rf (.src_clk(sys_clk), .src_pulse(tx_flush | stream_reset), .dst_clk(rf_clk), .dst_pulse(tx_flush_rf));
  perir_pulse_sync u_clr_rf (.src_clk(sys_clk), .src_pulse(counter_clear),           .dst_clk(rf_clk), .dst_pulse(clear_rf));

  // ---------------------------------------------------------------- RX path + PCIe branch FIFO
  wire        rxf_full, rxf_wr;
  wire [32:0] rxf_data;
  wire [63:0] rx_dropped_rf;
  wire        rx_ovf_evt_rf;

  perir_rx_path u_rx (
    .clk(rf_clk), .rst(rf_rst),
    .adc_valid_i0(adc_valid_i0), .adc_data_i0(adc_data_i0), .adc_data_q0(adc_data_q0),
    .rx_en(rx_en_rf), .rx_dest(rx_dest_rf), .flush(rx_flush_rf), .counter_clear(clear_rf),
    .pcie_full(rxf_full), .pcie_wr(rxf_wr), .pcie_data(rxf_data),
    .usb_valid(usb_rx_valid), .usb_data(usb_rx_data), .usb_end(usb_rx_end),
    .pcie_dropped(rx_dropped_rf), .pcie_overflow_evt(rx_ovf_evt_rf), .pcie_dropping(rx_dropping));

  wire rx_flush_pcie;
  perir_pulse_sync u_rxf_pcie (.src_clk(sys_clk), .src_pulse(rx_flush | stream_reset), .dst_clk(pcie_clk), .dst_pulse(rx_flush_pcie));
  assign pcie_rx_flush = rx_flush_pcie;

  wire [PCIE_FIFO_AW:0] rxf_wlevel, rxf_rlevel;
  perir_afifo #(.WIDTH(33), .AW(PCIE_FIFO_AW)) u_rx_pcie_fifo (
    .wr_clk(rf_clk), .wr_rst(rf_rst | rx_flush_rf), .wr_en(rxf_wr), .wr_data(rxf_data),
    .wr_full(rxf_full), .wr_level(rxf_wlevel),
    .rd_clk(pcie_clk), .rd_rst(pcie_rst | rx_flush_pcie), .rd_en(pcie_rx_rd & pcie_rx_valid),
    .rd_data(pcie_rx_data), .rd_valid(pcie_rx_valid), .rd_level(rxf_rlevel));

  // ---------------------------------------------------------------- TX path + PCIe branch FIFO
  wire        txf_valid;
  wire [32:0] txf_data;
  wire        txf_rd;
  wire [PCIE_FIFO_AW:0] txf_wlevel, txf_rlevel;

  wire tx_flush_pcie;
  perir_pulse_sync u_txf_pcie (.src_clk(sys_clk), .src_pulse(tx_flush | stream_reset), .dst_clk(pcie_clk), .dst_pulse(tx_flush_pcie));
  assign pcie_tx_flush = tx_flush_pcie;
  assign usb_rx_flush      = rx_flush | stream_reset;
  assign usb_tx_flush      = tx_flush | stream_reset;
  assign usb_counter_clear = counter_clear;
  perir_pulse_sync u_clr_pcie (.src_clk(sys_clk), .src_pulse(counter_clear), .dst_clk(pcie_clk), .dst_pulse(pcie_counter_clear));

  perir_afifo #(.WIDTH(33), .AW(PCIE_FIFO_AW)) u_tx_pcie_fifo (
    .wr_clk(pcie_clk), .wr_rst(pcie_rst | tx_flush_pcie), .wr_en(pcie_tx_wr), .wr_data(pcie_tx_data),
    .wr_full(pcie_tx_full), .wr_level(txf_wlevel),
    .rd_clk(rf_clk), .rd_rst(rf_rst | tx_flush_rf), .rd_en(txf_rd & (tx_src_rf == 2'd1)),
    .rd_data(txf_data), .rd_valid(txf_valid), .rd_level(txf_rlevel));

  // TX source: PCIe FIFO or the USB TX FIFO (Phase 4)
  wire        sel_usb   = (tx_src_rf == 2'd2);
  wire        src_valid = sel_usb ? usb_tx_valid : (tx_src_rf == 2'd1) & txf_valid;
  wire [32:0] src_data  = sel_usb ? usb_tx_data  : txf_data;
  assign usb_tx_rd = txf_rd & sel_usb;

  wire [63:0] tx_underrun_rf;
  wire        tx_running_rf;

  perir_tx_path u_tx (
    .clk(rf_clk), .rst(rf_rst),
    .tx_en(tx_en_rf), .flush(tx_flush_rf), .counter_clear(clear_rf),
    .fifo_valid(src_valid), .fifo_data(src_data), .fifo_rd(txf_rd),
    .dac_valid_i0(dac_valid_i0), .dac_data_i0(dac_data_i0), .dac_data_q0(dac_data_q0),
    .underrun(tx_underrun_rf), .underrun_evt(tx_unf_evt), .running(tx_running_rf));

  // FIFO levels are kept for the Phase 3 block builder and for synthesis reports
  wire unused_levels = &{1'b0, rxf_wlevel, rxf_rlevel, txf_wlevel, txf_rlevel};

  // ---------------------------------------------------------------- status back to sys_clk
  // both RX branches count their drops; registered sum so the snapshot input is a flop
  reg [63:0] rx_dropped_all_rf = 64'd0;
  always @(posedge rf_clk) rx_dropped_all_rf <= rx_dropped_rf + usb_rx_dropped;

  wire [129:0] rf_snap;
  perir_snapshot #(.WIDTH(130)) u_rf_snap (
    .src_clk(rf_clk), .src_value({rx_en_rf, tx_running_rf, tx_underrun_rf, rx_dropped_all_rf}),
    .dst_clk(sys_clk), .dst_rst(sys_rst), .dst_value(rf_snap), .dst_fresh(rf_snap_fresh));
  assign rx_dropped_s  = rf_snap[63:0];
  assign tx_underrun_s = rf_snap[127:64];
  assign tx_running_s  = rf_snap[128];
  assign rx_running_s  = rf_snap[129];

  perir_pulse_sync u_ovf_sys (.src_clk(rf_clk), .src_pulse(rx_ovf_evt_rf | usb_rx_ovf_evt), .dst_clk(sys_clk), .dst_pulse(rx_ovf_evt_s));
  perir_pulse_sync u_unf_sys (.src_clk(rf_clk), .src_pulse(tx_unf_evt),    .dst_clk(sys_clk), .dst_pulse(tx_unf_evt_s));

  wire [128:0] pcie_snap;
  perir_snapshot #(.WIDTH(129)) u_pcie_snap (
    .src_clk(pcie_clk),
    .src_value({pcie_link_up, pcie_tx_seq_gaps, pcie_tx_bad_block, pcie_tx_blocks, pcie_rx_blocks}),
    .dst_clk(sys_clk), .dst_rst(sys_rst), .dst_value(pcie_snap), .dst_fresh(pcie_snap_fresh));
  assign rx_blocks_s = pcie_snap[31:0];
  assign tx_blocks_s = pcie_snap[63:32];
  assign tx_bad_s    = pcie_snap[95:64];
  assign tx_gaps_s   = pcie_snap[127:96];
  assign pcie_link_s = pcie_snap[128];
endmodule

`default_nettype wire

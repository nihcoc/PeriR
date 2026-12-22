// PeriR - USB transport: FT2232HL Async 245 bridge, protocol and USB stream path
// (Verilog-2001). Phase 4.
//
//   sys_clk  perir_ft245         FT245 asynchronous FIFO master (pins)
//            perir_usb_rx_frame  host -> FPGA frames (4 KiB byte buffer, CRC, resync)
//            perir_usb_cmd       commands on register fabric port 2, response buffer
//            perir_usb_tx_block  TX_DATA payload -> TX USB FIFO
//            perir_usb_rx_block  RX USB FIFO -> RX_DATA payload
//            perir_usb_tx_frame  FPGA -> host frames (RSP > EVT > RX_DATA), SIWU
//            perir_cic_gain x2   CIC gain constants from USB_RX_DECIM / USB_TX_INTERP
//   rf_clk   perir_cic_dec       RX decimator -> perir_gap_writer -> RX USB FIFO
//            perir_cic_int       TX USB FIFO -> TX interpolator -> perir_core usb_tx_*
// FIFOs (perir_afifo, Gray pointers): RX 33 b x 8192 rf_clk -> sys_clk, TX 33 b x 4096
// sys_clk -> rf_clk (docs/architecture.md 4.1). CIC configuration crosses to rf_clk through a
// perir_snapshot handshake; rf_clk copies it into the filters only while the matching USB
// stream is stopped (a synchronised hold level), and perir_regs accepts a new ratio only
// while that stream is stopped, so the values are stable whenever they are used.
// Protocol: docs/data_formats.md section 3. Pins: docs/interface_map.md section 4.

`timescale 1ns/1ps
`default_nettype none
`include "perir_regs.vh"

module perir_usb_wrap #(
  parameter integer MS_CYCLES = 100000          // sys_clk cycles per millisecond
) (
  input  wire        sys_clk,
  input  wire        sys_rst,
  input  wire        rf_clk,
  input  wire        rf_rst,

  // FT2232HL channel A pins
  input  wire        ft_rxf_n,
  input  wire        ft_txe_n,
  input  wire        ft_acbus5,
  input  wire        ft_acbus6,
  output wire        ft_rd_n,
  output wire        ft_wr_n,
  output wire        ft_siwu_n,
  input  wire [7:0]  ft_d_i,
  output wire [7:0]  ft_d_o,
  output wire [7:0]  ft_d_t,

  // register fabric port 2 (sys_clk)
  output wire        m_awvalid, input wire m_awready, output wire [16:0] m_awaddr,
  output wire        m_wvalid,  input wire m_wready,  output wire [31:0] m_wdata, output wire [3:0] m_wstrb,
  input  wire        m_bvalid,  output wire m_bready, input  wire [1:0]  m_bresp,
  output wire        m_arvalid, input wire m_arready, output wire [16:0] m_araddr,
  input  wire        m_rvalid,  output wire m_rready, input  wire [31:0] m_rdata, input wire [1:0] m_rresp,
  input  wire [2:0]  m_cause,

  // configuration and events from perir_core (sys_clk)
  input  wire [31:0] usb_ctrl,
  input  wire        usb_flush,
  input  wire [15:0] usb_rx_decim,
  input  wire [15:0] usb_tx_interp,
  input  wire        usb_format_cs8,
  input  wire [15:0] usb_block_samples,
  input  wire [31:0] strm_ctrl,
  input  wire [1:0]  owner,
  input  wire        irq,
  input  wire [6:0]  irq_status,
  input  wire        usb_rx_flush,
  input  wire        usb_tx_flush,
  input  wire        counter_clear,

  // status to perir_core (sys_clk)
  output wire [31:0] usb_status,
  output wire [31:0] usb_bytes_rx,
  output wire [31:0] usb_bytes_tx,
  output wire [31:0] usb_frames_rx,
  output wire [31:0] usb_frames_tx,
  output wire [31:0] usb_err_hcrc,
  output wire [31:0] usb_err_pcrc,
  output wire [31:0] usb_err_resync,
  output wire [31:0] usb_err_timeout,
  output wire [1:0]  usb_acbus_raw,
  output wire        usb_framing_evt,
  output wire        usb_active,
  output wire [31:0] usb_rx_blocks,
  output wire [31:0] usb_tx_blocks,
  output wire [31:0] usb_tx_bad_block,
  output wire [31:0] usb_tx_seq_gaps,

  // stream branch (rf_clk)
  input  wire        usb_rx_valid,
  input  wire [31:0] usb_rx_data,
  input  wire        usb_rx_end,
  output wire [63:0] usb_rx_dropped,
  output wire        usb_rx_ovf_evt,
  output wire        usb_tx_valid,
  output wire [32:0] usb_tx_data,
  input  wire        usb_tx_rd
);
  localparam [31:0] MS_LAST_W = MS_CYCLES - 1;
  localparam [31:0] T_TXD_W   = `PERIR_USB_TYPE_TX_DATA;

  // ---------------------------------------------------------------- millisecond tick
  reg [16:0] ms_cnt;
  reg        ms_tick;
  always @(posedge sys_clk)
    if (sys_rst) begin ms_cnt <= 17'd0; ms_tick <= 1'b0; end
    else if (ms_cnt == MS_LAST_W[16:0]) begin ms_cnt <= 17'd0; ms_tick <= 1'b1; end
    else begin ms_cnt <= ms_cnt + 17'd1; ms_tick <= 1'b0; end

  wire enable  = usb_ctrl[`PERIR_USB_CTRL_ENABLE_LSB];
  wire siwu_en = usb_ctrl[`PERIR_USB_CTRL_SIWU_AFTER_RSP_LSB];
  wire [15:0] timeout_ms = usb_ctrl[`PERIR_USB_CTRL_PARSE_TIMEOUT_MS_MSB:`PERIR_USB_CTRL_PARSE_TIMEOUT_MS_LSB];

  wire rx_active = strm_ctrl[`PERIR_STRM_CTRL_RX_EN_LSB] &
                   (strm_ctrl[`PERIR_STRM_CTRL_RX_DEST_MSB:`PERIR_STRM_CTRL_RX_DEST_LSB] == 2'd2);
  wire tx_active = strm_ctrl[`PERIR_STRM_CTRL_TX_EN_LSB] &
                   (strm_ctrl[`PERIR_STRM_CTRL_TX_SRC_MSB:`PERIR_STRM_CTRL_TX_SRC_LSB] == 2'd2);
  wire unused_cfg = &{1'b0, usb_ctrl[15:3], usb_ctrl[1], strm_ctrl[31:6], usb_tx_interp[15:9], usb_rx_decim[15:9]};

  // ---------------------------------------------------------------- FT245 and frames
  wire       in_valid, in_ready, out_valid, out_ready, siwu_req;
  wire [7:0] in_data, out_data;
  wire       rxf_asserted, txe_asserted;

  perir_ft245 u_ft245 (
    .clk(sys_clk), .rst(sys_rst), .enable(enable), .counter_clear(counter_clear),
    .rxf_n(ft_rxf_n), .txe_n(ft_txe_n), .acbus5(ft_acbus5), .acbus6(ft_acbus6),
    .rd_n(ft_rd_n), .wr_n(ft_wr_n), .siwu_n(ft_siwu_n), .d_i(ft_d_i), .d_o(ft_d_o), .d_t(ft_d_t),
    .in_valid(in_valid), .in_data(in_data), .in_ready(in_ready),
    .out_valid(out_valid), .out_data(out_data), .out_ready(out_ready),
    .siwu_req(siwu_req), .rxf_asserted(rxf_asserted), .txe_asserted(txe_asserted),
    .acbus_raw(usb_acbus_raw), .bytes_rx(usb_bytes_rx), .bytes_tx(usb_bytes_tx));

  wire        frm_valid, frm_done, cmd_done, txb_done;
  wire [7:0]  frm_pver, frm_type, pl_rdata;
  wire [15:0] frm_opcode, frm_seq;
  wire [11:0] frm_len;
  wire [10:0] cmd_raddr, txb_raddr;
  wire        frm_txd = (frm_type == T_TXD_W[7:0]);

  perir_usb_rx_frame u_rx_frame (
    .clk(sys_clk), .rst(sys_rst), .flush(usb_flush), .counter_clear(counter_clear),
    .ms_tick(ms_tick), .timeout_ms(timeout_ms),
    .in_valid(in_valid), .in_data(in_data), .in_ready(in_ready),
    .frm_valid(frm_valid), .frm_pver(frm_pver), .frm_type(frm_type), .frm_opcode(frm_opcode),
    .frm_seq(frm_seq), .frm_len(frm_len), .pl_raddr(frm_txd ? txb_raddr : cmd_raddr),
    .pl_rdata(pl_rdata), .frm_done(frm_done),
    .frames_rx(usb_frames_rx), .err_hcrc(usb_err_hcrc), .err_pcrc(usb_err_pcrc),
    .err_resync(usb_err_resync), .err_timeout(usb_err_timeout),
    .framing_evt(usb_framing_evt), .active(usb_active));
  assign frm_done = cmd_done | txb_done;

  wire        rsp_req, rsp_ack;
  wire [15:0] rsp_opcode, rsp_seq;
  wire [11:0] rsp_len;
  wire [10:0] rsp_raddr;
  wire [7:0]  rsp_rdata;

  perir_usb_cmd u_cmd (
    .clk(sys_clk), .rst(sys_rst),
    .frm_valid(frm_valid), .frm_pver(frm_pver), .frm_type(frm_type), .frm_opcode(frm_opcode),
    .frm_seq(frm_seq), .frm_len(frm_len), .pl_raddr(cmd_raddr), .pl_rdata(pl_rdata), .frm_done(cmd_done),
    .m_awvalid(m_awvalid), .m_awready(m_awready), .m_awaddr(m_awaddr),
    .m_wvalid(m_wvalid), .m_wready(m_wready), .m_wdata(m_wdata), .m_wstrb(m_wstrb),
    .m_bvalid(m_bvalid), .m_bready(m_bready), .m_bresp(m_bresp),
    .m_arvalid(m_arvalid), .m_arready(m_arready), .m_araddr(m_araddr),
    .m_rvalid(m_rvalid), .m_rready(m_rready), .m_rdata(m_rdata), .m_rresp(m_rresp),
    .m_cause(m_cause),
    .rsp_req(rsp_req), .rsp_opcode(rsp_opcode), .rsp_seq(rsp_seq), .rsp_len(rsp_len),
    .rsp_raddr(rsp_raddr), .rsp_rdata(rsp_rdata), .rsp_ack(rsp_ack));

  // ---------------------------------------------------------------- TX: frames -> FIFO -> interpolator
  wire        txf_wr, txf_full;
  wire [32:0] txf_wdata;

  perir_usb_tx_block u_tx_block (
    .clk(sys_clk), .rst(sys_rst), .flush(usb_tx_flush), .counter_clear(counter_clear),
    .cs8(usb_format_cs8), .tx_active(tx_active),
    .frm_valid(frm_valid), .frm_pver(frm_pver), .frm_type(frm_type), .frm_len(frm_len),
    .pl_raddr(txb_raddr), .pl_rdata(pl_rdata), .frm_done(txb_done),
    .fifo_wr(txf_wr), .fifo_data(txf_wdata), .fifo_full(txf_full),
    .blocks(usb_tx_blocks), .bad_blocks(usb_tx_bad_block), .seq_gaps(usb_tx_seq_gaps));

  wire tx_flush_rf, rx_flush_rf;
  perir_pulse_sync u_txfl_rf (.src_clk(sys_clk), .src_pulse(usb_tx_flush), .dst_clk(rf_clk), .dst_pulse(tx_flush_rf));
  perir_flush_sync u_rxfl_rf (.src_clk(sys_clk), .src_pulse(usb_rx_flush), .dst_clk(rf_clk), .dst_flush(rx_flush_rf));

  wire        txq_valid, txq_rd;
  wire [32:0] txq_data;
  wire [12:0] txf_wlevel, txf_rlevel;
  perir_afifo #(.WIDTH(33), .AW(12)) u_tx_usb_fifo (
    .wr_clk(sys_clk), .wr_rst(sys_rst | usb_tx_flush), .wr_en(txf_wr), .wr_data(txf_wdata),
    .wr_full(txf_full), .wr_level(txf_wlevel),
    .rd_clk(rf_clk), .rd_rst(rf_rst | tx_flush_rf), .rd_en(txq_rd & txq_valid),
    .rd_data(txq_data), .rd_valid(txq_valid), .rd_level(txf_rlevel));

  // CIC constants: sys_clk computation, quasi-static copy into rf_clk while the stream is stopped
  wire [5:0]  rx_s, tx_s;
  wire [17:0] rx_m, tx_m;
  wire        rx_g_ready, tx_g_ready;
  perir_cic_gain #(.N(4)) u_rx_gain (.clk(sys_clk), .rst(sys_rst), .r(usb_rx_decim),  .s(rx_s), .m(rx_m), .ready(rx_g_ready));
  perir_cic_gain #(.N(3)) u_tx_gain (.clk(sys_clk), .rst(sys_rst), .r(usb_tx_interp), .s(tx_s), .m(tx_m), .ready(tx_g_ready));

  // The constants reach rf_clk through perir_snapshot (handshake, the word is held stable for
  // the whole crossing). rf_clk copies the snapshot into the filters only while hold is low.
  // hold rises when the stream runs and its constants have been ready for HOLD_DELAY sys_clk
  // cycles, longer than one snapshot round trip, so the copy taken last is the current one.
  localparam [6:0] HOLD_DELAY = 7'd100;
  reg [6:0] rx_rdy_cnt = 7'd0, tx_rdy_cnt = 7'd0;
  reg       rx_hold_s = 1'b0, tx_hold_s = 1'b0;
  always @(posedge sys_clk) begin
    rx_rdy_cnt <= !rx_g_ready ? 7'd0 : (rx_rdy_cnt == HOLD_DELAY) ? rx_rdy_cnt : rx_rdy_cnt + 7'd1;
    tx_rdy_cnt <= !tx_g_ready ? 7'd0 : (tx_rdy_cnt == HOLD_DELAY) ? tx_rdy_cnt : tx_rdy_cnt + 7'd1;
    rx_hold_s  <= rx_active & (rx_rdy_cnt == HOLD_DELAY);
    tx_hold_s  <= tx_active & (tx_rdy_cnt == HOLD_DELAY);
  end
  wire rx_hold_rf, tx_hold_rf;
  perir_sync #(.WIDTH(2)) u_hold_sync (.clk(rf_clk), .d({tx_hold_s, rx_hold_s}), .q({tx_hold_rf, rx_hold_rf}));

  wire [65:0] cic_snap;
  wire        cic_snap_fresh;
  perir_snapshot #(.WIDTH(66)) u_cic_snap (
    .src_clk(sys_clk),
    .src_value({usb_tx_interp[8:0], tx_s, tx_m, usb_rx_decim[8:0], rx_s, rx_m}),
    .dst_clk(rf_clk), .dst_rst(rf_rst), .dst_value(cic_snap), .dst_fresh(cic_snap_fresh));

  reg [8:0]  rx_r_rf = 9'd1, tx_r_rf = 9'd1;
  reg [5:0]  rx_s_rf = 6'd0, tx_s_rf = 6'd0;
  reg [17:0] rx_m_rf = 18'd0, tx_m_rf = 18'd0;
  always @(posedge rf_clk) begin
    if (!rx_hold_rf) {rx_r_rf, rx_s_rf, rx_m_rf} <= cic_snap[32:0];
    if (!tx_hold_rf) {tx_r_rf, tx_s_rf, tx_m_rf} <= cic_snap[65:33];
  end

  perir_cic_int u_cic_int (
    .clk(rf_clk), .rst(rf_rst | tx_flush_rf), .r(tx_r_rf), .s(tx_s_rf), .m(tx_m_rf),
    .in_valid(txq_valid), .in_data(txq_data), .in_rd(txq_rd),
    .out_valid(usb_tx_valid), .out_data(usb_tx_data), .out_rd(usb_tx_rd));

  // ---------------------------------------------------------------- RX: decimator -> FIFO -> frames
  wire        dec_valid, dec_end;
  wire [31:0] dec_data;
  perir_cic_dec u_cic_dec (
    .clk(rf_clk), .rst(rf_rst | rx_flush_rf), .r(rx_r_rf), .s(rx_s_rf), .m(rx_m_rf),
    .in_valid(usb_rx_valid), .in_data(usb_rx_data), .in_end(usb_rx_end),
    .out_valid(dec_valid), .out_data(dec_data), .out_end(dec_end));

  wire        rxf_wr, rxf_full;
  wire [32:0] rxf_wdata;
  wire        rx_dropping;
  wire        clear_rf;
  perir_pulse_sync u_clr_rf (.src_clk(sys_clk), .src_pulse(counter_clear), .dst_clk(rf_clk), .dst_pulse(clear_rf));

  perir_gap_writer u_rx_writer (
    .clk(rf_clk), .rst(rf_rst), .flush(rx_flush_rf), .counter_clear(clear_rf),
    .in_valid(dec_valid), .in_data(dec_data), .end_req(dec_end), .fifo_full(rxf_full),
    .wr_en(rxf_wr), .wr_data(rxf_wdata),
    .dropped(usb_rx_dropped), .overflow_evt(usb_rx_ovf_evt), .dropping(rx_dropping));

  wire        rxq_valid, rxq_rd;
  wire [32:0] rxq_data;
  wire [13:0] rxf_wlevel, rxf_rlevel;
  perir_afifo #(.WIDTH(33), .AW(13)) u_rx_usb_fifo (
    .wr_clk(rf_clk), .wr_rst(rf_rst | rx_flush_rf), .wr_en(rxf_wr), .wr_data(rxf_wdata),
    .wr_full(rxf_full), .wr_level(rxf_wlevel),
    .rd_clk(sys_clk), .rd_rst(sys_rst | usb_rx_flush), .rd_en(rxq_rd & rxq_valid),
    .rd_data(rxq_data), .rd_valid(rxq_valid), .rd_level(rxf_rlevel));

  wire        blk_req, blk_last, blk_ack, blk_busy;
  wire [11:0] blk_len;
  wire [10:0] blk_raddr;
  wire [7:0]  blk_rdata;
  perir_usb_rx_block u_rx_block (
    .clk(sys_clk), .rst(sys_rst), .flush(usb_rx_flush), .counter_clear(counter_clear),
    .block_samples(usb_block_samples), .cs8(usb_format_cs8),
    .fifo_data(rxq_data), .fifo_valid(rxq_valid), .fifo_rd(rxq_rd),
    .blk_req(blk_req), .blk_len(blk_len), .blk_last(blk_last),
    .blk_raddr(blk_raddr), .blk_rdata(blk_rdata), .blk_ack(blk_ack), .blk_busy(blk_busy),
    .blocks(usb_rx_blocks));

  perir_usb_tx_frame u_tx_frame (
    .clk(sys_clk), .rst(sys_rst), .counter_clear(counter_clear), .siwu_en(siwu_en),
    .rsp_req(rsp_req), .rsp_opcode(rsp_opcode), .rsp_seq(rsp_seq), .rsp_len(rsp_len),
    .rsp_raddr(rsp_raddr), .rsp_rdata(rsp_rdata), .rsp_ack(rsp_ack),
    .blk_req(blk_req), .blk_len(blk_len), .blk_last(blk_last),
    .blk_raddr(blk_raddr), .blk_rdata(blk_rdata), .blk_ack(blk_ack), .blk_busy(blk_busy),
    .irq(irq), .irq_status(irq_status), .owner(owner),
    .out_valid(out_valid), .out_data(out_data), .out_ready(out_ready), .siwu_req(siwu_req),
    .frames_tx(usb_frames_tx));

  // ---------------------------------------------------------------- status
  assign usb_status = {27'd0, txe_asserted, rxf_asserted, ~rxq_valid, txf_full, usb_active};

  wire unused_lvl = &{1'b0, txf_wlevel, txf_rlevel, rxf_wlevel, rxf_rlevel, rx_dropping, cic_snap_fresh};
endmodule

`default_nettype wire

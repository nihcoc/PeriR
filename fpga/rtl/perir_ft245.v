// PeriR - FT2232HL channel A, FT245 asynchronous FIFO master (Verilog-2001), sys_clk domain.
//
// Async 245 only (AGENTS.md: never the synchronous FIFO mode). The FPGA drives RD#, WR# and
// SIWU#, watches RXF# and TXE#, and drives D[7:0] only during its own write cycles. The nets
// CLK (ACBUS5, FPGA C13) and OE (ACBUS6, B17) have no function in this mode (FT2232H
// datasheet v2.9 section 4.5: "does not provide a CLKOUT signal and it does not expect an OE#
// input"); they are only sampled for USB_ACBUS_RAW and never driven (docs/interface_map.md 4).
//
// Timing (FT2232H datasheet v2.9 Table 4.2, min/max columns; one cycle = 10 ns at 100 MHz):
//   read : RD# low for RD_LOW = 5 cycles (t4 >= 30 ns); the byte taken is the IOB sample
//          40 ns after RD# fell (t3 <= 14 ns). The FT2232H latches on the
//          falling edge of RD#, so the next read waits until synchronised RXF# was seen high
//          (inactive) and then low again (t1 1-14 ns after RD# rises, t2 >= 49 ns high).
//   write: D driven DATA_SETUP = 2 cycles before WR# falls (t8 >= 5 ns), WR# low WR_LOW = 5
//          cycles (t10 >= 30 ns), D held one cycle after WR# rises (t9 >= 5 ns after the
//          falling edge); the next write waits for TXE# high then low (t6, t7 >= 49 ns).
//   turn : the bus is released at least TURN = 3 cycles before RD# falls; the FPGA never
//          drives D while RD# is low.
// RXF#/TXE# pulse high for about 80 ns on every byte (TN_167 "runt pulses"); the >= 49 ns high
// time is at least four samples at 100 MHz, so the two-flop synchronisers always see it.
// SIWU# (Send Immediate): strobed low for SIWU_LOW = 8 cycles when requested, only while no
// write is in progress or pending ("should only be used when you have stopped sending data").
//
// Arbitration: read and write alternate when both are possible; a read needs room in the
// inbound path (in_ready), a write needs a byte (out_valid). enable = 0 stops new cycles;
// a cycle in progress always completes.

`timescale 1ns/1ps
`default_nettype none

module perir_ft245 (
  input  wire        clk,
  input  wire        rst,
  input  wire        enable,            // USB_CTRL.ENABLE
  input  wire        counter_clear,

  // pins (through IOBUF/IBUF/OBUF in perir_top)
  input  wire        rxf_n,
  input  wire        txe_n,
  input  wire        acbus5,            // net CLK, sampled only
  input  wire        acbus6,            // net OE, sampled only
  output reg         rd_n,
  output reg         wr_n,
  output reg         siwu_n,
  input  wire [7:0]  d_i,
  output reg  [7:0]  d_o,
  output wire [7:0]  d_t,               // 1 = released (input), per bit for IOB packing

  // bytes from the host
  output reg         in_valid,          // one-cycle strobe
  output reg  [7:0]  in_data,
  input  wire        in_ready,          // room for one more byte

  // bytes to the host
  input  wire        out_valid,
  input  wire [7:0]  out_data,
  output wire        out_ready,         // one-cycle accept

  input  wire        siwu_req,          // pulse: strobe SIWU# when the write side is idle

  // status
  output wire        rxf_asserted,
  output wire        txe_asserted,
  output wire [1:0]  acbus_raw,
  output reg  [31:0] bytes_rx,
  output reg  [31:0] bytes_tx
);
  localparam [3:0] RD_LOW = 4'd5, WR_LOW = 4'd5, DATA_SETUP = 4'd2, TURN = 4'd3, SIWU_LOW = 4'd8;

  // ---------------------------------------------------------------- input capture
  (* IOB = "TRUE" *) reg [7:0] d_q;
  // one tri-state register per bit, kept apart so each can sit in its pin's OLOGIC
  (* IOB = "TRUE", equivalent_register_removal = "no" *) reg [7:0] d_t_r;
  assign d_t = d_t_r;
  always @(posedge clk) d_q <= d_i;

  wire rxf_s, txe_s;
  perir_sync #(.WIDTH(4), .INIT(4'b0011)) u_in_sync (
    .clk(clk), .d({acbus6, acbus5, txe_n, rxf_n}), .q({acbus_raw, txe_s, rxf_s}));

  assign rxf_asserted = ~rxf_s;
  assign txe_asserted = ~txe_s;

  // a flag may be acted on only after it was seen inactive since our last cycle
  reg rxf_armed, txe_armed;

  // ---------------------------------------------------------------- state machine
  localparam [2:0] S_IDLE = 3'd0, S_RD = 3'd1, S_RD_DONE = 3'd2, S_WR_SETUP = 3'd3,
                   S_WR = 3'd4, S_WR_HOLD = 3'd5, S_TURN = 3'd6, S_SIWU = 3'd7;
  reg [2:0] state;
  reg [3:0] cnt;
  reg       last_wr;                    // last cycle was a write (alternation)
  reg       siwu_pend;
  reg [7:0] d_q_hold;

  wire can_rd = enable & ~rxf_s & rxf_armed & in_ready & ~in_valid;
  wire can_wr = enable & ~txe_s & txe_armed & out_valid;
  wire go_rd  = can_rd & (~can_wr | last_wr);
  wire go_wr  = can_wr & ~go_rd;

  assign out_ready = (state == S_IDLE) & go_wr;

  always @(posedge clk)
    if (rst) begin
      state     <= S_IDLE;
      cnt       <= 4'd0;
      rd_n      <= 1'b1;
      wr_n      <= 1'b1;
      siwu_n    <= 1'b1;
      d_o       <= 8'd0;
      d_t_r     <= 8'hFF;
      in_valid  <= 1'b0;
      in_data   <= 8'd0;
      rxf_armed <= 1'b1;
      txe_armed <= 1'b1;
      last_wr   <= 1'b0;
      siwu_pend <= 1'b0;
    end else begin
      in_valid <= 1'b0;
      if (siwu_req) siwu_pend <= 1'b1;
      if (rxf_s) rxf_armed <= 1'b1;
      if (txe_s) txe_armed <= 1'b1;

      case (state)
        S_IDLE:
          if (go_rd) begin
            rd_n      <= 1'b0;
            rxf_armed <= 1'b0;
            cnt       <= RD_LOW - 4'd1;
            last_wr   <= 1'b0;
            state     <= S_RD;
          end else if (go_wr) begin
            d_o       <= out_data;
            d_t_r     <= 8'h00;
            txe_armed <= 1'b0;
            cnt       <= DATA_SETUP - 4'd1;
            last_wr   <= 1'b1;
            state     <= S_WR_SETUP;
          end else if (siwu_pend & ~out_valid) begin
            siwu_n    <= 1'b0;
            siwu_pend <= 1'b0;
            cnt       <= SIWU_LOW - 4'd1;
            state     <= S_SIWU;
          end

        // RD# low; d_q captures the bus every cycle, the value taken (d_q_hold) is the one
        // captured 4 edges after RD# fell, i.e. 40 ns
        S_RD:
          if (cnt == 4'd0) begin
            rd_n  <= 1'b1;
            state <= S_RD_DONE;
          end else cnt <= cnt - 4'd1;

        S_RD_DONE: begin
          in_valid <= 1'b1;
          in_data  <= d_q_hold;
          state    <= S_IDLE;
        end

        S_WR_SETUP:
          if (cnt == 4'd0) begin
            wr_n  <= 1'b0;
            cnt   <= WR_LOW - 4'd1;
            state <= S_WR;
          end else cnt <= cnt - 4'd1;

        S_WR:
          if (cnt == 4'd0) begin
            wr_n  <= 1'b1;
            state <= S_WR_HOLD;
          end else cnt <= cnt - 4'd1;

        S_WR_HOLD: begin
          d_t_r <= 8'hFF;
          cnt   <= TURN - 4'd1;
          state <= S_TURN;
        end

        S_TURN:
          if (cnt == 4'd0) state <= S_IDLE;
          else             cnt <= cnt - 4'd1;

        S_SIWU:
          if (cnt == 4'd0) begin
            siwu_n <= 1'b1;
            state  <= S_IDLE;
          end else cnt <= cnt - 4'd1;

        default: state <= S_IDLE;
      endcase
    end

  // d_q as it stands on the edge where rd_n is set high: the sample of the previous edge
  always @(posedge clk)
    if (state == S_RD && cnt == 4'd0) d_q_hold <= d_q;

  always @(posedge clk)
    if (rst | counter_clear) begin
      bytes_rx <= 32'd0;
      bytes_tx <= 32'd0;
    end else begin
      if (in_valid)  bytes_rx <= bytes_rx + 32'd1;
      if (out_ready) bytes_tx <= bytes_tx + 32'd1;
    end
endmodule

`default_nettype wire

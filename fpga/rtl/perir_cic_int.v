// PeriR - USB TX CIC interpolator (Verilog-2001), rf_clk domain.
//
// Owner decision Q43 (2026-11-08): 4-stage CIC, differential delay 1, R = 1 .. 256, no
// compensation FIR (docs/data_formats.md 4.1). Structure for I and Q:
//   4 combs at the input rate (registered, one sample of delay each), zero stuffing to R
//   outputs per input, 4 integrators at the output rate (registered), gain normalisation by
//   R^3 (perir_cic_scale), round and saturate to CS16.
// Register width 44 >= 16 + 3 x log2(256) (interpolator growth R^N / R; modular arithmetic).
//
// Tick-driven: one tick = one output sample. The core's TX path takes a sample from the
// first-word-fall-through output (out_valid/out_data/out_rd) whenever the AD9364 needs one;
// a tick moves the whole pipeline by one step. A tick that starts a new input period
// (phase 0) needs an input word; if the TX USB FIFO is empty the pipeline waits, out_valid
// drops, and perir_tx_path inserts zeros (counted as underrun inside a burst).
// Bursts: the input word with the tag (last sample of a LAST block) is followed by DRAIN zero
// input periods so the filter tail leaves; the last tail output carries the tag, so the burst
// ends in perir_tx_path after the tail. Until that output has been taken no new input is
// accepted; then the filter state is cleared and the next burst starts from zero.
// Configuration (r, s, m) is quasi-static: it may change only while the USB TX stream is
// stopped (perir_regs rejects it otherwise).

`timescale 1ns/1ps
`default_nettype none

module perir_cic_int (
  input  wire        clk,
  input  wire        rst,               // rf_rst or the TX flush
  input  wire [8:0]  r,                 // 1 .. 256
  input  wire [5:0]  s,                 // gain shift for R^3, perir_cic_gain
  input  wire [17:0] m,                 // gain mantissa

  // TX USB branch FIFO, FWFT read port: {tag, Q, I}
  input  wire        in_valid,
  input  wire [32:0] in_data,
  output wire        in_rd,

  // to perir_core usb_tx_* (FWFT)
  output reg         out_valid,
  output wire [32:0] out_data,
  input  wire        out_rd
);
  localparam integer W     = 44;
  localparam integer SL    = 4;         // scale pipeline length (perir_cic_scale)
  localparam integer IL    = 4;         // registered integrators
  localparam [4:0]   DRAIN = 5'd10;     // zero input periods after the tag: 4 combs + 4 + margin

  // ---------------------------------------------------------------- control
  reg [8:0] ph;                         // output index inside the current input period
  reg       draining, hold;
  reg [4:0] dcnt;

  wire need_in  = (ph == 9'd0) & ~draining & ~hold;
  wire can_step = ~need_in | in_valid;
  wire tick     = can_step & (~out_valid | out_rd);
  wire take_in  = tick & need_in;
  assign in_rd  = take_in;

  wire tag_in   = take_in & in_data[32];
  wire tag_tick = tick & draining & (dcnt == 5'd0) & (ph == 9'd0);    // the last tail output

  // ---------------------------------------------------------------- datapath
  wire [W-1:0] xi = take_in ? {{(W-16){in_data[15]}}, in_data[15:0]}  : {W{1'b0}};
  wire [W-1:0] xq = take_in ? {{(W-16){in_data[31]}}, in_data[31:16]} : {W{1'b0}};
  wire         p0 = (ph == 9'd0);

  reg [W-1:0] ci1, ci2, ci3, ci4, cq1, cq2, cq3, cq4;      // comb outputs
  reg [W-1:0] hi1, hi2, hi3, hi4, hq1, hq2, hq3, hq4;      // comb history
  reg [W-1:0] ji1, ji2, ji3, ji4, jq1, jq2, jq3, jq4;      // integrators
  wire [W-1:0] zi = p0 ? ci4 : {W{1'b0}};                  // zero stuffing
  wire [W-1:0] zq = p0 ? cq4 : {W{1'b0}};

  // valid / tag flags travelling with the samples: integrators, then the scale pipeline
  reg [IL+SL-1:0] vpipe, tpipe;
  reg             burst;               // inside a burst (from its first input to its tag)

  // state is cleared when the tagged output is taken
  wire clear = out_rd & out_valid & tpipe[IL+SL-1];

  always @(posedge clk)
    if (rst | clear) begin
      ph <= 9'd0; draining <= 1'b0; hold <= 1'b0; dcnt <= 5'd0; burst <= 1'b0;
      ci1 <= 0; ci2 <= 0; ci3 <= 0; ci4 <= 0; cq1 <= 0; cq2 <= 0; cq3 <= 0; cq4 <= 0;
      hi1 <= 0; hi2 <= 0; hi3 <= 0; hi4 <= 0; hq1 <= 0; hq2 <= 0; hq3 <= 0; hq4 <= 0;
      ji1 <= 0; ji2 <= 0; ji3 <= 0; ji4 <= 0; jq1 <= 0; jq2 <= 0; jq3 <= 0; jq4 <= 0;
      vpipe <= 0; tpipe <= 0;
    end else if (tick) begin
      ph <= (ph == r - 9'd1) ? 9'd0 : ph + 9'd1;

      // combs at the input rate: one step at the start of each input period
      if (p0) begin
        ci1 <= xi - hi1;   hi1 <= xi;    cq1 <= xq - hq1;   hq1 <= xq;
        ci2 <= ci1 - hi2;  hi2 <= ci1;   cq2 <= cq1 - hq2;  hq2 <= cq1;
        ci3 <= ci2 - hi3;  hi3 <= ci2;   cq3 <= cq2 - hq3;  hq3 <= cq2;
        ci4 <= ci3 - hi4;  hi4 <= ci3;   cq4 <= cq3 - hq4;  hq4 <= cq3;
      end

      // integrators at the output rate
      ji1 <= ji1 + zi;   ji2 <= ji2 + ji1;   ji3 <= ji3 + ji2;   ji4 <= ji4 + ji3;
      jq1 <= jq1 + zq;   jq2 <= jq2 + jq1;   jq3 <= jq3 + jq2;   jq4 <= jq4 + jq3;

      if (take_in) burst <= ~in_data[32];
      if (tag_in) begin draining <= 1'b1; dcnt <= DRAIN; end
      else if (draining & p0 & (dcnt != 5'd0)) dcnt <= dcnt - 5'd1;
      if (tag_tick) begin draining <= 1'b0; hold <= 1'b1; end

      vpipe <= {vpipe[IL+SL-2:0], (take_in | burst | draining) & ~hold};
      tpipe <= {tpipe[IL+SL-2:0], tag_tick};
    end

  // ---------------------------------------------------------------- gain and output
  wire [15:0] yi, yq;
  perir_cic_scale #(.W(W)) u_si (.clk(clk), .en(tick), .v(ji4), .s(s), .m(m), .y(yi));
  perir_cic_scale #(.W(W)) u_sq (.clk(clk), .en(tick), .v(jq4), .s(s), .m(m), .y(yq));

  always @(posedge clk)
    if (rst | clear)     out_valid <= 1'b0;
    else if (tick)       out_valid <= vpipe[IL+SL-2];   // the flag that moves into the last slot
    else if (out_rd)     out_valid <= 1'b0;

  assign out_data = {tpipe[IL+SL-1], yq, yi};
endmodule

`default_nettype wire

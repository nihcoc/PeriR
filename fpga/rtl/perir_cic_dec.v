// PeriR - USB RX CIC decimator (Verilog-2001), rf_clk domain.
//
// Owner decision Q43 (2026-11-08): 4-stage CIC, differential delay 1, R = 1 .. 256, no
// compensation FIR (docs/data_formats.md 4.1). Structure for I and Q:
//   4 integrators at the input rate (registered between stages, so each adds one sample of
//   delay), keep every R-th output, 4 combs at the output rate (one per cycle, pipelined),
//   gain normalisation by R^4 (perir_cic_scale), round and saturate to CS16.
// Register width 48 = 16 + 4 x log2(256) (Hogenauer: modular arithmetic, no overflow at the
// output). The registered integrators give z^-1/(1 - z^-1) per stage and the combs (1 - z^-1),
// so R = 1 is the identity delayed by 4 samples (gain 1). The passband droops towards the output Nyquist
// frequency (sinc^4); the host library reports the output rate and does not claim a flat
// passband.
// in_end (end of the USB stream, from perir_rx_path) leaves on out_end after the samples
// already decimated, so the end marker follows them; then the filter state is cleared and
// the next stream starts from zero. A partial group of fewer than R input samples at the end
// produces no output. Configuration (r, s, m) is quasi-static: it may change only while the
// USB RX stream is stopped (perir_regs rejects it otherwise).

`timescale 1ns/1ps
`default_nettype none

module perir_cic_dec (
  input  wire        clk,
  input  wire        rst,               // rf_rst or the RX flush
  input  wire [8:0]  r,                 // 1 .. 256
  input  wire [5:0]  s,                 // gain shift, perir_cic_gain
  input  wire [17:0] m,                 // gain mantissa

  input  wire        in_valid,
  input  wire [31:0] in_data,           // CS16 {Q, I}
  input  wire        in_end,

  output wire        out_valid,
  output wire [31:0] out_data,
  output wire        out_end
);
  localparam integer W = 48;
  localparam integer L = 4 + 4;         // comb stages + scale pipeline after the decimation register

  wire [W-1:0] xi = {{(W-16){in_data[15]}}, in_data[15:0]};
  wire [W-1:0] xq = {{(W-16){in_data[31]}}, in_data[31:16]};

  // ---------------------------------------------------------------- integrators
  reg [W-1:0] ii1, ii2, ii3, ii4, iq1, iq2, iq3, iq4;
  reg [8:0]   cnt;
  reg         dv;                       // decimated sample valid
  reg [W-1:0] di, dq;

  always @(posedge clk)
    if (rst | in_end) begin
      ii1 <= 0; ii2 <= 0; ii3 <= 0; ii4 <= 0;
      iq1 <= 0; iq2 <= 0; iq3 <= 0; iq4 <= 0;
      cnt <= 9'd0; dv <= 1'b0;
      di <= 0; dq <= 0;
    end else begin
      dv <= 1'b0;
      if (in_valid) begin
        ii1 <= ii1 + xi;  ii2 <= ii2 + ii1;  ii3 <= ii3 + ii2;  ii4 <= ii4 + ii3;
        iq1 <= iq1 + xq;  iq2 <= iq2 + iq1;  iq3 <= iq3 + iq2;  iq4 <= iq4 + iq3;
        if (cnt == r - 9'd1) begin
          cnt <= 9'd0;
          dv  <= 1'b1;
          di  <= ii4;
          dq  <= iq4;
        end else cnt <= cnt + 9'd1;
      end
    end

  // end marker delay: one cycle for the decimation register, then the comb/scale pipeline
  reg [L:0] endp;
  always @(posedge clk)
    if (rst) endp <= 0;
    else     endp <= {endp[L-1:0], in_end};
  assign out_end = endp[L];

  // ---------------------------------------------------------------- combs (pipelined)
  reg [W-1:0] ci [0:3], cq [0:3], hi [0:3], hq [0:3];
  reg [3:0]   cv;
  integer k;
  always @(posedge clk)
    if (rst) begin
      cv <= 4'd0;
      for (k = 0; k < 4; k = k + 1) begin ci[k] <= 0; cq[k] <= 0; hi[k] <= 0; hq[k] <= 0; end
    end else begin
      cv <= {cv[2:0], dv};
      if (dv)    begin ci[0] <= di - hi[0];       hi[0] <= di;     cq[0] <= dq - hq[0];       hq[0] <= dq;     end
      if (cv[0]) begin ci[1] <= ci[0] - hi[1];    hi[1] <= ci[0];  cq[1] <= cq[0] - hq[1];    hq[1] <= cq[0];  end
      if (cv[1]) begin ci[2] <= ci[1] - hi[2];    hi[2] <= ci[1];  cq[2] <= cq[1] - hq[2];    hq[2] <= cq[1];  end
      if (cv[2]) begin ci[3] <= ci[2] - hi[3];    hi[3] <= ci[2];  cq[3] <= cq[2] - hq[3];    hq[3] <= cq[2];  end
      // comb history belongs to the stream that just ended
      for (k = 0; k < 4; k = k + 1)
        if (endp[k + 1]) begin hi[k] <= 0; hq[k] <= 0; end
    end

  // ---------------------------------------------------------------- gain and output
  wire [15:0] yi, yq;
  perir_cic_scale #(.W(W)) u_si (.clk(clk), .en(1'b1), .v(ci[3]), .s(s), .m(m), .y(yi));
  perir_cic_scale #(.W(W)) u_sq (.clk(clk), .en(1'b1), .v(cq[3]), .s(s), .m(m), .y(yq));

  reg [3:0] sv;
  always @(posedge clk)
    if (rst) sv <= 4'd0;
    else     sv <= {sv[2:0], cv[3]};
  assign out_valid = sv[3];
  assign out_data  = {yq, yi};
endmodule

`default_nettype wire

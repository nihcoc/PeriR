// PeriR - CIC gain normalisation (Verilog-2001), rf_clk domain.
//
// y = round(v / P) for the CIC gain P (R^4 for the decimator, R^3 for the interpolator),
// computed as y = round(v * m / 2^(s + 16)) with s = floor(log2 P) and m = round(2^(s+16) / P)
// (2^15 < m <= 2^16, from perir_cic_gain). Since |v| < 2^15 * P < 2^(s+16), u = v * 2^8 / 2^s
// fits 25 signed bits, so one DSP48 multiply (25 x 18) does the scaling:
//   stage 1  t = (v << 8) >>> 8*s[5:3]     (coarse shift)
//   stage 2  u = t >>> s[2:0]               (fine shift, 25 bits kept)
//   stage 3  p = u * m                      (43 bits)
//   stage 4  y = sat16((p + 2^23) >>> 24)   (round half up, saturate)
// Every stage advances on en (tick-driven pipeline, latency 4 en cycles).

`timescale 1ns/1ps
`default_nettype none

module perir_cic_scale #(
  parameter integer W = 48              // input width (two's complement)
) (
  input  wire          clk,
  input  wire          en,
  input  wire [W-1:0]  v,
  input  wire [5:0]    s,
  input  wire [17:0]   m,
  output reg  [15:0]   y
);
  localparam integer TW = W + 8;

  reg  signed [TW-1:0] t;
  reg  signed [24:0]   u;
  reg  signed [42:0]   p;
  wire signed [TW-1:0] v8 = {v, 8'd0};
  wire signed [TW-1:0] tf = t >>> s[2:0];
  wire signed [42:0]   pr = p + 43'sd8388608;     // + 2^23
  wire signed [18:0]   q  = pr[42:24];

  always @(posedge clk)
    if (en) begin
      t <= v8 >>> {s[5:3], 3'b000};
      u <= tf[24:0];
      p <= u * $signed({1'b0, m});
      if (q > 19'sd32767)       y <= 16'h7FFF;
      else if (q < -19'sd32768) y <= 16'h8000;
      else                      y <= q[15:0];
    end

  wire unused_tf = &{1'b0, tf[TW-1:25], pr[23:0]};
endmodule

`default_nettype wire

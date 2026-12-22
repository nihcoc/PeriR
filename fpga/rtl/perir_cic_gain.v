// PeriR - CIC gain constants (Verilog-2001), sys_clk domain.
//
// For the rate ratio R (USB_RX_DECIM or USB_TX_INTERP, 1 .. 256) computes the constants of
// perir_cic_scale for the CIC gain P = R^N (N = 4 for the decimator, 3 for the interpolator):
//   s = floor(log2 P),  m = round(2^(s+16) / P)    (2^15 < m <= 2^16)
// so the filters normalise their gain exactly without a host-supplied value. P is built by
// repeated multiplication and m by a restoring division (about 60 cycles); the computation
// restarts whenever R changes, and ready is low meanwhile. R only changes while the matching
// stream is stopped (perir_regs), so the result is stable before the stream starts.

`timescale 1ns/1ps
`default_nettype none

module perir_cic_gain #(
  parameter integer N = 4
) (
  input  wire        clk,
  input  wire        rst,
  input  wire [15:0] r,
  output reg  [5:0]  s,
  output reg  [17:0] m,
  output reg         ready
);
  localparam [2:0] S_START = 3'd0, S_POW = 3'd1, S_LOG = 3'd2, S_DIV = 3'd3, S_DONE = 3'd4;
  reg [2:0]  state;
  reg [15:0] r_cur;
  reg [2:0]  k;
  reg [32:0] p;                         // up to 256^4 = 2^32
  reg [5:0]  sh;
  reg [5:0]  i;                         // division bit index, 49 .. 0
  reg [32:0] rem;
  reg [49:0] q;

  // most significant set bit of p
  function [5:0] msb33;
    input [32:0] x;
    integer j;
    begin
      msb33 = 6'd0;
      for (j = 0; j < 33; j = j + 1)
        if (x[j]) msb33 = j[5:0];
    end
  endfunction

  wire [41:0] p_mul  = p * r_cur[8:0];
  wire [33:0] rem_sh = {rem[32:0], (i == sh + 6'd17)};    // numerator 2^(s+17), one bit at a time
  wire [33:0] rem_sub = rem_sh - {1'b0, p};
  wire [49:0] q_rnd  = q + 50'd1;
  wire unused = &{1'b0, p_mul[41:33], r_cur[15:9], q_rnd[49:19], q_rnd[0], rem_sh[33], rem_sub[33]};

  always @(posedge clk)
    if (rst) begin
      state <= S_START; r_cur <= 16'd1; k <= 3'd0; p <= 33'd1; sh <= 6'd0; i <= 6'd0;
      rem <= 33'd0; q <= 50'd0; s <= 6'd0; m <= 18'd65536; ready <= 1'b0;
    end else begin
      if (r != r_cur) begin
        r_cur <= r; ready <= 1'b0; state <= S_START;
      end else case (state)
        S_START: begin p <= 33'd1; k <= 3'd0; state <= S_POW; end
        S_POW:
          if (k == N[2:0]) state <= S_LOG;
          else begin p <= p_mul[32:0]; k <= k + 3'd1; end
        S_LOG: begin
          sh <= msb33(p); rem <= 33'd0; q <= 50'd0; i <= 6'd49; state <= S_DIV;
        end
        S_DIV: begin
          if (rem_sh >= {1'b0, p}) begin rem <= rem_sub[32:0]; q[i] <= 1'b1; end
          else rem <= rem_sh[32:0];
          if (i == 6'd0) state <= S_DONE;
          else i <= i - 6'd1;
        end
        S_DONE: begin
          s <= sh;
          m <= q_rnd[18:1];             // round(q / 2), q = floor(2^(s+17) / P)
          ready <= 1'b1;
        end
        default: state <= S_START;
      endcase
    end
endmodule

`default_nettype wire

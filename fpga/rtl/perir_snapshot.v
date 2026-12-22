// PeriR - free-running snapshot of a multi-bit value into another clock domain.
//
// The source domain keeps publishing its value: whenever the previous copy has been
// acknowledged it captures the value and flips a request toggle; the destination
// captures on the toggle and flips the acknowledge back. Nothing in the destination
// ever waits for the source, so when the source clock stops (AD9364 in reset or
// retuning, PCIe link down) `dst_value` simply keeps the last copy and `dst_fresh`
// tells the reader whether copies are still arriving (Q51; docs/architecture.md
// section 4, CDC rules). Multi-bit data is held stable for the whole crossing, so no
// bus bit is synchronised on its own.

`timescale 1ns/1ps
`default_nettype none

module perir_snapshot #(
  parameter WIDTH = 32,
  parameter STALE_CYCLES = 100000   // dst cycles without a new copy before dst_fresh drops (1 ms at 100 MHz)
) (
  input  wire             src_clk,
  input  wire [WIDTH-1:0] src_value,

  input  wire             dst_clk,
  input  wire             dst_rst,
  output reg  [WIDTH-1:0] dst_value,
  output reg              dst_fresh
);
  reg             req_tgl = 1'b0;     // source domain
  reg [WIDTH-1:0] hold = {WIDTH{1'b0}};
  reg             ack_tgl = 1'b0;     // destination domain
  wire            ack_tgl_s;
  wire            req_tgl_d;

  // source side

  perir_sync #(.WIDTH(1)) u_ack_sync (.clk(src_clk), .d(ack_tgl), .q(ack_tgl_s));

  always @(posedge src_clk)
    if (ack_tgl_s == req_tgl) begin
      hold    <= src_value;
      req_tgl <= ~req_tgl;
    end

  // destination side
  perir_sync #(.WIDTH(1)) u_req_sync (.clk(dst_clk), .d(req_tgl), .q(req_tgl_d));

  function integer clog2;
    input integer v;
    integer i;
    begin
      clog2 = 0;
      for (i = v - 1; i > 0; i = i >> 1) clog2 = clog2 + 1;
    end
  endfunction

  localparam CW = clog2(STALE_CYCLES + 1);
  reg [CW-1:0] age;

  always @(posedge dst_clk)
    if (dst_rst) begin
      dst_value <= {WIDTH{1'b0}};
      dst_fresh <= 1'b0;
      ack_tgl   <= req_tgl_d;
      age       <= {CW{1'b0}};
    end else if (req_tgl_d != ack_tgl) begin
      dst_value <= hold;              // stable since the toggle was raised
      ack_tgl   <= req_tgl_d;
      dst_fresh <= 1'b1;
      age       <= {CW{1'b0}};
    end else if (age == STALE_CYCLES) begin
      dst_fresh <= 1'b0;
    end else begin
      age <= age + 1'b1;
    end
endmodule

`default_nettype wire

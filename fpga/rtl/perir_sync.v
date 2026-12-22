// PeriR - clock-domain-crossing helpers (Verilog-2001).
//
// perir_sync        : two-flop synchroniser for single-bit level signals.
// perir_pulse_sync  : single-cycle pulse from one domain to another (toggle based).
// perir_flush_sync  : perir_pulse_sync whose output stays high for four dst cycles.
// perir_rst_sync    : asynchronous-assert, synchronous-release reset (active-high out).
// perir_rst_leaf    : registered copy of a perir_rst_sync output for one region of the chip.
//
// Cell names deliberately avoid the patterns used by ADI's generic constraint files
// (*rst_sync*, *xfer*), so those constraints never attach to PeriR logic.
// docs/fpga-design.md section 6, docs/architecture.md section 4 (CDC rules).

`timescale 1ns/1ps
`default_nettype none

module perir_sync #(
  parameter WIDTH = 1,               // independent single-bit levels only, never a bus value
  parameter [WIDTH-1:0] INIT = {WIDTH{1'b0}}
) (
  input  wire             clk,
  input  wire [WIDTH-1:0] d,
  output wire [WIDTH-1:0] q
);
  (* ASYNC_REG = "TRUE" *) reg [WIDTH-1:0] cdc_m1 = INIT;
  (* ASYNC_REG = "TRUE" *) reg [WIDTH-1:0] cdc_m2 = INIT;

  always @(posedge clk) begin
    cdc_m1 <= d;
    cdc_m2 <= cdc_m1;
  end

  assign q = cdc_m2;
endmodule

module perir_pulse_sync (
  input  wire src_clk,
  input  wire src_pulse,             // one src_clk cycle; pulses closer than ~3 dst cycles merge
  input  wire dst_clk,
  output wire dst_pulse
);
  reg src_tgl = 1'b0;
  always @(posedge src_clk)
    if (src_pulse) src_tgl <= ~src_tgl;

  wire dst_tgl;
  perir_sync #(.WIDTH(1)) u_sync (.clk(dst_clk), .d(src_tgl), .q(dst_tgl));

  reg dst_tgl_d = 1'b0;
  always @(posedge dst_clk) dst_tgl_d <= dst_tgl;

  assign dst_pulse = dst_tgl ^ dst_tgl_d;
endmodule

// A flush raised in the src cycle that also clears a stream enable reaches dst together with
// that enable or one cycle after it. Four cycles cover the end-of-stream marker, which leaves
// the RX path up to two cycles after the enable falls, so no marker is left behind in the FIFO.
module perir_flush_sync (
  input  wire src_clk,
  input  wire src_pulse,
  input  wire dst_clk,
  output wire dst_flush
);
  wire      pulse;
  reg [2:0] hold = 3'b000;
  perir_pulse_sync u_pulse (.src_clk(src_clk), .src_pulse(src_pulse), .dst_clk(dst_clk), .dst_pulse(pulse));
  always @(posedge dst_clk) hold <= {hold[1:0], pulse};
  assign dst_flush = pulse | (|hold);
endmodule

module perir_rst_sync (
  input  wire clk,
  input  wire arst,                  // asynchronous, active high
  output wire rst                    // synchronous release to clk, active high
);
  (* ASYNC_REG = "TRUE" *) reg [2:0] rst_chain = 3'b111;

  always @(posedge clk or posedge arst)
    if (arst) rst_chain <= 3'b111;
    else      rst_chain <= {rst_chain[1:0], 1'b0};

  assign rst = rst_chain[2];
endmodule

// One copy per region keeps the fanout and the length of a large reset net down. arst is the
// arst of the perir_rst_sync that drives rst_in, so every copy still asserts without a clock.
// When arst falls rst_in is still high for at least two cycles, so the flop does not change on
// that edge; all copies then release in the same cycle, one after rst_in. Instantiate with
// DONT_TOUCH, or synthesis merges the copies.
module perir_rst_leaf (
  input  wire clk,
  input  wire arst,                  // asynchronous, active high
  input  wire rst_in,                // synchronous to clk
  output wire rst
);
  reg rst_leaf = 1'b1;

  always @(posedge clk or posedge arst)
    if (arst) rst_leaf <= 1'b1;
    else      rst_leaf <= rst_in;

  assign rst = rst_leaf;
endmodule

`default_nettype wire

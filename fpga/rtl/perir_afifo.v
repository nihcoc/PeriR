// PeriR - asynchronous FIFO (Verilog-2001), Gray-coded pointers, first-word-fall-through.
//
// Used for every multi-bit clock crossing of sample data (docs/architecture.md section 4).
// Sample paths use WIDTH = 33: bit 32 is the tag (RX gap marker, TX end of burst).
// Depth is 2**AW words. The memory is read synchronously, so Vivado maps it to block RAM
// for large depths. rd_data/rd_valid present the oldest word; rd_en pops it (only while
// rd_valid is high).
// Resets: wr_rst and rd_rst are synchronous to their own clocks, and either one resets the
// whole FIFO. Each is registered (wr_rst_q, rd_rst_q) and that register resets its own side
// and, through a perir_rst_sync (asynchronous assertion, synchronous release), the other side.
// The other side therefore enters reset no later than this side clears its pointer. That is
// enough for a reset that starts on the write side: the reader leaves reset after the writer.
// For a reset that starts on the read side the write pointer is cleared only at the next wr_clk
// edge, which can be many rd_clk cycles away. So the reader also stays in reset until a toggle
// (rst_tgl) has made the round trip through wr_clk (two flops there, two back), by which time
// the write pointer has been cleared. A read-side reset that arrives during a round trip starts
// another one. The reader therefore never sees a write pointer from before a reset, also when
// the two resets arrive cycles apart (a flush) or only one side resets (rf_clk restart, PCIe
// link reset). While wr_clk is stopped the reader stays in reset and the FIFO reads empty.
// The pointer synchronisers are cleared with their own side, so stale pointers cannot survive
// a reset either. Words written while the write side is in reset are discarded.
// Pointer crossings carry ASYNC_REG and are constrained in fpga/constraints/perir_timing.xdc
// (cells *afifo_*gray_m1*); the reset chains by the rst_chain PRE false path.

`timescale 1ns/1ps
`default_nettype none

module perir_afifo #(
  parameter WIDTH = 33,
  parameter AW    = 10
) (
  input  wire             wr_clk,
  input  wire             wr_rst,
  input  wire             wr_en,
  input  wire [WIDTH-1:0] wr_data,
  output reg              wr_full,
  output wire [AW:0]      wr_level,

  input  wire             rd_clk,
  input  wire             rd_rst,
  input  wire             rd_en,
  output reg  [WIDTH-1:0] rd_data,
  output reg              rd_valid,
  output wire [AW:0]      rd_level
);
  reg [WIDTH-1:0] mem [0:(1<<AW)-1];

  function [AW:0] bin2gray;
    input [AW:0] b;
    bin2gray = b ^ (b >> 1);
  endfunction

  function [AW:0] gray2bin;
    input [AW:0] g;
    integer i;
    begin
      gray2bin[AW] = g[AW];
      for (i = AW - 1; i >= 0; i = i - 1)
        gray2bin[i] = gray2bin[i+1] ^ g[i];
    end
  endfunction

  // ---------------------------------------------------------------- resets
  reg  wr_rst_q = 1'b1;
  reg  rd_rst_q = 1'b1;
  wire rd_rst_w, wr_rst_r;   // the other side's reset, in this side's clock

  always @(posedge wr_clk) wr_rst_q <= wr_rst;
  always @(posedge rd_clk) rd_rst_q <= rd_rst;

  perir_rst_sync u_r2w_rst (.clk(wr_clk), .arst(rd_rst_q), .rst(rd_rst_w));
  perir_rst_sync u_w2r_rst (.clk(rd_clk), .arst(wr_rst_q), .rst(wr_rst_r));

  // round trip of a read-side reset through wr_clk
  reg  rst_tgl  = 1'b0;
  reg  rst_pend = 1'b1;
  wire tgl_wr, tgl_rd;
  perir_sync #(.WIDTH(1)) u_tgl_wr (.clk(wr_clk), .d(rst_tgl), .q(tgl_wr));
  perir_sync #(.WIDTH(1)) u_tgl_rd (.clk(rd_clk), .d(tgl_wr),  .q(tgl_rd));
  wire tgl_busy = (rst_tgl != tgl_rd);

  always @(posedge rd_clk)
    if (rd_rst_q) rst_pend <= 1'b1;
    else if (rst_pend & ~tgl_busy) begin
      rst_pend <= 1'b0;
      rst_tgl  <= ~rst_tgl;
    end

  wire wr_rst_all = wr_rst_q | rd_rst_w;
  wire rd_rst_all = rd_rst_q | rst_pend | tgl_busy | wr_rst_r;

  // ---------------------------------------------------------------- write side
  reg  [AW:0] wbin  = {(AW+1){1'b0}};
  reg  [AW:0] wgray = {(AW+1){1'b0}};
  (* ASYNC_REG = "TRUE" *) reg [AW:0] afifo_rgray_m1 = {(AW+1){1'b0}};
  (* ASYNC_REG = "TRUE" *) reg [AW:0] afifo_rgray_m2 = {(AW+1){1'b0}};

  wire        wr_push    = wr_en & ~wr_full & ~wr_rst_all;
  wire [AW:0] wbin_next  = wbin + {{AW{1'b0}}, wr_push};
  wire [AW:0] wgray_next = bin2gray(wbin_next);
  // full: write pointer one lap ahead of the synchronised read pointer
  wire        full_next  = (wgray_next == {~afifo_rgray_m2[AW:AW-1], afifo_rgray_m2[AW-2:0]});

  always @(posedge wr_clk)
    if (wr_rst_all) begin
      afifo_rgray_m1 <= {(AW+1){1'b0}};
      afifo_rgray_m2 <= {(AW+1){1'b0}};
    end else begin
      afifo_rgray_m1 <= rgray;
      afifo_rgray_m2 <= afifo_rgray_m1;
    end

  always @(posedge wr_clk)
    if (wr_rst_all) begin
      wbin    <= {(AW+1){1'b0}};
      wgray   <= {(AW+1){1'b0}};
      wr_full <= 1'b0;
    end else begin
      wbin    <= wbin_next;
      wgray   <= wgray_next;
      wr_full <= full_next;
    end

  always @(posedge wr_clk)
    if (wr_push) mem[wbin[AW-1:0]] <= wr_data;

  assign wr_level = wbin - gray2bin(afifo_rgray_m2);

  // ----------------------------------------------------------------- read side
  reg  [AW:0] rbin  = {(AW+1){1'b0}};
  reg  [AW:0] rgray = {(AW+1){1'b0}};
  (* ASYNC_REG = "TRUE" *) reg [AW:0] afifo_wgray_m1 = {(AW+1){1'b0}};
  (* ASYNC_REG = "TRUE" *) reg [AW:0] afifo_wgray_m2 = {(AW+1){1'b0}};

  always @(posedge rd_clk)
    if (rd_rst_all) begin
      afifo_wgray_m1 <= {(AW+1){1'b0}};
      afifo_wgray_m2 <= {(AW+1){1'b0}};
    end else begin
      afifo_wgray_m1 <= wgray;
      afifo_wgray_m2 <= afifo_wgray_m1;
    end

  wire ram_empty = (rgray == afifo_wgray_m2);
  wire fetch     = ~ram_empty & (~rd_valid | rd_en) & ~rd_rst_all;   // refill the output register

  always @(posedge rd_clk)
    if (fetch) rd_data <= mem[rbin[AW-1:0]];

  // rd_rst itself is included, so rd_valid is low from the next cycle on and a reader that
  // restarts on the same flush pulse does not take one more old word
  always @(posedge rd_clk)
    if (rd_rst_all | rd_rst) begin
      rbin     <= {(AW+1){1'b0}};
      rgray    <= {(AW+1){1'b0}};
      rd_valid <= 1'b0;
    end else begin
      if (fetch) begin
        rbin  <= rbin + 1'b1;
        rgray <= bin2gray(rbin + 1'b1);
      end
      if (fetch)       rd_valid <= 1'b1;
      else if (rd_en)  rd_valid <= 1'b0;
    end

  assign rd_level = (gray2bin(afifo_wgray_m2) - rbin) + {{AW{1'b0}}, rd_valid};
endmodule

`default_nettype wire

// PeriR - single-clock FIFO (Verilog-2001), first-word-fall-through, 2**AW words.
// Used for the SPI command and response FIFOs (docs/register_map.md section 5).

`timescale 1ns/1ps
`default_nettype none

module perir_sfifo #(
  parameter WIDTH = 32,
  parameter AW    = 8
) (
  input  wire             clk,
  input  wire             rst,          // synchronous; empties the FIFO
  input  wire             wr_en,
  input  wire [WIDTH-1:0] wr_data,
  output wire             full,
  input  wire             rd_en,        // pops rd_data; only while valid
  output reg  [WIDTH-1:0] rd_data,
  output reg              valid,
  output wire [AW:0]      level         // words held, including the output register
);
  reg [WIDTH-1:0] mem [0:(1<<AW)-1];
  reg [AW:0] wptr = {(AW+1){1'b0}};
  reg [AW:0] rptr = {(AW+1){1'b0}};

  wire [AW:0] ram_count = wptr - rptr;
  wire        ram_empty = (ram_count == {(AW+1){1'b0}});
  // the output register counts as one entry, so the RAM may hold 2**AW - 1 words
  assign full  = (level == (1 << AW));
  assign level = ram_count + {{AW{1'b0}}, valid};

  wire push  = wr_en & ~full;
  wire fetch = ~ram_empty & (~valid | rd_en);

  always @(posedge clk)
    if (push) mem[wptr[AW-1:0]] <= wr_data;

  always @(posedge clk)
    if (fetch) rd_data <= mem[rptr[AW-1:0]];

  always @(posedge clk)
    if (rst) begin
      wptr  <= {(AW+1){1'b0}};
      rptr  <= {(AW+1){1'b0}};
      valid <= 1'b0;
    end else begin
      if (push)  wptr <= wptr + 1'b1;
      if (fetch) rptr <= rptr + 1'b1;
      if (fetch)      valid <= 1'b1;
      else if (rd_en) valid <= 1'b0;
    end
endmodule

`default_nettype wire

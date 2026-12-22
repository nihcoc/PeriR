// PeriR - TX sample path (Verilog-2001), rf_clk domain.
//
// Answers each dac_valid_i0 request of the ADI core from the selected TX FIFO (first-word-
// fall-through, 33 bits: bit 32 marks the last sample of a burst). docs/architecture.md 3.2:
//   DISABLED (TX_EN = 0, flush or reset): zero samples, the FIFO is drained. Draining stops
//            the moment TX_EN is seen high: everything queued before that was drained while
//            TX was off, and blocks the host queues after enabling must not be discarded
//            (TX_EN reaches rf_clk a few cycles after the host side starts accepting data).
//            A forced stop (owner lost, STREAM_RESET) also flushes the FIFOs themselves
//            (perir_regs), so nothing queued by the old owner is left for the next stream;
//   IDLE     (before the first sample, or after a LAST block drained): zero samples, nothing counted;
//   BURST    (first sample of a block until the end-of-burst tag): an empty FIFO is an underrun,
//            a zero sample is sent and counted. Old data is never repeated.
// The ADI TX core uses the 12 MSBs of each 16-bit component (data_formats.md 1.1), so the
// host's CS16 words go out unshifted: dac_data_i0 = word[15:0], dac_data_q0 = word[31:16].

`timescale 1ns/1ps
`default_nettype none

module perir_tx_path (
  input  wire        clk,               // rf_clk
  input  wire        rst,

  input  wire        tx_en,             // synchronised to rf_clk
  input  wire        flush,             // pulse in rf_clk (TX_FLUSH, STREAM_RESET)
  input  wire        counter_clear,     // pulse in rf_clk

  // selected TX FIFO read port (FWFT)
  input  wire        fifo_valid,
  input  wire [32:0] fifo_data,
  output wire        fifo_rd,

  // ADI axi_ad9361 channel 0
  input  wire        dac_valid_i0,
  output reg  [15:0] dac_data_i0,
  output reg  [15:0] dac_data_q0,

  // status
  output reg  [63:0] underrun,          // zero samples inserted during bursts
  output reg         underrun_evt,      // one cycle per underrun sample
  output wire        running            // a burst is in progress
);
  localparam [1:0] S_DISABLED = 2'd0, S_IDLE = 2'd1, S_BURST = 2'd2;
  reg [1:0] state;

  wire draining = ~tx_en | flush;
  wire take     = dac_valid_i0 & fifo_valid & ~draining & (state != S_DISABLED);

  assign fifo_rd = take | (draining & fifo_valid);
  assign running = (state == S_BURST);

  always @(posedge clk)
    if (rst) begin
      state        <= S_DISABLED;
      dac_data_i0  <= 16'd0;
      dac_data_q0  <= 16'd0;
      underrun     <= 64'd0;
      underrun_evt <= 1'b0;
    end else begin
      underrun_evt <= 1'b0;
      if (counter_clear) underrun <= 64'd0;

      if (!tx_en || flush) begin
        state       <= S_DISABLED;
        dac_data_i0 <= 16'd0;
        dac_data_q0 <= 16'd0;
      end else begin
        case (state)
          S_DISABLED: state <= S_IDLE;     // left-over data was drained while TX_EN was low
          S_IDLE:
            if (dac_valid_i0) begin
              if (fifo_valid) begin
                dac_data_i0 <= fifo_data[15:0];
                dac_data_q0 <= fifo_data[31:16];
                state       <= fifo_data[32] ? S_IDLE : S_BURST;
              end else begin
                dac_data_i0 <= 16'd0;
                dac_data_q0 <= 16'd0;
              end
            end
          S_BURST:
            if (dac_valid_i0) begin
              if (fifo_valid) begin
                dac_data_i0 <= fifo_data[15:0];
                dac_data_q0 <= fifo_data[31:16];
                if (fifo_data[32]) state <= S_IDLE;
              end else begin
                dac_data_i0  <= 16'd0;
                dac_data_q0  <= 16'd0;
                underrun_evt <= 1'b1;
                if (!counter_clear) underrun <= underrun + 1'b1;
              end
            end
          default: state <= S_DISABLED;
        endcase
      end
    end
endmodule

`default_nettype wire

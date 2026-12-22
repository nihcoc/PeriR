// PeriR - TX block parser for the XDMA H2C stream (Verilog-2001), pcie_clk domain.
//
// Takes 4096-byte blocks (docs/data_formats.md 2.2-2.3) from H2C channel 0 as AXI4-Stream
// packets of 64-bit beats (beat layout as in perir_rx_block) and writes their samples into
// the TX PCIe branch FIFO (33 bits: bit 32 marks the last sample of a LAST block, which ends
// the burst in perir_tx_path).
//   * Header check: MAGIC, BLK_VER = 1, FMT = CS16 (CS8 is USB only), NSAMP <= 1016. A bad
//     header counts TX_BAD_BLOCK and the packet is discarded up to tlast, so no sample of it
//     reaches the DAC. RSVD and SAMPLE_IDX are ignored.
//   * SEQ: a block whose SEQ is not the previous good block's SEQ + 1 counts TX_SEQ_GAPS
//     (not checked on the first block after a reset or on a block flagged FIRST); the stream
//     continues.
//   * The NSAMP samples are written in order; padding beats are consumed and dropped. A LAST
//     block with NSAMP = 0 writes one tagged zero sample so the burst still ends.
//   * A packet that ends (tlast) before NSAMP samples counts TX_BAD_BLOCK; the samples
//     already written stay in the FIFO.
//   * tready is held low while TX is not enabled for PCIe (STRM_CTRL.TX_EN with TX_SRC =
//     PCIe), so the H2C engine keeps the host's blocks until the owner enables TX.
// Rate: one sample per cycle at most, two cycles per beat plus one to accept it, i.e. about
// 83 MS/s at 125 MHz, above the 61.44 MS/s AD9364 maximum.

`timescale 1ns/1ps
`default_nettype none
`include "perir_regs.vh"

module perir_tx_block (
  input  wire        clk,
  input  wire        rst,
  input  wire        flush,             // TX flush pulse: restart at the next packet, keep the counters
  input  wire        counter_clear,     // pulse: zero the three counters
  input  wire        tx_en_async,       // STRM_CTRL.TX_EN & TX_SRC == PCIe (sys_clk level)

  // XDMA H2C channel 0
  input  wire [63:0] s_tdata,
  input  wire [7:0]  s_tkeep,
  input  wire        s_tlast,
  input  wire        s_tvalid,
  output wire        s_tready,

  // TX PCIe branch FIFO write port
  output wire        fifo_wr,           // same-cycle write: the decision sees the current full flag
  output wire [32:0] fifo_data,
  input  wire        fifo_full,

  output reg  [31:0] blocks,            // TX_BLOCKS: good headers
  output reg  [31:0] bad_blocks,        // TX_BAD_BLOCK
  output reg  [31:0] seq_gaps           // TX_SEQ_GAPS
);
  localparam [31:0] NOM_W    = `PERIR_PCIE_BLOCK_SAMPLES;
  localparam [31:0] MAGIC    = `PERIR_BLOCK_MAGIC;
  localparam [31:0] VER_W    = `PERIR_BLOCK_VERSION;
  localparam [31:0] F_FIRST_W = `PERIR_BLK_FLAG_FIRST;
  localparam [31:0] F_LAST_W  = `PERIR_BLK_FLAG_LAST;
  localparam [31:0] FMT_W    = `PERIR_BLK_FMT_CS16;

  wire unused_keep = &{1'b0, s_tkeep};   // 4096-byte descriptors: tkeep is always all ones

  wire tx_en;
  perir_sync #(.WIDTH(1)) u_en_sync (.clk(clk), .d(tx_en_async), .q(tx_en));

  localparam [1:0] S_HDR = 2'd0, S_DATA = 2'd1, S_SKIP = 2'd2, S_MARK = 2'd3;
  reg  [1:0]  state;
  reg  [1:0]  hbeat;                    // header beat 0..3
  reg  [31:0] h_seq;                    // SEQ of the block being parsed
  reg         h_first, h_last;
  reg  [10:0] h_nsamp;
  reg         h_ok0;                    // beat 0 checks passed
  reg  [10:0] rem;                      // samples still to write
  reg         seq_valid;
  reg  [31:0] seq_expect;

  // beat buffer in S_DATA: holds one beat, written out as two samples
  reg  [63:0] bbuf;
  reg  [1:0]  bphase;                   // 0 empty, 1 low sample next, 2 high sample next
  reg         blast;                    // the buffered beat carried tlast

  assign s_tready = tx_en & ((state == S_HDR) | (state == S_SKIP) | ((state == S_DATA) & (bphase == 2'd0)));
  wire acc = s_tvalid & s_tready;

  // a flush in the middle of a packet skips the rest of it, so its samples are not read as the
  // header of the next block
  reg  in_pkt;
  wire in_pkt_next = acc ? ~s_tlast : in_pkt;
  always @(posedge clk) in_pkt <= rst ? 1'b0 : in_pkt_next;

  wire [7:0]  b0_ver   = s_tdata[39:32];
  wire [7:0]  b0_flags = s_tdata[47:40];
  wire [15:0] b0_fmt   = s_tdata[63:48];
  wire        b0_ok    = (s_tdata[31:0] == MAGIC) & (b0_ver == VER_W[7:0]) & (b0_fmt == FMT_W[15:0]);
  wire [31:0] b1_seq   = s_tdata[31:0];
  wire [31:0] b1_nsamp = s_tdata[63:32];
  wire        b1_ok    = (b1_nsamp <= NOM_W);

  wire        out_go   = (state == S_DATA) & (bphase != 2'd0) & ~fifo_full;
  wire [31:0] out_smp  = (bphase == 2'd1) ? bbuf[31:0] : bbuf[63:32];
  wire        out_lastsmp = (rem == 11'd1);
  wire        mark_go  = (state == S_MARK) & ~fifo_full;

  assign fifo_wr   = out_go | mark_go;
  assign fifo_data = mark_go ? {1'b1, 32'd0} : {h_last & out_lastsmp, out_smp};

  // counter events
  wire hdr_end  = (state == S_HDR) & acc & ~s_tlast & (hbeat == 2'd3);
  wire cnt_good = hdr_end & h_ok0;
  wire cnt_bad  = ((state == S_HDR) & acc & s_tlast) | (hdr_end & ~h_ok0) |
                  (out_go & ~out_lastsmp & (bphase == 2'd2) & blast);
  wire cnt_gap  = cnt_good & seq_valid & ~h_first & (h_seq != seq_expect);

  always @(posedge clk)
    if (rst | flush) begin
      state          <= (~rst & in_pkt_next) ? S_SKIP : S_HDR;
      hbeat          <= 2'd0;
      h_seq <= 32'd0;
      h_first        <= 1'b0;
      h_last         <= 1'b0;
      h_nsamp        <= 11'd0;
      h_ok0          <= 1'b0;
      rem            <= 11'd0;
      seq_valid      <= 1'b0;
      seq_expect     <= 32'd0;
      bbuf           <= 64'd0;
      bphase         <= 2'd0;
      blast          <= 1'b0;
    end else begin
      case (state)
        S_HDR:
          if (acc) begin
            hbeat <= hbeat + 2'd1;
            case (hbeat)
              2'd0: begin
                h_ok0   <= b0_ok;
                h_first <= (b0_flags & F_FIRST_W[7:0]) != 8'd0;
                h_last  <= (b0_flags & F_LAST_W[7:0]) != 8'd0;
              end
              2'd1: begin
                h_seq <= b1_seq;
                h_nsamp        <= b1_nsamp[10:0];
                h_ok0          <= h_ok0 & b1_ok;
              end
              default: ;
            endcase
            if (s_tlast) begin
              // a packet shorter than the header (cnt_bad)
              hbeat      <= 2'd0;
            end else if (hbeat == 2'd3) begin
              hbeat <= 2'd0;
              if (!h_ok0) begin
                state      <= S_SKIP;
              end else begin
                seq_valid  <= 1'b1;
                seq_expect <= h_seq + 32'd1;
                rem    <= h_nsamp;
                bphase <= 2'd0;
                if (h_nsamp == 11'd0) begin
                  state <= h_last ? S_MARK : S_SKIP;
                end else begin
                  state <= S_DATA;
                end
              end
            end
          end

        S_DATA: begin
          if (acc) begin
            bbuf   <= s_tdata;
            blast  <= s_tlast;
            bphase <= 2'd1;
          end
          if (out_go) begin
            rem       <= rem - 11'd1;
            if (out_lastsmp) begin
              bphase <= 2'd0;
              state  <= blast ? S_HDR : S_SKIP;
            end else if (bphase == 2'd1) begin
              bphase <= 2'd2;
            end else begin
              bphase <= 2'd0;
              if (blast) state <= S_HDR;    // packet ended before NSAMP samples (cnt_bad)
            end
          end
        end

        S_SKIP:
          if (acc & s_tlast) state <= S_HDR;

        S_MARK:   // LAST block without samples: one tagged zero sample, then the padding
          if (mark_go) state <= S_SKIP;

      endcase
    end

  // ---------------------------------------------------------------- counters
  always @(posedge clk)
    if (rst | counter_clear) begin
      blocks     <= 32'd0;
      bad_blocks <= 32'd0;
      seq_gaps   <= 32'd0;
    end else if (~flush) begin
      if (cnt_good) blocks     <= blocks + 32'd1;
      if (cnt_bad)  bad_blocks <= bad_blocks + 32'd1;
      if (cnt_gap)  seq_gaps   <= seq_gaps + 32'd1;
    end
endmodule

`default_nettype wire

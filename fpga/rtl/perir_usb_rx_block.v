// PeriR - USB RX block builder (Verilog-2001), sys_clk domain.
//
// Reads 33-bit words from the RX USB branch FIFO (FWFT; samples after the CIC decimator, gap
// and end markers from perir_gap_writer) and builds the payload of RX_DATA frames: the 32-byte
// block header (docs/data_formats.md 2.2) followed by NSAMP samples, no padding. Block rules
// are those of perir_rx_block (PCIe):
//   * a block closes after USB_BLOCK_SAMPLES samples;
//   * a gap marker closes the current block early (PARTIAL); the next block has DISCONT and
//     SAMPLE_IDX advanced by the gap;
//   * the end marker closes the final block with LAST (header-only when empty); the next
//     sample starts a new stream (SEQ and SAMPLE_IDX 0, FIRST).
// Formats: CS16 (4 bytes {Q, I}) or CS8 (2 bytes I, Q; CS16 / 256 rounded half to even and
// saturated to -128..127, data_formats.md 1.2). Samples are written into a ping-pong buffer
// (2 x 2 KiB, byte lanes); the header is written into the bank when the block closes, so its
// fields are known. perir_usb_tx_frame reads a full bank byte by byte (blk_raddr/blk_rdata,
// one cycle latency) and acknowledges it. rst drops everything. flush drops the samples and
// closed blocks too, except a bank the sender is reading at that moment (blk_busy): that bank
// stays the sender's until its blk_ack and the fill side continues in the other bank, so the
// read and write bank order stays in step and no bank is refilled while it is being sent.
// blocks (part of RX_BLOCKS) is cleared by rst or counter_clear.

`timescale 1ns/1ps
`default_nettype none
`include "perir_regs.vh"

module perir_usb_rx_block (
  input  wire        clk,
  input  wire        rst,
  input  wire        flush,
  input  wire        counter_clear,
  input  wire [15:0] block_samples,     // USB_BLOCK_SAMPLES (stable while RX runs)
  input  wire        cs8,               // USB_FORMAT.CS8

  // RX USB branch FIFO, FWFT read port
  input  wire [32:0] fifo_data,
  input  wire        fifo_valid,
  output wire        fifo_rd,

  // to perir_usb_tx_frame
  output wire        blk_req,
  output wire [11:0] blk_len,           // payload bytes: 32 + NSAMP x bytes per sample
  output wire        blk_last,
  input  wire [10:0] blk_raddr,
  output wire [7:0]  blk_rdata,
  input  wire        blk_ack,
  input  wire        blk_busy,          // the sender has taken bank rbank and not yet acked it

  output reg  [31:0] blocks
);
  localparam [31:0] MAGIC     = `PERIR_BLOCK_MAGIC;
  localparam [31:0] VER_W     = `PERIR_BLOCK_VERSION;
  localparam [31:0] F_DISC_W  = `PERIR_BLK_FLAG_DISCONT;
  localparam [31:0] F_FIRST_W = `PERIR_BLK_FLAG_FIRST;
  localparam [31:0] F_LAST_W  = `PERIR_BLK_FLAG_LAST;
  localparam [31:0] F_PART_W  = `PERIR_BLK_FLAG_PARTIAL;
  localparam [7:0]  F_DISC = F_DISC_W[7:0], F_FIRST = F_FIRST_W[7:0], F_LAST = F_LAST_W[7:0], F_PART = F_PART_W[7:0];

  // ---------------------------------------------------------------- CS8 conversion
  function [7:0] to_cs8;                // round half to even, saturate
    input [15:0] x;
    reg   [8:0]  q;
    begin
      q = {x[15], x[15:8]};
      if (x[7:0] > 8'h80 || (x[7:0] == 8'h80 && x[8])) q = q + 9'd1;
      if (q[8] == 1'b0 && q[7] == 1'b1) to_cs8 = 8'h7F;     // +128 after rounding
      else                              to_cs8 = q[7:0];
    end
  endfunction

  // ---------------------------------------------------------------- buffer (2 banks x 512 words)
  reg [31:0] mem [0:1023];
  reg        mem_we;
  reg [9:0]  mem_wa;
  reg [3:0]  mem_be;
  reg [31:0] mem_wd;
  always @(posedge clk)
    if (mem_we) begin
      if (mem_be[0]) mem[mem_wa][7:0]   <= mem_wd[7:0];
      if (mem_be[1]) mem[mem_wa][15:8]  <= mem_wd[15:8];
      if (mem_be[2]) mem[mem_wa][23:16] <= mem_wd[23:16];
      if (mem_be[3]) mem[mem_wa][31:24] <= mem_wd[31:24];
    end

  // ---------------------------------------------------------------- fill side
  reg        wbank;
  reg        rbank;                     // bank perir_usb_tx_frame reads (read side below)
  reg [10:0] wcount;
  reg [1:0]  bank_full;
  reg        closing;                   // writing the header of the closed block
  reg [2:0]  hcnt;

  reg        first_pend, disc_pend;
  reg [63:0] sample_idx;
  reg [31:0] seq;
  reg        cur_first, cur_disc;
  reg [63:0] cur_idx;

  // closed-block fields
  reg [7:0]  h_flags;
  reg [10:0] h_nsamp;
  reg [31:0] h_seq;
  reg [63:0] h_idx;
  reg [11:0] meta_len [0:1];
  reg        meta_last [0:1];

  wire [32:0] w      = fifo_data;
  wire is_tag        = w[32];
  wire is_end        = is_tag & (w[31:0] == 32'd0);
  wire is_gap        = is_tag & ~is_end;

  assign fifo_rd     = fifo_valid & ~bank_full[wbank] & ~closing;
  wire take          = fifo_rd;
  wire take_smp      = take & ~is_tag;

  wire        empty_blk = (wcount == 11'd0);
  wire        blk_first = empty_blk ? first_pend : cur_first;
  wire        blk_disc  = empty_blk ? disc_pend  : cur_disc;
  wire [63:0] blk_idx   = empty_blk ? sample_idx : cur_idx;

  wire [10:0] nom        = block_samples[10:0];
  wire        close_full = take_smp & (wcount == nom - 11'd1);
  wire        close_gap  = take & is_gap & ~empty_blk;
  wire        close_end  = take & is_end;
  wire        close      = close_full | close_gap | close_end;
  wire [10:0] close_n    = close_full ? nom : wcount;

  wire unused_cfg = &{1'b0, block_samples[15:11]};

  // sample position in the bank (word 8 is the first sample)
  wire [8:0] smp_word = cs8 ? (9'd8 + wcount[9:1]) : (9'd8 + wcount[8:0]);
  wire [7:0] i8 = to_cs8(w[15:0]);
  wire [7:0] q8 = to_cs8(w[31:16]);

  always @(posedge clk) begin
    mem_we <= 1'b0;
    if (rst | flush) begin
      if (rst) begin
        wbank <= 1'b0; bank_full <= 2'b00;
      end else if (blk_busy & ~blk_ack) begin
        bank_full <= rbank ? 2'b10 : 2'b01;  // kept for the sender, freed by its blk_ack
        wbank     <= ~rbank;
      end else begin
        bank_full <= 2'b00;
        wbank     <= rbank ^ blk_ack;          // = rbank after this edge
      end
      wcount <= 11'd0; closing <= 1'b0; hcnt <= 3'd0;
      first_pend <= 1'b1; disc_pend <= 1'b0; sample_idx <= 64'd0; seq <= 32'd0;
      cur_first <= 1'b0; cur_disc <= 1'b0; cur_idx <= 64'd0;
      h_flags <= 8'd0; h_nsamp <= 11'd0; h_seq <= 32'd0; h_idx <= 64'd0;
    end else begin
      if (blk_ack) bank_full[rbank] <= 1'b0;

      if (take_smp) begin
        mem_we <= 1'b1;
        mem_wa <= {wbank, smp_word};
        if (cs8) begin
          mem_be <= wcount[0] ? 4'b1100 : 4'b0011;
          mem_wd <= {q8, i8, q8, i8};
        end else begin
          mem_be <= 4'b1111;
          mem_wd <= w[31:0];
        end
        if (empty_blk) begin
          cur_first <= first_pend; cur_disc <= disc_pend; cur_idx <= sample_idx;
          first_pend <= 1'b0; disc_pend <= 1'b0;
        end
        sample_idx <= sample_idx + 64'd1;
        wcount     <= wcount + 11'd1;
      end

      if (take & is_gap) begin
        sample_idx <= sample_idx + {32'd0, w[31:0]};
        disc_pend  <= 1'b1;
      end

      if (close) begin
        h_flags <= (blk_first ? F_FIRST : 8'd0) | (blk_disc ? F_DISC : 8'd0) |
                   (close_end ? F_LAST : 8'd0) | ((close_n != nom) ? F_PART : 8'd0);
        h_nsamp <= close_n;
        h_seq   <= seq;
        h_idx   <= blk_idx;
        seq     <= seq + 32'd1;
        closing <= 1'b1;
        hcnt    <= 3'd0;
      end

      if (close_end) begin
        first_pend <= 1'b1; disc_pend <= 1'b0; sample_idx <= 64'd0; seq <= 32'd0;
      end

      // header words 0..7, then hand the bank over
      if (closing) begin
        mem_we <= 1'b1;
        mem_wa <= {wbank, 6'd0, hcnt};
        mem_be <= 4'b1111;
        case (hcnt)
          3'd0: mem_wd <= MAGIC;
          3'd1: mem_wd <= {cs8 ? 16'd1 : 16'd0, h_flags, VER_W[7:0]};
          3'd2: mem_wd <= h_seq;
          3'd3: mem_wd <= {21'd0, h_nsamp};
          3'd4: mem_wd <= h_idx[31:0];
          3'd5: mem_wd <= h_idx[63:32];
          default: mem_wd <= 32'd0;
        endcase
        hcnt <= hcnt + 3'd1;
        if (hcnt == 3'd7) begin
          closing           <= 1'b0;
          bank_full[wbank]  <= 1'b1;
          meta_len[wbank]   <= 12'd32 + (cs8 ? {h_nsamp, 1'b0} : {h_nsamp[9:0], 2'b00});
          meta_last[wbank]  <= h_flags[2];
          wbank             <= ~wbank;
          wcount            <= 11'd0;
        end
      end
    end
  end

  // ---------------------------------------------------------------- read side
  reg [31:0] rword;
  reg [1:0]  rsel;
  always @(posedge clk) begin
    rword <= mem[{rbank, blk_raddr[10:2]}];
    rsel  <= blk_raddr[1:0];
  end
  assign blk_rdata = rword[{rsel, 3'b000} +: 8];
  assign blk_req   = bank_full[rbank];
  assign blk_len   = meta_len[rbank];
  assign blk_last  = meta_last[rbank];

  always @(posedge clk)
    if (rst)          rbank <= 1'b0;
    else if (blk_ack) rbank <= ~rbank;

  always @(posedge clk)
    if (rst | counter_clear) blocks <= 32'd0;
    else if (blk_ack)        blocks <= blocks + 32'd1;
endmodule

`default_nettype wire

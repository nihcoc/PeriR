// PeriR - RX block builder for the XDMA C2H stream (Verilog-2001), pcie_clk domain.
//
// Reads 33-bit words from the RX PCIe branch FIFO (first-word-fall-through) and sends
// 4096-byte blocks (docs/data_formats.md 2.2-2.3) as AXI4-Stream packets of 512 64-bit beats:
//   beat 0      MAGIC "PRBK" [31:0], BLK_VER [39:32], FLAGS [47:40], FMT (0 = CS16) [63:48]
//   beat 1      SEQ [31:0], NSAMP [63:32]
//   beat 2      SAMPLE_IDX
//   beat 3      reserved, 0
//   beat 4+j    sample 2j [31:0], sample 2j+1 [63:32]; samples at or beyond NSAMP are sent as 0
// tlast on beat 511, tkeep all ones (PG195 C2H stream rules).
//
// FIFO words: bit 32 = 0 is a CS16 sample {Q, I}; bit 32 = 1 with a non-zero count is a gap
// marker (that many samples were dropped); bit 32 = 1 with count 0 is the end-of-stream marker
// (perir_gap_writer). Samples are collected in a ping-pong buffer, so the header is written
// after the block's content is known:
//   * a block closes after PCIE_BLOCK_SAMPLES samples;
//   * a gap marker closes the current block early (PARTIAL) and the next block carries DISCONT
//     with SAMPLE_IDX advanced by the gap (one header can only describe contiguous samples);
//   * the end marker closes the final block with LAST (PARTIAL when short); with no samples
//     pending it produces a header-only LAST block (NSAMP = 0). The next sample starts a new
//     stream: SEQ and SAMPLE_IDX restart at 0 and FIRST is set.
// rst (pcie_rst) drops everything. flush (the RX flush pulse) drops every buffered sample and
// starts a new stream, except that a packet already on the stream is sent to its end: AXI4-Stream
// does not allow tvalid to drop without a handshake, and a packet without tlast would shift the
// block boundaries of the next stream. If only its first beat was on the bus it is sent with
// NSAMP = 0; otherwise its header is already out. libperir skips such a left-over block, because
// it has no FIRST flag or no samples. RX_BLOCKS is cleared by rst and counter_clear.

`timescale 1ns/1ps
`default_nettype none
`include "perir_regs.vh"

module perir_rx_block (
  input  wire        clk,
  input  wire        rst,
  input  wire        flush,
  input  wire        counter_clear,

  // RX PCIe branch FIFO, FWFT read port
  input  wire [32:0] fifo_data,
  input  wire        fifo_valid,
  output wire        fifo_rd,

  // XDMA C2H channel 0
  output wire [63:0] m_tdata,
  output wire [7:0]  m_tkeep,
  output wire        m_tlast,
  output wire        m_tvalid,
  input  wire        m_tready,

  output reg  [31:0] blocks             // blocks handed to the DMA (RX_BLOCKS)
);
  localparam [31:0] NOM_W     = `PERIR_PCIE_BLOCK_SAMPLES;
  localparam [9:0]  NOM       = NOM_W[9:0];          // 1016
  localparam [31:0] MAGIC     = `PERIR_BLOCK_MAGIC;
  localparam [31:0] VER_W     = `PERIR_BLOCK_VERSION;
  localparam [31:0] F_DISC_W  = `PERIR_BLK_FLAG_DISCONT;
  localparam [31:0] F_FIRST_W = `PERIR_BLK_FLAG_FIRST;
  localparam [31:0] F_LAST_W  = `PERIR_BLK_FLAG_LAST;
  localparam [31:0] F_PART_W  = `PERIR_BLK_FLAG_PARTIAL;
  localparam [7:0]  F_DISC    = F_DISC_W[7:0];
  localparam [7:0]  F_FIRST   = F_FIRST_W[7:0];
  localparam [7:0]  F_LAST    = F_LAST_W[7:0];
  localparam [7:0]  F_PART    = F_PART_W[7:0];

  // ---------------------------------------------------------------- block buffer
  // 2 banks x 508 x 64 bit; written 32 bits at a time, read 64 bits per beat.
  reg [63:0] mem [0:1023];

  reg        wbank;
  reg  [9:0] wcount;              // samples in the bank being filled
  reg  [1:0] bank_full;

  wire [32:0] w   = fifo_data;
  wire is_tag     = w[32];
  wire is_end     = is_tag & (w[31:0] == 32'd0);
  wire is_gap     = is_tag & ~is_end;

  assign fifo_rd  = fifo_valid & ~bank_full[wbank];
  wire take       = fifo_rd;
  wire take_smp   = take & ~is_tag;

  wire [9:0] waddr = {wbank, wcount[9:1]};
  always @(posedge clk) begin
    if (take_smp & ~wcount[0]) mem[waddr][31:0]  <= w[31:0];
    if (take_smp &  wcount[0]) mem[waddr][63:32] <= w[31:0];
  end

  // ---------------------------------------------------------------- stream state (fill side)
  reg        first_pend;          // the next block is the first of a stream
  reg        disc_pend;           // samples were lost before the next block
  reg [63:0] sample_idx;          // index of the next sample
  reg [31:0] seq;                 // SEQ of the next block

  // fields of the block being filled, captured with its first sample
  reg        cur_first, cur_disc;
  reg [63:0] cur_idx;

  // closed blocks waiting to be sent
  reg  [7:0] meta_flags [0:1];
  reg  [9:0] meta_nsamp [0:1];
  reg [31:0] meta_seq   [0:1];
  reg [63:0] meta_idx   [0:1];

  wire        empty_blk   = (wcount == 10'd0);
  // the first sample's fields, or the current state for a block closed with no sample yet
  wire        blk_first   = empty_blk ? first_pend : cur_first;
  wire        blk_disc    = empty_blk ? disc_pend  : cur_disc;
  wire [63:0] blk_idx     = empty_blk ? sample_idx : cur_idx;

  wire close_full = take_smp & (wcount == NOM - 10'd1);
  wire close_gap  = take & is_gap & ~empty_blk;
  wire close_end  = take & is_end;
  wire close      = close_full | close_gap | close_end;
  wire [9:0] close_n = close_full ? NOM : wcount;

  // drain side (declared here because the fill side clears bank_full through it)
  reg        sending;
  reg        rbank;
  reg  [8:0] beat;
  reg        cut;                 // flushed before beat 1 was presented: send NSAMP = 0
  wire       advance = sending & m_tready;
  wire       done    = advance & (beat == 9'd511);

  wire keep       = sending & ~done;          // a flush lets this packet finish from bank rbank

  always @(posedge clk)
    if (rst | flush) begin
      if (rst) begin
        wbank     <= 1'b0;
        bank_full <= 2'b00;
      end else begin
        wbank     <= rbank ^ sending;         // the bank not being sent, or the next one to send
        bank_full <= !keep ? 2'b00 : rbank ? 2'b10 : 2'b01;
      end
      wcount     <= 10'd0;
      first_pend <= 1'b1;
      disc_pend  <= 1'b0;
      sample_idx <= 64'd0;
      seq        <= 32'd0;
      cur_first  <= 1'b0;
      cur_disc   <= 1'b0;
      cur_idx    <= 64'd0;
    end else begin
      if (done) bank_full[rbank] <= 1'b0;

      if (take_smp) begin
        if (empty_blk) begin
          cur_first  <= first_pend;
          cur_disc   <= disc_pend;
          cur_idx    <= sample_idx;
          first_pend <= 1'b0;
          disc_pend  <= 1'b0;
        end
        sample_idx <= sample_idx + 64'd1;
        wcount     <= wcount + 10'd1;
      end

      if (take & is_gap) begin
        sample_idx <= sample_idx + {32'd0, w[31:0]};
        disc_pend  <= 1'b1;
      end

      if (close) begin
        meta_flags[wbank] <= (blk_first ? F_FIRST : 8'd0) | (blk_disc ? F_DISC : 8'd0) |
                             (close_end ? F_LAST : 8'd0) | ((close_n != NOM) ? F_PART : 8'd0);
        meta_nsamp[wbank] <= close_n;
        meta_seq[wbank]   <= seq;
        meta_idx[wbank]   <= blk_idx;
        bank_full[wbank]  <= 1'b1;
        wbank             <= ~wbank;
        wcount            <= 10'd0;
        seq               <= seq + 32'd1;
        // on close_gap the gap fields set above already belong to the next block
      end

      if (close_end) begin
        first_pend <= 1'b1;
        disc_pend  <= 1'b0;
        sample_idx <= 64'd0;
        seq        <= 32'd0;
      end
    end

  // ---------------------------------------------------------------- drain side
  // Sample beats come from the buffer with one cycle of read latency: the read for beat b+1
  // is issued on the edge that advances to b+1, so rdata always belongs to the current beat.
  reg  [63:0] rdata;
  wire [8:0]  beat_next = beat + 9'd1;
  wire [8:0]  rd_j      = beat_next - 9'd4;           // sample-pair index of the next beat

  always @(posedge clk)
    if (advance) rdata <= mem[{rbank, rd_j}];

  always @(posedge clk)
    if (rst | counter_clear) blocks <= 32'd0;
    else if (done)           blocks <= blocks + 32'd1;

  always @(posedge clk)
    if (rst) begin
      sending <= 1'b0;
      cut     <= 1'b0;
      rbank   <= 1'b0;
      beat    <= 9'd0;
    end else begin
      if (flush & sending & (beat == 9'd0)) cut <= 1'b1;
      else if (done)                         cut <= 1'b0;
      if (!sending) begin
        if (bank_full[rbank] & ~flush) begin
          sending <= 1'b1;
          beat    <= 9'd0;
        end
      end else if (advance) begin
        beat <= beat_next;
        if (beat == 9'd511) begin
          sending <= 1'b0;
          rbank   <= ~rbank;
        end
      end
    end

  wire [7:0]  o_flags = meta_flags[rbank];
  wire [9:0]  o_nsamp = cut ? 10'd0 : meta_nsamp[rbank];
  wire [8:0]  j       = beat - 9'd4;
  wire        lo_ok   = ({j, 1'b0} < o_nsamp);
  wire        hi_ok   = ({j, 1'b1} < o_nsamp);

  reg [63:0] tdata;
  always @(*)
    case (beat)
      9'd0:    tdata = {16'd0, o_flags, VER_W[7:0], MAGIC};
      9'd1:    tdata = {22'd0, o_nsamp, meta_seq[rbank]};
      9'd2:    tdata = meta_idx[rbank];
      9'd3:    tdata = 64'd0;
      default: tdata = {hi_ok ? rdata[63:32] : 32'd0, lo_ok ? rdata[31:0] : 32'd0};
    endcase

  assign m_tdata  = tdata;
  assign m_tkeep  = 8'hFF;
  assign m_tlast  = (beat == 9'd511);
  assign m_tvalid = sending;
endmodule

`default_nettype wire

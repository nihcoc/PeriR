// PeriR - USB TX block unpacker (Verilog-2001), sys_clk domain.
//
// Takes each held TX_DATA frame from perir_usb_rx_frame (payload already PCRC-checked) and
// writes its samples into the TX USB branch FIFO as 33-bit words {tag, Q, I}. The payload is
// one stream block (docs/data_formats.md 2.2). Checks, as perir_tx_block does for PCIe:
// MAGIC, BLK_VER = 1, FMT = USB_FORMAT (0 CS16, 1 CS8), NSAMP <= the USB block limit and
// 32 + NSAMP x bytes-per-sample <= LEN. A failing block counts as TX_BAD_BLOCK and no sample
// of it is written. Also counted as bad (and dropped, never stalled): a TX_DATA frame with
// PVER != 1, or one that arrives while TX is not enabled with TX_SRC = USB, because a stalled
// frame would block the commands queued behind it on the same byte stream.
// SEQ gaps (SEQ != previous + 1 on a block without FIRST) are counted (TX_SEQ_GAPS). The last
// sample of a LAST block carries the tag (ends the burst in perir_tx_path); a LAST block with
// NSAMP = 0 writes one tagged zero sample (as the PCIe path). CS8 samples are expanded to
// CS16 by x256. When the FIFO is full the unpacker waits, so the parser holds the frame and
// the FT245 read stops (TX flow control, data_formats.md 3.6).

`timescale 1ns/1ps
`default_nettype none
`include "perir_regs.vh"

module perir_usb_tx_block (
  input  wire        clk,
  input  wire        rst,
  input  wire        flush,
  input  wire        counter_clear,
  input  wire        cs8,               // USB_FORMAT.CS8
  input  wire        tx_active,         // STRM_CTRL.TX_EN and TX_SRC = USB

  // held frame from perir_usb_rx_frame
  input  wire        frm_valid,
  input  wire [7:0]  frm_pver,
  input  wire [7:0]  frm_type,
  input  wire [11:0] frm_len,
  output reg  [10:0] pl_raddr,
  input  wire [7:0]  pl_rdata,
  output reg         frm_done,

  // TX USB branch FIFO write port
  output reg         fifo_wr,
  output reg  [32:0] fifo_data,
  input  wire        fifo_full,

  output reg  [31:0] blocks,
  output reg  [31:0] bad_blocks,
  output reg  [31:0] seq_gaps
);
  localparam [31:0] T_TXD_W = `PERIR_USB_TYPE_TX_DATA, PV_W = `PERIR_USB_PROTO_VERSION;
  localparam [31:0] MAGIC = `PERIR_BLOCK_MAGIC, VER_W = `PERIR_BLOCK_VERSION;
  localparam [31:0] F_FIRST_W = `PERIR_BLK_FLAG_FIRST, F_LAST_W = `PERIR_BLK_FLAG_LAST;
  localparam [7:0]  T_TXD = T_TXD_W[7:0];

  localparam [2:0] S_IDLE = 3'd0, S_HDR = 3'd1, S_CHECK = 3'd2, S_SMP = 3'd3, S_PUSH = 3'd4,
                   S_DONE = 3'd5;
  reg [2:0]  state;
  reg [5:0]  hb;                        // header byte counter (address phase)
  reg [255:0] hdr;
  reg [10:0] smp, nsamp;
  reg [2:0]  sb;                        // sample byte counter
  reg [31:0] sw;                        // sample bytes, little-endian
  reg        last, seq_valid;
  reg [31:0] seq_expect;

  wire [31:0] h_magic = hdr[31:0];
  wire [7:0]  h_ver   = hdr[39:32];
  wire [7:0]  h_flags = hdr[47:40];
  wire [15:0] h_fmt   = hdr[63:48];
  wire [31:0] h_seq   = hdr[95:64];
  wire [31:0] h_nsamp = hdr[127:96];
  wire unused_hdr = &{1'b0, hdr[255:128], h_flags[7:3], h_flags[0]};

  wire [31:0] nmax     = cs8 ? 32'd1008 : 32'd504;
  wire [12:0] need     = 13'd32 + (cs8 ? {1'b0, h_nsamp[10:0], 1'b0} : {h_nsamp[10:0], 2'b00});
  wire        hdr_ok   = (h_magic == MAGIC) & (h_ver == VER_W[7:0]) &
                         (h_fmt == (cs8 ? 16'd1 : 16'd0)) & (h_nsamp <= nmax) &
                         (need <= {1'b0, frm_len});
  wire        h_first  = h_flags[1];
  wire        h_last   = h_flags[2];
  wire unused_f = &{1'b0, F_FIRST_W, F_LAST_W};

  // frm_valid is still high in the cycle of our own frm_done (the parser releases the frame
  // on the next edge), so that cycle must not start the same frame again
  wire is_txd = frm_valid & ~frm_done & (frm_type == T_TXD);

  // CS16 word from the sample bytes: CS16 {Q, I} as sent; CS8 {Q8, 0, I8, 0}
  wire [31:0] smp16 = cs8 ? {sw[31:24], 8'h00, sw[23:16], 8'h00} : sw;

  wire srst = rst | flush;

  always @(posedge clk)
    if (srst) begin
      state <= S_IDLE; hb <= 6'd0; hdr <= 256'd0; smp <= 11'd0; nsamp <= 11'd0; sb <= 3'd0;
      sw <= 32'd0; last <= 1'b0; pl_raddr <= 11'd0; frm_done <= 1'b0;
      fifo_wr <= 1'b0; fifo_data <= 33'd0;
    end else begin
      frm_done <= 1'b0;
      fifo_wr  <= 1'b0;
      case (state)
        S_IDLE:
          if (is_txd) begin
            if (frm_pver != PV_W[7:0] || !tx_active || frm_len < 12'd32) begin
              state <= S_DONE;
            end else begin
              pl_raddr <= 11'd0; hb <= 6'd0; state <= S_HDR;
            end
          end

        // header bytes 0..31; the byte addressed in cycle n arrives in cycle n+1
        S_HDR: begin
          hb <= hb + 6'd1;
          if (hb != 6'd0) hdr <= {pl_rdata, hdr[255:8]};
          if (hb < 6'd31) pl_raddr <= pl_raddr + 11'd1;
          if (hb == 6'd32) state <= S_CHECK;
        end

        S_CHECK:
          if (!hdr_ok) state <= S_DONE;
          else begin
            nsamp <= h_nsamp[10:0];
            last  <= h_last;
            smp   <= 11'd0;
            sb    <= 3'd0;
            pl_raddr <= 11'd32;
            state <= S_SMP;
          end

        // read one sample (2 or 4 bytes)
        S_SMP:
          if (smp == nsamp) begin
            if (nsamp == 11'd0 && last) begin
              sw <= 32'd0; state <= S_PUSH;          // one tagged zero sample
            end else state <= S_DONE;
          end else begin
            sb <= sb + 3'd1;
            if (sb != 3'd0) sw <= cs8 ? {pl_rdata, sw[31:24], 16'd0} : {pl_rdata, sw[31:8]};
            if (sb < (cs8 ? 3'd1 : 3'd3)) pl_raddr <= pl_raddr + 11'd1;
            if (sb == (cs8 ? 3'd2 : 3'd4)) state <= S_PUSH;
          end

        S_PUSH:
          if (!fifo_full) begin
            fifo_wr   <= 1'b1;
            fifo_data <= {last & ((smp + 11'd1 == nsamp) | (nsamp == 11'd0)), smp16};
            pl_raddr  <= pl_raddr + 11'd1;
            sb        <= 3'd0;
            if (nsamp == 11'd0) state <= S_DONE;
            else begin smp <= smp + 11'd1; state <= S_SMP; end
          end

        default: begin                                  // S_DONE
          frm_done <= 1'b1;
          state    <= S_IDLE;
        end
      endcase
    end

  // counters and SEQ tracking (good blocks only)
  wire good_blk = (state == S_CHECK) & hdr_ok;
  wire bad_blk  = ((state == S_IDLE) & is_txd & (frm_pver != PV_W[7:0] || !tx_active || frm_len < 12'd32)) |
                  ((state == S_CHECK) & ~hdr_ok);

  always @(posedge clk)
    if (rst | counter_clear) begin
      blocks <= 32'd0; bad_blocks <= 32'd0; seq_gaps <= 32'd0;
    end else begin
      if (good_blk) blocks <= blocks + 32'd1;
      if (bad_blk & ~flush) bad_blocks <= bad_blocks + 32'd1;
      if (good_blk & seq_valid & ~h_first & (h_seq != seq_expect)) seq_gaps <= seq_gaps + 32'd1;
    end

  always @(posedge clk)
    if (rst) begin
      seq_valid  <= 1'b0;
      seq_expect <= 32'd0;
    end else if (good_blk & ~flush) begin
      seq_valid  <= 1'b1;
      seq_expect <= h_seq + 32'd1;
    end
endmodule

`default_nettype wire

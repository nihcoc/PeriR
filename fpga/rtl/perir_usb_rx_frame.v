// PeriR - USB frame parser, host -> FPGA (Verilog-2001), sys_clk domain.
//
// Frame format and resynchronisation: docs/data_formats.md section 3.1. All bytes read from
// the FT245 go into a 4 KiB circular byte buffer. Pointers:
//   head  first byte of the current frame candidate (everything before it is consumed)
//   scan  next byte to examine (head <= scan <= tail)
//   tail  next free byte
// The scanner walks the candidate from head: SYNC (A5 5A), the header with HCRC
// (CRC-16/CCITT-FALSE over bytes 2..9) and LEN <= USB_MAX_PAYLOAD, then the payload and its
// PCRC. A failure at any point discards exactly one byte (head + 1) and rescans from there,
// which is the contract's rule for a bad HCRC and for a bad PCRC ("rescan from the byte after
// the header's SYNC"); the bytes are still in the buffer, so nothing is lost by the rescan.
// A good frame is held (frm_valid) with its payload in place at head + 12; the consumer reads
// it through pl_raddr/pl_rdata (one cycle latency) and pulses frm_done, then head moves past
// the frame. While a frame is held or the buffer is full, in_ready is low, the FT245 master
// stops reading and RXF# stays asserted (host write stalls, data_formats.md 3.6).
//
// Parse timeout: with a partial candidate and no new byte for timeout_ms milliseconds, the
// buffered bytes are dropped (USB_ERR_TIMEOUT). Counters are cleared by counter_clear.
// active is high for USB_ACTIVE_MS after each valid frame (STATUS.USB_ACTIVE).

`timescale 1ns/1ps
`default_nettype none
`include "perir_regs.vh"

module perir_usb_rx_frame (
  input  wire        clk,
  input  wire        rst,
  input  wire        flush,             // drop buffered bytes (USB_CTRL.FLUSH)
  input  wire        counter_clear,
  input  wire        ms_tick,
  input  wire [15:0] timeout_ms,        // USB_CTRL.PARSE_TIMEOUT_MS, 0 = off

  // bytes from perir_ft245
  input  wire        in_valid,
  input  wire [7:0]  in_data,
  output wire        in_ready,

  // held frame
  output wire        frm_valid,
  output reg  [7:0]  frm_pver,
  output reg  [7:0]  frm_type,
  output reg  [15:0] frm_opcode,
  output reg  [15:0] frm_seq,
  output reg  [11:0] frm_len,
  input  wire [10:0] pl_raddr,          // payload byte offset
  output wire [7:0]  pl_rdata,          // one cycle after pl_raddr
  input  wire        frm_done,

  // status
  output reg  [31:0] frames_rx,
  output reg  [31:0] err_hcrc,
  output reg  [31:0] err_pcrc,
  output reg  [31:0] err_resync,
  output reg  [31:0] err_timeout,
  output reg         framing_evt,       // one cycle per HCRC/PCRC error or timeout
  output wire        active
);
  localparam [31:0] SYNC0_W = `PERIR_USB_SYNC0, SYNC1_W = `PERIR_USB_SYNC1;
  localparam [31:0] MAXPL_W = `PERIR_USB_MAX_PAYLOAD, ACT_W = `PERIR_USB_ACTIVE_MS;
  localparam [7:0]  SYNC0 = SYNC0_W[7:0], SYNC1 = SYNC1_W[7:0];
  localparam [11:0] MAXPL = MAXPL_W[11:0];

  function [15:0] crc16_byte;            // CRC-16/CCITT-FALSE, poly 0x1021, MSB first
    input [15:0] c;
    input [7:0]  b;
    integer i;
    reg [15:0] x;
    begin
      x = c ^ {b, 8'h00};
      for (i = 0; i < 8; i = i + 1)
        x = x[15] ? {x[14:0], 1'b0} ^ 16'h1021 : {x[14:0], 1'b0};
      crc16_byte = x;
    end
  endfunction

  // ---------------------------------------------------------------- byte buffer
  reg  [7:0]  mem [0:4095];
  reg  [12:0] head, scan, tail;          // one wrap bit above the 12-bit address
  wire [12:0] level = tail - head;
  reg  [7:0]  rdata;

  localparam [2:0] S_SCAN = 3'd0, S_BYTE = 3'd1, S_HOLD = 3'd2;
  reg [2:0] state;

  wire [12:0] pl_addr = head + 13'd12 + {2'b00, pl_raddr};
  wire [11:0] rd_addr = (state == S_HOLD) ? pl_addr[11:0] : scan[11:0];
  wire        unused_pl = pl_addr[12];

  always @(posedge clk) begin
    if (in_valid) mem[tail[11:0]] <= in_data;
    rdata <= mem[rd_addr];
  end
  assign pl_rdata = rdata;

  assign in_ready  = (state != S_HOLD) & (level < 13'd4094);
  assign frm_valid = (state == S_HOLD);

  // ---------------------------------------------------------------- scanner
  wire [12:0] pos     = scan - head;
  wire [12:0] pl_end  = 13'd12 + {1'b0, frm_len};        // position of the PCRC low byte
  reg  [15:0] hcrc, pcrc;
  reg  [7:0]  crc_lo;
  reg         flush_pend;
  reg  [15:0] idle_ms;
  reg  [10:0] active_ms;

  wire        timeout_hit = (timeout_ms != 16'd0) & (idle_ms >= timeout_ms) &
                            (state == S_SCAN) & (scan == tail) & (scan != head);

  // one byte discarded: head + 1, rescan from there
  wire [12:0] head_p1 = head + 13'd1;

  always @(posedge clk)
    if (rst) begin
      state <= S_SCAN;
      head <= 13'd0; scan <= 13'd0; tail <= 13'd0;
      hcrc <= 16'hFFFF; pcrc <= 16'hFFFF; crc_lo <= 8'd0;
      frm_pver <= 8'd0; frm_type <= 8'd0; frm_opcode <= 16'd0; frm_seq <= 16'd0; frm_len <= 12'd0;
      flush_pend <= 1'b0;
      idle_ms <= 16'd0;
      framing_evt <= 1'b0;
    end else begin
      framing_evt <= 1'b0;
      if (in_valid) tail <= tail + 13'd1;
      if (in_valid) idle_ms <= 16'd0;
      else if (ms_tick && idle_ms != 16'hFFFF) idle_ms <= idle_ms + 16'd1;
      if (flush) flush_pend <= 1'b1;

      case (state)
        S_SCAN:
          if (flush_pend | flush) begin
            head <= tail; scan <= tail;
            flush_pend <= 1'b0;
          end else if (timeout_hit) begin
            head <= tail; scan <= tail;
            framing_evt <= 1'b1;
          end else if (scan != tail) begin
            state <= S_BYTE;                  // rdata = mem[scan] next cycle
          end

        S_BYTE: begin
          state <= S_SCAN;
          if (pos == 13'd0) begin
            if (rdata == SYNC0) scan <= scan + 13'd1;
            else begin head <= head_p1; scan <= head_p1; end
          end else if (pos == 13'd1) begin
            if (rdata == SYNC1) begin hcrc <= 16'hFFFF; scan <= scan + 13'd1; end
            else begin head <= head_p1; scan <= head_p1; end
          end else if (pos < 13'd10) begin
            hcrc <= crc16_byte(hcrc, rdata);
            case (pos[3:0])
              4'd2: frm_pver          <= rdata;
              4'd3: frm_type          <= rdata;
              4'd4: frm_opcode[7:0]   <= rdata;
              4'd5: frm_opcode[15:8]  <= rdata;
              4'd6: frm_seq[7:0]      <= rdata;
              4'd7: frm_seq[15:8]     <= rdata;
              4'd8: frm_len[7:0]      <= rdata;
              default: frm_len[11:8]  <= (rdata[7:4] == 4'd0) ? rdata[3:0] : 4'hF;  // >4095 -> bad
            endcase
            // LEN above 4095 is folded into 0xFFF so the range check below rejects it
            if (pos == 13'd9 && rdata[7:4] != 4'd0) frm_len[7:0] <= 8'hFF;
            scan <= scan + 13'd1;
          end else if (pos == 13'd10) begin
            crc_lo <= rdata;
            scan   <= scan + 13'd1;
          end else if (pos == 13'd11) begin
            if ({rdata, crc_lo} == hcrc && frm_len <= MAXPL) begin
              pcrc <= 16'hFFFF;
              scan <= scan + 13'd1;
            end else begin
              head <= head_p1; scan <= head_p1;
              framing_evt <= 1'b1;
            end
          end else if (pos < pl_end) begin
            pcrc <= crc16_byte(pcrc, rdata);
            scan <= scan + 13'd1;
          end else if (pos == pl_end) begin
            crc_lo <= rdata;
            scan   <= scan + 13'd1;
          end else begin                        // pos == pl_end + 1
            if ({rdata, crc_lo} == pcrc) begin
              scan  <= scan + 13'd1;
              state <= S_HOLD;
            end else begin
              head <= head_p1; scan <= head_p1;
              framing_evt <= 1'b1;
            end
          end
        end

        S_HOLD:
          if (frm_done) begin
            head  <= scan;
            state <= S_SCAN;
          end

        default: state <= S_SCAN;
      endcase
    end

  // ---------------------------------------------------------------- counters
  wire byte_ev  = (state == S_BYTE);
  wire bad_sync = byte_ev & (((pos == 13'd0) & (rdata != SYNC0)) | ((pos == 13'd1) & (rdata != SYNC1)));
  wire bad_hdr  = byte_ev & (pos == 13'd11) & ~({rdata, crc_lo} == hcrc && frm_len <= MAXPL);
  wire chk_pl   = byte_ev & (pos > 13'd11) & (pos == pl_end + 13'd1);
  wire bad_pl   = chk_pl & ({rdata, crc_lo} != pcrc);
  wire good     = chk_pl & ({rdata, crc_lo} == pcrc);

  always @(posedge clk)
    if (rst | counter_clear) begin
      frames_rx <= 32'd0; err_hcrc <= 32'd0; err_pcrc <= 32'd0;
      err_resync <= 32'd0; err_timeout <= 32'd0;
    end else begin
      if (good)                           frames_rx  <= frames_rx + 32'd1;
      if (bad_hdr)                        err_hcrc   <= err_hcrc + 32'd1;
      if (bad_pl)                         err_pcrc   <= err_pcrc + 32'd1;
      if (bad_sync | bad_hdr | bad_pl)    err_resync <= err_resync + 32'd1;
      if (timeout_hit & ~(flush_pend | flush)) err_timeout <= err_timeout + 32'd1;
    end

  always @(posedge clk)
    if (rst)                            active_ms <= 11'd0;
    else if (good)                      active_ms <= ACT_W[10:0];
    else if (ms_tick && active_ms != 0) active_ms <= active_ms - 11'd1;
  assign active = (active_ms != 11'd0);
endmodule

`default_nettype wire

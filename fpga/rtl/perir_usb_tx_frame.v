// PeriR - USB frame sender, FPGA -> host (Verilog-2001), sys_clk domain.
//
// Builds frames (docs/data_formats.md 3.1) byte by byte for perir_ft245:
//   A5 5A | PVER | TYPE | OPCODE | SEQ | LEN | HCRC | payload | PCRC     (integers little-endian)
// HCRC and PCRC (CRC-16/CCITT-FALSE) are computed on the fly as the bytes leave, so a
// payload is never read twice. Sources, chosen only between frames (3.6):
//   1. RSP     the response of perir_usb_cmd (SEQ and OPCODE echo the command)
//   2. EVT     0x0101 owner changed (payload: new OWNER code), 0x0100 an enabled interrupt
//              source fired while USB owns (payload: IRQ_STATUS at send time); pending
//              events are flags, so repeats merge (a lost event is not an error, 3.5)
//   3. RX_DATA one stream block from perir_usb_rx_block (SEQ: per-direction frame counter)
// After an RSP, an EVT or an RX_DATA block with LAST, SIWU is requested when siwu_en is set
// (USB_CTRL.SIWU_AFTER_RSP), so the FT2232H sends its buffer without waiting for the latency
// timer (FT2232H datasheet v2.9 SIWU description).

`timescale 1ns/1ps
`default_nettype none
`include "perir_regs.vh"

module perir_usb_tx_frame (
  input  wire        clk,
  input  wire        rst,
  input  wire        counter_clear,
  input  wire        siwu_en,

  // response from perir_usb_cmd
  input  wire        rsp_req,
  input  wire [15:0] rsp_opcode,
  input  wire [15:0] rsp_seq,
  input  wire [11:0] rsp_len,
  output wire [10:0] rsp_raddr,
  input  wire [7:0]  rsp_rdata,
  output reg         rsp_ack,

  // stream blocks from perir_usb_rx_block
  input  wire        blk_req,
  input  wire [11:0] blk_len,
  input  wire        blk_last,
  output wire [10:0] blk_raddr,
  input  wire [7:0]  blk_rdata,
  output reg         blk_ack,
  output wire        blk_busy,          // a block is taken and not yet acknowledged

  // event sources
  input  wire        irq,               // (IRQ_STATUS & IRQ_ENABLE) != 0
  input  wire [6:0]  irq_status,
  input  wire [1:0]  owner,

  // bytes to perir_ft245
  output wire        out_valid,
  output reg  [7:0]  out_data,
  input  wire        out_ready,
  output reg         siwu_req,

  output reg  [31:0] frames_tx
);
  localparam [31:0] PV_W = `PERIR_USB_PROTO_VERSION, SY0_W = `PERIR_USB_SYNC0, SY1_W = `PERIR_USB_SYNC1;
  localparam [31:0] T_RSP_W = `PERIR_USB_TYPE_RSP, T_EVT_W = `PERIR_USB_TYPE_EVT, T_RXD_W = `PERIR_USB_TYPE_RX_DATA;
  localparam [31:0] E_IRQ_W = `PERIR_USB_EVT_IRQ, E_OWN_W = `PERIR_USB_EVT_OWNER, OWN_USB_W = `PERIR_OWNER_USB;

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

  // ---------------------------------------------------------------- frame state
  localparam [1:0] SRC_RSP = 2'd0, SRC_EVT = 2'd1, SRC_BLK = 2'd2;
  localparam [1:0] S_IDLE = 2'd0, S_LOAD = 2'd1, S_EMIT = 2'd2, S_DONE = 2'd3;
  reg [1:0]  state, src;
  reg [7:0]  f_type;
  reg [15:0] f_opc, f_seq;
  reg [11:0] f_len;
  reg [31:0] f_evt;                     // EVT payload
  reg        f_last;
  reg [12:0] b;                         // byte index in the frame
  reg [15:0] hcrc, pcrc;
  reg [15:0] evt_seq, data_seq;
  reg        irq_d, evt_irq, evt_own;
  reg [1:0]  owner_d;

  wire take_rsp = (state == S_IDLE) & rsp_req;
  wire take_evt = (state == S_IDLE) & ~rsp_req & (evt_own | evt_irq);
  wire take_blk = (state == S_IDLE) & ~rsp_req & ~(evt_own | evt_irq) & blk_req;
  assign blk_busy = take_blk | ((state != S_IDLE) & (src == SRC_BLK));

  // ---------------------------------------------------------------- events
  always @(posedge clk)
    if (rst) begin
      irq_d <= 1'b0; owner_d <= 2'd0; evt_irq <= 1'b0; evt_own <= 1'b0;
    end else begin
      irq_d   <= irq;
      owner_d <= owner;
      // a new event in the cycle its flag is taken is kept (set after clear)
      if (take_evt & evt_own)                      evt_own <= 1'b0;
      else if (take_evt)                           evt_irq <= 1'b0;
      if (irq & ~irq_d & (owner == OWN_USB_W[1:0])) evt_irq <= 1'b1;
      if (owner != owner_d)                        evt_own <= 1'b1;
    end

  wire [12:0] pl_idx  = b - 13'd12;
  wire [12:0] pcrc_at = 13'd12 + {1'b0, f_len};
  assign rsp_raddr = pl_idx[10:0];
  assign blk_raddr = pl_idx[10:0];
  wire unused_idx = &{1'b0, pl_idx[12:11]};

  assign out_valid = (state == S_EMIT);

  // the byte at index b (payload bytes were addressed in S_LOAD)
  always @* begin
    case (b)
      13'd0:  out_data = SY0_W[7:0];
      13'd1:  out_data = SY1_W[7:0];
      13'd2:  out_data = PV_W[7:0];
      13'd3:  out_data = f_type;
      13'd4:  out_data = f_opc[7:0];
      13'd5:  out_data = f_opc[15:8];
      13'd6:  out_data = f_seq[7:0];
      13'd7:  out_data = f_seq[15:8];
      13'd8:  out_data = f_len[7:0];
      13'd9:  out_data = {4'd0, f_len[11:8]};
      13'd10: out_data = hcrc[7:0];
      13'd11: out_data = hcrc[15:8];
      default:
        if (b == pcrc_at)              out_data = pcrc[7:0];
        else if (b == pcrc_at + 13'd1) out_data = pcrc[15:8];
        else case (src)
          SRC_RSP: out_data = rsp_rdata;
          SRC_BLK: out_data = blk_rdata;
          default: out_data = f_evt[{pl_idx[1:0], 3'b000} +: 8];
        endcase
    endcase
  end

  wire in_payload = (b >= 13'd12) & (b < pcrc_at);

  always @(posedge clk)
    if (rst) begin
      state <= S_IDLE; src <= SRC_RSP;
      f_type <= 8'd0; f_opc <= 16'd0; f_seq <= 16'd0; f_len <= 12'd0; f_evt <= 32'd0; f_last <= 1'b0;
      b <= 13'd0; hcrc <= 16'hFFFF; pcrc <= 16'hFFFF;
      evt_seq <= 16'd0; data_seq <= 16'd0;
      rsp_ack <= 1'b0; blk_ack <= 1'b0; siwu_req <= 1'b0;
    end else begin
      rsp_ack  <= 1'b0;
      blk_ack  <= 1'b0;
      siwu_req <= 1'b0;
      case (state)
        S_IDLE: begin
          b <= 13'd0; hcrc <= 16'hFFFF; pcrc <= 16'hFFFF;
          if (take_rsp) begin
            src <= SRC_RSP; f_type <= T_RSP_W[7:0]; f_opc <= rsp_opcode; f_seq <= rsp_seq;
            f_len <= rsp_len; f_last <= 1'b0; state <= S_LOAD;
          end else if (take_evt) begin
            src <= SRC_EVT; f_type <= T_EVT_W[7:0]; f_seq <= evt_seq; f_len <= 12'd4; f_last <= 1'b0;
            evt_seq <= evt_seq + 16'd1;
            if (evt_own) begin f_opc <= E_OWN_W[15:0]; f_evt <= {30'd0, owner}; end
            else         begin f_opc <= E_IRQ_W[15:0]; f_evt <= {25'd0, irq_status}; end
            state <= S_LOAD;
          end else if (take_blk) begin
            src <= SRC_BLK; f_type <= T_RXD_W[7:0]; f_opc <= 16'd0; f_seq <= data_seq;
            f_len <= blk_len; f_last <= blk_last; data_seq <= data_seq + 16'd1;
            state <= S_LOAD;
          end
        end

        // one cycle for the payload read (address = b - 12)
        S_LOAD: state <= S_EMIT;

        S_EMIT:
          if (out_ready) begin
            if (b >= 13'd2 && b < 13'd10) hcrc <= crc16_byte(hcrc, out_data);
            if (in_payload)               pcrc <= crc16_byte(pcrc, out_data);
            if (b == pcrc_at + 13'd1) begin
              state <= S_DONE;
              if (src == SRC_RSP) rsp_ack <= 1'b1;
              if (src == SRC_BLK) blk_ack <= 1'b1;
              siwu_req <= siwu_en & ((src != SRC_BLK) | f_last);
            end else begin
              b     <= b + 13'd1;
              state <= S_LOAD;
            end
          end

        // the source sees its ack before the next choice
        default: state <= S_IDLE;
      endcase
    end

  always @(posedge clk)
    if (rst | counter_clear) frames_tx <= 32'd0;
    else if (state == S_EMIT && out_ready && b == pcrc_at + 13'd1) frames_tx <= frames_tx + 32'd1;
endmodule

`default_nettype wire

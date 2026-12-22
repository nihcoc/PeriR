// PeriR - USB command executor (Verilog-2001), sys_clk domain.
//
// Takes each held frame that is not TX_DATA from perir_usb_rx_frame, executes it on register
// fabric port 2 (AXI4-Lite, one access at a time, tagged USB by perir_ctl_xbar) and builds the
// RSP payload in a 2 KiB response buffer for perir_usb_tx_frame. Commands: docs/data_formats.md
// 3.3; status codes 3.4; one RSP for every well-formed frame, in arrival order (3.7).
//   * PVER != 1 or TYPE != CMD               -> E_UNSUPPORTED
//   * unknown OPCODE                         -> E_UNSUPPORTED
//   * bad length/count, unaligned address or an address beyond the 128 KiB window
//                                            -> E_BAD_ARG (nothing executed, or, once accesses
//                                               have started, the partial-failure rule below)
//   * a failed access                        -> the fabric's cause (s2_cause: NOT_OWNER, BUSY,
//                                               BAD_ARG, TIMEOUT); E_INTERNAL if none given
// Partial failure of REG_WRITE, REG_READ, FIFO_WRITE, FIFO_READ: the RSP data is the 16-bit
// number of completed accesses (data_formats.md 3.4 states it for REG_*; PeriR applies it to
// FIFO_* as well). Read data of a failed REG_READ/FIFO_READ is not returned.
// Payload integers are little-endian. The frame is released (frm_done) when its RSP is
// queued; the next frame is taken only after the sender has sent that RSP.

`timescale 1ns/1ps
`default_nettype none
`include "perir_regs.vh"

module perir_usb_cmd (
  input  wire        clk,
  input  wire        rst,

  // held frame from perir_usb_rx_frame (frames with TYPE TX_DATA are not for this block)
  input  wire        frm_valid,
  input  wire [7:0]  frm_pver,
  input  wire [7:0]  frm_type,
  input  wire [15:0] frm_opcode,
  input  wire [15:0] frm_seq,
  input  wire [11:0] frm_len,
  output reg  [10:0] pl_raddr,
  input  wire [7:0]  pl_rdata,
  output reg         frm_done,

  // register fabric port 2
  output reg         m_awvalid, input wire m_awready, output reg [16:0] m_awaddr,
  output reg         m_wvalid,  input wire m_wready,  output reg [31:0] m_wdata, output wire [3:0] m_wstrb,
  input  wire        m_bvalid,  output reg m_bready,  input wire [1:0]  m_bresp,
  output reg         m_arvalid, input wire m_arready, output reg [16:0] m_araddr,
  input  wire        m_rvalid,  output reg m_rready,  input wire [31:0] m_rdata, input wire [1:0] m_rresp,
  input  wire [2:0]  m_cause,

  // response for perir_usb_tx_frame
  output reg         rsp_req,           // level until rsp_ack
  output reg  [15:0] rsp_opcode,
  output reg  [15:0] rsp_seq,
  output reg  [11:0] rsp_len,
  input  wire [10:0] rsp_raddr,
  output reg  [7:0]  rsp_rdata,         // one cycle after rsp_raddr
  input  wire        rsp_ack
);
  localparam [31:0] T_CMD_W = `PERIR_USB_TYPE_CMD, T_TXD_W = `PERIR_USB_TYPE_TX_DATA, PV_W = `PERIR_USB_PROTO_VERSION;
  localparam [31:0] OP_PING_W = `PERIR_USB_OP_PING, OP_IDENT_W = `PERIR_USB_OP_IDENT;
  localparam [31:0] OP_RW_W = `PERIR_USB_OP_REG_WRITE, OP_RR_W = `PERIR_USB_OP_REG_READ;
  localparam [31:0] OP_FW_W = `PERIR_USB_OP_FIFO_WRITE, OP_FR_W = `PERIR_USB_OP_FIFO_READ;
  localparam [31:0] ST_UNS_W = `PERIR_USB_ST_UNSUPPORTED, ST_BAD_W = `PERIR_USB_ST_BAD_ARG;
  localparam [31:0] ST_INT_W = `PERIR_USB_ST_INTERNAL;
  localparam [31:0] PING_MAX_W = `PERIR_USB_PING_MAX, RW_MAX_W = `PERIR_USB_REG_WRITE_MAX;
  localparam [31:0] RR_MAX_W = `PERIR_USB_REG_READ_MAX, FIFO_MAX_W = `PERIR_USB_FIFO_MAX;
  localparam [7:0]  T_CMD = T_CMD_W[7:0], T_TXD = T_TXD_W[7:0], PV = PV_W[7:0];

  // operation codes inside this block
  localparam [2:0] K_PING = 3'd0, K_IDENT = 3'd1, K_RW = 3'd2, K_RR = 3'd3, K_FW = 3'd4, K_FR = 3'd5;

  assign m_wstrb = 4'hF;
  wire unused_resp = &{1'b0, m_bresp[0], m_rresp[0]};

  // ---------------------------------------------------------------- response buffer
  reg  [7:0]  rbuf [0:2047];
  reg         rb_we;
  reg  [10:0] rb_waddr;
  reg  [7:0]  rb_wdata;
  always @(posedge clk) begin
    if (rb_we) rbuf[rb_waddr] <= rb_wdata;
    rsp_rdata <= rbuf[rsp_raddr];
  end

  // ---------------------------------------------------------------- state
  localparam [3:0] S_IDLE = 4'd0, S_DECODE = 4'd1, S_ITEM = 4'd2, S_FETCH = 4'd3,
                   S_ACCESS = 4'd4, S_WAIT = 4'd5, S_PUT = 4'd6, S_PING = 4'd7,
                   S_STATUS = 4'd8, S_SEND = 4'd9, S_FADDR = 4'd10, S_FCNT = 4'd11,
                   S_RWADDR = 4'd12, S_RRADDR = 4'd13;
  reg [3:0]  state, ret;                // ret: state that takes the fetched word
  reg [2:0]  kind;
  reg [8:0]  n_items, idx;              // up to 256
  reg [15:0] status;
  reg        partial;                   // report the completed count
  reg [10:0] wptr;                      // next response byte
  reg [31:0] word, addr_w;
  reg [2:0]  fcnt;                      // fetch byte counter
  reg [1:0]  pcnt;                      // put byte counter
  reg        acc_we;
  reg [1:0]  stcnt;

  wire [11:0] len = frm_len;
  wire        is_ours = frm_valid & (frm_type != T_TXD);
  wire [31:0] fetched = {pl_rdata, word[31:8]};     // complete word on the last fetch cycle

  // address check: inside the 17-bit window and 32-bit aligned
  wire addr_bad = (addr_w[31:17] != 15'd0) | (addr_w[1:0] != 2'd0);

  always @(posedge clk)
    if (rst) begin
      state <= S_IDLE; ret <= S_IDLE;
      kind <= K_PING; n_items <= 9'd0; idx <= 9'd0;
      status <= 16'd0; partial <= 1'b0; wptr <= 11'd2;
      word <= 32'd0; addr_w <= 32'd0; fcnt <= 3'd0; pcnt <= 2'd0;
      acc_we <= 1'b0; stcnt <= 2'd0;
      pl_raddr <= 11'd0; frm_done <= 1'b0;
      m_awvalid <= 1'b0; m_wvalid <= 1'b0; m_bready <= 1'b0; m_arvalid <= 1'b0; m_rready <= 1'b0;
      m_awaddr <= 17'd0; m_araddr <= 17'd0; m_wdata <= 32'd0;
      rsp_req <= 1'b0; rsp_opcode <= 16'd0; rsp_seq <= 16'd0; rsp_len <= 12'd0;
      rb_we <= 1'b0; rb_waddr <= 11'd0; rb_wdata <= 8'd0;
    end else begin
      frm_done <= 1'b0;
      rb_we    <= 1'b0;

      case (state)
        S_IDLE:
          if (is_ours) begin
            rsp_opcode <= frm_opcode;
            rsp_seq    <= frm_seq;
            status     <= 16'd0;
            partial    <= 1'b0;
            wptr       <= 11'd2;
            idx        <= 9'd0;
            state      <= S_DECODE;
          end

        S_DECODE: begin
          state <= S_ITEM;
          if (frm_pver != PV || frm_type != T_CMD) begin
            status <= ST_UNS_W[15:0]; state <= S_STATUS;
          end else case (frm_opcode)
            OP_PING_W[15:0]: begin
              kind <= K_PING; n_items <= len[8:0]; pl_raddr <= 11'd0; fcnt <= 3'd0;
              if (len > PING_MAX_W[11:0]) begin status <= ST_BAD_W[15:0]; state <= S_STATUS; end
              else state <= S_PING;
            end
            OP_IDENT_W[15:0]: begin
              kind <= K_IDENT; n_items <= 9'd6;
              if (len != 12'd0) begin status <= ST_BAD_W[15:0]; state <= S_STATUS; end
            end
            OP_RW_W[15:0]: begin
              kind <= K_RW; n_items <= len[11:3];
              if (len[2:0] != 3'd0 || len[11:3] > RW_MAX_W[8:0]) begin status <= ST_BAD_W[15:0]; state <= S_STATUS; end
            end
            OP_RR_W[15:0]: begin
              kind <= K_RR; n_items <= len[10:2];
              if (len[1:0] != 2'd0 || len > {RR_MAX_W[9:0], 2'b00}) begin status <= ST_BAD_W[15:0]; state <= S_STATUS; end
            end
            OP_FW_W[15:0]: begin
              kind <= K_FW; n_items <= len[10:2] - 9'd1;
              pl_raddr <= 11'd0; fcnt <= 3'd0; ret <= S_FADDR;
              if (len[1:0] != 2'd0 || len < 12'd4 || len > {FIFO_MAX_W[9:0] + 10'd1, 2'b00}) begin
                status <= ST_BAD_W[15:0]; state <= S_STATUS;
              end else state <= S_FETCH;
            end
            OP_FR_W[15:0]: begin
              kind <= K_FR;
              pl_raddr <= 11'd0; fcnt <= 3'd0; ret <= S_FADDR;
              if (len != 12'd8) begin status <= ST_BAD_W[15:0]; state <= S_STATUS; end
              else state <= S_FETCH;
            end
            default: begin status <= ST_UNS_W[15:0]; state <= S_STATUS; end
          endcase
        end

        // FIFO_*: the fixed address (offset 0); FIFO_READ then fetches its count (offset 4)
        S_FADDR: begin
          addr_w <= word;
          if (kind == K_FR) begin
            pl_raddr <= 11'd4; fcnt <= 3'd0; ret <= S_FCNT; state <= S_FETCH;
          end else state <= S_ITEM;
        end

        S_FCNT:
          if (word[15:0] > FIFO_MAX_W[15:0]) begin status <= ST_BAD_W[15:0]; state <= S_STATUS; end
          else begin n_items <= word[8:0]; state <= S_ITEM; end

        // the next item: fetch what it needs, then access
        S_ITEM:
          if (idx == n_items) state <= S_STATUS;
          else case (kind)
            K_IDENT: begin                                   // ID .. CAPS2 at 0x00..0x14
              addr_w <= {27'd0, idx[2:0], 2'b00}; acc_we <= 1'b0; state <= S_ACCESS;
            end
            K_RW: begin                                      // {addr, data} at 8*idx
              pl_raddr <= {idx[7:0], 3'b000}; fcnt <= 3'd0; ret <= S_RWADDR; state <= S_FETCH;
            end
            K_RR: begin                                      // addr at 4*idx
              pl_raddr <= {idx, 2'b00}; fcnt <= 3'd0; ret <= S_RRADDR; state <= S_FETCH;
            end
            K_FW: begin                                      // data at 4 + 4*idx
              pl_raddr <= {idx, 2'b00} + 11'd4; fcnt <= 3'd0; acc_we <= 1'b1;
              ret <= S_ACCESS; state <= S_FETCH;
            end
            default: begin                                   // K_FR
              acc_we <= 1'b0; state <= S_ACCESS;
            end
          endcase

        S_RWADDR: begin
          addr_w <= word;
          pl_raddr <= {idx[7:0], 3'b100}; fcnt <= 3'd0; acc_we <= 1'b1;
          ret <= S_ACCESS; state <= S_FETCH;
        end

        S_RRADDR: begin
          addr_w <= word; acc_we <= 1'b0; state <= S_ACCESS;
        end

        // read 4 payload bytes little-endian into word (one cycle read latency): the address
        // is presented in cycles 0..3, the bytes arrive in cycles 1..4
        S_FETCH: begin
          fcnt <= fcnt + 3'd1;
          if (fcnt != 3'd0) word <= fetched;
          if (fcnt < 3'd3)  pl_raddr <= pl_raddr + 11'd1;
          if (fcnt == 3'd4) state <= ret;
        end

        S_ACCESS:
          if (addr_bad) begin
            status <= ST_BAD_W[15:0]; partial <= 1'b1; state <= S_STATUS;
          end else if (acc_we) begin
            m_awaddr <= addr_w[16:0]; m_wdata <= word;
            m_awvalid <= 1'b1; m_wvalid <= 1'b1; m_bready <= 1'b1;
            state <= S_WAIT;
          end else begin
            m_araddr <= addr_w[16:0];
            m_arvalid <= 1'b1; m_rready <= 1'b1;
            state <= S_WAIT;
          end

        S_WAIT: begin
          if (m_awvalid & m_awready) m_awvalid <= 1'b0;
          if (m_wvalid & m_wready)   m_wvalid  <= 1'b0;
          if (m_arvalid & m_arready) m_arvalid <= 1'b0;
          if (m_bvalid & m_bready) begin
            m_bready <= 1'b0;
            if (m_bresp[1]) begin
              status <= (m_cause != 3'd0) ? {13'd0, m_cause} : ST_INT_W[15:0];
              partial <= (kind != K_IDENT); state <= S_STATUS;
            end else begin
              idx <= idx + 9'd1; state <= S_ITEM;
            end
          end
          if (m_rvalid & m_rready) begin
            m_rready <= 1'b0;
            if (m_rresp[1]) begin
              status <= (m_cause != 3'd0) ? {13'd0, m_cause} : ST_INT_W[15:0];
              partial <= (kind != K_IDENT); state <= S_STATUS;
            end else begin
              word <= m_rdata; pcnt <= 2'd0; state <= S_PUT;
            end
          end
        end

        // append word to the response, 4 bytes
        S_PUT: begin
          rb_we <= 1'b1; rb_waddr <= wptr; rb_wdata <= word[7:0];
          word  <= {8'd0, word[31:8]};
          wptr  <= wptr + 11'd1;
          pcnt  <= pcnt + 2'd1;
          if (pcnt == 2'd3) begin idx <= idx + 9'd1; state <= S_ITEM; end
        end

        // PING: copy n_items payload bytes
        S_PING: begin
          fcnt <= 3'd1;
          if (idx == n_items) state <= S_STATUS;
          else begin
            pl_raddr <= pl_raddr + 11'd1;
            if (fcnt != 3'd0) begin
              rb_we <= 1'b1; rb_waddr <= wptr; rb_wdata <= pl_rdata;
              wptr <= wptr + 11'd1; idx <= idx + 9'd1;
            end
          end
        end

        // STATUS16 at 0..1, completed count at 2..3 on partial failure
        S_STATUS: begin
          rb_we <= 1'b1;
          stcnt <= stcnt + 2'd1;
          case (stcnt)
            2'd0: begin rb_waddr <= 11'd0; rb_wdata <= status[7:0]; end
            2'd1: begin rb_waddr <= 11'd1; rb_wdata <= status[15:8]; end
            2'd2: begin rb_waddr <= 11'd2; rb_wdata <= {idx[7:0]}; end
            default: begin rb_waddr <= 11'd3; rb_wdata <= {7'd0, idx[8]}; end
          endcase
          if ((stcnt == 2'd1 && !(status != 16'd0 && partial)) || stcnt == 2'd3) begin
            stcnt   <= 2'd0;
            rsp_len <= (status == 16'd0) ? {1'b0, wptr} : (partial ? 12'd4 : 12'd2);
            frm_done <= 1'b1;
            state   <= S_SEND;
          end
        end

        S_SEND:
          if (!rsp_req && !frm_done) rsp_req <= 1'b1;
          else if (rsp_ack) begin
            rsp_req <= 1'b0;
            state   <= S_IDLE;
          end

        default: state <= S_IDLE;
      endcase
    end
endmodule

`default_nettype wire

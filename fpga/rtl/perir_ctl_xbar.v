// PeriR - control crossbar (Verilog-2001), sys_clk domain.
//
// Two AXI4-Lite slave ports (master 1 = PCIe through perir_axil_cdc in Phase 3,
// master 2 = USB command parser in Phase 4) are served one transaction at a time,
// alternating when both wait. Each access is tagged with its transport code and sent to
//   * perir_regs        for the PeriR blocks (0x00000-0x0FFFF), which enforces ownership;
//   * the ADI axi_ad9361 slave for the ADI window (0x10000-0x1FFFF, 16-bit address);
//     writes there are allowed only from the current owner (checked here).
// Errors (non-owner write, unmapped address, partial write, ADI timeout) complete with
// SLVERR and no side effect. docs/architecture.md section 5, docs/register_map.md sections 2-3.
// s2_cause (valid with s2_bvalid/s2_rvalid) tells the USB executor why an access failed, as a
// USB STATUS16 code (Phase 4): NOT_OWNER, BUSY or BAD_ARG from perir_regs, NOT_OWNER/BAD_ARG for
// a refused ADI write, TIMEOUT when the ADI core did not answer.

`timescale 1ns/1ps
`default_nettype none
`include "perir_regs.vh"

module perir_ctl_xbar #(
  parameter integer ADI_TIMEOUT = 1023          // sys_clk cycles before an ADI access fails
) (
  input  wire        clk,
  input  wire        rst,

  // slave port 1 (PCIe) and 2 (USB): AXI4-Lite, 17-bit byte address
  input  wire        s1_awvalid, output wire s1_awready, input wire [16:0] s1_awaddr,
  input  wire        s1_wvalid,  output wire s1_wready,  input wire [31:0] s1_wdata, input wire [3:0] s1_wstrb,
  output wire        s1_bvalid,  input  wire s1_bready,  output wire [1:0] s1_bresp,
  input  wire        s1_arvalid, output wire s1_arready, input wire [16:0] s1_araddr,
  output wire        s1_rvalid,  input  wire s1_rready,  output wire [31:0] s1_rdata, output wire [1:0] s1_rresp,

  input  wire        s2_awvalid, output wire s2_awready, input wire [16:0] s2_awaddr,
  input  wire        s2_wvalid,  output wire s2_wready,  input wire [31:0] s2_wdata, input wire [3:0] s2_wstrb,
  output wire        s2_bvalid,  input  wire s2_bready,  output wire [1:0] s2_bresp,
  input  wire        s2_arvalid, output wire s2_arready, input wire [16:0] s2_araddr,
  output wire        s2_rvalid,  input  wire s2_rready,  output wire [31:0] s2_rdata, output wire [1:0] s2_rresp,
  output wire [2:0]  s2_cause,

  // perir_regs request port
  output reg         r_req,
  output reg         r_we,
  output reg  [16:0] r_addr,
  output reg  [31:0] r_wdata,
  output reg  [3:0]  r_wstrb,
  output reg  [1:0]  r_transport,
  input  wire        r_rsp_valid,
  input  wire [31:0] r_rsp_rdata,
  input  wire        r_rsp_err,
  input  wire [2:0]  r_rsp_cause,
  input  wire [1:0]  owner,

  // ADI axi_ad9361 AXI4-Lite master (16-bit address)
  output reg         m_awvalid, input wire m_awready, output reg [15:0] m_awaddr,
  output reg         m_wvalid,  input wire m_wready,  output reg [31:0] m_wdata, output reg [3:0] m_wstrb,
  input  wire        m_bvalid,  output reg m_bready,  input wire [1:0] m_bresp,
  output reg         m_arvalid, input wire m_arready, output reg [15:0] m_araddr,
  input  wire        m_rvalid,  output reg m_rready,  input wire [31:0] m_rdata, input wire [1:0] m_rresp
);
  localparam [1:0] RESP_OKAY = 2'b00, RESP_SLVERR = 2'b10;
  localparam [31:0] ST_BAD_ARG_W = `PERIR_USB_ST_BAD_ARG, ST_NOT_OWNER_W = `PERIR_USB_ST_NOT_OWNER,
                    ST_TIMEOUT_W = `PERIR_USB_ST_TIMEOUT;
  localparam [2:0] ST_BAD_ARG = ST_BAD_ARG_W[2:0], ST_NOT_OWNER = ST_NOT_OWNER_W[2:0],
                   ST_TIMEOUT = ST_TIMEOUT_W[2:0];
  localparam [31:0] TMO_W    = ADI_TIMEOUT;
  localparam [10:0] TMO_LAST = TMO_W[10:0];

  localparam [2:0] S_IDLE = 3'd0, S_REGS = 3'd1, S_ADI_AW = 3'd2, S_ADI_B = 3'd3,
                   S_ADI_AR = 3'd4, S_ADI_R = 3'd5, S_RESP = 3'd6;

  reg  [2:0]  state;
  reg         cur_m;          // 0 = port 1, 1 = port 2
  reg         cur_we;
  reg         last_m;         // port served last, for alternation
  reg  [1:0]  resp;
  reg  [2:0]  cause;
  reg  [31:0] rdata;
  reg  [10:0] tmo;
  reg         aw_done, w_done;

  // a port has a complete request when AW and W (write) or AR (read) are both waiting
  wire p1_wr = s1_awvalid & s1_wvalid;
  wire p2_wr = s2_awvalid & s2_wvalid;
  wire p1_any = p1_wr | s1_arvalid;
  wire p2_any = p2_wr | s2_arvalid;
  // pick port 2 when only it waits, or both wait and port 1 went last
  wire pick2  = p2_any & (~p1_any | ~last_m);

  wire        take = (state == S_IDLE) & (p1_any | p2_any);
  wire        sel_we   = pick2 ? p2_wr : p1_wr;          // writes before reads on one port
  wire [16:0] sel_addr = pick2 ? (p2_wr ? s2_awaddr : s2_araddr) : (p1_wr ? s1_awaddr : s1_araddr);
  wire [31:0] sel_wdata = pick2 ? s2_wdata : s1_wdata;
  wire [3:0]  sel_wstrb = pick2 ? s2_wstrb : s1_wstrb;
  wire [1:0]  sel_t     = pick2 ? 2'd2 : 2'd1;
  wire        sel_adi   = sel_addr[16];                  // 0x10000-0x1FFFF

  // accept handshakes in the cycle the request is taken
  assign s1_awready = take & ~pick2 & p1_wr;
  assign s1_wready  = take & ~pick2 & p1_wr;
  assign s1_arready = take & ~pick2 & ~p1_wr & s1_arvalid;
  assign s2_awready = take &  pick2 & p2_wr;
  assign s2_wready  = take &  pick2 & p2_wr;
  assign s2_arready = take &  pick2 & ~p2_wr & s2_arvalid;

  wire in_resp = (state == S_RESP);
  assign s1_bvalid = in_resp & ~cur_m &  cur_we;
  assign s1_rvalid = in_resp & ~cur_m & ~cur_we;
  assign s2_bvalid = in_resp &  cur_m &  cur_we;
  assign s2_rvalid = in_resp &  cur_m & ~cur_we;
  assign s1_bresp = resp;  assign s1_rresp = resp;  assign s1_rdata = rdata;
  assign s2_bresp = resp;  assign s2_rresp = resp;  assign s2_rdata = rdata;
  assign s2_cause = cause;

  wire resp_done = in_resp & (cur_m ? (cur_we ? s2_bready : s2_rready)
                                    : (cur_we ? s1_bready : s1_rready));

  always @(posedge clk)
    if (rst) begin
      state <= S_IDLE;
      cur_m <= 1'b0; cur_we <= 1'b0; last_m <= 1'b1;
      resp <= RESP_OKAY; cause <= 3'd0; rdata <= 32'd0; tmo <= 11'd0;
      r_req <= 1'b0; r_we <= 1'b0; r_addr <= 17'd0; r_wdata <= 32'd0; r_wstrb <= 4'd0; r_transport <= 2'd0;
      m_awvalid <= 1'b0; m_wvalid <= 1'b0; m_bready <= 1'b0; m_arvalid <= 1'b0; m_rready <= 1'b0;
      m_awaddr <= 16'd0; m_araddr <= 16'd0; m_wdata <= 32'd0; m_wstrb <= 4'd0;
      aw_done <= 1'b0; w_done <= 1'b0;
    end else begin
      r_req <= 1'b0;
      case (state)
        S_IDLE:
          if (take) begin
            cur_m       <= pick2;
            last_m      <= pick2;
            cur_we      <= sel_we;
            r_we        <= sel_we;
            r_addr      <= sel_addr;
            r_wdata     <= sel_wdata;
            r_wstrb     <= sel_wstrb;
            r_transport <= sel_t;
            tmo         <= 11'd0;
            if (!sel_adi) begin
              r_req <= 1'b1;
              state <= S_REGS;
            end else if (sel_we) begin
              if (owner != sel_t || sel_wstrb != 4'hF) begin   // non-owner or partial write
                resp  <= RESP_SLVERR;
                cause <= (owner != sel_t) ? ST_NOT_OWNER : ST_BAD_ARG;
                state <= S_RESP;
              end else begin
                m_awaddr  <= sel_addr[15:0];
                m_wdata   <= sel_wdata;
                m_wstrb   <= sel_wstrb;
                m_awvalid <= 1'b1;
                m_wvalid  <= 1'b1;
                aw_done   <= 1'b0;
                w_done    <= 1'b0;
                state     <= S_ADI_AW;
              end
            end else begin
              m_araddr  <= sel_addr[15:0];
              m_arvalid <= 1'b1;
              state     <= S_ADI_AR;
            end
          end

        S_REGS:
          if (r_rsp_valid) begin
            resp  <= r_rsp_err ? RESP_SLVERR : RESP_OKAY;
            cause <= r_rsp_cause;
            rdata <= r_rsp_rdata;
            state <= S_RESP;
          end

        S_ADI_AW: begin
          tmo <= tmo + 1'b1;
          if (m_awready) begin m_awvalid <= 1'b0; aw_done <= 1'b1; end
          if (m_wready)  begin m_wvalid  <= 1'b0; w_done  <= 1'b1; end
          if ((aw_done | m_awready) & (w_done | m_wready)) begin
            m_bready <= 1'b1;
            state    <= S_ADI_B;
          end else if (tmo == TMO_LAST) begin
            m_awvalid <= 1'b0; m_wvalid <= 1'b0;
            resp  <= RESP_SLVERR;
            cause <= ST_TIMEOUT;
            state <= S_RESP;
          end
        end

        S_ADI_B: begin
          tmo <= tmo + 1'b1;
          if (m_bvalid) begin
            m_bready <= 1'b0;
            resp     <= m_bresp;
            cause    <= ST_BAD_ARG;
            state    <= S_RESP;
          end else if (tmo == TMO_LAST) begin
            m_bready <= 1'b0;
            resp     <= RESP_SLVERR;
            cause    <= ST_TIMEOUT;
            state    <= S_RESP;
          end
        end

        S_ADI_AR: begin
          tmo <= tmo + 1'b1;
          if (m_arready) begin
            m_arvalid <= 1'b0;
            m_rready  <= 1'b1;
            state     <= S_ADI_R;
          end else if (tmo == TMO_LAST) begin
            m_arvalid <= 1'b0;
            resp      <= RESP_SLVERR;
            cause     <= ST_TIMEOUT;
            rdata     <= 32'd0;
            state     <= S_RESP;
          end
        end

        S_ADI_R: begin
          tmo <= tmo + 1'b1;
          if (m_rvalid) begin
            m_rready <= 1'b0;
            resp     <= m_rresp;
            cause    <= ST_BAD_ARG;
            rdata    <= m_rdata;
            state    <= S_RESP;
          end else if (tmo == TMO_LAST) begin
            m_rready <= 1'b0;
            resp     <= RESP_SLVERR;
            cause    <= ST_TIMEOUT;
            rdata    <= 32'd0;
            state    <= S_RESP;
          end
        end

        S_RESP:
          if (resp_done) begin
            resp  <= RESP_OKAY;
            state <= S_IDLE;
          end

        default: state <= S_IDLE;
      endcase
    end
endmodule

`default_nettype wire

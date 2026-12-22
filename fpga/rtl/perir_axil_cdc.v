// PeriR - AXI4-Lite clock crossing, XDMA master (pcie_clk) -> register fabric (sys_clk).
// Verilog-2001.
//
// One transaction at a time (docs/architecture.md section 4: single-outstanding handshake
// bridge). The PCIe side collects AW+W (or AR), holds the request in hs_p_* registers and
// flips req_tgl; the sys side sees the flip through a two-flop synchroniser, copies hs_p_*
// into hs_s_*, runs the access on the s_* master port, stores the response in hs_s_* and
// sets ack_tgl = req_tgl. The PCIe side sees ack_tgl == req_tgl, copies the response and
// completes the XDMA transaction. The hs_p_*/hs_s_* registers are stable whenever the other
// side samples them (they only change while the toggles say the other side is not looking);
// they need no constraint beyond the clock groups in fpga/constraints/perir_pcie.xdc.
//
// Window: the PeriR register window is 128 KiB (17 address bits). An XDMA address at or above
// it never reaches the fabric. Every access is a single 32-bit word (PG195: the 7-series Gen2
// AXI4-Lite master issues 1-DW transactions).
//
// Errors: a write outside the window or refused by the fabric gets SLVERR (the PCIe write is
// posted, so the host never sees it). A failed read (outside the window, or SLVERR/DECERR
// from the fabric) is answered OKAY with data 0xFFFFFFFF: an error completion would reach the
// CM4 as a failed MMIO read, and the BCM2711 root complex does not turn that into all-ones
// (pcie-brcmstb.c applies UBUS_PCIE_REPLY_ERR_DIS only on BCM2712), so it could abort the CPU.
// All-ones is the PCIe convention for a failed read.
//
// Resets: sys_clk always runs, so a request always completes and register reads never wait on
// pcie_clk or rf_clk (Q51). The toggles are not reset: after pcie_rst the PCIe side discards
// the response of a transaction still in flight (state P_FLUSH) before it accepts new ones, so
// a request is never replayed.

`timescale 1ns/1ps
`default_nettype none

module perir_axil_cdc #(
  parameter AW = 17
) (
  // XDMA m_axil (pcie_clk)
  input  wire          p_clk,
  input  wire          p_rst,
  input  wire [31:0]   p_awaddr,
  input  wire          p_awvalid,
  output wire          p_awready,
  input  wire [31:0]   p_wdata,
  input  wire [3:0]    p_wstrb,
  input  wire          p_wvalid,
  output wire          p_wready,
  output reg  [1:0]    p_bresp,
  output reg           p_bvalid,
  input  wire          p_bready,
  input  wire [31:0]   p_araddr,
  input  wire          p_arvalid,
  output wire          p_arready,
  output reg  [31:0]   p_rdata,
  output reg  [1:0]    p_rresp,
  output reg           p_rvalid,
  input  wire          p_rready,

  // register fabric master port (sys_clk)
  input  wire          s_clk,
  input  wire          s_rst,
  output reg           s_awvalid,
  input  wire          s_awready,
  output wire [AW-1:0] s_awaddr,
  output reg           s_wvalid,
  input  wire          s_wready,
  output wire [31:0]   s_wdata,
  output wire [3:0]    s_wstrb,
  input  wire          s_bvalid,
  output reg           s_bready,
  input  wire [1:0]    s_bresp,
  output reg           s_arvalid,
  input  wire          s_arready,
  output wire [AW-1:0] s_araddr,
  input  wire          s_rvalid,
  output reg           s_rready,
  input  wire [31:0]   s_rdata,
  input  wire [1:0]    s_rresp
);
  localparam [1:0] SLVERR = 2'b10;

  // ---------------------------------------------------------------- handshake registers
  reg           req_tgl = 1'b0;   // pcie_clk
  reg           ack_tgl = 1'b0;   // sys_clk
  reg           hs_p_we;
  reg  [AW-1:0] hs_p_addr;
  reg  [31:0]   hs_p_wdata;
  reg  [3:0]    hs_p_wstrb;
  reg           hs_s_we;
  reg  [AW-1:0] hs_s_addr;
  reg  [31:0]   hs_s_wdata;
  reg  [3:0]    hs_s_wstrb;
  reg  [31:0]   hs_s_rdata;
  reg  [1:0]    hs_s_resp;

  wire ack_p, req_s;
  perir_sync #(.WIDTH(1)) u_ack_sync (.clk(p_clk), .d(ack_tgl), .q(ack_p));
  perir_sync #(.WIDTH(1)) u_req_sync (.clk(s_clk), .d(req_tgl), .q(req_s));

  // ---------------------------------------------------------------- PCIe side
  localparam [2:0] P_IDLE = 3'd0, P_WAIT = 3'd1, P_B = 3'd2, P_R = 3'd3, P_FLUSH = 3'd4;
  reg  [2:0]  p_state;
  reg         aw_have, w_have;
  reg  [31:0] aw_addr;
  reg  [31:0] w_data;
  reg  [3:0]  w_strb;

  assign p_awready = (p_state == P_IDLE) & ~aw_have;
  assign p_wready  = (p_state == P_IDLE) & ~w_have;
  assign p_arready = (p_state == P_IDLE) & ~aw_have & ~w_have;

  wire aw_in_win = (aw_addr[31:AW] == {(32-AW){1'b0}});
  wire ar_in_win = (p_araddr[31:AW] == {(32-AW){1'b0}});
  wire wr_ready  = aw_have & w_have;
  wire rd_take   = p_arvalid & p_arready;

  always @(posedge p_clk)
    if (p_rst) begin
      p_state  <= P_FLUSH;
      aw_have  <= 1'b0;
      w_have   <= 1'b0;
      p_bvalid <= 1'b0;
      p_rvalid <= 1'b0;
      p_bresp  <= 2'b00;
      p_rresp  <= 2'b00;
      p_rdata  <= 32'd0;
    end else begin
      case (p_state)
        P_FLUSH:
          if (ack_p == req_tgl) p_state <= P_IDLE;

        P_IDLE: begin
          if (p_awvalid & p_awready) begin aw_have <= 1'b1; aw_addr <= p_awaddr; end
          if (p_wvalid & p_wready)   begin w_have <= 1'b1; w_data <= p_wdata; w_strb <= p_wstrb; end
          if (wr_ready) begin
            aw_have <= 1'b0;
            w_have  <= 1'b0;
            if (!aw_in_win) begin
              p_bresp  <= SLVERR;
              p_bvalid <= 1'b1;
              p_state  <= P_B;
            end else begin
              hs_p_we    <= 1'b1;
              hs_p_addr  <= aw_addr[AW-1:0];
              hs_p_wdata <= w_data;
              hs_p_wstrb <= w_strb;
              req_tgl    <= ~req_tgl;
              p_state    <= P_WAIT;
            end
          end else if (rd_take) begin
            if (!ar_in_win) begin
              p_rresp  <= 2'b00;
              p_rdata  <= 32'hFFFF_FFFF;
              p_rvalid <= 1'b1;
              p_state  <= P_R;
            end else begin
              hs_p_we   <= 1'b0;
              hs_p_addr <= p_araddr[AW-1:0];
              req_tgl   <= ~req_tgl;
              p_state   <= P_WAIT;
            end
          end
        end

        P_WAIT:
          if (ack_p == req_tgl) begin
            if (hs_p_we) begin
              p_bresp  <= hs_s_resp;
              p_bvalid <= 1'b1;
              p_state  <= P_B;
            end else begin
              p_rresp  <= 2'b00;
              p_rdata  <= hs_s_resp[1] ? 32'hFFFF_FFFF : hs_s_rdata;
              p_rvalid <= 1'b1;
              p_state  <= P_R;
            end
          end

        P_B:
          if (p_bready) begin p_bvalid <= 1'b0; p_state <= P_IDLE; end

        P_R:
          if (p_rready) begin p_rvalid <= 1'b0; p_state <= P_IDLE; end

        default: p_state <= P_FLUSH;
      endcase
    end

  // ---------------------------------------------------------------- sys side
  // S_IDLE copies the request into hs_s_*; S_ISSUE starts the access from the copy, so no
  // pcie_clk register feeds the sys_clk control logic directly
  localparam [1:0] S_IDLE = 2'd0, S_ISSUE = 2'd1, S_WR = 2'd2, S_RD = 2'd3;
  reg [1:0] s_state;

  assign s_awaddr = hs_s_addr;
  assign s_araddr = hs_s_addr;
  assign s_wdata  = hs_s_wdata;
  assign s_wstrb  = hs_s_wstrb;

  always @(posedge s_clk)
    if (s_rst) begin
      s_state   <= S_IDLE;
      s_awvalid <= 1'b0;
      s_wvalid  <= 1'b0;
      s_bready  <= 1'b0;
      s_arvalid <= 1'b0;
      s_rready  <= 1'b0;
      // a request arriving during sys_rst is answered once the fabric is out of reset
    end else begin
      case (s_state)
        S_IDLE:
          if (req_s != ack_tgl) begin
            hs_s_we    <= hs_p_we;
            hs_s_addr  <= hs_p_addr;
            hs_s_wdata <= hs_p_wdata;
            hs_s_wstrb <= hs_p_wstrb;
            s_state    <= S_ISSUE;
          end

        S_ISSUE:
          if (hs_s_we) begin
            s_awvalid <= 1'b1;
            s_wvalid  <= 1'b1;
            s_bready  <= 1'b1;
            s_state   <= S_WR;
          end else begin
            s_arvalid <= 1'b1;
            s_rready  <= 1'b1;
            s_state   <= S_RD;
          end

        S_WR: begin
          if (s_awvalid & s_awready) s_awvalid <= 1'b0;
          if (s_wvalid & s_wready)   s_wvalid  <= 1'b0;
          if (s_bvalid & s_bready) begin
            s_bready  <= 1'b0;
            hs_s_resp <= s_bresp;
            ack_tgl   <= req_s;
            s_state   <= S_IDLE;
          end
        end

        S_RD: begin
          if (s_arvalid & s_arready) s_arvalid <= 1'b0;
          if (s_rvalid & s_rready) begin
            s_rready   <= 1'b0;
            hs_s_rdata <= s_rdata;
            hs_s_resp  <= s_rresp;
            ack_tgl    <= req_s;
            s_state    <= S_IDLE;
          end
        end

      endcase
    end

endmodule

`default_nettype wire

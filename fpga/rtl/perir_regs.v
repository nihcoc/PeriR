// PeriR - register blocks SYS, SPI, STRM, USBB, ADCTL (Verilog-2001), sys_clk domain.
//
// Contract: docs/register_map.md (generated summary in section 11, addresses from
// fpga/rtl/perir_regs.vh) and docs/architecture.md section 5 (ownership, lease).
//
// Bus: one request at a time from perir_ctl_xbar, already tagged with the issuing
// transport. The response follows one cycle later on rsp_valid with rsp_err = SLVERR.
// Access rules enforced here (hardware, not software):
//   * reads: any transport; WO registers read as 0; a non-owner read of SPI_RSP is an
//     error (it would pop the FIFO);
//   * writes: owner only, except OWNER_CTRL (ANY_WO); RO and unmapped -> error;
//   * partial writes (wstrb != 4'hF) -> error;
//   * stream-configuration writes while the matching stream runs -> error.
// Values from other clock domains arrive here already snapshotted (perir_snapshot), so no
// read ever waits on rf_clk or pcie_clk (Q51).
// rsp_cause gives the reason for an error as a USB STATUS16 code (Phase 4): NOT_OWNER for a
// write (or SPI_RSP read) that needs ownership, BUSY for stream configuration while the
// stream runs, BAD_ARG for everything else (unmapped, read-only, partial, invalid value).

`timescale 1ns/1ps
`default_nettype none
`include "perir_regs.vh"

module perir_regs #(
  parameter [31:0] BUILD_ID    = 32'h0,
  parameter [31:0] CAPS_VALUE  = 32'h0,
  parameter integer MS_CYCLES  = 100000   // sys_clk cycles per millisecond
) (
  input  wire        clk,
  input  wire        rst,

  // request from perir_ctl_xbar
  input  wire        req,
  input  wire        req_we,
  input  wire [16:0] req_addr,
  input  wire [31:0] req_wdata,
  input  wire [3:0]  req_wstrb,
  input  wire [1:0]  req_transport,      // 1 = PCIe, 2 = USB
  output reg         rsp_valid,
  output reg  [31:0] rsp_rdata,
  output reg         rsp_err,
  output reg  [2:0]  rsp_cause,          // USB STATUS16 code when rsp_err (Phase 4)

  output reg  [1:0]  owner,              // 0 none, 1 PCIe, 2 USB

  // status inputs (sys_clk domain)
  input  wire        mmcm_locked,
  input  wire        dly_rdy,
  input  wire        rf_clk_alive,
  input  wire        pcie_link_up,
  input  wire        usb_active,
  input  wire        resetb_level,

  // stream counters (snapshotted into sys_clk)
  input  wire [31:0] rx_blocks,
  input  wire [63:0] rx_dropped,
  input  wire [31:0] tx_blocks,
  input  wire [31:0] tx_bad_block,
  input  wire [31:0] tx_seq_gaps,
  input  wire [63:0] tx_underrun,
  input  wire        rx_running,
  input  wire        tx_running,
  input  wire        rx_overflow_evt,    // one-cycle events in sys_clk
  input  wire        tx_underrun_evt,

  // USB bridge status (Phase 4 drives these; zero until then)
  input  wire [31:0] usb_status,
  input  wire [31:0] usb_bytes_rx,
  input  wire [31:0] usb_bytes_tx,
  input  wire [31:0] usb_frames_rx,
  input  wire [31:0] usb_frames_tx,
  input  wire [31:0] usb_err_hcrc,
  input  wire [31:0] usb_err_pcrc,
  input  wire [31:0] usb_err_resync,
  input  wire [31:0] usb_err_timeout,
  input  wire [1:0]  usb_acbus_raw,
  input  wire        usb_framing_evt,

  // SPI bridge
  output wire        spi_enable,
  output wire [7:0]  spi_clk_div,
  output wire        spi_cmd_reset,
  output wire        spi_rsp_reset,
  output wire        spi_cmd_wr,
  output wire [31:0] spi_cmd_wdata,
  output wire        spi_rsp_rd,
  input  wire [31:0] spi_rsp_rdata,
  input  wire [31:0] spi_status,
  input  wire [31:0] spi_level,
  input  wire        spi_pending,
  input  wire        spi_idle_evt,

  // control outputs
  output reg  [31:0] strm_ctrl,          // RX_EN, TX_EN, RX_DEST, TX_SRC (flush bits read 0)
  output reg         rx_flush,           // pulses
  output reg         tx_flush,
  output reg         stream_reset,
  output reg         counter_clear,
  output reg  [15:0] usb_rx_decim,
  output reg  [15:0] usb_tx_interp,
  output reg         usb_format_cs8,
  output reg  [15:0] usb_block_samples,
  output reg  [31:0] usb_ctrl,
  output reg         usb_flush,
  output reg  [31:0] ad_ctrl,
  output reg         gain_update,        // AD9364 CTRL_IN2 pulse, straight from a register
  output wire        irq,
  output wire [6:0]  irq_status_o       // IRQ_STATUS for the USB EVT 0x0100 payload (Phase 4)
);
  // ------------------------------------------------------------ helpers
  localparam [1:0] T_NONE = 2'd0, T_PCIE = 2'd1, T_USB = 2'd2;
  localparam [3:0] RES_OK = 4'd0, RES_DENIED = 4'd1, RES_NOT_OWNER = 4'd2, RES_NO_FORCE = 4'd3;
  localparam [31:0] R_MAX_W      = `PERIR_R_MAX;
  localparam [31:0] SPI_LOG2_W   = `PERIR_SPI_FIFO_LOG2_DEPTH;
  localparam [31:0] LEASE_DEF_W  = `PERIR_LEASE_MS_DEFAULT;
  localparam [31:0] USB_BLK_DEF_W = `PERIR_USB_BLOCK_SAMPLES_DEFAULT;
  localparam [15:0] R_MAX        = R_MAX_W[15:0];
  localparam [31:0] MS_LAST_W    = MS_CYCLES - 1;
  localparam [16:0] MS_LAST      = MS_LAST_W[16:0];

  wire is_owner  = (owner != T_NONE) && (owner == req_transport);
  wire full_word = (req_wstrb == 4'hF);

  // ------------------------------------------------------------ registers
  reg  [31:0] scratch;
  reg  [15:0] lease_ms;
  reg  [6:0]  irq_status, irq_enable;
  reg         lease_expired;
  reg  [3:0]  owner_result;
  reg  [1:0]  owner_result_t;
  reg  [15:0] lease_left;
  reg  [16:0] ms_cnt;
  reg  [31:0] rx_dropped_hi_l [1:2];   // per-transport LO-latches-HI copies
  reg  [31:0] tx_underrun_hi_l [1:2];
  reg         rf_alive_d;

  // SPI register file
  reg  [31:0] spi_ctrl;
  reg         spi_cmd_wr_r, spi_rsp_rd_r, spi_cmd_reset_r, spi_rsp_reset_r;
  reg  [31:0] spi_cmd_wdata_r;

  assign spi_enable    = spi_ctrl[`PERIR_SPI_CTRL_ENABLE_LSB];
  assign spi_clk_div   = spi_ctrl[`PERIR_SPI_CTRL_CLK_DIV_MSB:`PERIR_SPI_CTRL_CLK_DIV_LSB];
  assign spi_cmd_wr    = spi_cmd_wr_r;
  assign spi_cmd_wdata = spi_cmd_wdata_r;
  assign spi_rsp_rd    = spi_rsp_rd_r;
  assign spi_cmd_reset = spi_cmd_reset_r;
  assign spi_rsp_reset = spi_rsp_reset_r;

  assign irq = |(irq_status & irq_enable);
  assign irq_status_o = irq_status;

  // ------------------------------------------------------------ read mux
  reg [31:0] rd;
  reg        rd_ok;
  always @* begin
    rd    = 32'd0;
    rd_ok = 1'b1;
    case (req_addr)
      `PERIR_REG_ID:           rd = `PERIR_ID_VALUE;
      `PERIR_REG_VERSION:      rd = `PERIR_VERSION_VALUE;
      `PERIR_REG_BUILD_ID:     rd = BUILD_ID;
      `PERIR_REG_PROTO:        rd = `PERIR_PROTO_RESET;
      `PERIR_REG_CAPS:         rd = CAPS_VALUE;
      `PERIR_REG_CAPS2:        rd = {8'd0, SPI_LOG2_W[7:0], R_MAX};
      `PERIR_REG_STATUS:       rd = {26'd0, usb_active, resetb_level, pcie_link_up, rf_clk_alive, dly_rdy, mmcm_locked};
      `PERIR_REG_TRANSPORT:    rd = {30'd0, req_transport};
      `PERIR_REG_OWNER:        rd = {(owner == T_USB && lease_ms != 16'd0) ? lease_left : 16'd0,
                                     7'd0, lease_expired, 6'd0, owner};
      `PERIR_REG_OWNER_CTRL:   rd = 32'd0;
      `PERIR_REG_OWNER_RESULT: rd = {26'd0, owner_result_t, owner_result};
      `PERIR_REG_LEASE_MS:     rd = {16'd0, lease_ms};
      `PERIR_REG_SOFT_RESET:   rd = 32'd0;
      `PERIR_REG_IRQ_STATUS:   rd = {25'd0, irq_status};
      `PERIR_REG_IRQ_ENABLE:   rd = {25'd0, irq_enable};
      `PERIR_REG_SCRATCH:      rd = scratch;

      `PERIR_REG_SPI_CTRL:     rd = spi_ctrl & 32'h0000FF01;
      `PERIR_REG_SPI_STATUS:   rd = spi_status;
      `PERIR_REG_SPI_CMD:      rd = 32'd0;
      `PERIR_REG_SPI_RSP:      begin rd = spi_rsp_rdata; rd_ok = is_owner; end
      `PERIR_REG_SPI_LEVEL:    rd = spi_level;

      `PERIR_REG_STRM_CTRL:    rd = strm_ctrl;
      `PERIR_REG_STRM_STATUS:  rd = {28'd0, sticky_tx_underrun, sticky_rx_overflow, tx_running, rx_running};
      `PERIR_REG_RX_BLOCKS:    rd = rx_blocks;
      `PERIR_REG_RX_DROPPED_LO: rd = rx_dropped[31:0];
      `PERIR_REG_RX_DROPPED_HI: rd = (req_transport == T_USB) ? rx_dropped_hi_l[2] : rx_dropped_hi_l[1];
      `PERIR_REG_TX_BLOCKS:    rd = tx_blocks;
      `PERIR_REG_TX_BAD_BLOCK: rd = tx_bad_block;
      `PERIR_REG_TX_SEQ_GAPS:  rd = tx_seq_gaps;
      `PERIR_REG_TX_UNDERRUN_LO: rd = tx_underrun[31:0];
      `PERIR_REG_TX_UNDERRUN_HI: rd = (req_transport == T_USB) ? tx_underrun_hi_l[2] : tx_underrun_hi_l[1];
      `PERIR_REG_USB_RX_DECIM: rd = {16'd0, usb_rx_decim};
      `PERIR_REG_USB_TX_INTERP: rd = {16'd0, usb_tx_interp};
      `PERIR_REG_USB_FORMAT:   rd = {31'd0, usb_format_cs8};
      `PERIR_REG_USB_BLOCK_SAMPLES: rd = {16'd0, usb_block_samples};
      `PERIR_REG_PCIE_BLOCK_INFO: rd = `PERIR_PCIE_BLOCK_INFO_RESET;

      `PERIR_REG_USB_CTRL:     rd = usb_ctrl & 32'hFFFF0005;
      `PERIR_REG_USB_STATUS:   rd = usb_status;
      `PERIR_REG_USB_BYTES_RX: rd = usb_bytes_rx;
      `PERIR_REG_USB_BYTES_TX: rd = usb_bytes_tx;
      `PERIR_REG_USB_FRAMES_RX: rd = usb_frames_rx;
      `PERIR_REG_USB_FRAMES_TX: rd = usb_frames_tx;
      `PERIR_REG_USB_ERR_HCRC: rd = usb_err_hcrc;
      `PERIR_REG_USB_ERR_PCRC: rd = usb_err_pcrc;
      `PERIR_REG_USB_ERR_RESYNC: rd = usb_err_resync;
      `PERIR_REG_USB_ERR_TIMEOUT: rd = usb_err_timeout;
      `PERIR_REG_USB_ACBUS_RAW: rd = {30'd0, usb_acbus_raw};

      `PERIR_REG_AD_CTRL:      rd = ad_ctrl & 32'h0000003F;
      `PERIR_REG_AD_STATUS:    rd = {29'd0, resetb_level, dly_rdy, rf_clk_alive};
      default:                 rd_ok = 1'b0;
    endcase
  end

  // ------------------------------------------------------------ write checks
  wire [1:0] w_rx_dest = req_wdata[`PERIR_STRM_CTRL_RX_DEST_MSB:`PERIR_STRM_CTRL_RX_DEST_LSB];
  wire [1:0] w_tx_src  = req_wdata[`PERIR_STRM_CTRL_TX_SRC_MSB:`PERIR_STRM_CTRL_TX_SRC_LSB];
  wire       w_rx_en   = req_wdata[`PERIR_STRM_CTRL_RX_EN_LSB];
  wire       w_tx_en   = req_wdata[`PERIR_STRM_CTRL_TX_EN_LSB];
  wire       cur_rx_en = strm_ctrl[`PERIR_STRM_CTRL_RX_EN_LSB];
  wire       cur_tx_en = strm_ctrl[`PERIR_STRM_CTRL_TX_EN_LSB];
  wire [1:0] cur_rx_dest = strm_ctrl[`PERIR_STRM_CTRL_RX_DEST_MSB:`PERIR_STRM_CTRL_RX_DEST_LSB];
  wire [1:0] cur_tx_src  = strm_ctrl[`PERIR_STRM_CTRL_TX_SRC_MSB:`PERIR_STRM_CTRL_TX_SRC_LSB];

  // STRM_CTRL: an enabled direction must route to the owner's transport; routing may only
  // change while that direction is stopped
  wire strm_ok =
       (~w_rx_en | (w_rx_dest == owner)) &
       (~w_tx_en | (w_tx_src  == owner)) &
       (~cur_rx_en | (w_rx_dest == cur_rx_dest)) &
       (~cur_tx_en | (w_tx_src  == cur_tx_src));

  wire [15:0] w16      = req_wdata[15:0];
  wire        r_ok     = (w16 != 16'd0) && (w16 <= R_MAX);
  wire [15:0] blk_max  = usb_format_cs8 ? 16'd1008 : 16'd504;   // (2048 - 32) / bytes per sample
  wire [15:0] blk_max_w = req_wdata[0] ? 16'd1008 : 16'd504;

  reg w_ok;   // write accepted (owner/access/range checks)
  always @* begin
    w_ok = 1'b0;
    case (req_addr)
      `PERIR_REG_OWNER_CTRL:  w_ok = 1'b1;                          // ANY_WO
      `PERIR_REG_LEASE_MS,
      `PERIR_REG_SOFT_RESET,
      `PERIR_REG_IRQ_STATUS,
      `PERIR_REG_IRQ_ENABLE,
      `PERIR_REG_SCRATCH,
      `PERIR_REG_SPI_CMD,
      `PERIR_REG_USB_CTRL,
      `PERIR_REG_AD_CTRL:     w_ok = is_owner;
      // CLK_DIV >= 4: SPI_DO is sampled through a two-flop synchroniser, see perir_spi_bridge
      `PERIR_REG_SPI_CTRL:    w_ok = is_owner &
                                     (req_wdata[`PERIR_SPI_CTRL_CLK_DIV_MSB:`PERIR_SPI_CTRL_CLK_DIV_LSB] >= 8'd4);
      `PERIR_REG_STRM_CTRL:   w_ok = is_owner & strm_ok;
      `PERIR_REG_USB_RX_DECIM: w_ok = is_owner & ~cur_rx_en & r_ok;
      `PERIR_REG_USB_TX_INTERP: w_ok = is_owner & ~cur_tx_en & r_ok;
      // CS8 only when the build supports it (CAPS.CS8); the block size must still fit
      `PERIR_REG_USB_FORMAT:  w_ok = is_owner & ~cur_rx_en & ~cur_tx_en &
                                     (~req_wdata[0] | CAPS_VALUE[`PERIR_CAPS_CS8_LSB]) &
                                     (usb_block_samples <= blk_max_w);
      `PERIR_REG_USB_BLOCK_SAMPLES: w_ok = is_owner & ~cur_rx_en & ~cur_tx_en &
                                     (w16 != 16'd0) & (w16 <= blk_max);
      default:                w_ok = 1'b0;                          // RO, FIFO_RO, unmapped
    endcase
    w_ok = w_ok & full_word;
  end

  // error cause (USB STATUS16 codes): ownership first, then busy stream, else bad argument
  reg w_needs_owner, w_busy;
  always @* begin
    w_needs_owner = 1'b1;
    w_busy        = 1'b0;
    case (req_addr)
      `PERIR_REG_OWNER_CTRL:        w_needs_owner = 1'b0;
      `PERIR_REG_LEASE_MS, `PERIR_REG_SOFT_RESET, `PERIR_REG_IRQ_STATUS, `PERIR_REG_IRQ_ENABLE,
      `PERIR_REG_SCRATCH, `PERIR_REG_SPI_CMD, `PERIR_REG_USB_CTRL, `PERIR_REG_AD_CTRL,
      `PERIR_REG_SPI_CTRL:          w_busy = 1'b0;
      `PERIR_REG_STRM_CTRL:         w_busy = (cur_rx_en & (w_rx_dest != cur_rx_dest)) |
                                             (cur_tx_en & (w_tx_src  != cur_tx_src));
      `PERIR_REG_USB_RX_DECIM:      w_busy = cur_rx_en;
      `PERIR_REG_USB_TX_INTERP:     w_busy = cur_tx_en;
      `PERIR_REG_USB_FORMAT,
      `PERIR_REG_USB_BLOCK_SAMPLES: w_busy = cur_rx_en | cur_tx_en;
      default:                      w_needs_owner = 1'b0;   // RO, FIFO_RO, unmapped
    endcase
  end
  localparam [31:0] ST_BAD_W = `PERIR_USB_ST_BAD_ARG, ST_NOWN_W = `PERIR_USB_ST_NOT_OWNER,
                    ST_BUSY_W = `PERIR_USB_ST_BUSY;
  wire [2:0] st_bad_arg   = ST_BAD_W[2:0];
  wire [2:0] st_not_owner = ST_NOWN_W[2:0];
  wire [2:0] st_busy      = ST_BUSY_W[2:0];
  wire [2:0] w_cause = (w_needs_owner & ~is_owner) ? st_not_owner :
                       (w_busy & full_word)        ? st_busy : st_bad_arg;
  wire [2:0] r_cause = (req_addr == `PERIR_REG_SPI_RSP) ? st_not_owner : st_bad_arg;

  wire do_write = req & req_we & w_ok;
  wire do_read  = req & ~req_we & rd_ok;

  // ------------------------------------------------------------ ownership and lease
  wire       oc_acquire   = req_wdata[`PERIR_OWNER_CTRL_ACQUIRE_LSB];
  wire       oc_release   = req_wdata[`PERIR_OWNER_CTRL_RELEASE_LSB];
  wire       oc_force     = req_wdata[`PERIR_OWNER_CTRL_FORCE_LSB];
  wire       oc_heartbeat = req_wdata[`PERIR_OWNER_CTRL_HEARTBEAT_LSB];
  wire       oc_write     = do_write & (req_addr == `PERIR_REG_OWNER_CTRL);

  wire       ms_tick      = (ms_cnt == MS_LAST);
  wire       lease_active = (owner == T_USB) && (lease_ms != 16'd0);
  // any successful owner-only write by the USB owner restarts the lease
  wire       usb_touch    = do_write & (req_transport == T_USB) & is_owner;
  wire       lease_expire = lease_active & ~spi_pending & ms_tick & (lease_left <= 16'd1) & ~usb_touch;
  wire       pcie_loss    = (owner == T_PCIE) & ~pcie_link_up;

  // AD_CTRL.GAIN_UPDATE: one pulse on AD9364 CTRL_IN2. The AD9364 needs two ClkRF periods high
  // and two low to see a pulse on a CTRL_IN pin (UG-673, manual gain control); ClkRF is at
  // least 25/12 MHz here, so 4 us each way leaves a factor of four. A request while a pulse or
  // the low time after it runs is dropped. The pin goes low at once when the streams are forced
  // off, on STREAM_RESET and when the AD9364 is put into reset.
  localparam [9:0] GU_LOW  = 10'd400;    // sys_clk cycles low after a pulse
  localparam [9:0] GU_ALL  = 10'd800;    // high + low
  reg  [9:0] gu_cnt;
  wire       ad_write = do_write & (req_addr == `PERIR_REG_AD_CTRL);
  wire       ad_run   = req_wdata[`PERIR_AD_CTRL_RESETB_RELEASE_LSB];
  wire       gu_start = ad_write & ad_run & req_wdata[`PERIR_AD_CTRL_GAIN_UPDATE_LSB] & (gu_cnt == 10'd0);
  wire       gu_stop  = (ad_write & ~ad_run) |
                        (do_write & (req_addr == `PERIR_REG_SOFT_RESET) & req_wdata[`PERIR_SOFT_RESET_STREAM_RESET_LSB]);

  reg  [1:0] owner_next;
  reg        owner_changed;
  reg        sticky_rx_overflow, sticky_tx_underrun;
  reg        force_stop;                 // streams and TX_PA_EN forced off

  always @* begin
    owner_next    = owner;
    owner_changed = 1'b0;
    force_stop    = 1'b0;
    if (pcie_loss) begin
      owner_next = T_NONE;              // link loss: no OWNER_CHANGED/LEASE_EXPIRED
      force_stop = 1'b1;
    end else if (lease_expire) begin
      owner_next = T_NONE;
      force_stop = 1'b1;
    end else if (oc_write) begin
      if (oc_release) begin
        if (is_owner) begin owner_next = T_NONE; owner_changed = 1'b1; force_stop = 1'b1; end
      end else if (oc_acquire) begin
        if (owner == T_NONE) begin
          owner_next = req_transport; owner_changed = 1'b1;
        end else if (owner != req_transport && oc_force && req_transport == T_PCIE) begin
          owner_next = T_PCIE; owner_changed = 1'b1; force_stop = 1'b1;
        end
      end
    end
  end

  // ------------------------------------------------------------ sequential
  always @(posedge clk)
    if (rst) begin
      owner             <= T_NONE;
      owner_result      <= RES_OK;
      owner_result_t    <= T_NONE;
      lease_expired     <= 1'b0;
      lease_ms          <= LEASE_DEF_W[15:0];
      lease_left        <= 16'd0;
      ms_cnt            <= 17'd0;
      irq_status        <= 7'd0;
      irq_enable        <= 7'd0;
      scratch           <= 32'd0;
      spi_ctrl          <= `PERIR_SPI_CTRL_RESET;
      strm_ctrl         <= 32'd0;
      usb_rx_decim      <= 16'd1;
      usb_tx_interp     <= 16'd1;
      usb_format_cs8    <= 1'b0;
      usb_block_samples <= USB_BLK_DEF_W[15:0];
      usb_ctrl          <= `PERIR_USB_CTRL_RESET;
      ad_ctrl           <= 32'd0;
      gain_update       <= 1'b0;
      gu_cnt            <= 10'd0;
      sticky_rx_overflow <= 1'b0;
      sticky_tx_underrun <= 1'b0;
      rx_dropped_hi_l[1] <= 32'd0;  rx_dropped_hi_l[2] <= 32'd0;
      tx_underrun_hi_l[1] <= 32'd0; tx_underrun_hi_l[2] <= 32'd0;
      rf_alive_d        <= 1'b0;
      rsp_valid         <= 1'b0;
      rsp_err           <= 1'b0;
      rsp_cause         <= 3'd0;
      rsp_rdata         <= 32'd0;
      {rx_flush, tx_flush, stream_reset, counter_clear, usb_flush} <= 5'd0;
      {spi_cmd_wr_r, spi_rsp_rd_r, spi_cmd_reset_r, spi_rsp_reset_r} <= 4'd0;
      spi_cmd_wdata_r   <= 32'd0;
    end else begin
      // strobes default low
      {rx_flush, tx_flush, stream_reset, counter_clear, usb_flush} <= 5'd0;
      {spi_cmd_wr_r, spi_rsp_rd_r, spi_cmd_reset_r, spi_rsp_reset_r} <= 4'd0;
      rf_alive_d <= rf_clk_alive;

      // response, one cycle after the request
      rsp_valid <= req;
      rsp_err   <= req & ~(req_we ? w_ok : rd_ok);
      rsp_cause <= req_we ? w_cause : r_cause;
      rsp_rdata <= (req & ~req_we & rd_ok) ? rd : 32'd0;

      // ---- reads with side effects
      if (do_read && req_addr == `PERIR_REG_SPI_RSP) spi_rsp_rd_r <= 1'b1;
      if (do_read && req_addr == `PERIR_REG_RX_DROPPED_LO) begin
        if (req_transport == T_USB) rx_dropped_hi_l[2] <= rx_dropped[63:32];
        else                        rx_dropped_hi_l[1] <= rx_dropped[63:32];
      end
      if (do_read && req_addr == `PERIR_REG_TX_UNDERRUN_LO) begin
        if (req_transport == T_USB) tx_underrun_hi_l[2] <= tx_underrun[63:32];
        else                        tx_underrun_hi_l[1] <= tx_underrun[63:32];
      end

      // ---- writes
      if (do_write) case (req_addr)
        `PERIR_REG_LEASE_MS:   lease_ms <= w16;
        `PERIR_REG_SOFT_RESET: begin
          stream_reset    <= req_wdata[`PERIR_SOFT_RESET_STREAM_RESET_LSB];
          // the streams stop in the cycle that raises the flush pulse, as in a forced stop
          if (req_wdata[`PERIR_SOFT_RESET_STREAM_RESET_LSB]) begin
            strm_ctrl[1:0] <= 2'b00;                   // RX_EN, TX_EN
            ad_ctrl[`PERIR_AD_CTRL_TX_PA_EN_LSB] <= 1'b0;
          end
          counter_clear   <= req_wdata[`PERIR_SOFT_RESET_COUNTER_CLEAR_LSB];
          spi_cmd_reset_r <= req_wdata[`PERIR_SOFT_RESET_SPI_FLUSH_LSB];
          spi_rsp_reset_r <= req_wdata[`PERIR_SOFT_RESET_SPI_FLUSH_LSB];
        end
        `PERIR_REG_IRQ_ENABLE: irq_enable <= req_wdata[6:0];
        `PERIR_REG_SCRATCH:    scratch    <= req_wdata;
        `PERIR_REG_SPI_CTRL: begin
          spi_ctrl        <= req_wdata & 32'h0000FF01;
          spi_cmd_reset_r <= req_wdata[`PERIR_SPI_CTRL_CMD_RESET_LSB];
          spi_rsp_reset_r <= req_wdata[`PERIR_SPI_CTRL_RSP_RESET_LSB];
        end
        `PERIR_REG_SPI_CMD: begin
          spi_cmd_wr_r    <= 1'b1;
          spi_cmd_wdata_r <= req_wdata;
        end
        `PERIR_REG_STRM_CTRL: begin
          strm_ctrl <= req_wdata & 32'h0000003F;
          rx_flush  <= req_wdata[`PERIR_STRM_CTRL_RX_FLUSH_LSB];
          tx_flush  <= req_wdata[`PERIR_STRM_CTRL_TX_FLUSH_LSB];
        end
        `PERIR_REG_USB_RX_DECIM:  usb_rx_decim  <= w16;
        `PERIR_REG_USB_TX_INTERP: usb_tx_interp <= w16;
        `PERIR_REG_USB_FORMAT:    usb_format_cs8 <= req_wdata[0];
        `PERIR_REG_USB_BLOCK_SAMPLES: usb_block_samples <= w16;
        `PERIR_REG_USB_CTRL: begin
          usb_ctrl  <= req_wdata & 32'hFFFF0005;
          usb_flush <= req_wdata[`PERIR_USB_CTRL_FLUSH_LSB];
        end
        `PERIR_REG_AD_CTRL:  ad_ctrl <= req_wdata & 32'h0000003F;
        default: ;
      endcase

      // ---- AD9364 gain-update pulse
      if (force_stop | gu_stop) begin
        gain_update <= 1'b0;
        if (gu_cnt > GU_LOW) gu_cnt <= GU_LOW;
        else if (gu_cnt != 10'd0) gu_cnt <= gu_cnt - 1'b1;
      end else if (gu_start) begin
        gain_update <= 1'b1;
        gu_cnt      <= GU_ALL;
      end else if (gu_cnt != 10'd0) begin
        gu_cnt <= gu_cnt - 1'b1;
        if (gu_cnt == GU_LOW + 10'd1) gain_update <= 1'b0;
      end

      // ---- ownership
      owner <= owner_next;
      if (oc_write) begin
        owner_result_t <= req_transport;
        if (oc_release)
          owner_result <= is_owner ? RES_OK : RES_NOT_OWNER;
        else if (oc_acquire) begin
          if (owner == T_NONE || owner == req_transport) begin
            owner_result <= RES_OK;
            lease_expired <= 1'b0;                     // cleared by the next ACQUIRE
          end else if (oc_force && req_transport == T_PCIE) begin
            owner_result <= RES_OK;
            lease_expired <= 1'b0;
          end else if (oc_force)
            owner_result <= RES_NO_FORCE;
          else
            owner_result <= RES_DENIED;
        end else if (oc_heartbeat)
          owner_result <= is_owner ? RES_OK : RES_NOT_OWNER;
      end

      // ---- lease countdown (ms), held at full while the SPI engine has work
      ms_cnt <= ms_tick ? 17'd0 : ms_cnt + 1'b1;
      if (!lease_active || spi_pending || usb_touch ||
          (oc_write && (oc_acquire || oc_heartbeat) && owner_next == T_USB))
        lease_left <= lease_ms;
      else if (ms_tick && lease_left != 16'd0)
        lease_left <= lease_left - 1'b1;
      if (lease_expire) lease_expired <= 1'b1;

      // ---- forced stop: streams off, TX amplifier off, FIFOs emptied so the next owner's
      //      stream never starts with samples of this one
      if (force_stop) begin
        strm_ctrl <= 32'd0;
        ad_ctrl[`PERIR_AD_CTRL_TX_PA_EN_LSB] <= 1'b0;
        rx_flush  <= 1'b1;
        tx_flush  <= 1'b1;
      end

      // ---- sticky stream flags
      if (counter_clear) begin
        sticky_rx_overflow <= 1'b0;
        sticky_tx_underrun <= 1'b0;
      end else begin
        if (rx_overflow_evt) sticky_rx_overflow <= 1'b1;
        if (tx_underrun_evt) sticky_tx_underrun <= 1'b1;
      end

      // ---- interrupts: set by events, cleared by writing 1 (owner only)
      irq_status <= (irq_status &
                     ~((do_write && req_addr == `PERIR_REG_IRQ_STATUS) ? req_wdata[6:0] : 7'd0))
                    | {rf_alive_d & ~rf_clk_alive,             // RF_CLK_LOST
                       usb_framing_evt,
                       lease_expire,
                       owner_changed,
                       spi_idle_evt,
                       tx_underrun_evt,
                       rx_overflow_evt};
    end
endmodule

`default_nettype wire

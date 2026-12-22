// PeriR - AD9364 SPI bridge (Verilog-2001), sys_clk domain.
//
// Contract: docs/register_map.md section 5 (SPI_CTRL, SPI_STATUS, SPI_CMD, SPI_RSP, SPI_LEVEL)
// and docs/architecture.md section 7.
//   * commands execute strictly in order from a 2**AW-word command FIFO;
//   * WRITE/READ = one 24-bit AD9364 transfer: 16-bit instruction
//     {W/R, NB[2:0]=000, 2'b00, ADDR[9:0]} then one data byte (UG-673 instruction format);
//   * DELAY = wait ARG microseconds (US_CYCLES sys_clk cycles each);
//   * each READ pushes {1'b0, 5'b0, ADDR[9:0], 8'b0, DATA[7:0]} into the response FIFO.
// SPI mode CPOL=0 / CPHA=1, MSB first (ADI no-OS spi_init(..., 1, 0)): SCLK idles low, this
// master launches SPI_DI on the rising edge and samples SPI_DO on the falling edge.
// AD9364 limits (data sheet SPI timing): SCLK period >= 20 ns, DI setup 2 ns / hold 1 ns,
// DO valid 3-8 ns after the clock edge. One SCLK half period = (CLK_DIV + 1) sys_clk cycles,
// so the reset value CLK_DIV = 9 gives 5 MHz. SPI_DO passes a two-flop synchroniser (it is an
// asynchronous input to sys_clk), so the value sampled at the falling edge is the pin level
// about 20 ns earlier. The round trip from the SCLK register to that pin level is the FPGA
// output delay + board + the AD9364's 8 ns DO delay + the FPGA input delay, roughly 20 ns.
// CLK_DIV must therefore be >= 4 (half period >= 50 ns, SCLK <= 10 MHz): the pin is then
// sampled 30 ns after the rising edge, about 10 ns after DO is valid. perir_regs rejects
// smaller values.

`timescale 1ns/1ps
`default_nettype none

module perir_spi_bridge #(
  parameter AW        = 8,     // FIFO depth 2**AW (CAPS2.SPI_FIFO_LOG2)
  parameter US_CYCLES = 100    // sys_clk cycles per microsecond
) (
  input  wire        clk,
  input  wire        rst,

  // configuration from SPI_CTRL
  input  wire        cfg_enable,
  input  wire [7:0]  cfg_clk_div,
  input  wire        cmd_reset,       // SPI_CTRL.CMD_RESET or SOFT_RESET.SPI_FLUSH (pulse)
  input  wire        rsp_reset,       // SPI_CTRL.RSP_RESET or SOFT_RESET.SPI_FLUSH (pulse)
  input  wire        sticky_clear,    // SOFT_RESET.COUNTER_CLEAR (pulse)

  // register-fabric ports
  input  wire        cmd_wr,          // owner write to SPI_CMD
  input  wire [31:0] cmd_wdata,
  input  wire        rsp_rd,          // owner read of SPI_RSP (pops)
  output wire [31:0] rsp_rdata,       // value returned by that read (combinational)
  output wire [31:0] status,          // SPI_STATUS
  output wire [31:0] level,           // SPI_LEVEL
  output wire        pending,         // engine busy or work queued: pauses the USB lease
  output reg         idle_event,      // one cycle when the engine went idle with an empty queue

  // AD9364 pins
  output reg         spi_clk,
  output reg         spi_enb,         // active low
  output reg         spi_di,
  input  wire        spi_do
);
  // ------------------------------------------------------------- FIFOs
  wire        cmd_full, cmd_valid;
  wire [31:0] cmd_word;
  wire [AW:0] cmd_level;
  reg         cmd_pop;

  perir_sfifo #(.WIDTH(32), .AW(AW)) u_cmd (
    .clk(clk), .rst(rst | cmd_reset),
    .wr_en(cmd_wr), .wr_data(cmd_wdata), .full(cmd_full),
    .rd_en(cmd_pop), .rd_data(cmd_word), .valid(cmd_valid), .level(cmd_level));

  wire        rsp_full, rsp_valid;
  wire [31:0] rsp_word;
  wire [AW:0] rsp_level;
  reg         rsp_push;
  reg  [31:0] rsp_push_data;

  perir_sfifo #(.WIDTH(32), .AW(AW)) u_rsp (
    .clk(clk), .rst(rst | rsp_reset),
    .wr_en(rsp_push), .wr_data(rsp_push_data), .full(rsp_full),
    .rd_en(rsp_rd & rsp_valid), .rd_data(rsp_word), .valid(rsp_valid), .level(rsp_level));

  assign rsp_rdata = rsp_valid ? rsp_word : 32'h80000000;

  // SPI_CMD[29:26] are reserved and ignored
  wire unused_cmd_bits = &{1'b0, cmd_word[29:26]};

  // ------------------------------------------------------------- sticky flags
  reg cmd_overflow, rsp_overflow, rsp_underflow;
  reg op_error;   // OP = 3 counts as a command error (reported through CMD_OVERFLOW)

  always @(posedge clk)
    if (rst | sticky_clear) begin
      cmd_overflow  <= 1'b0;
      rsp_overflow  <= 1'b0;
      rsp_underflow <= 1'b0;
    end else begin
      if (cmd_reset) cmd_overflow <= 1'b0;
      if (rsp_reset) begin rsp_overflow <= 1'b0; rsp_underflow <= 1'b0; end
      if ((cmd_wr & cmd_full) | op_error) cmd_overflow  <= 1'b1;
      if (rsp_push & rsp_full)            rsp_overflow  <= 1'b1;
      if (rsp_rd & ~rsp_valid)            rsp_underflow <= 1'b1;
    end

  // ------------------------------------------------------------- SPI_DO synchroniser
  wire spi_do_s;
  perir_sync #(.WIDTH(1)) u_do_sync (.clk(clk), .d(spi_do), .q(spi_do_s));

  // ------------------------------------------------------------- engine
  localparam S_IDLE = 3'd0, S_LEAD = 3'd1, S_HIGH = 3'd2, S_LOW = 3'd3,
             S_TAIL = 3'd4, S_DELAY = 3'd5;

  reg  [2:0]  state;
  reg  [7:0]  div_cnt;
  reg  [4:0]  bit_cnt;           // bits left in the 24-bit transfer
  reg  [23:0] tx_shift;
  reg  [7:0]  rx_shift;
  reg         is_read;
  reg  [9:0]  cur_addr;
  reg  [15:0] us_left;
  reg  [6:0]  us_cnt;
  reg         was_busy;

  wire busy     = (state != S_IDLE);
  wire half_end = (div_cnt == cfg_clk_div);

  assign pending = busy | (cfg_enable & cmd_valid);

  always @(posedge clk)
    if (rst) begin
      state      <= S_IDLE;
      spi_clk    <= 1'b0;
      spi_enb    <= 1'b1;
      spi_di     <= 1'b0;
      cmd_pop    <= 1'b0;
      rsp_push   <= 1'b0;
      op_error   <= 1'b0;
      div_cnt    <= 8'd0;
      bit_cnt    <= 5'd0;
      idle_event <= 1'b0;
      was_busy   <= 1'b0;
    end else begin
      cmd_pop    <= 1'b0;
      rsp_push   <= 1'b0;
      op_error   <= 1'b0;
      was_busy   <= busy;
      idle_event <= was_busy & ~busy & ~cmd_valid;

      case (state)
        S_IDLE: begin
          spi_clk <= 1'b0;
          spi_enb <= 1'b1;
          if (cfg_enable & cmd_valid & ~cmd_pop) begin
            cmd_pop  <= 1'b1;
            cur_addr <= cmd_word[25:16];
            div_cnt  <= 8'd0;
            case (cmd_word[31:30])
              2'd0, 2'd1: begin
                is_read  <= cmd_word[30];
                // instruction: bit15 = 1 write / 0 read, NB = 000 (one byte), A[9:0]
                tx_shift <= {~cmd_word[30], 3'b000, 2'b00, cmd_word[25:16],
                             cmd_word[30] ? 8'h00 : cmd_word[7:0]};
                bit_cnt  <= 5'd24;
                spi_enb  <= 1'b0;
                state    <= S_LEAD;
              end
              2'd2: begin
                us_left <= cmd_word[15:0];
                us_cnt  <= 7'd0;
                state   <= S_DELAY;
              end
              default: op_error <= 1'b1;   // reserved OP: discarded
            endcase
          end
        end

        // SPI_ENB low for one half period before the first rising edge (tSC >= 1 ns)
        S_LEAD: begin
          div_cnt <= div_cnt + 1'b1;
          if (half_end) begin
            div_cnt  <= 8'd0;
            spi_clk  <= 1'b1;                 // rising edge: launch the next bit
            spi_di   <= tx_shift[23];
            tx_shift <= {tx_shift[22:0], 1'b0};
            state    <= S_HIGH;
          end
        end

        S_HIGH: begin
          div_cnt <= div_cnt + 1'b1;
          if (half_end) begin
            div_cnt  <= 8'd0;
            spi_clk  <= 1'b0;                 // falling edge: sample SPI_DO
            rx_shift <= {rx_shift[6:0], spi_do_s};
            bit_cnt  <= bit_cnt - 1'b1;
            state    <= (bit_cnt == 5'd1) ? S_TAIL : S_LOW;
          end
        end

        S_LOW: begin
          div_cnt <= div_cnt + 1'b1;
          if (half_end) begin
            div_cnt  <= 8'd0;
            spi_clk  <= 1'b1;
            spi_di   <= tx_shift[23];
            tx_shift <= {tx_shift[22:0], 1'b0};
            state    <= S_HIGH;
          end
        end

        // hold SPI_ENB low for one more half period after the last falling edge, then release
        S_TAIL: begin
          div_cnt <= div_cnt + 1'b1;
          if (half_end) begin
            spi_enb <= 1'b1;
            spi_di  <= 1'b0;
            if (is_read) begin
              rsp_push      <= 1'b1;
              rsp_push_data <= {1'b0, 5'b0, cur_addr, 8'h00, rx_shift};
            end
            state <= S_IDLE;
          end
        end

        S_DELAY: begin
          if (us_left == 16'd0) begin
            state <= S_IDLE;
          end else if (us_cnt == US_CYCLES - 1) begin
            us_cnt  <= 7'd0;
            us_left <= us_left - 1'b1;
          end else begin
            us_cnt <= us_cnt + 1'b1;
          end
        end

        default: state <= S_IDLE;
      endcase
    end

  // ------------------------------------------------------------- status words
  wire [8:0] cmd_lvl9 = cmd_level;   // AW = 8 -> 9 bits; wider FIFOs saturate in the field
  wire [8:0] rsp_lvl9 = rsp_level;

  assign status = {24'd0, rsp_underflow, rsp_overflow, cmd_overflow,
                   rsp_full, ~rsp_valid, cmd_full, ~cmd_valid & ~cmd_pop, busy};
  assign level  = {7'd0, rsp_lvl9, 7'd0, cmd_lvl9};
endmodule

`default_nettype wire

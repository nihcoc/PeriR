// PeriR - RX sample path (Verilog-2001), rf_clk domain.
//
// perir_gap_writer : the write port of one RX branch FIFO. A sample that finds the FIFO
//                    full is dropped and counted; once space is free a gap marker (tag
//                    bit 32 = 1, bits 31:0 = number of samples dropped, saturating) is
//                    written before the next sample, so the reader learns about every drop
//                    through the data itself (docs/architecture.md section 3.1).
//                    end_req (one pulse after the last sample of a stream) queues an
//                    end-of-stream marker, a tagged word with count 0 (a real gap count is
//                    never 0), written after any pending gap marker. The block builder closes
//                    the final LAST block on it (Phase 3 decision, docs/data_formats.md 2.2).
//                    Write priority: gap marker, end marker, sample.
//                    flush forgets a pending gap and end marker but keeps the drop counter.
// perir_rx_path    : CS16 scaling and {Q,I} packing of the ADI channel-0 samples, routing to
//                    the selected branch (STRM_CTRL.RX_DEST), the PCIe branch writer. The
//                    USB branch is handed out raw for the Phase 4 decimator, which has its
//                    own perir_gap_writer after it; usb_end marks the end of a USB stream
//                    the same way pcie_end does (Phase 4).
//
// ADI facts (docs/data_formats.md 1.1): in 1R1T one I/Q sample arrives on adc_*_i0/q0 every
// second l_clk cycle; samples are 12-bit values sign-extended to 16 bits. PeriR shifts them
// left by 4 so RX and TX share the full scale 32768 (data_formats.md 1.2).

`timescale 1ns/1ps
`default_nettype none

module perir_gap_writer (
  input  wire        clk,
  input  wire        rst,
  input  wire        flush,             // RX flush, high while the FIFO is being emptied
  input  wire        counter_clear,     // pulse: zero the drop counter
  input  wire        in_valid,
  input  wire [31:0] in_data,
  input  wire        end_req,           // pulse: queue an end-of-stream marker
  input  wire        fifo_full,         // registered full flag of the FIFO (reflects every earlier push)
  output wire        wr_en,             // same-cycle write: decision and push see the same fifo_full
  output wire [32:0] wr_data,
  output reg  [63:0] dropped,           // samples dropped since the last clear
  output reg         overflow_evt,      // one cycle when dropping starts
  output wire        dropping           // level: a gap is pending
);
  reg  [31:0] gap;
  reg         end_pending;
  wire        gap_sat   = &gap;
  wire        flush_gap = (gap != 32'd0) & ~fifo_full;                 // gap marker goes first
  wire        flush_end = end_pending & (gap == 32'd0) & ~fifo_full;   // then the end marker
  wire        marker    = flush_gap | flush_end;

  assign dropping = (gap != 32'd0);
  assign wr_en    = ~fifo_full & ((gap != 32'd0) | end_pending | in_valid);
  assign wr_data  = flush_gap ? {1'b1, gap} : flush_end ? {1'b1, 32'd0} : {1'b0, in_data};

  always @(posedge clk)
    if (rst) begin
      gap          <= 32'd0;
      end_pending  <= 1'b0;
      dropped      <= 64'd0;
      overflow_evt <= 1'b0;
    end else if (flush) begin
      gap          <= 32'd0;
      end_pending  <= 1'b0;
      overflow_evt <= 1'b0;
      if (counter_clear) dropped <= 64'd0;
    end else begin
      overflow_evt <= 1'b0;
      if (end_req)        end_pending <= 1'b1;
      else if (flush_end) end_pending <= 1'b0;
      if (marker) begin
        // a sample arriving with a marker is dropped and opens a new gap
        gap <= in_valid ? 32'd1 : 32'd0;
      end else if (in_valid & fifo_full) begin
        if (!gap_sat) gap <= gap + 1'b1;
        if (gap == 32'd0) overflow_evt <= 1'b1;
      end
      if (counter_clear)
        dropped <= 64'd0;
      else if (in_valid & (fifo_full | marker))
        dropped <= dropped + 1'b1;
    end
endmodule

module perir_rx_path (
  input  wire        clk,               // rf_clk (ADI l_clk)
  input  wire        rst,

  // ADI axi_ad9361 channel 0
  input  wire        adc_valid_i0,
  input  wire [15:0] adc_data_i0,
  input  wire [15:0] adc_data_q0,

  // control (already synchronised to rf_clk)
  input  wire        rx_en,
  input  wire [1:0]  rx_dest,           // 1 = PCIe, 2 = USB
  input  wire        flush,             // RX flush, see perir_gap_writer
  input  wire        counter_clear,

  // PCIe branch FIFO write port
  input  wire        pcie_full,
  output wire        pcie_wr,
  output wire [32:0] pcie_data,

  // USB branch, raw samples for the decimator (Phase 4)
  output reg         usb_valid,
  output reg  [31:0] usb_data,
  output reg         usb_end,           // one cycle after the last USB sample of a stream

  // status
  output wire [63:0] pcie_dropped,
  output wire        pcie_overflow_evt,
  output wire        pcie_dropping
);
  // CS16 word {Q[15:0], I[15:0]}, each component shifted left by 4
  wire [31:0] sample = {adc_data_q0[11:0], 4'b0000, adc_data_i0[11:0], 4'b0000};
  wire unused_sign = &{1'b0, adc_data_i0[15:12], adc_data_q0[15:12]};

  reg        s_valid_pcie;
  reg [31:0] s_data;

  // end of a PCIe stream: RX_EN (or the PCIe destination) went away. Delayed one cycle so
  // the marker follows the last sample registered in s_valid_pcie.
  wire pcie_en = rx_en & (rx_dest == 2'd1);
  reg  pcie_en_q, pcie_end;
  wire usb_en = rx_en & (rx_dest == 2'd2);
  reg  usb_en_q;

  always @(posedge clk)
    if (rst) begin
      s_valid_pcie <= 1'b0;
      pcie_en_q    <= 1'b0;
      pcie_end     <= 1'b0;
      usb_valid    <= 1'b0;
      usb_en_q     <= 1'b0;
      usb_end      <= 1'b0;
      s_data       <= 32'd0;
      usb_data     <= 32'd0;
    end else begin
      s_valid_pcie <= adc_valid_i0 & pcie_en;
      pcie_en_q    <= pcie_en;
      pcie_end     <= pcie_en_q & ~pcie_en;
      usb_valid    <= adc_valid_i0 & usb_en;
      usb_en_q     <= usb_en;
      usb_end      <= usb_en_q & ~usb_en;
      s_data       <= sample;
      usb_data     <= sample;
    end

  perir_gap_writer u_pcie_writer (
    .clk(clk), .rst(rst), .flush(flush), .counter_clear(counter_clear),
    .in_valid(s_valid_pcie), .in_data(s_data), .end_req(pcie_end), .fifo_full(pcie_full),
    .wr_en(pcie_wr), .wr_data(pcie_data),
    .dropped(pcie_dropped), .overflow_evt(pcie_overflow_evt), .dropping(pcie_dropping));
endmodule

`default_nettype wire

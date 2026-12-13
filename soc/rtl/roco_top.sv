/// @file roco_top.sv
/// @brief ECP5 board top level for the roco SoC.
///
/// @details
/// A 24 MHz reference on ball A4 drives an EHXPLLL that produces a 96 MHz
/// SDRAM clock (CLKOP) and a phase-aligned 48 MHz core clock (CLKOS with
/// `CLKOS_DIV = 2 * CLKOP_DIV`). The SoC drives the 16-bit SDRAM, the
/// FT2232H UART, SPI flash, and four user LEDs, and samples two user buttons.
///
/// `app_reset_n` is the active-low board reset. Its unsynchronized release
/// is filtered in each clock domain by a three-flop synchronizer, and the
/// PLL lock is required before either domain leaves reset.
///
/// @note The SDRAM clock is the 96 MHz output routed to ball C13. Its
/// clock-to-pin delay and board skew must be checked against the
/// IS42S16160J timing at 96 MHz; the clock is not phase shifted. This file
/// contains the ECP5 PLL primitive and is excluded from simulation.
///
/// @see roco_soc

`default_nettype none

/// @brief Board wrapper: PLL, reset synchronization, and pin mapping.
///
/// @details
/// CLKOS is shifted by one CLKOP period so Diamond relates coincident
/// active edges instead of imposing a full CLKOP cycle of hold skew.
/// A halted program displays `1xxx` on the LEDs, where the low three bits
/// are the exit code.
module roco_top (
  input logic clk_24,  ///< 24 MHz board reference clock.
  input logic app_reset_n,  ///< Active-low board reset.
  input logic [1:0] user_button_n,  ///< Active-low user buttons.
  input logic uart_rx,  ///< UART receive line.
  output logic uart_tx,  ///< UART transmit line.
  output logic [3:0] user_led,  ///< User LEDs.
  output logic flash_cs_n,  ///< Flash select after FPGA configuration.
  output logic flash_mosi,  ///< Flash serial command and write data.
  input logic flash_miso,  ///< Flash serial read data.
  output logic flash_wp_n,  ///< Inactive write-protect input in SPI mode.
  output logic flash_hold_n,  ///< Inactive hold input in SPI mode.
  /// @name SDRAM device pins
  /// @{
  output logic [12:0] sdram_a,  ///< Address and command bits.
  output logic [1:0] sdram_ba,  ///< Bank address.
  output logic [1:0] sdram_dqm,  ///< Byte data masks.
  output logic sdram_cs_n,  ///< Chip select, active low.
  output logic sdram_ras_n,  ///< Row address strobe, active low.
  output logic sdram_cas_n,  ///< Column address strobe, active low.
  output logic sdram_we_n,  ///< Write enable, active low.
  output logic sdram_cke,  ///< Clock enable.
  output logic sdram_clk,  ///< SDRAM clock output.
  inout wire [15:0] sdram_dq  ///< Bidirectional SDRAM data bus.
  /// @}
);

  localparam int CORE_CLK_HZ = 48_000_000;
  localparam int MEM_CLK_HZ  = 96_000_000;

  logic clk_core;
  logic clk_mem;
  logic pll_locked;
  logic unused_clk_os2;
  logic unused_clk_os3;
  logic unused_pll_intlock;
  logic unused_pll_refclk;
  logic unused_pll_clkintfb;

  EHXPLLL #(
      .CLKI_DIV(1),
      .CLKFB_DIV(4),
      .CLKOP_DIV(6),
      .CLKOP_ENABLE("ENABLED"),
      .CLKOP_CPHASE(0),
      .CLKOP_FPHASE(0),
      .CLKOS_DIV(12),
      .CLKOS_ENABLE("ENABLED"),
      // Shift CLKOS by one CLKOP period (six VCO cycles). The active
      // edges remain coincident, but Diamond relates the coincident
      // edges instead of imposing a full CLKOP cycle of hold skew.
      .CLKOS_CPHASE(6),
      .CLKOS_FPHASE(0),
      .FEEDBK_PATH("INT_OP"),
      .OUTDIVIDER_MUXA("DIVA"),
      .OUTDIVIDER_MUXB("DIVB"),
      .OUTDIVIDER_MUXC("DIVC"),
      .OUTDIVIDER_MUXD("DIVD"),
      .PLLRST_ENA("DISABLED"),
      .STDBY_ENABLE("DISABLED"),
      .DPHASE_SOURCE("DISABLED"),
      .INTFB_WAKE("DISABLED"),
      .REFIN_RESET("DISABLED"),
      .SYNC_ENABLE("DISABLED"),
      .PLL_LOCK_MODE(0),
      .PLL_LOCK_DELAY(200)
  ) u_pll (
      .CLKI(clk_24),
      .CLKFB(1'b0),
      .RST(1'b0),
      .STDBY(1'b0),
      .PHASESEL0(1'b0),
      .PHASESEL1(1'b0),
      .PHASEDIR(1'b0),
      .PHASESTEP(1'b0),
      .PHASELOADREG(1'b0),
      .PLLWAKESYNC(1'b0),
      .ENCLKOP(1'b1),
      .ENCLKOS(1'b1),
      .ENCLKOS2(1'b0),
      .ENCLKOS3(1'b0),
      .CLKOP(clk_mem),
      .CLKOS(clk_core),
      .CLKOS2(unused_clk_os2),
      .CLKOS3(unused_clk_os3),
      .LOCK(pll_locked),
      .INTLOCK(unused_pll_intlock),
      .REFCLK(unused_pll_refclk),
      .CLKINTFB(unused_pll_clkintfb)
  );

  logic [2:0] rst_core_sync, rst_mem_sync;
  logic [1:0] btn_meta;
  logic [1:0] btn_sync;

  always_ff @(posedge clk_core) begin
    rst_core_sync <= {rst_core_sync[1:0], (app_reset_n && pll_locked)};
    btn_meta <= ~user_button_n;
    btn_sync <= btn_meta;
  end

  always_ff @(posedge clk_mem) begin
    rst_mem_sync <= {rst_mem_sync[1:0], (app_reset_n && pll_locked)};
  end

  logic rst_core_raw, rst_mem_raw;
  logic rst_core, rst_mem;
  assign rst_core_raw = !rst_core_sync[2];
  assign rst_mem_raw = !rst_mem_sync[2];
`ifdef YOSYS
`ifndef FORMAL
  // Promote high-fanout resets onto dedicated ECP5 primary global trees
  // so nextpnr-ecp5 does not route ~3k LSR pins through fabric.
  DCCA u_rst_core_glb (
      .CLKI(rst_core_raw),
      .CE(1'b1),
      .CLKO(rst_core)
  );
  DCCA u_rst_mem_glb (
      .CLKI(rst_mem_raw),
      .CE(1'b1),
      .CLKO(rst_mem)
  );
`else
  assign rst_core = rst_core_raw;
  assign rst_mem = rst_mem_raw;
`endif
`else
  assign rst_core = rst_core_raw;
  assign rst_mem = rst_mem_raw;
`endif

  logic [3:0] soc_leds;
  logic soc_halted;
  logic [2:0] soc_exit_code;
  logic [31:3] unused_exit_code;
  logic unused_trace_valid;
  logic [31:0] unused_trace_pc;
  logic [31:0] unused_trace_instr;
  logic [4:0] unused_trace_rd;
  logic [31:0] unused_trace_wdata;
  logic unused_trace1_valid;
  logic [31:0] unused_trace1_pc;
  logic [31:0] unused_trace1_instr;
  logic [4:0] unused_trace1_rd;
  logic [31:0] unused_trace1_wdata;
  logic [15:0] sdram_dq_out;
  logic sdram_dq_oe;
  logic [15:0] sdram_dq_in;
  logic flash_sck;

  USRMCLK u_flash_clock (
      .USRMCLKI(flash_sck),
      .USRMCLKTS(flash_cs_n)
  )  /* synthesis syn_noprune=1 */;
  assign flash_wp_n = 1'b1;
  assign flash_hold_n = 1'b1;

  roco_soc #(
      .CLK_HZ(CORE_CLK_HZ),
      .MEM_CLK_HZ(MEM_CLK_HZ),
      .BAUD(115200),
      .BOOT_OVERRIDE(1'b0),
      .FLASH_ENABLE(1'b1),
      // The 85F fits full-size caches for both harts: 2 KiB I$ and
      // 4 KiB D$ per hart. The hub and coherence protocol are
      // geometry-agnostic (see docs/bus.md).
      .ICACHE_LINES(128),
      .DCACHE_LINES(128)
  ) u_soc (
      .clk(clk_core),
      .rst(rst_core),
      .clk_mem(clk_mem),
      .rst_mem(rst_mem),
      .buttons(btn_sync),
      .leds(soc_leds),
      .uart_rx(uart_rx),
      .uart_tx(uart_tx),
      .flash_sck(flash_sck),
      .flash_cs_n(flash_cs_n),
      .flash_mosi(flash_mosi),
      .flash_miso(flash_miso),
      .sdram_a(sdram_a),
      .sdram_ba(sdram_ba),
      .sdram_dqm(sdram_dqm),
      .sdram_cs_n(sdram_cs_n),
      .sdram_ras_n(sdram_ras_n),
      .sdram_cas_n(sdram_cas_n),
      .sdram_we_n(sdram_we_n),
      .sdram_cke(sdram_cke),
      .sdram_clk(sdram_clk),
      .sdram_dq_out(sdram_dq_out),
      .sdram_dq_oe(sdram_dq_oe),
      .sdram_dq_in(sdram_dq_in),
      .halted(soc_halted),
      .exit_code({unused_exit_code, soc_exit_code}),
      .trace0_valid(unused_trace_valid),
      .trace0_pc(unused_trace_pc),
      .trace0_instr(unused_trace_instr),
      .trace0_rd(unused_trace_rd),
      .trace0_wdata(unused_trace_wdata),
      .trace1_valid(unused_trace1_valid),
      .trace1_pc(unused_trace1_pc),
      .trace1_instr(unused_trace1_instr),
      .trace1_rd(unused_trace1_rd),
      .trace1_wdata(unused_trace1_wdata)
  );

  assign sdram_dq = sdram_dq_oe ? sdram_dq_out : 16'hzzzz;
  assign sdram_dq_in = sdram_dq;

  // A halted program shows 1xxx on the LEDs: the high bit marks halt and
  // the low three bits are the exit code (001 for the usual PASS value).
  assign user_led = soc_halted ? {1'b1, soc_exit_code} : soc_leds;

endmodule : roco_top

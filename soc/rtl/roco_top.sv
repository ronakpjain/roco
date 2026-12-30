/// @file roco_top.sv
/// @brief ECP5 board top level for the roco SoC.
///
/// @details
/// In the performance build a 24 MHz reference on ball A4 drives an EHXPLLL that produces a 96 MHz
/// SDRAM clock (CLKOP) and a phase-aligned 48 MHz core clock (CLKOS with
/// `CLKOS_DIV = 2 * CLKOP_DIV`). The SoC drives the 16-bit SDRAM, the
/// FT2232H UART, SPI flash, and four user LEDs, and samples two user buttons.
///
/// `app_reset_n` is the active-low board reset. Its unsynchronized release
/// is filtered in each clock domain by a three-flop synchronizer, and the
/// PLL lock is required before either domain leaves reset.
///
/// @note CLKOS2 drives a phase-shifted clock to C13 via ODDRX1F.
/// The W9825G6KH captures registered command and write data. This file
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
`ifdef ROCO_BRINGUP
  localparam int MEM_CLK_HZ = 48_000_000;
  localparam int MEM_DIV = 12;
  localparam int FEEDBACK_DIV = 2;
  localparam int CORE_PHASE = 0;
  // Four VCO periods (6.94 ns) after launch, leaving 13.89 ns for reads.
  localparam int FORWARD_PHASE = 4;
  localparam int FORWARD_FINE = 0;
`else
  localparam int MEM_CLK_HZ = 96_000_000;
  localparam int MEM_DIV = 6;
  localparam int FEEDBACK_DIV = 4;
  localparam int CORE_PHASE = 6;
  // 3.125 VCO periods (5.43 ns) after launch. DQ capture below uses this
  // same forwarded clock, so moving it later costs read setup only through
  // the clock board delay already in the external budget. The value
  // balances write setup against the PLL phase-accuracy allowance in
  // the external screen (pcb/scripts/si.py).
  localparam int FORWARD_PHASE = 3;
  localparam int FORWARD_FINE = 1;
`endif

  logic clk_core;
  logic clk_mem;
  logic pll_locked;
  logic clk_forward;
  logic unused_clk_os3;
  logic unused_pll_intlock;
  logic unused_pll_refclk;
  logic unused_pll_clkintfb;

  EHXPLLL #(
      .CLKI_DIV(1),
      .CLKFB_DIV(FEEDBACK_DIV),
      .CLKOP_DIV(MEM_DIV),
      .CLKOP_ENABLE("ENABLED"),
      .CLKOP_CPHASE(0),
      .CLKOP_FPHASE(0),
      .CLKOS_DIV(12),
      .CLKOS_ENABLE("ENABLED"),
      // Shift CLKOS by one CLKOP period (six VCO cycles). The active
      // edges remain coincident, but Diamond relates the coincident
      // edges instead of imposing a full CLKOP cycle of hold skew.
      .CLKOS_CPHASE(CORE_PHASE),
      .CLKOS_FPHASE(0),
      // Delay the forwarded clock from CLKOP by FORWARD_PHASE/FINE cycles.
      .CLKOS2_DIV(MEM_DIV),
      .CLKOS2_ENABLE("ENABLED"),
      .CLKOS2_CPHASE(FORWARD_PHASE),
      .CLKOS2_FPHASE(FORWARD_FINE),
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
      .ENCLKOS2(1'b1),
      .ENCLKOS3(1'b0),
      .CLKOP(clk_mem),
      .CLKOS(clk_core),
      .CLKOS2(clk_forward),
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
  logic [12:0] cmd_a;
  logic [1:0] cmd_ba, cmd_dqm;
  logic cmd_cs_n, cmd_ras_n, cmd_cas_n, cmd_we_n, unused_sdram_clk;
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
      .SDRAM_IO_REG(1'b1),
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
      .sdram_a(cmd_a),
      .sdram_ba(cmd_ba),
      .sdram_dqm(cmd_dqm),
      .sdram_cs_n(cmd_cs_n),
      .sdram_ras_n(cmd_ras_n),
      .sdram_cas_n(cmd_cas_n),
      .sdram_we_n(cmd_we_n),
      .sdram_cke(sdram_cke),
      .sdram_clk(unused_sdram_clk),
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

  // Use the pad registers for both directions and for each tristate.
  // The shifted clock samples the command launched on this memory edge.
  ODDRX1F u_clock (
      .SCLK(clk_forward),
      .RST(1'b0),
      .D0(1'b1),
      .D1(1'b0),
      .Q(sdram_clk)
  );
  wire [20:0] cmd = {cmd_a, cmd_ba, cmd_dqm, cmd_cs_n, cmd_ras_n, cmd_cas_n, cmd_we_n};
  // Isolate the command decoder from fanout to the entire I/O bank.
  logic [20:0] launch_cmd;
  logic [15:0] launch_data;
  logic launch_disable;
  always_ff @(posedge clk_mem) begin
    launch_cmd <= rst_mem ? '1 : cmd;
    launch_data <= sdram_dq_out;
    launch_disable <= rst_mem || !sdram_dq_oe;
  end
  wire [20:0] pins;
  assign {sdram_a, sdram_ba, sdram_dqm, sdram_cs_n, sdram_ras_n, sdram_cas_n, sdram_we_n} = pins;
  for (genvar i = 0; i < 21; i++) begin : g_cmd
    OFS1P3BX u_cmd (
        .SCLK(clk_mem),
        .PD(rst_mem),
        .SP(1'b1),
        .D(launch_cmd[i]),
        .Q(pins[i])
    );
  end
  for (genvar i = 0; i < 16; i++) begin : g_dq
    wire tx, rx, disable_tx;
    OFS1P3DX u_tx (
        .SCLK(clk_mem),
        .CD(rst_mem),
        .SP(1'b1),
        .D(launch_data[i]),
        .Q(tx)
    );
    (* keep *) OFS1P3BX u_oe (
        .SCLK(clk_mem),
        .PD(rst_mem),
        .SP(1'b1),
        .D(launch_disable),
        .Q(disable_tx)
    );
    // Capture DQ on the forwarded SDRAM clock. The beats are launched by
    // that clock at U10; sampling them here keeps read setup independent
    // of the chosen forward phase except for board clock/data skew.
    // A fabric register, not the IOLOGIC input FF: nextpnr will not pack
    // a second clock into the same IOL as the clk_mem output registers.
    // scripts/place_dq_capture.py pins these beside their pads; the
    // pad-to-register route is otherwise untimed and ran to 5.4 ns.
    always_ff @(posedge clk_forward or posedge rst_mem) begin
      if (rst_mem) begin
        sdram_dq_in[i] <= 1'b0;
      end else begin
        sdram_dq_in[i] <= rx;
      end
    end
    BB u_pad (
        .I(tx),
        .T(disable_tx),
        .O(rx),
        .B(sdram_dq[i])
    );
  end

  // A halted program shows 1xxx on the LEDs: the high bit marks halt and
  // the low three bits are the exit code (001 for the usual PASS value).
  assign user_led = soc_halted ? {1'b1, soc_exit_code} : soc_leds;

endmodule : roco_top

/// @file roco_soc.sv
/// @brief Dual-hart RISC-V SoC with caches, Sv32, and SDRAM.
///
/// @details
/// Two RV32 hart tiles (`roco_soc_hart`, `mhartid` 0/1) with Sv32 MMUs and
/// private I/D caches share an SDRAM controller in a faster memory clock
/// domain behind an AXI CDC bridge, a UART, a boot loader with optional SPI
/// flash cold boot, and memory-mapped timer, LEDs, buttons, cache counters,
/// and boot status. AXI4 connects the caches, boot loader, walkers, and MMIO
/// ports; a snooping hub serializes exclusive D-cache fills (see
/// `docs/bus.md`).
///
/// Hart1 spins in reset until hart0 publishes its entry point at `0x110`
/// and writes the release register at `0x114`. A boot restart re-parks
/// hart1 and drains both caches before the new image runs.
///
/// Memory map:
/// - `0x1000_0000`: SDRAM, 32 MiB (cached)
/// - `0x8000_0000`: UART data (read pops RX, write pushes TX)
/// - `0x8000_0004`: UART status `[0] tx_ready [1] rx_valid [3] rx_overflow`
/// - `0x8000_0010`: LEDs
/// - `0x8000_0014`: buttons
/// - `0x8000_0018`/`0x8000_001c`: mtime low/high
/// - `0x8000_0020`/`0x8000_0024`: hart0 mtimecmp low/high
/// - `0x8000_0028`/`0x8000_002c`: hart0/hart1 timer pending
/// - `0x8000_0030`..`0x8000_003c`: cache hit/miss counters
/// - `0x8000_0050`/`0x8000_0054`: hart0/hart1 software interrupt
/// - `0x8000_0060`/`0x8000_0064`: hart1 mtimecmp low/high
/// - `0x8000_0100`: boot status `[0] done [1] busy [2] error`
/// - `0x8000_0104`: loaded image base
/// - `0x8000_0108`: write to restart the boot loader
/// - `0x8000_010c`: warm-boot capability magic (read) / committed entry (write)
/// - `0x8000_0110`: hart1 boot address
/// - `0x8000_0114`: hart1 release (write releases, read shows status)
/// - `0x8000_0200`..`0x8000_0208`: optional SPI flash controller
/// - `0x8000_1000`: tohost; write halts both cores and records the exit code
///
/// @note Instruction fetch outside SDRAM returns an illegal instruction,
/// which traps through mtvec. The caches and SDRAM controller keep running
/// through CPU reset so accepted AXI transactions always drain.
///
/// @see roco_top
/// @see roco_soc_hart
/// @see docs/bus.md

`include "axi4_defs.svh"
`default_nettype none

/// @brief Board-independent dual-core SoC.
///
/// @details
/// FENCE.I/SFENCE.VMA is serialized by one fence engine: the requester's
/// D-cache writes back and drains, then both I-caches are invalidated and
/// the peer's MMU receives a single shootdown pulse. A boot restart performs
/// the same maintenance before releasing either core.
module roco_soc #(
    /// Core clock frequency in Hz.
    parameter int CLK_HZ = 48_000_000,
    /// Memory clock for the SDRAM controller and adapter.
    parameter int MEM_CLK_HZ = 96_000_000,
    /// Extra read latency from the registered board PHY.
    parameter bit SDRAM_IO_REG = 1'b0,
    /// SDRAM power-up delay in memory-clock cycles.
    parameter int SDRAM_POWERUP = MEM_CLK_HZ / 5000,
    /// UART line rate in bits per second.
    parameter int BAUD = 115200,
    /// Skip the UART image load and boot directly from SDRAM.
    parameter bit BOOT_OVERRIDE = 1'b0,
    /// Expose the SPI flash controller and try the OS slot on cold start.
    parameter bit FLASH_ENABLE = 1'b0,
    /// Number of instruction-cache lines per hart.
    parameter int ICACHE_LINES = 128,
    /// Number of data-cache lines per hart.
    parameter int DCACHE_LINES = 128
) (
  /// @name Clocks and resets
  /// @{
  input logic clk,  ///< Core and fabric clock.
  input logic rst,  ///< Core-domain asynchronous reset.
  input logic clk_mem,  ///< Memory-domain clock; tie to `clk` in simulation.
  input logic rst_mem,  ///< Memory-domain asynchronous reset.
  /// @}
  /// @name Board I/O
  /// @{
  input logic [1:0] buttons,  ///< Board buttons.
  output logic [3:0] leds,  ///< Board LEDs.
  input logic uart_rx,  ///< UART receive line.
  output logic uart_tx,  ///< UART transmit line.
  output logic flash_sck,  ///< SPI flash clock.
  output logic flash_cs_n,  ///< SPI flash chip select.
  output logic flash_mosi,  ///< SPI flash serial output.
  input logic flash_miso,  ///< SPI flash serial input.
  /// @}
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
  output logic sdram_clk,  ///< SDRAM clock.
  output logic [15:0] sdram_dq_out,  ///< Write data.
  output logic sdram_dq_oe,  ///< Data output enable.
  input logic [15:0] sdram_dq_in,  ///< Read data.
  /// @}
  /// @name Test and debug status
  /// @{
  output logic halted,  ///< A core wrote tohost.
  output logic [31:0] exit_code,  ///< Value written to tohost.
  /// @}
  /// @name Hart0 retire trace (simulation and debug)
  /// @{
  output logic trace0_valid,
  output logic [31:0] trace0_pc,
  output logic [31:0] trace0_instr,
  output logic [4:0] trace0_rd,
  output logic [31:0] trace0_wdata,
  /// @}
  /// @name Hart1 retire trace (simulation and debug)
  /// @{
  output logic trace1_valid,
  output logic [31:0] trace1_pc,
  output logic [31:0] trace1_instr,
  output logic [4:0] trace1_rd,
  output logic [31:0] trace1_wdata
  /// @}
);

  // ------------------------------------------------ Formal observation nets
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
  `include "checks/bus/axi_sdram_state.svh"
  logic f_ctrl_busy, f_ctrl_read_owned, f_ctrl_we;
  logic [22:0] f_ctrl_addr;
  logic [3:0] f_ctrl_len;
  logic [4:0] f_ctrl_read_count, f_ctrl_write_count, f_ctrl_pins_written;
  logic [14:0] f_pin_row;
  logic [1:0] f_w_entries;
  axi4_w_t f_w_tail;
  logic r_waiting;
  axi4_r_t saved_r;
  logic [22:0] saved_r_word;
  logic b_waiting;
  axi4_b_t saved_b;
  logic [1:0] f_ram_r_m0_count, f_ram_r_m1_count;
  axi4_r_t f_ram_r_m0_head, f_ram_r_m1_head;
  logic [1:0] dc0_axi_state, dc1_axi_state, ic0_axi_state, ic1_axi_state;
  logic f_ram_rd_data;
  logic [1:0] f_ram_wr_phase, f_ram_ar_count0;
  logic [22:0] dc0_write_line, dc1_write_line;
  logic [2:0] dc0_beat, dc1_beat;
  logic [3:0] dc0_axi_rem, dc1_axi_rem, boot_axi_rem;
  logic [1:0] boot_axi_state;
`endif
`ifdef FORMAL
  logic imem0_req, imem1_req;
  logic [31:0] imem0_addr, imem1_addr;
  logic imem0_in_sdram, imem1_in_sdram;
  logic imem0_rsp_valid, imem1_rsp_valid;
  logic [31:0] imem0_rsp_addr, imem1_rsp_addr;
  logic [31:0] imem0_rsp_data, imem1_rsp_data;
  logic i0_unc_rsp, i1_unc_rsp;
  logic ic0_cpu_rsp, ic1_cpu_rsp;
  logic [31:0] ic0_cpu_rsp_data, ic1_cpu_rsp_data;
  logic ic0_mem_req, ic1_mem_req;
  logic ic0_mem_ready, ic1_mem_ready;
  logic [22:0] ic0_mem_word_addr, ic1_mem_word_addr;
  logic [3:0] ic0_mem_len, ic1_mem_len;
  logic ic0_mem_rvalid, ic1_mem_rvalid;
  logic [31:0] ic0_mem_rdata, ic1_mem_rdata;
  logic dmem0_lu_valid, dmem1_lu_valid;
  logic [31:2] dmem0_lu_addr, dmem1_lu_addr;
  logic dmem0_lu_in_sdram, dmem1_lu_in_sdram;
  logic dmem0_req, dmem1_req;
  logic dmem0_valid, dmem1_valid;
  logic dmem0_amo_read, dmem1_amo_read;
  logic dmem0_we, dmem1_we;
  logic dmem0_in_sdram, dmem1_in_sdram;
  logic [31:0] dmem0_addr, dmem1_addr;
  logic dc0_cm_ready, dc1_cm_ready;
  logic dc0_mem_req, dc1_mem_req;
  logic dc0_mem_ready, dc1_mem_ready;
  logic dc0_mem_we, dc1_mem_we;
  logic [22:0] dc0_mem_word_addr, dc1_mem_word_addr;
  logic [3:0] dc0_mem_len, dc1_mem_len;
  logic dc0_mem_wvalid, dc1_mem_wvalid;
  logic dc0_mem_wready, dc1_mem_wready;
  logic [31:0] dc0_mem_wdata, dc1_mem_wdata;
  logic [3:0] dc0_mem_wbe, dc1_mem_wbe;
  logic dc0_mem_rvalid, dc1_mem_rvalid;
  logic [31:0] dc0_mem_rdata, dc1_mem_rdata;
  logic mmio0_done, mmio1_done;
  logic mmio0_read_done, mmio1_read_done;
  logic mmio0_write_done, mmio1_write_done;
  logic [31:0] mmio0_rsp_data, mmio1_rsp_data;
`endif
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
  logic f_mem_packet, f_mem_packet1;
`endif
`ifdef ROCO_SOC_DCACHE_MEMORY_FORMAL
  logic [22:0] f_dc_beat_word;
  logic f_dc_memory_active, f_dc_memory_write;
  logic [4:0] f_dc_write_left, f_dc_cache_read_left;
  logic f_dc_checker_pending, f_dc_checker_abandoned;
  logic [22:0] f_dc_checker_cpu_word;
  logic [31:0] f_dc_arch_data;
  logic [3:0] dc0_probe_hit, dc1_probe_hit;
  logic [3:0] dc0_probe_dirty, dc1_probe_dirty;
  logic [3:0] dc0_state, dc1_state;
  logic dc0_flush_active, dc1_flush_active;
  logic dc0_probe_active, dc1_probe_active;
  logic dc0_probe_pending, dc1_probe_pending;
  logic dc0_probe_entry, dc1_probe_entry;
  logic dc0_full_entry, dc1_full_entry;
  logic dc0_resume_fill, dc1_resume_fill;
  logic dc0_pending_miss, dc1_pending_miss;
  logic dc0_lookup_valid, dc1_lookup_valid;
  logic dc0_lookup_hit, dc1_lookup_hit;
  logic dc0_replay_lookup, dc1_replay_lookup;
  logic dc0_snoop_q_valid, dc1_snoop_q_valid;
  logic dc0_snoop_q_match, dc1_snoop_q_match;
  logic dc0_snoop_q_dirty, dc1_snoop_q_dirty;
  logic [22:0] dc0_snoop_line, dc1_snoop_line;
  logic dc0_snoop_drop, dc1_snoop_drop;
  logic dc0_snoop_probe_match, dc1_snoop_probe_match;
  logic dc0_filling, dc1_filling;
  logic dc0_flush_busy, dc1_flush_busy;
`endif
`ifdef ROCO_SOC_ICACHE_MEMORY_FORMAL
  logic f_instruction_coherent;
  always_ff @(posedge clk) begin
    if (rst) f_instruction_coherent <= 1'b1;
    else if (dmem0_req && dmem0_in_sdram && dmem0_we && dmem0_addr[24:2] == cell_addr)
      f_instruction_coherent <= 1'b0;
    else if (icache_flush) f_instruction_coherent <= 1'b1;
    if (!rst && f_instruction_coherent) assert (f_dc_arch_data == native_cell);
    if (!rst && core0_rst && !boot_cache_maintenance) assert (f_instruction_coherent);
    if (!rst && icache_flush) begin
      assert (!dmem0_req);
      assert (f_dc_arch_data == native_cell);
    end
  end
`endif
`ifdef ROCO_SOC_FENCE_FORMAL
  logic f_dc_idle, f_dc_lookup_pending;
`endif
`ifdef ROCO_SOC_GPR_FORMAL
  (* anyconst *) logic [4:0] f_gpr_watch_addr;
`endif
`ifdef ROCO_SOC_MMIO_FORMAL
  logic [3:0] f_periph_read_owner, f_periph_write_owner;
  logic [1:0] f_periph_rd_phase, f_periph_wr_phase;
  logic [1:0] f_m4_r_count, f_m8_r_count, f_m4_b_count, f_m8_b_count;
  logic [39:0] f_m4_r_head, f_m8_r_head;
  logic [6:0] f_m4_b_head, f_m8_b_head;
  logic [2:0] f_apb_state;
`endif
`ifdef ROCO_SOC_CONTROL_FORMAL
  logic f_warm_commit;
`endif
`ifdef ROCO_SOC_RAM_FORMAL
  logic [4:0] f_d_write_left, f_d1_write_left, f_boot_write_left;
  logic f_boot_write_owned;
  logic f_ram_wphase;
  logic [3:0] f_ram_wowner;
`endif
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
  logic f_ram_read_d, f_ram_read_i, f_ram_read_d1, f_ram_read_i1;
  logic [8:0] f_adapter_read_left;
`endif

  // ------------------------------------------------ Inter-hart & SoC state
  logic core0_rst, core1_rst, cache_rst;
  logic irq_timer0, irq_timer1, irq_software0, irq_software1;
  logic res0_store_valid, res1_store_valid;
  logic [29:0] res0_store_addr, res1_store_addr;
  logic ic0_hit, ic0_miss, dc0_hit, dc0_miss;
  logic ic1_hit, ic1_miss, dc1_hit, dc1_miss;
  logic mmio0_commit, mmio1_commit;

  // Coherence hub signals.
  logic need0_fill, need1_fill;
  logic [22:0] dc0_miss_line, dc1_miss_line;
  logic fill0_accept, fill1_accept;
  logic fill0_rlast, fill1_rlast;
  logic dc0_snoop_dirty, dc1_snoop_dirty;
  logic hub_snoop0_valid, hub_snoop1_valid;
  logic [2:0] hub_state;
  logic hub_owner;
  logic [22:0] hub_addr;
  logic grant0_fill, grant1_fill;
  logic unused_hub_state;
  assign unused_hub_state = ^hub_state;
  logic hub_inv0, hub_inv1;
  logic hub_wb0, hub_wb1, hub_wb_done0, hub_wb_done1;

  // Fence and cache-maintenance sequencer signals.
  logic core0_fence_req, core1_fence_req;
  logic fence_done0, fence_done1;
  logic fence_owner;
  logic remote_tlb_flush0, remote_tlb_flush1;
  logic dcache_flush, dcache_flush0, dcache_flush1;
  logic peer_tlb_pulse;
  logic dcache_flush_done0, dcache_flush_done1;
  logic icache_flush;
  logic [1:0] fence_state;
  logic unused_fence_state;
  assign unused_fence_state = ^fence_state;
  logic boot_cache_maintenance;

  // Bootloader and warm-boot signals.
  logic boot_axi_ready, boot_axi_busy;
  logic boot_rx_ready;
  logic [7:0] boot_tx_data;
  logic boot_tx_valid, boot_tx_ready, loader_tx_valid;
  logic flash_owns_boot, flash_suppress_tx, flash_restart;
  logic flash_rx_valid;
  logic [7:0] flash_rx_data;
  logic flash_mmio, flash_pready, devices_pready;
  logic [31:0] flash_rdata, devices_rdata;
  logic boot_mem_req, boot_mem_ready;
  logic boot_mem_wvalid, boot_mem_wready;
  logic [22:0] boot_mem_word_addr;
  logic [31:0] boot_mem_wdata;
  logic [3:0] boot_mem_wbe;
  logic boot_done, boot_busy, boot_error;
  logic [31:0] boot_addr;
  logic boot_restart, boot_done_eff, boot_release;
  logic unused_boot_release;
  assign unused_boot_release = ^boot_release;
  logic [31:0] warm_entry;
  logic warm_active, warm_restart;
  logic halted_hart0, halted_hart1;
  logic [31:0] hart1_boot_addr;
  logic hart1_release;

  // UART signals.
  logic [7:0] uart_tx_data, uart_rx_data, mmio_tx_byte;
  logic uart_tx_valid, uart_tx_ready;
  logic uart_rx_valid, uart_rx_ready, uart_rx_overflow, uart_rx_clear;
  logic mmio_tx_push, mmio_rx_pop;

  // APB peripheral bus.
  logic [31:0] mmio_rdata;
  logic psel, penable, pwrite, pready;
  logic [31:0] paddr, pwdata;
  logic [15:0] unused_paddr_upper;
  assign unused_paddr_upper = paddr[31:16];
  logic [3:0] pstrb;
  logic [2:0] unused_pprot;

  // AXI4 fabric channels.
  axi4_ar_t i0_ar, d0_ar, ptw0_ar, mmio0_ar, boot_ar;
  axi4_aw_t i0_aw, d0_aw, mmio0_aw, boot_aw;
  axi4_w_t i0_w, d0_w, mmio0_w, boot_w;
  axi4_b_t i0_b, d0_b, mmio0_b, boot_b, unused_ptw_b;
  axi4_r_t i0_r, d0_r, ptw0_r, mmio0_r, boot_r;
  logic i0_arready, d0_arready, ptw0_ready, mmio0_arready, boot_arready;
  logic i0_awready, d0_awready, mmio0_awready, boot_awready;
  logic i0_wready, d0_wready, mmio0_wready, boot_wready;
  logic i0_rready, d0_rready, ptw0_r_ready, mmio0_rready, boot_rready;
  logic i0_bready, d0_bready, mmio0_bready, boot_bready;

  axi4_ar_t i1_ar, d1_ar, ptw1_ar, mmio1_ar;
  axi4_aw_t i1_aw, d1_aw, mmio1_aw;
  axi4_w_t i1_w, d1_w, mmio1_w;
  axi4_b_t i1_b, d1_b, mmio1_b, unused_ptw1_b;
  axi4_r_t i1_r, d1_r, ptw1_r, mmio1_r;
  logic i1_arready, d1_arready, ptw1_ready, mmio1_arready;
  logic i1_awready, d1_awready, mmio1_awready;
  logic i1_wready, d1_wready, mmio1_wready;
  logic i1_rready, d1_rready, ptw1_r_ready, mmio1_rready;
  logic i1_bready, d1_bready, mmio1_bready;

  axi4_ar_t ram_ar, periph_ar, mem_ram_ar;
  axi4_aw_t ram_aw, periph_aw, mem_ram_aw;
  axi4_w_t ram_w, periph_w, mem_ram_w;
  axi4_b_t ram_b, periph_b, mem_ram_b;
  axi4_r_t ram_r, periph_r, mem_ram_r;
  logic ram_arready, periph_arready, mem_ram_arready;
  logic ram_awready, periph_awready, mem_ram_awready;
  logic ram_wready, periph_wready, mem_ram_wready;
  logic ram_rready, periph_rready, mem_ram_rready;
  logic ram_bready, periph_bready, mem_ram_bready;

  logic unused_boot_done, unused_boot_rvalid, unused_boot_rlast;
  logic [31:0] unused_boot_rdata;
  logic unused_ptw_awready, unused_ptw_wready;
  logic unused_ptw1_awready, unused_ptw1_wready;

  // SDRAM controller interface (memory clock domain) and CDC status sync.
  logic c_req, c_ready, c_we;
  logic [22:0] c_word_addr;
  logic [3:0] c_len;
  logic c_wready, c_wvalid;
  logic [31:0] c_wdata;
  logic [3:0] c_wbe;
  logic c_rvalid;
  logic [31:0] c_rdata;
  logic unused_c_rlast;
  logic sdram_init_done;
  logic c_ready_sync0, c_ready_sync1, init_done_sync0, init_done_sync1;
  logic c_ready_synced, init_done_synced;

  // ------------------------------------------------ Boot & reset controller
  roco_soc_boot u_boot_ctrl (
      .clk(clk),
      .rst(rst),
      .boot_override(BOOT_OVERRIDE),
      .warm_active(warm_active),
      .boot_done(boot_done),
      .hart1_release(hart1_release),
      .boot_cache_maintenance(boot_cache_maintenance),
      .icache_flush(icache_flush),
      .boot_axi_ready(boot_axi_ready),
      .boot_axi_busy(boot_axi_busy),
      .boot_done_eff(boot_done_eff),
      .boot_release(boot_release),
      .core0_rst(core0_rst),
      .core1_rst(core1_rst),
      .cache_rst(cache_rst),
      .boot_mem_ready(boot_mem_ready)
  );

  // ----------------------------------------------------- Coherence hub
  // Serialize exclusive fills, including the arbitration cycle. A fill
  // cannot reach AXI before the peer has relinquished its copy. Clean
  // lines are still exclusive, so stores never need a separate grant.
  // Victim and probe writebacks bypass the hub: AW reaches the SDRAM
  // adapter before W, and the adapter drains the write before servicing
  // a later read.
  logic owner_accept, owner_rlast, peer_dirty, peer_wb_done;
  assign owner_accept = hub_owner ? fill1_accept : fill0_accept;
  assign owner_rlast = hub_owner ? fill1_rlast : fill0_rlast;
  assign peer_dirty = hub_owner ? dc0_snoop_dirty : dc1_snoop_dirty;
  assign peer_wb_done = hub_owner ? hub_wb_done0 : hub_wb_done1;

  roco_soc_coherence_hub u_hub (
      .clk(clk),
      .rst(rst),
      .need0_fill(need0_fill),
      .need1_fill(need1_fill),
      .miss_line0(dc0_miss_line),
      .miss_line1(dc1_miss_line),
      .owner_accept(owner_accept),
      .owner_rlast(owner_rlast),
      .peer_dirty(peer_dirty),
      .peer_wb_done(peer_wb_done),
      .hub_state(hub_state),
      .hub_owner(hub_owner),
      .hub_addr(hub_addr),
      .grant0_fill(grant0_fill),
      .grant1_fill(grant1_fill),
      .snoop0_valid(hub_snoop0_valid),
      .snoop1_valid(hub_snoop1_valid),
      .invalidate0(hub_inv0),
      .invalidate1(hub_inv1),
      .writeback0(hub_wb0),
      .writeback1(hub_wb1)
  );

  // ------------------------------------------------------------ Hart tiles
  roco_soc_hart #(
      .HART_ID(0),
      .ICACHE_LINES(ICACHE_LINES),
      .DCACHE_LINES(DCACHE_LINES),
      .FORMAL_CHECK(1'b1)
  ) u_hart0 (
`ifdef FORMAL
      .f_imem_req(imem0_req),
      .f_imem_addr(imem0_addr),
      .f_imem_in_sdram(imem0_in_sdram),
      .f_imem_rsp_valid(imem0_rsp_valid),
      .f_imem_rsp_addr(imem0_rsp_addr),
      .f_imem_rsp_data(imem0_rsp_data),
      .f_i_unc_rsp(i0_unc_rsp),
      .f_ic_cpu_rsp(ic0_cpu_rsp),
      .f_ic_cpu_rsp_data(ic0_cpu_rsp_data),
      .f_ic_mem_req(ic0_mem_req),
      .f_ic_mem_ready(ic0_mem_ready),
      .f_ic_mem_word_addr(ic0_mem_word_addr),
      .f_ic_mem_len(ic0_mem_len),
      .f_ic_mem_rvalid(ic0_mem_rvalid),
      .f_ic_mem_rdata(ic0_mem_rdata),
      .f_dmem_lu_valid(dmem0_lu_valid),
      .f_dmem_lu_addr(dmem0_lu_addr),
      .f_dmem_lu_in_sdram(dmem0_lu_in_sdram),
      .f_dmem_req(dmem0_req),
      .f_dmem_valid(dmem0_valid),
      .f_dmem_amo_read(dmem0_amo_read),
      .f_dmem_we(dmem0_we),
      .f_dmem_in_sdram(dmem0_in_sdram),
      .f_dmem_addr(dmem0_addr),
      .f_dc_cm_ready(dc0_cm_ready),
      .f_dc_mem_req(dc0_mem_req),
      .f_dc_mem_ready(dc0_mem_ready),
      .f_dc_mem_we(dc0_mem_we),
      .f_dc_mem_word_addr(dc0_mem_word_addr),
      .f_dc_mem_len(dc0_mem_len),
      .f_dc_mem_wvalid(dc0_mem_wvalid),
      .f_dc_mem_wready(dc0_mem_wready),
      .f_dc_mem_wdata(dc0_mem_wdata),
      .f_dc_mem_wbe(dc0_mem_wbe),
      .f_dc_mem_rvalid(dc0_mem_rvalid),
      .f_dc_mem_rdata(dc0_mem_rdata),
      .f_mmio_done(mmio0_done),
      .f_mmio_read_done(mmio0_read_done),
      .f_mmio_write_done(mmio0_write_done),
      .f_mmio_rsp_data(mmio0_rsp_data),
`endif
`ifdef ROCO_SOC_GPR_FORMAL
      .f_gpr_watch_addr(f_gpr_watch_addr),
`endif
`ifdef ROCO_SOC_FETCH_MEMORY_FORMAL
      .f_cpu_watch_word(cell_addr),
      .f_cpu_watch_data(f_dc_arch_data),
      .f_cpu_instruction_coherent(f_instruction_coherent),
`endif
`ifdef ROCO_SOC_ICACHE_MEMORY_FORMAL
      .f_ic_watch_word(cell_addr),
      .f_ic_watch_data(f_dc_arch_data),
      .f_ic_backing_data(native_cell),
      .f_ic_coherent(f_instruction_coherent),
      .f_ic_boot_loading(core0_rst && !boot_cache_maintenance),
      .f_ic_ram_word(ic_read_word),
      .f_ic_read_left(f_ic_read_left),
`endif
`ifdef ROCO_SOC_DCACHE_MEMORY_FORMAL
      .f_dc_memory_addr(cell_addr),
      .f_dc_initial_word(rst ? initial_cell : native_cell),
      .f_dc_backing_word(native_cell),
      .f_dc_cancel(core0_rst),
      .f_dc_boot_loading(core0_rst && !boot_cache_maintenance),
      .f_dc_global_reset(rst),
      .f_dc_flush_clean((fence_state == F_DRAIN || fence_state == F_ICACHE) &&
                        (boot_cache_maintenance || fence_owner == 1'b0)),
      .f_dc_external_write((boot_write_fire || dc1_write_fire) && incoming.addr == cell_addr),
      .f_dc_external_boot(boot_write_fire),
      .f_dc_external_data(incoming.data),
      .f_dc_external_be(incoming.mask),
      .f_dc_probe_hub(hub_addr),
      .f_dc_probe_miss0(dc0_miss_line),
      .f_dc_probe_miss1(dc1_miss_line),
      .f_dc_beat_word(f_dc_beat_word),
      .f_dc_memory_active(f_dc_memory_active),
      .f_dc_memory_write(f_dc_memory_write),
      .f_dc_write_left(f_dc_write_left),
      .f_dc_read_left(f_dc_cache_read_left),
      .f_dc_pending(f_dc_checker_pending),
      .f_dc_abandoned(f_dc_checker_abandoned),
      .f_dc_cpu_word(f_dc_checker_cpu_word),
      .f_dc_arch_data(f_dc_arch_data),
      .f_dc_probe_hit(dc0_probe_hit),
      .f_dc_probe_dirty(dc0_probe_dirty),
      .f_dc_state(dc0_state),
      .f_dc_flush_active(dc0_flush_active),
      .f_dc_probe_active(dc0_probe_active),
      .f_dc_probe_pending(dc0_probe_pending),
      .f_dc_probe_entry(dc0_probe_entry),
      .f_dc_full_entry(dc0_full_entry),
      .f_dc_resume_fill(dc0_resume_fill),
      .f_dc_pending_miss(dc0_pending_miss),
      .f_dc_lookup_valid(dc0_lookup_valid),
      .f_dc_lookup_hit(dc0_lookup_hit),
      .f_dc_replay_lookup(dc0_replay_lookup),
      .f_dc_snoop_q_valid(dc0_snoop_q_valid),
      .f_dc_snoop_q_match(dc0_snoop_q_match),
      .f_dc_snoop_q_dirty(dc0_snoop_q_dirty),
      .f_dc_snoop_line(dc0_snoop_line),
      .f_dc_snoop_drop(dc0_snoop_drop),
      .f_dc_snoop_probe_match(dc0_snoop_probe_match),
      .f_dc_filling(dc0_filling),
      .f_dc_flush_busy(dc0_flush_busy),
      .f_dc_write_line(dc0_write_line),
      .f_dc_beat(dc0_beat),
`endif
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
      .f_d_axi_state(dc0_axi_state),
      .f_i_axi_state(ic0_axi_state),
      .f_d_axi_rem(dc0_axi_rem),
`endif
`ifdef ROCO_SOC_FENCE_FORMAL
      .f_dc_idle(f_dc_idle),
      .f_dc_lookup_pending(f_dc_lookup_pending),
`endif
`ifdef ROCO_SOC_RAM_FORMAL
      .f_d_write_left(f_d_write_left),
`endif
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
      .f_mem_packet(f_mem_packet),
`endif
      .clk(clk),
      .rst(rst),
      .core_rst(core0_rst),
      .cache_rst(cache_rst),
      .boot_addr(warm_active ? warm_entry : (BOOT_OVERRIDE ? 32'h1000_0000 : boot_addr)),
      .halt(halted_hart0),
      .irq_timer(irq_timer0),
      .irq_external(1'b0),
      .irq_software(irq_software0),
      .fence_req(core0_fence_req),
      .fence_done(fence_done0),
      .dcache_flush(dcache_flush0),
      .dcache_flush_done(dcache_flush_done0),
      .icache_flush(icache_flush),
      .remote_tlb_flush(remote_tlb_flush0),
      .res_store_valid(res0_store_valid),
      .res_store_addr(res0_store_addr),
      .res_remote_valid(res1_store_valid),
      .res_remote_addr(res1_store_addr),
      .need_fill(need0_fill),
      .miss_line(dc0_miss_line),
      .grant_fill(grant0_fill),
      .fill_accept(fill0_accept),
      .fill_rlast(fill0_rlast),
      .snoop_valid(hub_snoop0_valid),
      .snoop_addr(hub_addr),
      .snoop_dirty(dc0_snoop_dirty),
      .snoop_invalidate(hub_inv0),
      .snoop_writeback(hub_wb0),
      .snoop_writeback_done(hub_wb_done0),
      .ic_hit(ic0_hit),
      .ic_miss(ic0_miss),
      .dc_hit(dc0_hit),
      .dc_miss(dc0_miss),
      .mmio_commit(mmio0_commit),
      .i_ar(i0_ar),
      .i_ar_ready(i0_arready),
      .i_r(i0_r),
      .i_r_ready(i0_rready),
      .i_aw(i0_aw),
      .i_aw_ready(i0_awready),
      .i_w(i0_w),
      .i_w_ready(i0_wready),
      .i_b(i0_b),
      .i_b_ready(i0_bready),
      .d_ar(d0_ar),
      .d_ar_ready(d0_arready),
      .d_r(d0_r),
      .d_r_ready(d0_rready),
      .d_aw(d0_aw),
      .d_aw_ready(d0_awready),
      .d_w(d0_w),
      .d_w_ready(d0_wready),
      .d_b(d0_b),
      .d_b_ready(d0_bready),
      .ptw_ar(ptw0_ar),
      .ptw_ar_ready(ptw0_ready),
      .ptw_r(ptw0_r),
      .ptw_r_ready(ptw0_r_ready),
      .mmio_ar(mmio0_ar),
      .mmio_ar_ready(mmio0_arready),
      .mmio_r(mmio0_r),
      .mmio_r_ready(mmio0_rready),
      .mmio_aw(mmio0_aw),
      .mmio_aw_ready(mmio0_awready),
      .mmio_w(mmio0_w),
      .mmio_w_ready(mmio0_wready),
      .mmio_b(mmio0_b),
      .mmio_b_ready(mmio0_bready),
      .trace_valid(trace0_valid),
      .trace_pc(trace0_pc),
      .trace_instr(trace0_instr),
      .trace_rd(trace0_rd),
      .trace_wdata(trace0_wdata)
  );

  // Hart1 spins in reset until hart0 publishes an entry point and releases
  // it through the SMP boot mailbox.
  roco_soc_hart #(
      .HART_ID(1),
      .ICACHE_LINES(ICACHE_LINES),
      .DCACHE_LINES(DCACHE_LINES),
      .FORMAL_CHECK(1'b0)
  ) u_hart1 (
`ifdef FORMAL
      .f_imem_req(imem1_req),
      .f_imem_addr(imem1_addr),
      .f_imem_in_sdram(imem1_in_sdram),
      .f_imem_rsp_valid(imem1_rsp_valid),
      .f_imem_rsp_addr(imem1_rsp_addr),
      .f_imem_rsp_data(imem1_rsp_data),
      .f_i_unc_rsp(i1_unc_rsp),
      .f_ic_cpu_rsp(ic1_cpu_rsp),
      .f_ic_cpu_rsp_data(ic1_cpu_rsp_data),
      .f_ic_mem_req(ic1_mem_req),
      .f_ic_mem_ready(ic1_mem_ready),
      .f_ic_mem_word_addr(ic1_mem_word_addr),
      .f_ic_mem_len(ic1_mem_len),
      .f_ic_mem_rvalid(ic1_mem_rvalid),
      .f_ic_mem_rdata(ic1_mem_rdata),
      .f_dmem_lu_valid(dmem1_lu_valid),
      .f_dmem_lu_addr(dmem1_lu_addr),
      .f_dmem_lu_in_sdram(dmem1_lu_in_sdram),
      .f_dmem_req(dmem1_req),
      .f_dmem_valid(dmem1_valid),
      .f_dmem_amo_read(dmem1_amo_read),
      .f_dmem_we(dmem1_we),
      .f_dmem_in_sdram(dmem1_in_sdram),
      .f_dmem_addr(dmem1_addr),
      .f_dc_cm_ready(dc1_cm_ready),
      .f_dc_mem_req(dc1_mem_req),
      .f_dc_mem_ready(dc1_mem_ready),
      .f_dc_mem_we(dc1_mem_we),
      .f_dc_mem_word_addr(dc1_mem_word_addr),
      .f_dc_mem_len(dc1_mem_len),
      .f_dc_mem_wvalid(dc1_mem_wvalid),
      .f_dc_mem_wready(dc1_mem_wready),
      .f_dc_mem_wdata(dc1_mem_wdata),
      .f_dc_mem_wbe(dc1_mem_wbe),
      .f_dc_mem_rvalid(dc1_mem_rvalid),
      .f_dc_mem_rdata(dc1_mem_rdata),
      .f_mmio_done(mmio1_done),
      .f_mmio_read_done(mmio1_read_done),
      .f_mmio_write_done(mmio1_write_done),
      .f_mmio_rsp_data(mmio1_rsp_data),
`endif
`ifdef ROCO_SOC_GPR_FORMAL
      .f_gpr_watch_addr(f_gpr_watch_addr),
`endif
`ifdef ROCO_SOC_FETCH_MEMORY_FORMAL
      .f_cpu_watch_word(cell_addr),
      .f_cpu_watch_data(f_dc_arch_data),
      .f_cpu_instruction_coherent(f_instruction_coherent),
`endif
`ifdef ROCO_SOC_ICACHE_MEMORY_FORMAL
      .f_ic_watch_word('0),
      .f_ic_watch_data('0),
      .f_ic_backing_data('0),
      .f_ic_coherent(1'b0),
      .f_ic_boot_loading(1'b0),
      .f_ic_ram_word('0),
      .f_ic_read_left('0),
`endif
`ifdef ROCO_SOC_DCACHE_MEMORY_FORMAL
      .f_dc_memory_addr(cell_addr),
      .f_dc_initial_word('0),
      .f_dc_backing_word('0),
      .f_dc_cancel(1'b0),
      .f_dc_boot_loading(1'b0),
      .f_dc_global_reset(1'b0),
      .f_dc_flush_clean(1'b0),
      .f_dc_external_write(1'b0),
      .f_dc_external_boot(1'b0),
      .f_dc_external_data('0),
      .f_dc_external_be('0),
      .f_dc_probe_hub(hub_addr),
      .f_dc_probe_miss0(dc0_miss_line),
      .f_dc_probe_miss1(dc1_miss_line),
      .f_dc_beat_word(),
      .f_dc_memory_active(),
      .f_dc_memory_write(),
      .f_dc_write_left(),
      .f_dc_read_left(),
      .f_dc_pending(),
      .f_dc_abandoned(),
      .f_dc_cpu_word(),
      .f_dc_arch_data(),
      .f_dc_probe_hit(dc1_probe_hit),
      .f_dc_probe_dirty(dc1_probe_dirty),
      .f_dc_state(dc1_state),
      .f_dc_flush_active(dc1_flush_active),
      .f_dc_probe_active(dc1_probe_active),
      .f_dc_probe_pending(dc1_probe_pending),
      .f_dc_probe_entry(dc1_probe_entry),
      .f_dc_full_entry(dc1_full_entry),
      .f_dc_resume_fill(dc1_resume_fill),
      .f_dc_pending_miss(dc1_pending_miss),
      .f_dc_lookup_valid(dc1_lookup_valid),
      .f_dc_lookup_hit(dc1_lookup_hit),
      .f_dc_replay_lookup(dc1_replay_lookup),
      .f_dc_snoop_q_valid(dc1_snoop_q_valid),
      .f_dc_snoop_q_match(dc1_snoop_q_match),
      .f_dc_snoop_q_dirty(dc1_snoop_q_dirty),
      .f_dc_snoop_line(dc1_snoop_line),
      .f_dc_snoop_drop(dc1_snoop_drop),
      .f_dc_snoop_probe_match(dc1_snoop_probe_match),
      .f_dc_filling(dc1_filling),
      .f_dc_flush_busy(dc1_flush_busy),
      .f_dc_write_line(dc1_write_line),
      .f_dc_beat(dc1_beat),
`endif
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
      .f_d_axi_state(dc1_axi_state),
      .f_i_axi_state(ic1_axi_state),
      .f_d_axi_rem(dc1_axi_rem),
`endif
`ifdef ROCO_SOC_FENCE_FORMAL
      .f_dc_idle(),
      .f_dc_lookup_pending(),
`endif
`ifdef ROCO_SOC_RAM_FORMAL
      .f_d_write_left(f_d1_write_left),
`endif
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
      .f_mem_packet(f_mem_packet1),
`endif
      .clk(clk),
      .rst(rst),
      .core_rst(core1_rst),
      .cache_rst(cache_rst),
      .boot_addr(hart1_boot_addr),
      .halt(halted_hart1),
      .irq_timer(irq_timer1),
      .irq_external(1'b0),
      .irq_software(irq_software1),
      .fence_req(core1_fence_req),
      .fence_done(fence_done1),
      .dcache_flush(dcache_flush1),
      .dcache_flush_done(dcache_flush_done1),
      .icache_flush(icache_flush),
      .remote_tlb_flush(remote_tlb_flush1),
      .res_store_valid(res1_store_valid),
      .res_store_addr(res1_store_addr),
      .res_remote_valid(res0_store_valid),
      .res_remote_addr(res0_store_addr),
      .need_fill(need1_fill),
      .miss_line(dc1_miss_line),
      .grant_fill(grant1_fill),
      .fill_accept(fill1_accept),
      .fill_rlast(fill1_rlast),
      .snoop_valid(hub_snoop1_valid),
      .snoop_addr(hub_addr),
      .snoop_dirty(dc1_snoop_dirty),
      .snoop_invalidate(hub_inv1),
      .snoop_writeback(hub_wb1),
      .snoop_writeback_done(hub_wb_done1),
      .ic_hit(ic1_hit),
      .ic_miss(ic1_miss),
      .dc_hit(dc1_hit),
      .dc_miss(dc1_miss),
      .mmio_commit(mmio1_commit),
      .i_ar(i1_ar),
      .i_ar_ready(i1_arready),
      .i_r(i1_r),
      .i_r_ready(i1_rready),
      .i_aw(i1_aw),
      .i_aw_ready(i1_awready),
      .i_w(i1_w),
      .i_w_ready(i1_wready),
      .i_b(i1_b),
      .i_b_ready(i1_bready),
      .d_ar(d1_ar),
      .d_ar_ready(d1_arready),
      .d_r(d1_r),
      .d_r_ready(d1_rready),
      .d_aw(d1_aw),
      .d_aw_ready(d1_awready),
      .d_w(d1_w),
      .d_w_ready(d1_wready),
      .d_b(d1_b),
      .d_b_ready(d1_bready),
      .ptw_ar(ptw1_ar),
      .ptw_ar_ready(ptw1_ready),
      .ptw_r(ptw1_r),
      .ptw_r_ready(ptw1_r_ready),
      .mmio_ar(mmio1_ar),
      .mmio_ar_ready(mmio1_arready),
      .mmio_r(mmio1_r),
      .mmio_r_ready(mmio1_rready),
      .mmio_aw(mmio1_aw),
      .mmio_aw_ready(mmio1_awready),
      .mmio_w(mmio1_w),
      .mmio_w_ready(mmio1_wready),
      .mmio_b(mmio1_b),
      .mmio_b_ready(mmio1_bready),
      .trace_valid(trace1_valid),
      .trace_pc(trace1_pc),
      .trace_instr(trace1_instr),
      .trace_rd(trace1_rd),
      .trace_wdata(trace1_wdata)
  );

  // ------------------------------------------------------------- AXI4 fabric
  axi4_mem_master u_boot_axi (
      .clk(clk),
      .rst(rst),
      .req(boot_mem_req && !boot_cache_maintenance),
      .we(1'b1),
      .addr({7'd8, boot_mem_word_addr, 2'b00}),
      .len(4'd0),
      .ready(boot_axi_ready),
      .busy(boot_axi_busy),
      .wvalid(boot_mem_wvalid),
      .wready(boot_mem_wready),
      .wdata(boot_mem_wdata),
      .wbe(boot_mem_wbe),
      .rvalid(unused_boot_rvalid),
      .rdata(unused_boot_rdata),
      .rlast(unused_boot_rlast),
      .write_done(unused_boot_done),
`ifdef ROCO_SOC_RAM_FORMAL
      .f_write_left(f_boot_write_left),
`endif
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
      .f_state(boot_axi_state),
      .f_remaining(boot_axi_rem),
`endif
      .ar(boot_ar),
      .ar_ready(boot_arready),
      .r(boot_r),
      .r_ready(boot_rready),
      .aw(boot_aw),
      .aw_ready(boot_awready),
      .w(boot_w),
      .w_ready(boot_wready),
      .b(boot_b),
      .b_ready(boot_bready)
  );

  axi4_xbar u_xbar (
      .clk(clk),
      .rst(rst),
`ifdef ROCO_SOC_MMIO_FORMAL
      .f_periph_read_owner(f_periph_read_owner),
      .f_periph_write_owner(f_periph_write_owner),
      .f_periph_rd_phase(f_periph_rd_phase),
      .f_periph_wr_phase(f_periph_wr_phase),
      .f_m4_r_count(f_m4_r_count),
      .f_m8_r_count(f_m8_r_count),
      .f_m4_b_count(f_m4_b_count),
      .f_m8_b_count(f_m8_b_count),
      .f_m4_r_head(f_m4_r_head),
      .f_m8_r_head(f_m8_r_head),
      .f_m4_b_head(f_m4_b_head),
      .f_m8_b_head(f_m8_b_head),
`endif
      .m0_ar(i0_ar),
      .m0_ar_ready(i0_arready),
      .m0_r(i0_r),
      .m0_r_ready(i0_rready),
      .m0_aw(i0_aw),
      .m0_aw_ready(i0_awready),
      .m0_w(i0_w),
      .m0_w_ready(i0_wready),
      .m0_b(i0_b),
      .m0_b_ready(i0_bready),
      .m1_ar(d0_ar),
      .m1_ar_ready(d0_arready),
      .m1_r(d0_r),
      .m1_r_ready(d0_rready),
      .m1_aw(d0_aw),
      .m1_aw_ready(d0_awready),
      .m1_w(d0_w),
      .m1_w_ready(d0_wready),
      .m1_b(d0_b),
      .m1_b_ready(d0_bready),
      .m2_ar(boot_ar),
      .m2_ar_ready(boot_arready),
      .m2_r(boot_r),
      .m2_r_ready(boot_rready),
      .m2_aw(boot_aw),
      .m2_aw_ready(boot_awready),
      .m2_w(boot_w),
      .m2_w_ready(boot_wready),
      .m2_b(boot_b),
      .m2_b_ready(boot_bready),
      .m3_ar(ptw0_ar),
      .m3_ar_ready(ptw0_ready),
      .m3_r(ptw0_r),
      .m3_r_ready(ptw0_r_ready),
      .m3_aw(53'd0),
      .m3_aw_ready(unused_ptw_awready),
      .m3_w(38'd0),
      .m3_w_ready(unused_ptw_wready),
      .m3_b(unused_ptw_b),
      .m3_b_ready(1'b1),
      .m4_ar(mmio0_ar),
      .m4_ar_ready(mmio0_arready),
      .m4_r(mmio0_r),
      .m4_r_ready(mmio0_rready),
      .m4_aw(mmio0_aw),
      .m4_aw_ready(mmio0_awready),
      .m4_w(mmio0_w),
      .m4_w_ready(mmio0_wready),
      .m4_b(mmio0_b),
      .m4_b_ready(mmio0_bready),
      .m5_ar(i1_ar),
      .m5_ar_ready(i1_arready),
      .m5_r_ready(i1_rready),
      .m5_r(i1_r),
      .m5_aw(i1_aw),
      .m5_aw_ready(i1_awready),
      .m5_w(i1_w),
      .m5_w_ready(i1_wready),
      .m5_b_ready(i1_bready),
      .m5_b(i1_b),
      .m6_ar(d1_ar),
      .m6_ar_ready(d1_arready),
      .m6_r_ready(d1_rready),
      .m6_r(d1_r),
      .m6_aw(d1_aw),
      .m6_aw_ready(d1_awready),
      .m6_w(d1_w),
      .m6_w_ready(d1_wready),
      .m6_b_ready(d1_bready),
      .m6_b(d1_b),
      .m7_ar(ptw1_ar),
      .m7_ar_ready(ptw1_ready),
      .m7_r_ready(ptw1_r_ready),
      .m7_r(ptw1_r),
      .m7_aw(53'd0),
      .m7_aw_ready(unused_ptw1_awready),
      .m7_w(38'd0),
      .m7_w_ready(unused_ptw1_wready),
      .m7_b(unused_ptw1_b),
      .m7_b_ready(1'b1),
      .m8_ar(mmio1_ar),
      .m8_ar_ready(mmio1_arready),
      .m8_r_ready(mmio1_rready),
      .m8_r(mmio1_r),
      .m8_aw(mmio1_aw),
      .m8_aw_ready(mmio1_awready),
      .m8_w(mmio1_w),
      .m8_w_ready(mmio1_wready),
      .m8_b_ready(mmio1_bready),
      .m8_b(mmio1_b),
      .s0_ar(ram_ar),
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
      .f_ram_read_d(f_ram_read_d),
      .f_ram_read_i(f_ram_read_i),
      .f_ram_read_d1(f_ram_read_d1),
      .f_ram_read_i1(f_ram_read_i1),
`endif
      .s0_ar_ready(ram_arready),
      .s0_r(ram_r),
      .s0_r_ready(ram_rready),
`ifdef ROCO_SOC_RAM_FORMAL
      .f_ram_wphase(f_ram_wphase),
      .f_ram_wowner(f_ram_wowner),
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
      .f_w_entries(f_w_entries),
      .f_w_tail(f_w_tail),
      .f_ram_rd_data(f_ram_rd_data),
      .f_ram_wr_phase(f_ram_wr_phase),
      .f_ram_ar_count0(f_ram_ar_count0),
      .f_ram_r_m0_count(f_ram_r_m0_count),
      .f_ram_r_m1_count(f_ram_r_m1_count),
      .f_ram_r_m0_head(f_ram_r_m0_head),
      .f_ram_r_m1_head(f_ram_r_m1_head),
`endif
`endif
      .s0_aw(ram_aw),
      .s0_aw_ready(ram_awready),
      .s0_w(ram_w),
      .s0_w_ready(ram_wready),
      .s0_b(ram_b),
      .s0_b_ready(ram_bready),
      .s1_ar(periph_ar),
      .s1_ar_ready(periph_arready),
      .s1_r(periph_r),
      .s1_r_ready(periph_rready),
      .s1_aw(periph_aw),
      .s1_aw_ready(periph_awready),
      .s1_w(periph_w),
      .s1_w_ready(periph_wready),
      .s1_b(periph_b),
      .s1_b_ready(periph_bready)
  );

  // ----------------------------------------- Memory clock domain & SDRAM
  // Single-outstanding per direction matches the crossbar's slave model.
  axi_cdc_bridge u_mem_cdc (
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
      .f_aw_waiting(aw_waiting),
      .f_ar_waiting(ar_waiting),
      .f_w_waiting(w_waiting),
      .f_r_waiting(r_waiting),
      .f_b_waiting(b_waiting),
      .f_saved_aw(saved_aw),
      .f_saved_ar(saved_ar),
      .f_saved_w(saved_w),
      .f_saved_r(saved_r),
      .f_saved_b(saved_b),
`endif
      .clk_s(clk),
      .rst_s(rst),
      .s_ar(ram_ar),
      .s_ar_ready(ram_arready),
      .s_r(ram_r),
      .s_r_ready(ram_rready),
      .s_aw(ram_aw),
      .s_aw_ready(ram_awready),
      .s_w(ram_w),
      .s_w_ready(ram_wready),
      .s_b(ram_b),
      .s_b_ready(ram_bready),
      .clk_f(clk_mem),
      .rst_f(rst_mem),
      .m_ar(mem_ram_ar),
      .m_ar_ready(mem_ram_arready),
      .m_r(mem_ram_r),
      .m_r_ready(mem_ram_rready),
      .m_aw(mem_ram_aw),
      .m_aw_ready(mem_ram_awready),
      .m_w(mem_ram_w),
      .m_w_ready(mem_ram_wready),
      .m_b(mem_ram_b),
      .m_b_ready(mem_ram_bready)
  );

  // Synchronize memory-domain readiness back into the core clock.
  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      c_ready_sync0 <= 1'b0;
      c_ready_sync1 <= 1'b0;
      init_done_sync0 <= 1'b0;
      init_done_sync1 <= 1'b0;
    end else begin
      c_ready_sync0 <= c_ready;
      c_ready_sync1 <= c_ready_sync0;
      init_done_sync0 <= sdram_init_done;
      init_done_sync1 <= init_done_sync0;
    end
  end
  assign c_ready_synced = c_ready_sync1;
  assign init_done_synced = init_done_sync1;

  axi4_sdram_adapter u_sdram_axi (
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
      .f_watch(f_watch),
      .f_phase(f_phase),
      .f_captured(f_captured),
      .f_beat(f_beat),
      .f_len(f_len),
      .f_id(f_id),
      .f_addr(f_addr),
      .f_write(f_write),
      .f_error(f_error),
      .f_read_word(f_read_word),
`endif
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
      .f_read_left(f_adapter_read_left),
`endif
      .clk(clk_mem),
      .rst(rst_mem),
      .ar(mem_ram_ar),
      .ar_ready(mem_ram_arready),
      .r(mem_ram_r),
      .r_ready(mem_ram_rready),
      .aw(mem_ram_aw),
      .aw_ready(mem_ram_awready),
      .w(mem_ram_w),
      .w_ready(mem_ram_wready),
      .b(mem_ram_b),
      .b_ready(mem_ram_bready),
      .req_valid(c_req),
      .req_ready(c_ready),
      .req_we(c_we),
      .req_word_addr(c_word_addr),
      .req_len(c_len),
      .wvalid(c_wvalid),
      .wready(c_wready),
      .wdata(c_wdata),
      .wbe(c_wbe),
      .rvalid(c_rvalid),
      .rdata(c_rdata)
  );

  sdram_ctrl #(
      .CLK_HZ(MEM_CLK_HZ),
      .T_POWERUP(SDRAM_POWERUP),
      .IO_REG(SDRAM_IO_REG),
      .CL(3)
  ) u_sdram (
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
      .f_ctrl_busy(f_ctrl_busy),
      .f_ctrl_read_owned(f_ctrl_read_owned),
      .f_ctrl_we(f_ctrl_we),
      .f_ctrl_addr(f_ctrl_addr),
      .f_ctrl_len(f_ctrl_len),
      .f_ctrl_read_count(f_ctrl_read_count),
      .f_ctrl_write_count(f_ctrl_write_count),
      .f_ctrl_pins_written(f_ctrl_pins_written),
      .f_pin_row(f_pin_row),
`endif
      .clk(clk_mem),
      .rst(rst_mem),
      .req_valid(c_req),
      .req_ready(c_ready),
      .req_we(c_we),
      .req_word_addr(c_word_addr),
      .req_len(c_len),
      .wvalid(c_wvalid),
      .wready(c_wready),
      .wdata(c_wdata),
      .wbe(c_wbe),
      .rvalid(c_rvalid),
      .rdata(c_rdata),
      .rlast(unused_c_rlast),
      .init_done(sdram_init_done),
      .sd_a(sdram_a),
      .sd_ba(sdram_ba),
      .sd_cs_n(sdram_cs_n),
      .sd_ras_n(sdram_ras_n),
      .sd_cas_n(sdram_cas_n),
      .sd_we_n(sdram_we_n),
      .sd_dqm(sdram_dqm),
      .sd_dq_out(sdram_dq_out),
      .sd_dq_oe(sdram_dq_oe),
      .sd_dq_in(sdram_dq_in)
  );

  assign sdram_cke = 1'b1;
  assign sdram_clk = clk_mem;

  // ------------------------------------------------ APB bridge & peripherals
  axi4_apb_bridge u_apb (
      .clk(clk),
      .rst(rst),
`ifdef ROCO_SOC_MMIO_FORMAL
      .f_apb_state(f_apb_state),
`endif
      .ar(periph_ar),
      .ar_ready(periph_arready),
      .r(periph_r),
      .r_ready(periph_rready),
      .aw(periph_aw),
      .aw_ready(periph_awready),
      .w(periph_w),
      .w_ready(periph_wready),
      .b(periph_b),
      .b_ready(periph_bready),
      .psel(psel),
      .penable(penable),
      .pwrite(pwrite),
      .paddr(paddr),
      .pwdata(pwdata),
      .pstrb(pstrb),
      .pprot(unused_pprot),
      .pready(pready),
      .pslverr(1'b0),
      .prdata(mmio_rdata)
  );

  // --------------------------------------------------------------- UART
  assign boot_tx_valid = loader_tx_valid && !flash_suppress_tx;
  assign uart_tx_valid = boot_tx_valid | mmio_tx_push;
  assign uart_tx_data = boot_tx_valid ? boot_tx_data : mmio_tx_byte;
  assign boot_tx_ready = flash_suppress_tx || uart_tx_ready;
  assign uart_rx_ready = (boot_rx_ready && !flash_owns_boot) | mmio_rx_pop;

  uart #(
      .CLK_HZ(CLK_HZ),
      .BAUD(BAUD)
  ) u_uart (
      .clk(clk),
      .rst(rst),
      .tx_data(uart_tx_data),
      .tx_valid(uart_tx_valid),
      .tx_ready(uart_tx_ready),
      .rx_data(uart_rx_data),
      .rx_valid(uart_rx_valid),
      .rx_ready(uart_rx_ready),
      .rx_overflow(uart_rx_overflow),
      .clear_overflow(uart_rx_clear),
      .uart_rx(uart_rx),
      .uart_tx(uart_tx)
  );

  // ----------------------------------------------------------- Bootloader
  roco_soc_flash_boot #(
      .FLASH_ENABLE(FLASH_ENABLE),
      .BOOT_OVERRIDE(BOOT_OVERRIDE)
  ) u_flash_subsys (
      .clk(clk),
      .rst(rst),
      .button0(buttons[0]),
      .sdram_ready(init_done_synced),
      .psel(psel),
      .penable(penable),
      .pwrite(pwrite),
      .paddr(paddr[15:0]),
      .pwdata(pwdata),
      .pstrb(pstrb),
      .flash_mmio(flash_mmio),
      .pready(flash_pready),
      .prdata(flash_rdata),
      .boot_rx_ready(boot_rx_ready),
      .boot_done(boot_done),
      .boot_error(boot_error),
      .flash_owns_boot(flash_owns_boot),
      .flash_rx_data(flash_rx_data),
      .flash_rx_valid(flash_rx_valid),
      .flash_restart(flash_restart),
      .flash_suppress_tx(flash_suppress_tx),
      .flash_sck(flash_sck),
      .flash_cs_n(flash_cs_n),
      .flash_mosi(flash_mosi),
      .flash_miso(flash_miso)
  );

  uart_boot u_boot (
`ifdef ROCO_SOC_RAM_FORMAL
      .f_write_owned(f_boot_write_owned),
`endif
      .clk(clk),
      .rst(rst),
      .restart(boot_restart || flash_restart),
      .rx_data(flash_owns_boot ? flash_rx_data : uart_rx_data),
      .rx_valid(flash_owns_boot ? flash_rx_valid : uart_rx_valid),
      .rx_ready(boot_rx_ready),
      .tx_data(boot_tx_data),
      .tx_valid(loader_tx_valid),
      .tx_ready(boot_tx_ready),
      .mem_req(boot_mem_req),
      .mem_ready(boot_mem_ready),
      .mem_wvalid(boot_mem_wvalid),
      .mem_wready(boot_mem_wready),
      .mem_word_addr(boot_mem_word_addr),
      .mem_wdata(boot_mem_wdata),
      .mem_wbe(boot_mem_wbe),
      .boot_done(boot_done),
      .boot_addr(boot_addr),
      .boot_busy(boot_busy),
      .boot_error(boot_error)
  );

  // --------------------------------------------------------------- MMIO
  assign pready = flash_mmio ? flash_pready : devices_pready;
  assign mmio_rdata = flash_mmio ? flash_rdata : devices_rdata;

  roco_apb_peripherals u_peripherals (
      .clk(clk),
      .rst(rst),
      .psel(psel && !flash_mmio),
      .penable(penable),
      .pwrite(pwrite),
      .paddr(paddr[15:0]),
      .pwdata(pwdata),
      .pstrb(pstrb),
      .pready(devices_pready),
      .prdata(devices_rdata),
      .uart_rx_data(uart_rx_data),
      .uart_rx_valid(uart_rx_valid),
      .uart_rx_overflow(uart_rx_overflow),
      .uart_tx_ready(uart_tx_ready),
      .boot_tx_valid(boot_tx_valid),
      .uart_tx_push(mmio_tx_push),
      .uart_rx_pop(mmio_rx_pop),
      .uart_rx_clear(uart_rx_clear),
      .uart_tx_byte(mmio_tx_byte),
      .buttons(buttons),
      .leds(leds),
      .irq_timer0(irq_timer0),
      .irq_timer1(irq_timer1),
      .irq_software0(irq_software0),
      .irq_software1(irq_software1),
      .mmio_commit1(mmio1_commit),
      .ic_hit(ic0_hit || ic1_hit),
      .ic_miss(ic0_miss || ic1_miss),
      .dc_hit(dc0_hit || dc1_hit),
      .dc_miss(dc0_miss || dc1_miss),
      .boot_status({init_done_synced, boot_error, boot_busy, boot_done_eff}),
      .boot_addr(boot_addr),
      .mmio_commit(mmio0_commit),
      .boot_restart(boot_restart),
      .hart1_boot_addr(hart1_boot_addr),
      .hart1_release(hart1_release),
      .warm_entry(warm_entry),
      .warm_active(warm_active),
      .warm_restart(warm_restart),
`ifdef ROCO_SOC_CONTROL_FORMAL
      .f_warm_commit(f_warm_commit),
`endif
      .halted(halted),
      .halted_hart0(halted_hart0),
      .halted_hart1(halted_hart1),
      .exit_code(exit_code)
  );

  // ------------------------------------------- FENCE.I/SFENCE sequence
`ifdef ROCO_SOC_FENCE_FORMAL
  localparam logic [1:0] F_IDLE   = 2'd0;
  localparam logic [1:0] F_DCACHE = 2'd1;
  localparam logic [1:0] F_DRAIN  = 2'd2;
  localparam logic [1:0] F_ICACHE = 2'd3;
`endif

  // Only the requesting hart's D-cache is written back for a demand fence.
  // Boot maintenance flushes both caches because neither hart is trusted yet.
  assign dcache_flush0 = dcache_flush && (boot_cache_maintenance || fence_owner == 1'b0);
  assign dcache_flush1 = dcache_flush && (boot_cache_maintenance || fence_owner == 1'b1);

  // TLB shootdown: invalidate the peer's MMU once after the D-cache drain.
  assign remote_tlb_flush0 = peer_tlb_pulse && fence_owner == 1'b1;
  assign remote_tlb_flush1 = peer_tlb_pulse && fence_owner == 1'b0;

  roco_soc_fence u_fence (
      .clk(clk),
      .rst(rst),
      .boot_restart(boot_restart),
      .boot_override(BOOT_OVERRIDE),
      .warm_restart(warm_restart),
      .core0_fence_req(core0_fence_req),
      .core1_fence_req(core1_fence_req),
      .dcache_flush_done0(dcache_flush_done0),
      .dcache_flush_done1(dcache_flush_done1),
      .mem_idle(c_ready_synced),
      .fence_state(fence_state),
      .fence_owner(fence_owner),
      .dcache_flush(dcache_flush),
      .icache_flush(icache_flush),
      .peer_tlb_pulse(peer_tlb_pulse),
      .fence_done0(fence_done0),
      .fence_done1(fence_done1),
      .boot_cache_maintenance(boot_cache_maintenance)
  );

`ifdef ROCO_SOC_CONTROL_FORMAL
  `include "checks/soc/control.svh"
`endif
`ifdef ROCO_SOC_MMIO_FORMAL
  `include "checks/soc/mmio.svh"
`endif
`ifdef ROCO_SOC_FENCE_FORMAL
  `include "checks/soc/fence.svh"
`endif
`ifdef ROCO_SOC_RAM_FORMAL
  `include "checks/soc/ram.svh"
`endif
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
  `include "checks/soc/sdram_memory.svh"
`endif
`ifdef ROCO_SOC_DCACHE_MEMORY_FORMAL
  `include "checks/soc/dcache_coherence.svh"
`endif

endmodule : roco_soc

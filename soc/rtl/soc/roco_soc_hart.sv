/// @file roco_soc_hart.sv
/// @brief Single hart tile integrating CPU, caches, AXI masters, and routing glue.
///
/// @details
/// Instantiates one `roco_cpu` hart together with its physically addressed
/// `icache` and `dcache`, the three `axi4_mem_master` bridges (instruction
/// cache, data cache, uncached MMIO), SDRAM address-window classification,
/// uncached instruction-fetch responder, and exclusive-fill coherence gating.
///
/// The page-table walker's native AXI4 read channel is passed directly to the
/// crossbar. Target classification (`dmem_in_sdram`) is captured on the EX
/// lookup edge and held while MEM waits so unrelated ALU payloads do not
/// disturb memory readiness or front-end holds. Instruction fetches outside
/// the 32 MiB SDRAM window (`addr[31:25] != 7'd8`) return word `0` one cycle
/// later, which decodes as an illegal instruction and traps cleanly.
///
/// @note Exclusive D-cache fills wait for `grant_fill` from the shared
/// coherence hub before entering `u_d_axi`; victim and snoop writebacks
/// bypass the grant gate. Only cached reads drive the early MEM-to-EX
/// forwarding bus.
///
/// @see roco_soc
/// @see roco_cpu
/// @see roco_soc_coherence_hub

`include "axi4_defs.svh"
`default_nettype none

/// @brief Complete dual-cache RV32 hart tile for `roco_soc`.
///
/// @details
/// Parameterized by `HART_ID`, cache line counts, and `FORMAL_CHECK` so both
/// harts share one structural definition without copy-pasted interconnect.
module roco_soc_hart #(
    /// Value returned by `mhartid` for this hart.
    parameter int HART_ID = 0,
    /// Number of instruction-cache lines.
    parameter int ICACHE_LINES = 128,
    /// Number of data-cache lines.
    parameter int DCACHE_LINES = 128,
    /// Enable single-hart cache coherence checkers on this instance.
    parameter bit FORMAL_CHECK = 1'b0
) (
`ifdef FORMAL
  /// @name Formal verification hooks
  /// @{
  output logic f_imem_req,
  output logic [31:0] f_imem_addr,
  output logic f_imem_in_sdram,
  output logic f_imem_rsp_valid,
  output logic [31:0] f_imem_rsp_addr,
  output logic [31:0] f_imem_rsp_data,
  output logic f_i_unc_rsp,
  output logic f_ic_cpu_rsp,
  output logic [31:0] f_ic_cpu_rsp_data,
  output logic f_ic_mem_req,
  output logic f_ic_mem_ready,
  output logic [22:0] f_ic_mem_word_addr,
  output logic [3:0] f_ic_mem_len,
  output logic f_ic_mem_rvalid,
  output logic [31:0] f_ic_mem_rdata,
  output logic f_dmem_lu_valid,
  output logic [31:2] f_dmem_lu_addr,
  output logic f_dmem_lu_in_sdram,
  output logic f_dmem_req,
  output logic f_dmem_valid,
  output logic f_dmem_amo_read,
  output logic f_dmem_we,
  output logic f_dmem_in_sdram,
  output logic [31:0] f_dmem_addr,
  output logic f_dc_cm_ready,
  output logic f_dc_mem_req,
  output logic f_dc_mem_ready,
  output logic f_dc_mem_we,
  output logic [22:0] f_dc_mem_word_addr,
  output logic [3:0] f_dc_mem_len,
  output logic f_dc_mem_wvalid,
  output logic f_dc_mem_wready,
  output logic [31:0] f_dc_mem_wdata,
  output logic [3:0] f_dc_mem_wbe,
  output logic f_dc_mem_rvalid,
  output logic [31:0] f_dc_mem_rdata,
  output logic f_mmio_done,
  output logic f_mmio_read_done,
  output logic f_mmio_write_done,
  output logic [31:0] f_mmio_rsp_data,
`endif
`ifdef ROCO_SOC_GPR_FORMAL
  input logic [4:0] f_gpr_watch_addr,
`endif
`ifdef ROCO_SOC_FETCH_MEMORY_FORMAL
  input logic [22:0] f_cpu_watch_word,
  input logic [31:0] f_cpu_watch_data,
  input logic f_cpu_instruction_coherent,
`endif
`ifdef ROCO_SOC_ICACHE_MEMORY_FORMAL
  input logic [22:0] f_ic_watch_word,
  input logic [31:0] f_ic_watch_data,
  input logic [31:0] f_ic_backing_data,
  input logic f_ic_coherent,
  input logic f_ic_boot_loading,
  input logic [22:0] f_ic_ram_word,
  input logic [2:0] f_ic_read_left,
`endif
`ifdef ROCO_SOC_DCACHE_MEMORY_FORMAL
  input logic [22:0] f_dc_memory_addr,
  input logic [31:0] f_dc_initial_word,
  input logic [31:0] f_dc_backing_word,
  input logic f_dc_cancel,
  input logic f_dc_boot_loading,
  input logic f_dc_global_reset,
  input logic f_dc_flush_clean,
  input logic f_dc_external_write,
  input logic f_dc_external_boot,
  input logic [31:0] f_dc_external_data,
  input logic [3:0] f_dc_external_be,
  input logic [22:0] f_dc_probe_hub,
  input logic [22:0] f_dc_probe_miss0,
  input logic [22:0] f_dc_probe_miss1,
  output logic [22:0] f_dc_beat_word,
  output logic f_dc_memory_active,
  output logic f_dc_memory_write,
  output logic [4:0] f_dc_write_left,
  output logic [4:0] f_dc_read_left,
  output logic f_dc_pending,
  output logic f_dc_abandoned,
  output logic [22:0] f_dc_cpu_word,
  output logic [31:0] f_dc_arch_data,
  output logic [3:0] f_dc_probe_hit,
  output logic [3:0] f_dc_probe_dirty,
  output logic [3:0] f_dc_state,
  output logic f_dc_flush_active,
  output logic f_dc_probe_active,
  output logic f_dc_probe_pending,
  output logic f_dc_probe_entry,
  output logic f_dc_full_entry,
  output logic f_dc_resume_fill,
  output logic f_dc_pending_miss,
  output logic f_dc_lookup_valid,
  output logic f_dc_lookup_hit,
  output logic f_dc_replay_lookup,
  output logic f_dc_snoop_q_valid,
  output logic f_dc_snoop_q_match,
  output logic f_dc_snoop_q_dirty,
  output logic [22:0] f_dc_snoop_line,
  output logic f_dc_snoop_drop,
  output logic f_dc_snoop_probe_match,
  output logic f_dc_filling,
  output logic f_dc_flush_busy,
  output logic [22:0] f_dc_write_line,
  output logic [2:0] f_dc_beat,
`endif
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
  output logic [1:0] f_d_axi_state,
  output logic [1:0] f_i_axi_state,
  output logic [3:0] f_d_axi_rem,
`endif
`ifdef ROCO_SOC_FENCE_FORMAL
  output logic f_dc_idle,
  output logic f_dc_lookup_pending,
`endif
`ifdef ROCO_SOC_RAM_FORMAL
  output logic [4:0] f_d_write_left,
`endif
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
  output logic f_mem_packet,
`endif
  /// @}
  /// @name Clocks, resets, and boot control
  /// @{
  input logic clk,  ///< Core and fabric clock.
  input logic rst,  ///< Shared fabric asynchronous reset.
  input logic core_rst,  ///< Per-hart CPU reset.
  input logic cache_rst,  ///< D-cache reset during boot maintenance.
  input logic [31:0] boot_addr,  ///< First fetch address after core reset.
  input logic halt,  ///< Freeze execution after a `tohost` write.
  /// @}
  /// @name Platform interrupts
  /// @{
  input logic irq_timer,  ///< Machine timer interrupt.
  input logic irq_external,  ///< Machine external interrupt.
  input logic irq_software,  ///< Machine software interrupt (IPI).
  /// @}
  /// @name Fence, TLB shootdown, and reservation coherence
  /// @{
  output logic fence_req,  ///< Hart executed `FENCE.I` or `SFENCE.VMA`.
  input logic fence_done,  ///< Fence maintenance completed.
  input logic dcache_flush,  ///< Write back all dirty D-cache lines.
  output logic dcache_flush_done,  ///< D-cache writeback completed.
  input logic icache_flush,  ///< Invalidate all I-cache lines.
  input logic remote_tlb_flush,  ///< Remote `SFENCE.VMA` or `satp` shootdown.
  output logic res_store_valid,  ///< Committed store from this hart.
  output logic [29:0] res_store_addr,  ///< Committed store word address.
  input logic res_remote_valid,  ///< Committed store from peer hart.
  input logic [29:0] res_remote_addr,  ///< Peer committed store word address.
  /// @}
  /// @name Exclusive-fill coherence hub port
  /// @{
  output logic need_fill,  ///< D-cache requests an exclusive line fill.
  output logic [22:0] miss_line,  ///< Line base being fetched on a D-cache miss.
  input logic grant_fill,  ///< Hub grants exclusive fill issue.
  output logic fill_accept,  ///< Fill request accepted by `u_d_axi`.
  output logic fill_rlast,  ///< Final fill beat returned to D-cache.
  input logic snoop_valid,  ///< Peer probe is active.
  input logic [22:0] snoop_addr,  ///< Probed SDRAM word address.
  output logic snoop_dirty,  ///< Probed line is dirty in this D-cache.
  input logic snoop_invalidate,  ///< Invalidate clean matching line.
  input logic snoop_writeback,  ///< Write back and invalidate dirty line.
  output logic snoop_writeback_done,  ///< Requested probe writeback finished.
  /// @}
  /// @name Performance counters and MMIO retire strobe
  /// @{
  output logic ic_hit,  ///< I-cache hit pulse.
  output logic ic_miss,  ///< I-cache miss pulse.
  output logic dc_hit,  ///< D-cache hit pulse.
  output logic dc_miss,  ///< D-cache miss pulse.
  output logic mmio_commit,  ///< Hart retired an uncached MMIO transfer.
  /// @}
  /// @name AXI4 master: instruction cache
  /// @{
  output axi4_ar_t i_ar,
  input logic i_ar_ready,
  input axi4_r_t i_r,
  output logic i_r_ready,
  output axi4_aw_t i_aw,
  input logic i_aw_ready,
  output axi4_w_t i_w,
  input logic i_w_ready,
  input axi4_b_t i_b,
  output logic i_b_ready,
  /// @}
  /// @name AXI4 master: data cache
  /// @{
  output axi4_ar_t d_ar,
  input logic d_ar_ready,
  input axi4_r_t d_r,
  output logic d_r_ready,
  output axi4_aw_t d_aw,
  input logic d_aw_ready,
  output axi4_w_t d_w,
  input logic d_w_ready,
  input axi4_b_t d_b,
  output logic d_b_ready,
  /// @}
  /// @name AXI4 master: page-table walker (read-only)
  /// @{
  output axi4_ar_t ptw_ar,
  input logic ptw_ar_ready,
  input axi4_r_t ptw_r,
  output logic ptw_r_ready,
  /// @}
  /// @name AXI4 master: uncached MMIO data
  /// @{
  output axi4_ar_t mmio_ar,
  input logic mmio_ar_ready,
  input axi4_r_t mmio_r,
  output logic mmio_r_ready,
  output axi4_aw_t mmio_aw,
  input logic mmio_aw_ready,
  output axi4_w_t mmio_w,
  input logic mmio_w_ready,
  input axi4_b_t mmio_b,
  output logic mmio_b_ready,
  /// @}
  /// @name Retire trace (simulation and debug)
  /// @{
  output logic trace_valid,
  output logic [31:0] trace_pc,
  output logic [31:0] trace_instr,
  output logic [4:0] trace_rd,
  output logic [31:0] trace_wdata
  /// @}
);

  // ------------------------------------------------------------- Core buses
  logic imem_req;
  logic [31:0] imem_addr;
  logic imem_rsp_valid;
  logic [31:0] imem_rsp_addr;
  logic [31:0] imem_rsp_data;
  logic imem_miss;
  logic imem_busy;
  logic dmem_lu_valid;
  logic [31:2] dmem_lu_addr;
  logic [1:0] dmem_lu_offset;
  logic [2:0] dmem_lu_funct3;
  logic dmem_ready;
  logic dmem_req;
  logic dmem_valid;
  logic dmem_amo_read;
  logic dmem_we;
  logic [31:0] dmem_addr;
  logic [1:0] unused_dmem_byte_offset;
  assign unused_dmem_byte_offset = dmem_addr[1:0];
  logic [31:0] dmem_wdata;
  logic [3:0] dmem_be;
  logic [31:0] dmem_rsp_data;
  logic [31:0] dmem_forward_data;
  logic [31:0] dc_forward_data;

  // ----------------------------------------------- Address-window routing
  logic imem_in_sdram;
  logic dmem_in_sdram;
  logic dmem_lu_in_sdram;
  logic i_unc_req;
  logic i_unc_rsp;
  logic imem_rsp_in_sdram;
  logic [31:0] i_unc_rsp_addr;
  logic [31:0] i_unc_rsp_data;

  // ----------------------------------------------------------- Cache ports
  logic ic_cpu_rsp;
  logic [31:0] ic_cpu_rsp_addr;
  logic [31:0] ic_cpu_rsp_data;
  logic ic_mem_req;
  logic [22:0] ic_mem_word_addr;
  logic [3:0] ic_mem_len;
  logic ic_mem_ready;
  logic ic_mem_rvalid;
  logic [31:0] ic_mem_rdata;
  logic ic_mem_rlast;
  logic ic_cpu_miss;
  logic ic_cpu_busy;

  logic dc_cm_ready_hit;
  logic [31:0] dc_cm_rdata;
  logic dc_amo_retry;
  logic dc_flush_busy;
  logic dc_filling, dmem_scalar_load;
  logic dc_mem_req;
  logic dc_mem_we;
  logic [22:0] dc_mem_word_addr;
  logic [3:0] dc_mem_len;
  logic dc_mem_ready;
  logic dc_mem_wvalid;
  logic dc_mem_wready;
  logic [31:0] dc_mem_wdata;
  logic [3:0] dc_mem_wbe;
  logic dc_mem_rvalid;
  logic [31:0] dc_mem_rdata;
  logic dc_mem_rlast;

  // Master-side D-cache port gated by the shared coherence hub.
  logic mdc_req;
  logic mdc_ready;

  // MMIO AXI master completion signals.
  logic mmio_done;
  logic mmio_read_done;
  logic mmio_write_done;
  logic [31:0] mmio_rsp_data;
  logic unused_i_wready, unused_i_done, unused_d_done, unused_dc_cm_ready;
  logic unused_mmio_accept, unused_mmio_wready, unused_mmio_rlast;

  assign imem_in_sdram = (imem_addr[31:25] == 7'd8);
  assign imem_miss = ic_cpu_miss;
  assign imem_busy = ic_cpu_busy;

  // Target classification belongs to the same EX lookup as the cache
  // response. Preserve it while MEM waits; an unrelated ALU payload must
  // not route its address bits through memory readiness and frontend hold.
  always_ff @(posedge clk or posedge rst) begin
    if (rst) dmem_in_sdram <= 1'b0;
    else if (dmem_lu_valid) dmem_in_sdram <= dmem_lu_in_sdram;
  end
  assign dmem_lu_in_sdram = (dmem_lu_addr[31:25] == 7'd8);
  assign i_unc_req = imem_req && !imem_in_sdram && !ic_cpu_busy;

  // An uncached failed SC has no transaction to wait for. Cached MEM requests
  // always assert cm_valid or cm_amo_read, so dc_cm_ready_hit breaks the
  // combinational loop from dmem_req through dcache.demand back to mem_wait.
  assign dmem_ready = dmem_in_sdram
                      ? (dc_cm_ready_hit && !(snoop_valid && dmem_amo_read))
                      : (!(dmem_valid || dmem_amo_read) || mmio_done);

  // The response-valid flop publishes this payload one cycle after the
  // request. Capturing unconditionally keeps late fetch/MMU qualification
  // off the address register enables; invalid responses are ignored.
  always_ff @(posedge clk) begin
    i_unc_rsp_addr <= imem_addr;
    imem_rsp_in_sdram <= imem_in_sdram;
  end
  assign i_unc_rsp_data = 32'd0;
  always_ff @(posedge clk or posedge rst) begin
    if (rst) i_unc_rsp <= 1'b0;
    else i_unc_rsp <= i_unc_req;
  end

  // Both paths reply to the previous cycle's lookup. A new speculative
  // address may already select the other region while that reply arrives.
  assign imem_rsp_valid = imem_rsp_in_sdram ? ic_cpu_rsp : i_unc_rsp;
  assign imem_rsp_addr = imem_rsp_in_sdram ? ic_cpu_rsp_addr : i_unc_rsp_addr;
  assign imem_rsp_data = imem_rsp_in_sdram ? ic_cpu_rsp_data : i_unc_rsp_data;
  assign dmem_rsp_data = dmem_in_sdram ? dc_cm_rdata : mmio_rsp_data;
  // Only cached reads use immediate MEM-to-EX forwarding. Uncached
  // dependencies wait for WB, keeping peripheral decode off the early bus.
  assign dmem_forward_data = dc_forward_data;

  // Coherence hub fill gating: exclusive fills wait for grant_fill, while
  // victim and probe writebacks bypass the hub.
  assign need_fill = dc_mem_req && !dc_mem_we;
  assign dc_mem_ready = mdc_ready && (!need_fill || grant_fill);
  assign mdc_req = dc_mem_req && (!need_fill || grant_fill);
  assign fill_accept = need_fill && mdc_ready;
  assign fill_rlast = dc_mem_rvalid && dc_mem_rlast;

  // dmem_req is level-held through stalls: publish the MMIO system-effect
  // commit only on the retire cycle when the uncached transfer finishes.
  assign mmio_done = mmio_read_done || mmio_write_done;
  assign mmio_commit = dmem_req && dmem_valid && !dmem_in_sdram && mmio_done;

  // ------------------------------------------------------------------ CPU
  roco_cpu #(
      .HART_ID(HART_ID)
  ) u_cpu (
`ifdef ROCO_SOC_GPR_FORMAL
      .rvfi_gpr_watch_addr(f_gpr_watch_addr),
      .rvfi_gpr_watch_value(),
`endif
`ifdef ROCO_SOC_FETCH_MEMORY_FORMAL
      .formal_watch_word(f_cpu_watch_word),
      .formal_watch_data(f_cpu_watch_data),
      .formal_instruction_coherent(f_cpu_instruction_coherent),
`endif
      .clk(clk),
      .rst(core_rst),
      .boot_addr(boot_addr),
      .halt(halt),
      .irq_timer(irq_timer),
      .irq_external(irq_external),
      .irq_software(irq_software),
      .imem_req(imem_req),
      .imem_addr(imem_addr),
      .imem_rsp_valid(imem_rsp_valid),
      .imem_rsp_addr(imem_rsp_addr),
      .imem_rsp_data(imem_rsp_data),
      .imem_miss(imem_miss),
      .imem_busy(imem_busy),
      .dmem_lu_valid(dmem_lu_valid),
      .dmem_lu_addr(dmem_lu_addr),
      .dmem_lu_offset(dmem_lu_offset),
      .dmem_lu_funct3(dmem_lu_funct3),
      .dmem_ready(dmem_ready),
      .dmem_busy(dc_flush_busy || (dc_filling && !dmem_lu_in_sdram)),
      .dmem_req(dmem_req),
      .dmem_valid(dmem_valid),
      .dmem_amo_read(dmem_amo_read),
      .dmem_amo_retry(dmem_in_sdram && dc_amo_retry),
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
      .f_mem_packet(f_mem_packet),
`endif
      .dmem_we(dmem_we),
      .dmem_scalar_load(dmem_scalar_load),
      .dmem_addr(dmem_addr),
      .dmem_wdata(dmem_wdata),
      .dmem_be(dmem_be),
      .dmem_rsp_data(dmem_rsp_data),
      .dmem_forward_data(dmem_forward_data),
      .ptw_bus_rst(rst),
      .ptw_ar(ptw_ar),
      .ptw_ready(ptw_ar_ready),
      .ptw_r(ptw_r),
      .ptw_r_ready(ptw_r_ready),
      .fence_req(fence_req),
      .fence_done(fence_done),
      .res_store_valid(res_store_valid),
      .res_store_addr(res_store_addr),
      .res_remote_valid(res_remote_valid),
      .res_remote_addr(res_remote_addr),
      .remote_tlb_flush(remote_tlb_flush),
      .trace_valid(trace_valid),
      .trace_pc(trace_pc),
      .trace_instr(trace_instr),
      .trace_rd(trace_rd),
      .trace_wdata(trace_wdata)
  );

  // -------------------------------------------------------------- I-cache
  icache #(
      .LINE_WORDS(4),
      .NUM_LINES(ICACHE_LINES),
      .FORMAL_CHECK(FORMAL_CHECK)
  ) u_icache (
`ifdef ROCO_SOC_ICACHE_MEMORY_FORMAL
      .formal_watch_word(f_ic_watch_word),
      .formal_watch_data(f_ic_watch_data),
      .formal_backing_data(f_ic_backing_data),
      .formal_coherent(f_ic_coherent),
      .formal_boot_loading(f_ic_boot_loading),
      .formal_ram_word(f_ic_ram_word),
      .formal_read_left(f_ic_read_left),
`endif
      .clk(clk),
      .rst(rst),
      .flush(icache_flush),
      .cpu_req(imem_req && imem_in_sdram),
      .cpu_addr(imem_addr),
      .cpu_rsp_valid(ic_cpu_rsp),
      .cpu_rsp_addr(ic_cpu_rsp_addr),
      .cpu_rsp_data(ic_cpu_rsp_data),
      .cpu_miss(ic_cpu_miss),
      .cpu_busy(ic_cpu_busy),
      .mem_req(ic_mem_req),
      .mem_word_addr(ic_mem_word_addr),
      .mem_len(ic_mem_len),
      .mem_ready(ic_mem_ready),
      .mem_rvalid(ic_mem_rvalid),
      .mem_rdata(ic_mem_rdata),
      .mem_rlast(ic_mem_rlast),
      .hit_pulse(ic_hit),
      .miss_pulse(ic_miss)
  );

  // -------------------------------------------------------------- D-cache
  dcache #(
      .LINE_WORDS(8),
      .NUM_LINES(DCACHE_LINES),
      .FORMAL_CHECK(FORMAL_CHECK)
  ) u_dcache (
`ifdef ROCO_SOC_DCACHE_MEMORY_FORMAL
      .formal_memory_addr(f_dc_memory_addr),
      .formal_initial_word(f_dc_initial_word),
      .formal_backing_word(f_dc_backing_word),
      .formal_cancel(f_dc_cancel),
      .formal_boot_loading(f_dc_boot_loading),
      .formal_global_reset(f_dc_global_reset),
      .formal_flush_clean(f_dc_flush_clean),
      .formal_external_write(f_dc_external_write),
      .formal_external_boot(f_dc_external_boot),
      .formal_external_data(f_dc_external_data),
      .formal_external_be(f_dc_external_be),
      .formal_probe_hub(f_dc_probe_hub),
      .formal_probe_miss0(f_dc_probe_miss0),
      .formal_probe_miss1(f_dc_probe_miss1),
      .formal_beat_word(f_dc_beat_word),
      .formal_memory_active(f_dc_memory_active),
      .formal_memory_write(f_dc_memory_write),
      .formal_write_left(f_dc_write_left),
      .formal_read_left(f_dc_read_left),
      .formal_pending(f_dc_pending),
      .formal_abandoned(f_dc_abandoned),
      .formal_cpu_word(f_dc_cpu_word),
      .formal_arch_data(f_dc_arch_data),
      .formal_probe_hit(f_dc_probe_hit),
      .formal_probe_dirty(f_dc_probe_dirty),
      .formal_state(f_dc_state),
      .formal_flush_active(f_dc_flush_active),
      .formal_probe_active(f_dc_probe_active),
      .formal_probe_pending(f_dc_probe_pending),
      .formal_probe_entry(f_dc_probe_entry),
      .formal_full_entry(f_dc_full_entry),
      .formal_resume_fill(f_dc_resume_fill),
      .formal_pending_miss(f_dc_pending_miss),
      .formal_lookup_valid(f_dc_lookup_valid),
      .formal_lookup_hit(f_dc_lookup_hit),
      .formal_replay_lookup(f_dc_replay_lookup),
      .formal_snoop_q_valid(f_dc_snoop_q_valid),
      .formal_snoop_q_match(f_dc_snoop_q_match),
      .formal_snoop_q_dirty(f_dc_snoop_q_dirty),
      .formal_snoop_line(f_dc_snoop_line),
      .formal_snoop_drop(f_dc_snoop_drop),
      .formal_snoop_probe_match(f_dc_snoop_probe_match),
      .formal_filling(f_dc_filling),
      .formal_flush_busy(f_dc_flush_busy),
      .formal_write_line(f_dc_write_line),
      .formal_beat(f_dc_beat),
`endif
`ifdef ROCO_SOC_FENCE_FORMAL
      .f_idle(f_dc_idle),
      .f_lookup_pending(f_dc_lookup_pending),
`endif
      .clk(clk),
      .rst(cache_rst),
      .flush(dcache_flush),
      .flush_done(dcache_flush_done),
      .lu_valid(dmem_lu_valid && dmem_lu_in_sdram),
      .lu_addr(dmem_lu_addr[24:2]),
      .lu_offset(dmem_lu_offset),
      .lu_funct3(dmem_lu_funct3),
      .cm_valid(dmem_req && dmem_in_sdram),
      .cm_amo_read(dmem_amo_read && dmem_in_sdram),
      .cm_amo_retry(dc_amo_retry),
      .cm_we(dmem_we),
      .cm_scalar_load(dmem_scalar_load),
      .filling(dc_filling),
      .cm_addr(dmem_addr[24:2]),
      .cm_wdata(dmem_wdata),
      .cm_be(dmem_be),
      .cm_rdata(dc_cm_rdata),
      .cm_forward_data(dc_forward_data),
      .cm_ready(unused_dc_cm_ready),
      .cm_ready_hit(dc_cm_ready_hit),
      .mem_req(dc_mem_req),
      .mem_we(dc_mem_we),
      .mem_word_addr(dc_mem_word_addr),
      .mem_len(dc_mem_len),
      .mem_ready(dc_mem_ready),
      .mem_wvalid(dc_mem_wvalid),
      .mem_wready(dc_mem_wready),
      .mem_wdata(dc_mem_wdata),
      .mem_wbe(dc_mem_wbe),
      .mem_rvalid(dc_mem_rvalid),
      .mem_rdata(dc_mem_rdata),
      .mem_rlast(dc_mem_rlast),
      .hit_pulse(dc_hit),
      .miss_pulse(dc_miss),
      .snoop_valid(snoop_valid),
      .snoop_addr(snoop_addr),
      .snoop_dirty(snoop_dirty),
      .snoop_invalidate(snoop_invalidate),
      .snoop_writeback(snoop_writeback),
      .snoop_writeback_done(snoop_writeback_done),
      .miss_line(miss_line),
      .flush_busy(dc_flush_busy)
  );

  // --------------------------------------------------------- AXI4 masters
  logic unused_i_busy, unused_d_busy, unused_mmio_busy;
  axi4_mem_master u_i_axi (
      .busy(unused_i_busy),
      .clk(clk),
      .rst(rst),
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
      .f_state(f_i_axi_state),
`endif
      .req(ic_mem_req),
      .we(1'b0),
      .addr({7'd8, ic_mem_word_addr, 2'b00}),
      .len(ic_mem_len),
      .ready(ic_mem_ready),
      .wvalid(1'b0),
      .wready(unused_i_wready),
      .wdata(32'd0),
      .wbe(4'd0),
      .rvalid(ic_mem_rvalid),
      .rdata(ic_mem_rdata),
      .rlast(ic_mem_rlast),
      .write_done(unused_i_done),
`ifdef ROCO_SOC_RAM_FORMAL
      .f_write_left(),
`endif
      .ar(i_ar),
      .ar_ready(i_ar_ready),
      .r(i_r),
      .r_ready(i_r_ready),
      .aw(i_aw),
      .aw_ready(i_aw_ready),
      .w(i_w),
      .w_ready(i_w_ready),
      .b(i_b),
      .b_ready(i_b_ready)
  );

  axi4_mem_master u_d_axi (
      .busy(unused_d_busy),
      .clk(clk),
      .rst(rst),
      .req(mdc_req),
      .we(dc_mem_we),
      .addr({7'd8, dc_mem_word_addr, 2'b00}),
      .len(dc_mem_len),
      .ready(mdc_ready),
      .wvalid(dc_mem_wvalid),
      .wready(dc_mem_wready),
      .wdata(dc_mem_wdata),
      .wbe(dc_mem_wbe),
      .rvalid(dc_mem_rvalid),
      .rdata(dc_mem_rdata),
      .rlast(dc_mem_rlast),
      .write_done(unused_d_done),
`ifdef ROCO_SOC_RAM_FORMAL
      .f_write_left(f_d_write_left),
`endif
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
      .f_state(f_d_axi_state),
      .f_remaining(f_d_axi_rem),
`endif
      .ar(d_ar),
      .ar_ready(d_ar_ready),
      .r(d_r),
      .r_ready(d_r_ready),
      .aw(d_aw),
      .aw_ready(d_aw_ready),
      .w(d_w),
      .w_ready(d_w_ready),
      .b(d_b),
      .b_ready(d_b_ready)
  );

  axi4_mem_master u_mmio_axi (
      .busy(unused_mmio_busy),
      .clk(clk),
      .rst(rst),
      // An uncached atomic reads its old value here; the cached path is
      // already served by the EX lookup, so only this port reads first.
      .req((dmem_valid || dmem_amo_read) && !dmem_in_sdram),
      .we(dmem_we && !dmem_amo_read),
      .addr({dmem_addr[31:2], 2'b00}),
      .len(4'd0),
      .ready(unused_mmio_accept),
      .wvalid(1'b1),
      .wready(unused_mmio_wready),
      .wdata(dmem_wdata),
      .wbe(dmem_be),
      .rvalid(mmio_read_done),
      .rdata(mmio_rsp_data),
      .rlast(unused_mmio_rlast),
      .write_done(mmio_write_done),
`ifdef ROCO_SOC_RAM_FORMAL
      .f_write_left(),
`endif
      .ar(mmio_ar),
      .ar_ready(mmio_ar_ready),
      .r(mmio_r),
      .r_ready(mmio_r_ready),
      .aw(mmio_aw),
      .aw_ready(mmio_aw_ready),
      .w(mmio_w),
      .w_ready(mmio_w_ready),
      .b(mmio_b),
      .b_ready(mmio_b_ready)
  );

`ifdef FORMAL
  assign f_imem_req = imem_req;
  assign f_imem_addr = imem_addr;
  assign f_imem_in_sdram = imem_in_sdram;
  assign f_imem_rsp_valid = imem_rsp_valid;
  assign f_imem_rsp_addr = imem_rsp_addr;
  assign f_imem_rsp_data = imem_rsp_data;
  assign f_i_unc_rsp = i_unc_rsp;
  assign f_ic_cpu_rsp = ic_cpu_rsp;
  assign f_ic_cpu_rsp_data = ic_cpu_rsp_data;
  assign f_ic_mem_req = ic_mem_req;
  assign f_ic_mem_ready = ic_mem_ready;
  assign f_ic_mem_word_addr = ic_mem_word_addr;
  assign f_ic_mem_len = ic_mem_len;
  assign f_ic_mem_rvalid = ic_mem_rvalid;
  assign f_ic_mem_rdata = ic_mem_rdata;
  assign f_dmem_lu_valid = dmem_lu_valid;
  assign f_dmem_lu_addr = dmem_lu_addr;
  assign f_dmem_lu_in_sdram = dmem_lu_in_sdram;
  assign f_dmem_req = dmem_req;
  assign f_dmem_valid = dmem_valid;
  assign f_dmem_amo_read = dmem_amo_read;
  assign f_dmem_we = dmem_we;
  assign f_dmem_in_sdram = dmem_in_sdram;
  assign f_dmem_addr = dmem_addr;
  assign f_dc_cm_ready = dc_cm_ready_hit && !(snoop_valid && dmem_amo_read);
  assign f_dc_mem_req = dc_mem_req;
  assign f_dc_mem_ready = dc_mem_ready;
  assign f_dc_mem_we = dc_mem_we;
  assign f_dc_mem_word_addr = dc_mem_word_addr;
  assign f_dc_mem_len = dc_mem_len;
  assign f_dc_mem_wvalid = dc_mem_wvalid;
  assign f_dc_mem_wready = dc_mem_wready;
  assign f_dc_mem_wdata = dc_mem_wdata;
  assign f_dc_mem_wbe = dc_mem_wbe;
  assign f_dc_mem_rvalid = dc_mem_rvalid;
  assign f_dc_mem_rdata = dc_mem_rdata;
  assign f_mmio_done = mmio_done;
  assign f_mmio_read_done = mmio_read_done;
  assign f_mmio_write_done = mmio_write_done;
  assign f_mmio_rsp_data = mmio_rsp_data;
`endif

endmodule : roco_soc_hart

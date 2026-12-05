/// @file roco_soc_fence.sv
/// @brief Shared FENCE.I and SFENCE.VMA maintenance sequencer.
///
/// @details
/// FENCE.I must make prior stores visible to the instruction stream, so the
/// sequencer writes back the requesting hart's D-cache, waits for the AXI
/// drain, invalidates both I-caches, pulses the peer's TLB shootdown, and
/// then releases the stalled fence instruction. The requesting core holds
/// IF/ID/EX until its `fence_done`; the other hart keeps running.
///
/// SFENCE.VMA rides the same window; the peer's MMU is invalidated after
/// the drain, when updated PTEs are already in memory.
///
/// @note Only the requesting hart's D-cache is written back for a demand
/// fence. Flushing the peer's cache would preempt a same-cycle lookup and
/// strand its MEM stage with stale hit data. Boot maintenance flushes both
/// caches because neither hart is trusted yet. A committed warm-boot entry
/// reuses the same window so staged payload and trampoline writes reach
/// SDRAM before either core fetches from the new image.
///
/// @see roco_soc
/// @see dcache
/// @see roco_cpu_mmu

`default_nettype none

/// @brief Four-state cache/TLB fence controller.
///
/// @details
/// Hart0 wins simultaneous fence requests; the loser stays asserted and is
/// served next. A boot restart reuses the same path while both cores are
/// held in reset, so the new image starts with clean D-caches and invalid
/// instruction caches.
module roco_soc_fence (
  input logic clk,  ///< SoC clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  input logic boot_restart,  ///< Boot loader requested a fresh image.
  input logic boot_override,  ///< Boot path is bypassed.
  input logic warm_restart,  ///< Committed warm-boot entry request.
  input logic core0_fence_req,  ///< Hart0 executed FENCE.I or SFENCE.VMA.
  input logic core1_fence_req,  ///< Hart1 executed FENCE.I or SFENCE.VMA.
  input logic dcache_flush_done0,  ///< Hart0 D-cache writeback completed.
  input logic dcache_flush_done1,  ///< Hart1 D-cache writeback completed.
  input logic mem_idle,  ///< SDRAM controller has drained accepted writes.
  output logic [1:0] fence_state,  ///< Current FSM state.
  output logic fence_owner,  ///< Requesting hart; 0 = hart0, 1 = hart1.
  output logic dcache_flush,  ///< Start a D-cache writeback.
  output logic icache_flush,  ///< One-cycle I-cache invalidate pulse.
  output logic peer_tlb_pulse,  ///< One-cycle peer TLB shootdown pulse.
  output logic fence_done0,  ///< Hart0 fence may retire.
  output logic fence_done1,  ///< Hart1 fence may retire.
  output logic boot_cache_maintenance  ///< A boot-image maintenance window is active.
);

  localparam logic [1:0] F_IDLE   = 2'd0;
  localparam logic [1:0] F_DCACHE = 2'd1;
  localparam logic [1:0] F_DRAIN  = 2'd2;
  localparam logic [1:0] F_ICACHE = 2'd3;

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      fence_state <= F_IDLE;
      fence_owner <= 1'b0;
      dcache_flush <= 1'b0;
      icache_flush <= 1'b0;
      peer_tlb_pulse <= 1'b0;
      fence_done0 <= 1'b0;
      fence_done1 <= 1'b0;
      boot_cache_maintenance <= 1'b0;
    end else begin
      icache_flush <= 1'b0;
      peer_tlb_pulse <= 1'b0;
      if ((boot_restart && !boot_override) || warm_restart) begin
        boot_cache_maintenance <= 1'b1;
        dcache_flush <= 1'b1;
        fence_done0 <= 1'b0;
        fence_done1 <= 1'b0;
        fence_state <= F_DCACHE;
      end else begin
        case (fence_state)
          F_IDLE: begin
            fence_done0 <= 1'b0;
            fence_done1 <= 1'b0;
            if (core0_fence_req || core1_fence_req) begin
              fence_owner <= core0_fence_req ? 1'b0 : 1'b1;
              dcache_flush <= 1'b1;
              fence_state <= F_DCACHE;
            end
          end
          F_DCACHE: begin
            if (boot_cache_maintenance
                    ? (dcache_flush_done0 && dcache_flush_done1)
                    : (fence_owner == 1'b0 ? dcache_flush_done0
                                           : dcache_flush_done1)) begin
              dcache_flush <= 1'b0;
              fence_state <= F_DRAIN;
            end
          end
          F_DRAIN: begin
            if (mem_idle) begin
              icache_flush <= 1'b1;
              peer_tlb_pulse <= 1'b1;
              fence_state <= F_ICACHE;
            end
          end
          F_ICACHE: begin
            if (fence_owner == 1'b0) fence_done0 <= 1'b1;
            else fence_done1 <= 1'b1;
            fence_state <= F_IDLE;
            boot_cache_maintenance <= 1'b0;
          end
          default: begin
            fence_state <= F_IDLE;
          end
        endcase
      end
    end
  end

endmodule : roco_soc_fence

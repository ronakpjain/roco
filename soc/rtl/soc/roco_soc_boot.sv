/// @file roco_soc_boot.sv
/// @brief Boot release, core reset, and boot-window memory gating.
///
/// @details
/// After reset both cores stay in reset until the boot loader reports a
/// valid image, `BOOT_OVERRIDE` selects the SDRAM entry directly, or a
/// committed warm-boot request selects an SDRAM entry. One extra cycle is
/// inserted after `boot_done` so the fetch PC samples the image base rather
/// than the pre-boot zero value.
///
/// Hart1 additionally waits for its release mailbox write from hart0. A
/// boot-image maintenance window holds both cores and the boot memory port
/// while the caches are written back and invalidated.
///
/// @note The AXI masters keep running through core reset so accepted
/// transactions always drain. Only the core-side reset is asserted here.
///
/// @see roco_soc
/// @see roco_soc_fence

`default_nettype none

/// @brief Core release and reset controller.
///
/// @details
/// `cache_rst` resets the D-caches during a boot maintenance window. The
/// boot memory port is blocked while that window is active so the new image
/// cannot pass an in-flight cache drain.
module roco_soc_boot (
  input logic clk,  ///< SoC clock.
  input logic rst,  ///< SoC asynchronous reset.
  input logic boot_override,  ///< Skip the UART image load.
  input logic warm_active,  ///< A warm SDRAM entry is effective.
  input logic boot_done,  ///< Boot loader verified an image.
  input logic hart1_release,  ///< Hart0 released hart1 from reset.
  input logic boot_cache_maintenance,  ///< Boot-image cache drain is active.
  input logic icache_flush,  ///< I-cache invalidate pulse.
  input logic boot_axi_ready,  ///< Boot loader's AXI write was accepted.
  input logic boot_axi_busy,  ///< Boot loader's AXI master is still active.
  output logic boot_done_eff,  ///< Effective boot completion.
  output logic boot_release,  ///< Registered core release.
  output logic core0_rst,  ///< Hart0 reset.
  output logic core1_rst,  ///< Hart1 reset.
  output logic cache_rst,  ///< D-cache reset during boot maintenance.
  output logic boot_mem_ready  ///< Boot loader may write memory.
);

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      boot_release <= 1'b0;
    end else begin
      boot_release <= boot_done_eff;
    end
  end

  logic core0_rst_raw, core1_rst_raw, cache_rst_raw;
  assign boot_done_eff = !boot_axi_busy && (warm_active || boot_override || boot_done);
  assign core0_rst_raw = rst || !boot_release || boot_cache_maintenance;
  assign core1_rst_raw = rst || !boot_release || !hart1_release || boot_cache_maintenance;
  assign cache_rst_raw = rst || (boot_cache_maintenance && icache_flush);
`ifdef YOSYS
`ifndef FORMAL
  DCCA u_core0_rst_glb (
      .CLKI(core0_rst_raw),
      .CE(1'b1),
      .CLKO(core0_rst)
  );
  DCCA u_core1_rst_glb (
      .CLKI(core1_rst_raw),
      .CE(1'b1),
      .CLKO(core1_rst)
  );
  DCCA u_cache_rst_glb (
      .CLKI(cache_rst_raw),
      .CE(1'b1),
      .CLKO(cache_rst)
  );
`else
  assign core0_rst = core0_rst_raw;
  assign core1_rst = core1_rst_raw;
  assign cache_rst = cache_rst_raw;
`endif
`else
  assign core0_rst = core0_rst_raw;
  assign core1_rst = core1_rst_raw;
  assign cache_rst = cache_rst_raw;
`endif
  assign boot_mem_ready = boot_axi_ready && !boot_cache_maintenance;

endmodule : roco_soc_boot

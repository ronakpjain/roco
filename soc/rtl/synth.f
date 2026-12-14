# Synthesis source list for `make synth`, one path per line, relative to soc/.
#
# Order is load-bearing: Yosys names generated cells in elaboration order, and
# nextpnr packs and places by those names, so the read order changes the mapped
# netlist (build/roco.json) even with identical RTL. This list preserves the
# order the netlist was validated with: macOS locale collation of `find`, which
# puts rtl/bus/axi_cdc_bridge.sv ahead of the rtl/bus/axi4_*.sv files and
# rtl/core/roco_cpu_wb_stage.sv ahead of rtl/core/roco_cpu.sv.
#
# The same parse feeds both the check and read_verilog: whole-line and
# trailing `#` comments and blank lines are ignored, nothing else is. `make
# synth` compares this list with the .sv files found under rtl/ and fails on a
# missing, extra or repeated entry, so add new RTL here (in the shape the old
# locale sort produced) rather than relying on discovery order.
rtl/bus/axi_cdc_bridge.sv
rtl/bus/axi4_apb_bridge.sv
rtl/bus/axi4_mem_master.sv
rtl/bus/axi4_register_slice.sv
rtl/bus/axi4_sdram_adapter.sv
rtl/bus/axi4_xbar.sv
rtl/core/roco_cpu_addsub.sv
rtl/core/roco_cpu_alu.sv
rtl/core/roco_cpu_amo.sv
rtl/core/roco_cpu_branch_predictor.sv
rtl/core/roco_cpu_compare.sv
rtl/core/roco_cpu_counters.sv
rtl/core/roco_cpu_csr.sv
rtl/core/roco_cpu_decoder.sv
rtl/core/roco_cpu_divider.sv
rtl/core/roco_cpu_ex_stage.sv
rtl/core/roco_cpu_ex_trap.sv
rtl/core/roco_cpu_id_stage.sv
rtl/core/roco_cpu_if_stage.sv
rtl/core/roco_cpu_irq.sv
rtl/core/roco_cpu_mem_stage.sv
rtl/core/roco_cpu_mmu.sv
rtl/core/roco_cpu_mul_finish.sv
rtl/core/roco_cpu_mul_prod.sv
rtl/core/roco_cpu_mul_sum.sv
rtl/core/roco_cpu_mul_term.sv
rtl/core/roco_cpu_redirect.sv
rtl/core/roco_cpu_regfile.sv
rtl/core/roco_cpu_reservation.sv
rtl/core/roco_cpu_scoreboard.sv
rtl/core/roco_cpu_sub_pair.sv
rtl/core/roco_cpu_vec_alu.sv
rtl/core/roco_cpu_vec_ctrl.sv
rtl/core/roco_cpu_vec_execute.sv
rtl/core/roco_cpu_vec_mem_seq.sv
rtl/core/roco_cpu_vec_reduce.sv
rtl/core/roco_cpu_vec.sv
rtl/core/roco_cpu_wb_stage.sv
rtl/core/roco_cpu.sv
rtl/mem/dcache.sv
rtl/mem/icache.sv
rtl/mem/mem_arbiter.sv
rtl/mem/sdram_cmd_decode.sv
rtl/mem/sdram_ctrl.sv
rtl/periph/roco_apb_peripherals.sv
rtl/periph/roco_flash_boot.sv
rtl/periph/roco_spi_flash.sv
rtl/periph/uart_boot.sv
rtl/periph/uart.sv
rtl/roco_soc.sv
rtl/roco_top.sv
rtl/soc/roco_soc_boot.sv
rtl/soc/roco_soc_coherence_hub.sv
rtl/soc/roco_soc_fence.sv
rtl/soc/roco_soc_flash_boot.sv
rtl/soc/roco_soc_hart.sv

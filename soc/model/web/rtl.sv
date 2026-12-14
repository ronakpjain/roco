// Browser simulation top. Board clocks are driven by rtl.cpp.
module rtl (
  input logic clk,
  mem_clk,
  rst,
  load,
  input logic [22:0] index,
  input logic [31:0] word,
  output logic [31:0] signals[0:31]
);
  logic [12:0] a;
  logic [1:0] ba, dqm;
  logic cs_n, ras_n, cas_n, we_n, cke, oe, drive, halted;
  logic [15:0] dq, dout, din;
  logic [31:0] code, errors;
  assign dq = oe ? dout : drive ? din : 16'b0;
  logic sck, flash_cs_n, mosi, miso;
  spi_nor_model #(
      .MEM_BYTES(1048576)
  ) flash (
      .cs_n(flash_cs_n),
      .sck,
      .mosi,
      .miso
  );

  roco_soc #(
      .CLK_HZ(48000000),
      .MEM_CLK_HZ(96000000),
      .BAUD(115200),
      .FLASH_ENABLE(1),
      .ICACHE_LINES(128),
      .DCACHE_LINES(128),
      .BOOT_OVERRIDE(1)
  ) soc (
      .clk(clk),
      .clk_mem(mem_clk),
      .rst(rst),
      .rst_mem(rst),
      .buttons(0),
      .leds(),
      .uart_rx(1),
      .uart_tx(),
      .flash_sck(sck),
      .flash_cs_n(flash_cs_n),
      .flash_mosi(mosi),
      .flash_miso(miso),
      .sdram_a(a),
      .sdram_ba(ba),
      .sdram_dqm(dqm),
      .sdram_cs_n(cs_n),
      .sdram_ras_n(ras_n),
      .sdram_cas_n(cas_n),
      .sdram_we_n(we_n),
      .sdram_cke(cke),
      .sdram_clk(),
      .sdram_dq_out(dout),
      .sdram_dq_oe(oe),
      .sdram_dq_in(dq),
      .halted(halted),
      .exit_code(code),
      .trace0_valid(),
      .trace0_pc(),
      .trace0_instr(),
      .trace0_rd(),
      .trace0_wdata(),
      .trace1_valid(),
      .trace1_pc(),
      .trace1_instr(),
      .trace1_rd(),
      .trace1_wdata()
  );
  sdram_model #(
      .WORD_AW(23),
      .REFRESH_MAX(1138)
  ) ram (
      .clk(mem_clk),
      .cke,
      .cs_n,
      .ras_n,
      .cas_n,
      .we_n,
      .a,
      .ba,
      .dqm,
      .dq_in(dq),
      .dq_out(din),
      .dq_oe(drive),
      .errors
  );
  always @(posedge mem_clk) if (load) ram.preload(index, word);

  `define HART(N, H) \
  assign signals[N] = {14'b0, soc.u_hart``H.u_cpu.memwb_valid, \
    soc.u_hart``H.u_cpu.idex_valid && soc.u_hart``H.u_cpu.idex_is_csr, \
    soc.u_hart``H.u_cpu.satp[31], soc.dc``H``_miss, soc.ic``H``_miss, \
    soc.u_hart``H.u_cpu.pred_taken, \
    soc.u_hart``H.u_cpu.idex_valid && soc.u_hart``H.u_cpu.idex_is_vec, \
    soc.ptw``H``_ar.valid, soc.dc``H``_hit || soc.dc``H``_miss, \
    soc.ic``H``_hit || soc.ic``H``_miss, \
    soc.u_hart``H.u_cpu.idex_valid && soc.u_hart``H.u_cpu.idex_is_amo, \
    soc.u_hart``H.u_cpu.idex_valid && soc.u_hart``H.u_cpu.idex_is_muldiv, \
    soc.u_hart``H.u_cpu.idex_valid && soc.u_hart``H.u_cpu.idex_is_branch, \
    soc.trace``H``_valid, soc.u_hart``H.u_cpu.exmem_valid, \
    soc.u_hart``H.u_cpu.idex_valid, soc.u_hart``H.u_cpu.if_valid, \
    soc.u_hart``H.imem_req}; \
  assign signals[N+1] = soc.u_hart``H.u_cpu.fetch_pc; \
  assign signals[N+2] = soc.trace``H``_pc; \
  assign signals[N+3] = soc.trace``H``_instr; \
  assign signals[N+4] = soc.u_hart``H.u_cpu.exmem_regwrite ? {27'b0, soc.trace``H``_rd} : 0; \
  assign signals[N+5] = soc.trace``H``_wdata;
  `HART(0, 0)
  `HART(6, 1)
  assign signals[12] = {
    16'b0,
    soc.mmio_tx_byte,
    soc.mmio_tx_push,
    soc.hart1_release,
    halted,
    soc.sdram_init_done,
    soc.psel,
    soc.hub_snoop0_valid || soc.hub_snoop1_valid,
    soc.ram_ar.valid || soc.ram_aw.valid || soc.ram_r.valid || soc.ram_w.valid ||
    soc.ram_b.valid || soc.periph_ar.valid || soc.periph_aw.valid ||
    soc.periph_r.valid || soc.periph_w.valid || soc.periph_b.valid,
    ram.is_read || ram.is_write || ram.is_act || ram.is_refresh || drive || oe
  };
  assign signals[13] = soc.paddr;
  assign signals[14] = code;
  assign signals[15] = errors;

  // Datapath probes, sampled before the same edge as the retirement trace.
  `define PIPE(N, C, H) \
  assign signals[N] = {11'b0, C.wb_rd, \
    C.idex_valid && (C.idex_is_jal || C.idex_is_jalr), \
    C.ex_trap_taken, C.mem_redirect, C.bubble, C.stall, \
    H.dmem_valid && !H.dmem_in_sdram, C.exmem_valid && C.exmem_is_store, \
    C.exmem_valid && C.exmem_is_load, C.ex_lu_valid, \
    C.idex_valid && (C.idex_rs1_from_mem || C.idex_rs2_from_mem), \
    C.ex_redirect_en, C.wb_we && C.wb_rd != 0, \
    C.dmem_lu_valid, C.if_consume, C.if_imem_rsp_valid, C.if_imem_req}; \
  assign signals[N+1] = C.if_instr; \
  assign signals[N+2] = C.idex_instr; \
  assign signals[N+3] = C.exmem_instr; \
  assign signals[N+4] = C.if_pc; \
  assign signals[N+5] = C.idex_pc; \
  assign signals[N+6] = C.exmem_pc; \
  assign signals[N+7] = C.wb_data;
  `PIPE(16, soc.u_hart0.u_cpu, soc.u_hart0)
  `PIPE(24, soc.u_hart1.u_cpu, soc.u_hart1)
endmodule

// SoC testbench with caches, SDRAM model and UART.
//
// The image is preloaded into the SDRAM model through a backdoor task
// (BOOT_OVERRIDE=1), so this testbench exercises the caches, arbiter and
// SDRAM controller without the UART bootloader. UART transmit bytes are
// decoded and printed; writing tohost halts the core and reports the
// exit code.

`timescale 1ns / 1ps

module tb_soc #(
    parameter int CLK_HZ = 96_000_000,
    parameter int MEM_CLK_HZ = 96_000_000
);
  localparam int BAUD = 1_000_000;
  localparam int DIV = CLK_HZ / BAUD;
  localparam int IMAGE_WORDS = 16384;
  // Common tick base. 384 MHz is an exact multiple of 96, 64 and 48 MHz,
  // so a 48/96 or 64/96 pair toggles on integer ticks with no rounding.
  localparam int TICK_HZ = 384_000_000;

  logic clk_core;
  logic clk_mem;
  logic rst;
  logic rst_mem;
  logic reset_request = 1'b1;
  logic dual_clock;
  integer core_mhz;
  integer core_half_ticks;
  integer mem_half_ticks;
  integer tick;

  initial begin
    clk_core = 1'b0;
    clk_mem = 1'b0;
    tick = 0;
    dual_clock = $test$plusargs("dual_clock");
    if (!dual_clock && (CLK_HZ != MEM_CLK_HZ))
      $fatal(1, "CLK_HZ != MEM_CLK_HZ requires +dual_clock");
    core_mhz = CLK_HZ / 1_000_000;
    if ((TICK_HZ % (2 * CLK_HZ)) != 0)
      $fatal(1, "CLK_HZ=%0d does not divide the %0d Hz tick base", CLK_HZ, TICK_HZ);
    if ((TICK_HZ % (2 * MEM_CLK_HZ)) != 0)
      $fatal(1, "MEM_CLK_HZ=%0d does not divide the %0d Hz tick base", MEM_CLK_HZ, TICK_HZ);
    core_half_ticks = TICK_HZ / (2 * CLK_HZ);
    mem_half_ticks = TICK_HZ / (2 * MEM_CLK_HZ);
    // Default single-clock behavior ties both domains to one edge. Opt-in
    // +dual_clock drives clk_core from the compiled CLK_HZ against the
    // compiled MEM_CLK_HZ. The tick counter is the exact common time base;
    // one tick is 1/(TICK_HZ) of simulated time, so no edge ever rounds.
    forever begin
      if (dual_clock) begin
        #1;
        tick = tick + 1;
        if ((tick % core_half_ticks) == 0) clk_core = ~clk_core;
        if ((tick % mem_half_ticks) == 0) clk_mem = ~clk_mem;
      end else begin
        #(500_000_000.0 / CLK_HZ);
        clk_core = ~clk_core;
        clk_mem = clk_core;
      end
    end
  end

  // Board-style reset: the raw request is held, then released independently
  // in each domain through a three-flop synchronizer, as in roco_top.
  logic [2:0] rst_core_sync, rst_mem_sync;
  always_ff @(posedge clk_core or posedge reset_request) begin
    if (reset_request) rst_core_sync <= '0;
    else rst_core_sync <= {rst_core_sync[1:0], 1'b1};
  end
  always_ff @(posedge clk_mem or posedge reset_request) begin
    if (reset_request) rst_mem_sync <= '0;
    else rst_mem_sync <= {rst_mem_sync[1:0], 1'b1};
  end
  assign rst = dual_clock ? ~rst_core_sync[2] : reset_request;
  assign rst_mem = dual_clock ? ~rst_mem_sync[2] : reset_request;

  // Reset fidelity: in dual mode each domain must leave reset after exactly
  // three of its own edges, independently of the other domain.
  int unsigned core_rst_hold, mem_rst_hold;
  logic core_rst_checked, mem_rst_checked;
  always @(posedge clk_core) begin
    if (reset_request) begin
      core_rst_hold <= 0;
      core_rst_checked <= 1'b0;
    end else if (rst) begin
      core_rst_hold <= core_rst_hold + 1;
    end else if (dual_clock && !core_rst_checked) begin
      if (core_rst_hold != 3) $fatal(1, "core reset released after %0d edges", core_rst_hold);
      core_rst_checked <= 1'b1;
    end
  end
  always @(posedge clk_mem) begin
    if (reset_request) begin
      mem_rst_hold <= 0;
      mem_rst_checked <= 1'b0;
    end else if (rst_mem) begin
      mem_rst_hold <= mem_rst_hold + 1;
    end else if (dual_clock && !mem_rst_checked) begin
      if (mem_rst_hold != 3) $fatal(1, "memory reset released after %0d edges", mem_rst_hold);
      mem_rst_checked <= 1'b1;
    end
  end

  // Tick-phase fidelity: every generated edge must land on the common tick
  // grid. A rounded or drifted edge is a benchmark harness bug.
  always @(posedge clk_core) begin
    if (dual_clock && ((tick % core_half_ticks) != 0))
      $fatal(1, "core clock edge off the exact tick grid at tick %0d", tick);
  end
  always @(posedge clk_mem) begin
    if (dual_clock && ((tick % mem_half_ticks) != 0))
      $fatal(1, "memory clock edge off the exact tick grid at tick %0d", tick);
  end
  logic [1:0] buttons;
  logic [3:0] leds;
  logic uart_rx;
  logic uart_tx;

  logic [12:0] sdram_a;
  logic [1:0] sdram_ba;
  logic [1:0] sdram_dqm;
  logic sdram_cs_n;
  logic sdram_ras_n;
  logic sdram_cas_n;
  logic sdram_we_n;
  logic sdram_cke;
  logic sdram_clk;
  logic [15:0] sdram_dq_out;
  logic sdram_dq_oe;
  logic [15:0] sdram_dq_in;
  logic [15:0] model_dq_out;
  logic model_dq_oe;
  logic [15:0] dq_bus;
  logic [31:0] sdram_errors;

  logic halted;
  logic [31:0] exit_code;
  logic check_atomic_order;
  integer atomic_wait_cycles = 0;
  initial check_atomic_order = $test$plusargs("check_atomic_order");

  // A stalled atomic must prevent every younger lookup from starting.
  // Check the instruction encoding and public memory interfaces, including
  // real SDRAM backpressure rather than only warmed hit behavior.
  always @(posedge clk_core) begin
    if (!rst && check_atomic_order && u_soc.u_hart0.u_cpu.exmem_valid &&
        (u_soc.u_hart0.u_cpu.exmem_instr[6:0] == 7'b0101111) && !u_soc.u_hart0.dmem_ready) begin
      atomic_wait_cycles <= atomic_wait_cycles + 1;
      // A newer lookup starting while the atomic is stalled is the escape;
      // dmem_req is level-held (like imem_req), so req alone is the atomic.
      if (u_soc.u_hart0.dmem_lu_valid) $fatal(1, "memory access escaped a pending atomic");
    end
  end

  logic [31:0] image[0:IMAGE_WORDS-1];
  string hexfile;
  integer hex_fd;
  integer hex_matched;
  int unsigned i;
  int first_retire_cycle = -1;
  int unsigned cycles;
  int unsigned max_cycles;
  int unsigned mem_cycles;
  int unsigned retired0;
  int unsigned retired1;

  // Optional phase windows: +phaseN_start=<pc> +phaseN_end=<pc>. They report
  // core cycles and retirements between the two retirement points, including
  // stall bubbles, so startup/preload/steady-state can be separated without
  // changing the workload.
  localparam int NPHASE = 4;
  logic [31:0] phase_start[0:NPHASE-1];
  logic [31:0] phase_end[0:NPHASE-1];
  logic phase_on[0:NPHASE-1];
  logic phase_active[0:NPHASE-1];
  logic phase_done[0:NPHASE-1];
  int unsigned phase_cycles[0:NPHASE-1];
  int unsigned phase_retired[0:NPHASE-1];

  initial begin
    for (int pi = 0; pi < NPHASE; pi = pi + 1) begin
      phase_active[pi] = 1'b0;
      phase_done[pi] = 1'b0;
      phase_cycles[pi] = 0;
      phase_retired[pi] = 0;
      phase_on[pi] = 1'b0;
    end
    phase_on[0] = $value$plusargs("phase0_start=%h", phase_start[0]);
    phase_on[1] = $value$plusargs("phase1_start=%h", phase_start[1]);
    phase_on[2] = $value$plusargs("phase2_start=%h", phase_start[2]);
    phase_on[3] = $value$plusargs("phase3_start=%h", phase_start[3]);
    if (phase_on[0] && !$value$plusargs("phase0_end=%h", phase_end[0]))
      $fatal(1, "phase0_start given without phase0_end");
    if (phase_on[1] && !$value$plusargs("phase1_end=%h", phase_end[1]))
      $fatal(1, "phase1_start given without phase1_end");
    if (phase_on[2] && !$value$plusargs("phase2_end=%h", phase_end[2]))
      $fatal(1, "phase2_start given without phase2_end");
    if (phase_on[3] && !$value$plusargs("phase3_end=%h", phase_end[3]))
      $fatal(1, "phase3_start given without phase3_end");
  end

  always @(posedge clk_core) begin
    if (rst) begin
      retired0 <= 0;
      retired1 <= 0;
    end else begin
      if (u_soc.trace0_valid && !u_soc.u_hart0.u_cpu.vec_element_commit) retired0 <= retired0 + 1;
      if (u_soc.trace1_valid) retired1 <= retired1 + 1;
    end
  end

  always @(posedge clk_mem) begin
    if (rst_mem) mem_cycles <= 0;
    else mem_cycles <= mem_cycles + 1;
  end

  always @(posedge clk_core) begin
    if (rst) begin
      for (int pi = 0; pi < NPHASE; pi = pi + 1) begin
        phase_active[pi] <= 1'b0;
        phase_done[pi] <= 1'b0;
        phase_cycles[pi] <= 0;
        phase_retired[pi] <= 0;
      end
    end else begin
      for (int pi = 0; pi < NPHASE; pi = pi + 1) begin
        if (phase_on[pi] && !phase_done[pi]) begin
          if (!phase_active[pi]) begin
            if (u_soc.trace0_valid && u_soc.trace0_pc == phase_start[pi]) begin
              phase_active[pi] <= 1'b1;
              phase_cycles[pi] <= 0;
              phase_retired[pi] <= 0;
            end
          end else begin
            phase_cycles[pi] <= phase_cycles[pi] + 1;
            if (u_soc.trace0_valid) begin
              phase_retired[pi] <= phase_retired[pi] + 1;
              if (u_soc.trace0_pc == phase_end[pi]) begin
                phase_active[pi] <= 1'b0;
                phase_done[pi] <= 1'b1;
              end
            end
          end
        end
      end
    end
  end
  logic [7:0] rx_byte;
  integer bit_idx;

  logic trace_on;
  int unsigned push_cnt = 0;
  int unsigned start_cnt = 0;
  int unsigned full_push_cnt = 0;
  logic [7:0] expected_tx[0:65535];
  int unsigned received_cnt = 0;
  logic tx_busy_q = 0;
  integer dbg_cnt2 = 0;
  cpi_monitor u_cpi (
      .clk(clk_core),
      .rst(rst),
      .halt(halted),
      .retire_valid(u_soc.trace0_valid && !u_soc.u_hart0.u_cpu.vec_element_commit),
      .retire_pc(u_soc.trace0_pc)
  );

  initial trace_on = $test$plusargs("trace");

  always @(posedge clk_core) begin
    if (trace_on && u_soc.trace1_valid)
      $display(
          "  retire1 pc=%08x instr=%08x rd=%0d data=%08x",
          u_soc.trace1_pc,
          u_soc.trace1_instr,
          u_soc.trace1_rd,
          u_soc.trace1_wdata
      );
    if (trace_on && !rst && u_soc.u_hart0.u_dcache.mem_req && u_soc.u_hart0.u_dcache.mem_ready)
      $display(
          "  dc0mem we=%b a=%h len=%0d",
          u_soc.u_hart0.u_dcache.mem_we,
          u_soc.u_hart0.u_dcache.mem_word_addr,
          u_soc.u_hart0.u_dcache.mem_len
      );
    if (trace_on && !rst && u_soc.u_hart0.u_dcache.mem_wvalid && u_soc.u_hart0.u_dcache.mem_wready)
      $display("  dc0wr d=%h", u_soc.u_hart0.u_dcache.mem_wdata);
    if (trace_on && !rst && u_soc.u_hart0.u_dcache.mem_rvalid)
      $display(
          "  dc0rd d=%h last=%b", u_soc.u_hart0.u_dcache.mem_rdata, u_soc.u_hart0.u_dcache.mem_rlast
      );
    if (trace_on && u_soc.trace0_valid) begin
      $display("  retire pc=%08x instr=%08x rd=%0d data=%08x", u_soc.trace0_pc, u_soc.trace0_instr,
               u_soc.trace0_rd, u_soc.trace0_wdata);
    end
    if (trace_on && u_soc.u_hart0.u_cpu.u_ex.idex_valid &&
        (u_soc.u_hart0.u_cpu.u_ex.idex_pc == 32'h10000148) && (dbg_cnt2 < 4)) begin
      dbg_cnt2 <= dbg_cnt2 + 1;
      $display("  st ex rs1=%0d rs1v=%h fwd=%h wb=%h wbv=%b wbrd=%0d exm=%b exmrd=%0d exmw=%h",
               u_soc.u_hart0.u_cpu.u_ex.idex_rs1, u_soc.u_hart0.u_cpu.u_ex.idex_rs1_val,
               u_soc.u_hart0.u_cpu.u_ex.rs1_fwd, u_soc.u_hart0.u_cpu.wb_data,
               u_soc.u_hart0.u_cpu.wb_we, u_soc.u_hart0.u_cpu.wb_rd,
               u_soc.u_hart0.u_cpu.u_ex.exmem_valid, u_soc.u_hart0.u_cpu.u_ex.exmem_rd,
               u_soc.u_hart0.u_cpu.u_ex.exmem_wbval);
    end
    if (trace_on && !u_soc.sdram_cs_n && u_soc.sdram_ras_n && !u_soc.sdram_cas_n && !u_soc.sdram_we_n) begin
      $display("  sdwr a=%h ba=%0d dq=%h", u_soc.sdram_a[8:0], u_soc.sdram_ba, u_soc.sdram_dq_out);
    end
    if (trace_on && !u_soc.sdram_cs_n && !u_soc.sdram_ras_n && u_soc.sdram_cas_n && u_soc.sdram_we_n) begin
      $display("  sdact a=%h ba=%0d cmd=%h", u_soc.sdram_a, u_soc.sdram_ba, u_soc.u_sdram.cmd_addr);
    end
    if (trace_on && u_soc.u_hart0.dmem_req && u_soc.u_hart0.dmem_we &&
        (u_soc.u_hart0.dmem_addr[15:0] == 16'h0244)) begin
      $display("  store244 state=%0d dirty36=%b cmwe=%b", u_soc.u_hart0.u_dcache.state,
               u_soc.u_hart0.u_dcache.dirty_ram[36], u_soc.u_hart0.dmem_we);
    end
    if (trace_on && (u_soc.u_hart0.u_dcache.state == 8) && u_soc.u_hart0.u_dcache.mem_ready) begin
      $display("  flushreq idx=%0d word=%h tag=%h valid=%b dirty=%b",
               u_soc.u_hart0.u_dcache.flush_idx, u_soc.u_hart0.u_dcache.mem_word_addr,
               u_soc.u_hart0.u_dcache.tag_ram[u_soc.u_hart0.u_dcache.flush_idx],
               u_soc.u_hart0.u_dcache.valid_ram[u_soc.u_hart0.u_dcache.flush_idx],
               u_soc.u_hart0.u_dcache.dirty_ram[u_soc.u_hart0.u_dcache.flush_idx]);
    end
    if (trace_on && (u_soc.u_hart0.u_dcache.state == 10) && u_soc.u_hart0.u_dcache.mem_wready) begin
      $display("  flushwr idx=%0d beat=%0d data=%h", u_soc.u_hart0.u_dcache.flush_idx,
               u_soc.u_hart0.u_dcache.beat, u_soc.u_hart0.u_dcache.mem_wdata);
    end
    if (trace_on && u_soc.u_hart0.dmem_req && (u_soc.u_hart0.dmem_addr[31:4] == 28'h1000034)) begin
      $display("  dc cm we=%b addr=%h wd=%h be=%b rdata=%h luq=%h pd=%h pb=%b st=%0d",
               u_soc.u_hart0.dmem_we, u_soc.u_hart0.dmem_addr, u_soc.u_hart0.dmem_wdata,
               u_soc.u_hart0.dmem_be, u_soc.u_hart0.dmem_rsp_data,
               u_soc.u_hart0.u_dcache.lu_addr_q, u_soc.u_hart0.u_dcache.prev_store_data,
               u_soc.u_hart0.u_dcache.prev_store_be, u_soc.u_hart0.u_dcache.state);
    end
    if (trace_on && u_soc.core0_fence_req) begin
      $display("  fence req, state=%0d dcache_done=%b", u_soc.fence_state,
               u_soc.dcache_flush_done0);
    end
    if (trace_on && (cycles % 100 == 0)) begin
      $display(
          "  dbg cyc=%0d pc=%08x icst=%0d dcst=%0d rd=%0d wr=%0d wown=%0d cst=%0d dre=%b dwe=%b dwv=%b dwr=%b",
          cycles, u_soc.u_hart0.u_cpu.u_if.pc_if, u_soc.u_hart0.u_icache.state,
          u_soc.u_hart0.u_dcache.state, u_soc.u_xbar.rd[0], u_soc.u_xbar.wr[0], u_soc.u_xbar.wo[0],
          u_soc.u_sdram.state, u_soc.u_hart0.u_dcache.mem_req, u_soc.u_hart0.u_dcache.mem_we,
          u_soc.u_hart0.u_dcache.mem_wvalid, u_soc.u_hart0.u_dcache.mem_wready);
    end
  end

  always @(posedge clk_core) begin
    if (rst) begin
      push_cnt <= 0;
      start_cnt <= 0;
      tx_busy_q <= 0;
    end else begin
      if (u_soc.mmio_tx_push) begin
        if (!u_soc.uart_tx_ready) begin
          $fatal(1, "UART write while not ready");
        end
        expected_tx[push_cnt] <= u_soc.mmio_tx_byte;
        push_cnt <= push_cnt + 1;
        if (u_soc.u_uart.tx_full) begin
          full_push_cnt <= full_push_cnt + 1;
        end
      end
      tx_busy_q <= u_soc.u_uart.tx_busy;
      if (u_soc.u_uart.tx_busy && !tx_busy_q) begin
        start_cnt <= start_cnt + 1;
      end
    end
  end

  assign dq_bus = sdram_dq_oe ? sdram_dq_out : (model_dq_oe ? model_dq_out : 16'hzzzz);
  assign sdram_dq_in = dq_bus;

  roco_soc #(
      .CLK_HZ(CLK_HZ),
      .MEM_CLK_HZ(MEM_CLK_HZ),
      .BAUD(BAUD),
      .BOOT_OVERRIDE(1'b1)
  ) u_soc (
      .clk(clk_core),
      .rst(rst),
      .clk_mem(clk_mem),
      .rst_mem(rst_mem),
      .buttons(buttons),
      .leds(leds),
      .uart_rx(uart_rx),
      .uart_tx(uart_tx),
      .flash_sck(),
      .flash_cs_n(),
      .flash_mosi(),
      .flash_miso(1'b1),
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
      .halted(halted),
      .exit_code(exit_code)
  );

  sdram_model #(
      // Refresh is a memory-domain event: count it at 96 MHz, not at the
      // core parameter.
      .REFRESH_MAX(MEM_CLK_HZ / 130_000 + 400),
      .CL(3)
  ) u_sdram (
      .clk(clk_mem),
      .cke(sdram_cke),
      .cs_n(sdram_cs_n),
      .ras_n(sdram_ras_n),
      .cas_n(sdram_cas_n),
      .we_n(sdram_we_n),
      .a(sdram_a),
      .ba(sdram_ba),
      .dqm(sdram_dqm),
      .dq_in(dq_bus),
      .dq_out(model_dq_out),
      .dq_oe(model_dq_oe),
      .errors(sdram_errors)
  );

  initial begin
    if (!$value$plusargs("hex=%s", hexfile)) begin
      $fatal(1, "tb_soc: no +hex image");
    end
    for (i = 0; i < IMAGE_WORDS; i = i + 1) begin
      image[i] = 32'd0;
    end
    hex_fd = $fopen(hexfile, "r");
    if (hex_fd == 0) begin
      $fatal(1, "tb_soc: cannot open %s", hexfile);
    end
    i = 0;
    hex_matched = 1;
    while ((hex_matched == 1) && (i < IMAGE_WORDS)) begin
      hex_matched = $fscanf(hex_fd, "%h", image[i]);
      if (hex_matched == 1) begin
        i = i + 1;
      end
    end
    $fclose(hex_fd);
    for (i = 0; i < IMAGE_WORDS; i = i + 1) begin
      u_sdram.preload(i[22:0], image[i]);
    end
    if (!$value$plusargs("max_cycles=%d", max_cycles)) begin
      max_cycles = 5_000_000;
    end
    cycles = 0;
    buttons = 2'b11;
    uart_rx = 1'b1;
    reset_request = 1'b1;
    repeat (10) @(posedge clk_core);
    // Release away from the sampling edge to avoid simulator scheduling races.
    @(negedge clk_core);
    reset_request = 1'b0;
  end

  // UART receiver on the transmit pin.
  initial begin
    forever begin
      @(negedge uart_tx);
      repeat (DIV + DIV / 2) @(posedge clk_core);
      for (bit_idx = 0; bit_idx < 8; bit_idx = bit_idx + 1) begin
        rx_byte[bit_idx] = uart_tx;
        repeat (DIV) @(posedge clk_core);
      end
      if (uart_tx !== 1'b1) begin
        $fatal(1, "UART stop bit missing");
      end
      if (received_cnt >= push_cnt || rx_byte !== expected_tx[received_cnt]) begin
        $fatal(1, "UART byte %0d: got %02x expected %02x", received_cnt, rx_byte,
               expected_tx[received_cnt]);
      end
      received_cnt = received_cnt + 1;
      $write("%c", rx_byte);
      $fflush();
    end
  end

  always @(posedge clk_core) begin
    if (!rst && !halted) begin
      cycles <= cycles + 1;
      if (u_soc.trace0_valid && first_retire_cycle < 0) first_retire_cycle <= cycles;
      if (cycles > max_cycles) begin
        $fatal(1, "tb_soc: TIMEOUT after %0d cycles", max_cycles);
      end
    end
  end

  // Reference the original counter transition rule, independently of
  // the registered-event implementation. Lookup events win over clear.
  logic [31:0] expected_ic_hits, expected_ic_misses;
  int counter_clear_count, counter_collision_count;
  always @(posedge clk_core or posedge rst) begin
    if (rst) begin
      expected_ic_hits <= '0;
      expected_ic_misses <= '0;
      counter_clear_count <= 0;
      counter_collision_count <= 0;
    end else begin
      if (u_soc.psel && u_soc.penable && u_soc.pready && u_soc.pwrite &&
          (|u_soc.pstrb) && u_soc.paddr[15:0] == 16'h0030) begin
        expected_ic_hits <= '0;
        expected_ic_misses <= '0;
        counter_clear_count <= counter_clear_count + 1;
        if ((u_soc.ic0_hit || u_soc.ic1_hit) || (u_soc.ic0_miss || u_soc.ic1_miss))
          counter_collision_count <= counter_collision_count + 1;
      end
      // Peripherals OR both harts' pulses; mirror that sum here.
      if (u_soc.ic0_hit || u_soc.ic1_hit) expected_ic_hits <= expected_ic_hits + 1;
      if (u_soc.ic0_miss || u_soc.ic1_miss) expected_ic_misses <= expected_ic_misses + 1;
    end
  end
  always @(negedge clk_core) begin
    if (!rst && (u_soc.u_peripherals.ic_hits !== expected_ic_hits ||
                 u_soc.u_peripherals.ic_misses !== expected_ic_misses))
      $fatal(1, "I-cache statistics changed timing or clear priority");
  end

  always @(negedge clk_core) begin
    if (!rst && u_soc.u_hart0.dmem_valid &&
        (u_soc.u_hart0.dmem_in_sdram !== (u_soc.u_hart0.dmem_addr[31:25] == 7'd8)))
      $fatal(1, "staged memory target differs from active MEM address");
  end

  logic apb_completed, apb_last_we;
  logic [31:0] apb_last_addr;
  always @(posedge clk_core or posedge rst) begin
    if (rst) apb_completed <= 1'b0;
    else if (u_soc.psel && u_soc.penable && u_soc.pready) begin
      // An uncached atomic reads its old value in the prepare phase, so that
      // phase is the one MMIO transfer window outside commit validity.
      if (!(u_soc.u_hart0.dmem_valid || u_soc.u_hart0.dmem_amo_read) ||
          u_soc.u_hart0.dmem_in_sdram ||
          u_soc.paddr !== {u_soc.u_hart0.dmem_addr[31:2], 2'b00} ||
          u_soc.pwrite !== (u_soc.u_hart0.dmem_we && !u_soc.u_hart0.dmem_amo_read))
        $fatal(1, "unexpected APB transfer");
      if (!u_soc.pwrite && u_soc.u_hart0.u_cpu.exmem_is_sc) $fatal(1, "SC generated an APB read");
      if (apb_completed && apb_last_addr == u_soc.paddr && apb_last_we == u_soc.pwrite)
        $fatal(1, "duplicate APB transfer");
      apb_completed <= 1'b1;
      apb_last_addr <= u_soc.paddr;
      apb_last_we <= u_soc.pwrite;
    end else if (u_soc.u_hart0.dmem_req && !u_soc.u_hart0.dmem_in_sdram &&
                 u_soc.u_hart0.dmem_valid && u_soc.u_hart0.mmio_done) begin
      // Retire cycle of an MMIO op (dmem_req is level-held through stalls).
      // apb_completed is sticky across idle cycles: the registered AXI
      // fabric may insert bubbles between APB completion and retire.
      if (!apb_completed) $fatal(1, "MMIO committed before APB/AXI completion");
      apb_completed <= 1'b0;
    end else if (u_soc.u_hart0.dmem_req && !u_soc.u_hart0.dmem_in_sdram &&
                 !u_soc.u_hart0.dmem_valid) begin
      if (apb_completed || u_soc.u_hart0.mmio_done) $fatal(1, "failed SC touched the MMIO bus");
    end else if (!u_soc.u_hart0.dmem_req || u_soc.u_hart0.dmem_in_sdram) begin
      // No hart0 MMIO op in flight: drop stale completion (e.g. hart1's
      // unchecked transfers). Inside hart0's op the flag holds across the
      // bubble cycles the registered fabric inserts before retire.
      apb_completed <= 1'b0;
    end
  end

  always @(posedge clk_core) begin
    if (!rst && halted) begin
      if ($test$plusargs("measure_execution"))
        $display("EXECUTION cycles=%0d active_cycles=%0d", cycles, cycles - first_retire_cycle);
      $display(
          "tb_soc: clock dual=%0d core_mhz=%0d mem_mhz=%0d rst_core_hold=%0d rst_mem_hold=%0d tick_hz=%0d ticks=%0d core_cycles=%0d mem_cycles=%0d startup_cycles=%0d execution_cycles=%0d retired0=%0d retired1=%0d",
          dual_clock, core_mhz, MEM_CLK_HZ / 1_000_000, core_rst_hold, mem_rst_hold, TICK_HZ, tick,
          cycles, mem_cycles, first_retire_cycle, cycles - first_retire_cycle, retired0, retired1);
      for (int pi = 0; pi < NPHASE; pi = pi + 1) begin
        if (phase_on[pi]) begin
          if (!phase_done[pi]) $fatal(1, "phase%0d window did not complete", pi);
          $display("tb_soc: phase%0d cycles=%0d retired=%0d", pi, phase_cycles[pi],
                   phase_retired[pi]);
        end
      end
      $display("tb_soc: bench cycles=%0d instret=%0d pushes=%0d starts=%0d full=%0d",
               u_soc.u_peripherals.dbg0, u_soc.u_peripherals.dbg1, push_cnt, start_cnt,
               full_push_cnt);
      if (exit_code == 32'd1) begin
        if (sdram_errors != 0) $fatal(1, "SDRAM model reported %0d errors", sdram_errors);
        if ($test$plusargs("check_counter_clear")) begin
          if (counter_clear_count != 32) $fatal(1, "missing or duplicate APB counter clear");
          $display("counter clear: PASS (%0d clears, %0d collisions)", counter_clear_count,
                   counter_collision_count);
        end
        if (check_atomic_order) begin
          if (atomic_wait_cycles == 0)
            $fatal(1, "atomic ordering test did not exercise a memory wait");
          $display("atomic ordering: PASS (%0d wait cycles)", atomic_wait_cycles);
        end
        $display("tb_soc: PASS (%0d sdram errors)", sdram_errors);
      end else begin
        $fatal(1, "tb_soc: FAIL code=%0d (%0d sdram errors)", exit_code, sdram_errors);
      end
      $finish;
    end
  end

endmodule

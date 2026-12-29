`include "axi4_defs.svh"
`default_nettype none
`ifdef ROCO_FORMAL_MULTIPLY
`define ROCO_FORMAL_ISA_MODEL rvfi_isa_rv32i_mul
`else
`define ROCO_FORMAL_ISA_MODEL rvfi_isa_rv32i
`endif

module rvfi_rv32i #(
    parameter bit AccountingOnly = 1'b0,
    parameter bit CoherentMemory = 1'b0,
    parameter bit Atomics = 1'b0,
    parameter bit StallMemory = 1'b0,
    parameter bit RegisterOnly = 1'b0,
    parameter bit StorageOnly = 1'b0
) (
  input logic clk
);
  logic rst = 1'b1;
  always @(posedge clk) rst <= 1'b0;

  localparam logic [31:0] BootAddr = 32'h1000_0000;
  logic imem_req, imem_rsp_valid;
  logic [31:0] imem_addr, imem_rsp_addr, imem_rsp_data;
  (* anyseq *) logic [31:0] fetch_word;
  (* anyseq *) logic [31:0] other_load_word;
  (* anyseq *) logic mem_accept;
`ifdef ROCO_IRQ_PIPELINE_CHECKS
  (* anyseq *) logic irq_timer, irq_external;
`else
  logic irq_timer, irq_external;
  assign irq_timer = 0;
  assign irq_external = 0;
`endif
  logic [31:0] load_word, dmem_addr, dmem_wdata;
  logic [3:0] dmem_be;
  logic dmem_req, dmem_valid, dmem_we, dmem_ready;
  axi4_r_t ptw_r;
  assign ptw_r = '0;
  assign dmem_ready = !StallMemory || mem_accept;

  logic rvfi_valid, rvfi_trap, rvfi_intr;
  logic [63:0] rvfi_order;
  logic [31:0] rvfi_insn, rvfi_pc_rdata, rvfi_pc_wdata;
  logic [4:0] rvfi_rs1_addr, rvfi_rs2_addr, rvfi_rd_addr;
  logic [31:0] rvfi_rs1_rdata, rvfi_rs2_rdata, rvfi_rd_wdata;
  logic [31:0] rvfi_mem_addr, rvfi_mem_rdata, rvfi_mem_wdata;
  logic [3:0] rvfi_mem_rmask, rvfi_mem_wmask;
  logic [1:0] rvfi_mode, rvfi_ixl;
  logic trace_valid;
  logic [31:0] trace_pc, trace_instr;
  (* anyconst *) logic [4:0] tracked_reg;
`ifdef ROCO_M_STREAM_CHECKS
  logic div_wb_valid, div_watched_write;
  logic [4:0] div_wb_rd;
  logic [31:0] div_wb_data;
  assign div_watched_write = div_wb_valid && div_wb_rd == tracked_reg;
`endif
`ifdef ROCO_ATOMIC_STREAM_CHECKS
  logic formal_res_valid, formal_amo_ready;
  logic [29:0] formal_res_word;
`endif
`ifdef ROCO_RVFI_PC_CHECKS
  logic [31:0] rvfi_oldest_pc, trace_wdata;
  logic [4:0] trace_rd;
  logic rvfi_mem_regwrite;
`endif
`ifdef ROCO_RVFI_GPR_STATE
  logic [31:0] tracked_physical_value;
`ifdef ROCO_RVFI_FORWARD_CHECKS
  logic [31:0] tracked_dut_hist;
`endif
`ifdef ROCO_RVFI_INSN_CHECKS
  logic rvfi_fwd_trap_pending;
  logic [3:0] rvfi_queue_live;
  logic [127:0] rvfi_queue_insn;
  logic rvfi_fwd_idex_valid, rvfi_fwd_exmem_valid;
  logic [31:0] rvfi_fwd_idex_instr, rvfi_fwd_exmem_instr;
  logic [31:0] rvfi_fwd_exc_instr;
`endif
`endif

`ifdef ROCO_VECTOR_MEM_STREAM
  (* anyconst *) logic [1:0] formal_vec_width;
  always @(posedge clk) assume (formal_vec_width <= 2);
`endif
  roco_cpu dut (
`ifdef ROCO_VECTOR_MEM_STREAM
      .formal_vec_width(formal_vec_width),
`endif
`ifdef ROCO_M_STREAM_CHECKS
      .rvfi_div_start(),
      .rvfi_div_op(),
      .rvfi_div_a(),
      .rvfi_div_b(),
      .rvfi_div_wb_valid(div_wb_valid),
      .rvfi_div_wb_rd(div_wb_rd),
      .rvfi_div_wb_data(div_wb_data),
`endif
`ifdef ROCO_ATOMIC_STREAM_CHECKS
      .formal_res_valid(formal_res_valid),
      .formal_res_word(formal_res_word),
      .formal_amo_ready(formal_amo_ready),
`endif
`ifdef ROCO_RVFI_PC_CHECKS
      .rvfi_oldest_pc(rvfi_oldest_pc),
      .rvfi_mem_regwrite(rvfi_mem_regwrite),
`endif
`ifdef ROCO_RVFI_GPR_STATE
      .rvfi_gpr_watch_addr(tracked_reg),
      .rvfi_gpr_watch_value(tracked_physical_value),
`ifdef ROCO_RVFI_FORWARD_CHECKS
      .rvfi_gpr_hist_value(tracked_dut_hist),
`endif
`ifdef ROCO_RVFI_INSN_CHECKS
      .rvfi_fwd_trap_pending(rvfi_fwd_trap_pending),
      .rvfi_queue_live(rvfi_queue_live),
      .rvfi_queue_insn(rvfi_queue_insn),
      .rvfi_fwd_idex_valid(rvfi_fwd_idex_valid),
      .rvfi_fwd_exmem_valid(rvfi_fwd_exmem_valid),
      .rvfi_fwd_idex_instr(rvfi_fwd_idex_instr),
      .rvfi_fwd_exmem_instr(rvfi_fwd_exmem_instr),
      .rvfi_fwd_exc_instr(rvfi_fwd_exc_instr),
`endif
`endif
      .clk(clk),
      .rst(rst),
      .boot_addr(BootAddr),
      .halt(1'b0),
      .irq_timer(irq_timer),
      .irq_external(irq_external),
      .irq_software(1'b0),
      .imem_req(imem_req),
      .imem_addr(imem_addr),
      .imem_rsp_valid(imem_rsp_valid),
      .imem_rsp_addr(imem_rsp_addr),
      .imem_rsp_data(imem_rsp_data),
      .imem_miss(1'b0),
      .imem_busy(1'b0),
      .dmem_lu_valid(),
      .dmem_lu_addr(),
      .dmem_lu_offset(),
      .dmem_lu_funct3(),
      .dmem_ready(dmem_ready),
      .dmem_busy(1'b0),
      .dmem_req(dmem_req),
      .dmem_valid(dmem_valid),
      .dmem_we(dmem_we),
      .dmem_scalar_load(),
      .dmem_addr(dmem_addr),
      .dmem_wdata(dmem_wdata),
      .dmem_be(dmem_be),
      .dmem_rsp_data(load_word),
      .dmem_forward_data(32'd0),
      .dmem_amo_retry(1'b0),
      .ptw_bus_rst(rst),
      .ptw_ar(),
      .ptw_ready(1'b0),
      .ptw_r(ptw_r),
      .ptw_r_ready(),
      .trace_valid(trace_valid),
      .trace_pc(trace_pc),
      .trace_instr(trace_instr),
`ifdef ROCO_RVFI_PC_CHECKS
      .trace_rd(trace_rd),
      .trace_wdata(trace_wdata),
`else
      .trace_rd(),
      .trace_wdata(),
`endif
      .fence_req(),
      .fence_done(1'b1),
      // This harness has no peer hart.
      .res_remote_valid(1'b0),
      .res_remote_addr(30'd0),
      .remote_tlb_flush(1'b0),
      .rvfi_halt(),
      .rvfi_valid(rvfi_valid),
      .rvfi_order(rvfi_order),
      .rvfi_insn(rvfi_insn),
      .rvfi_trap(rvfi_trap),
      .rvfi_intr(rvfi_intr),
      .rvfi_mode(rvfi_mode),
      .rvfi_ixl(rvfi_ixl),
      .rvfi_rs1_addr(rvfi_rs1_addr),
      .rvfi_rs2_addr(rvfi_rs2_addr),
      .rvfi_rd_addr(rvfi_rd_addr),
      .rvfi_rs1_rdata(rvfi_rs1_rdata),
      .rvfi_rs2_rdata(rvfi_rs2_rdata),
      .rvfi_rd_wdata(rvfi_rd_wdata),
      .rvfi_pc_rdata(rvfi_pc_rdata),
      .rvfi_pc_wdata(rvfi_pc_wdata),
      .rvfi_mem_addr(rvfi_mem_addr),
      .rvfi_mem_rdata(rvfi_mem_rdata),
      .rvfi_mem_wdata(rvfi_mem_wdata),
      .rvfi_mem_rmask(rvfi_mem_rmask),
      .rvfi_mem_wmask(rvfi_mem_wmask)
  );

  if (CoherentMemory) begin : g_memory
    (* anyconst *) logic [29:0] watched_addr;
    (* anyconst *) logic [31:0] initial_word;
    logic [31:0] physical_word, architectural_word;
    logic [3:0] written_lanes;
    logic rvfi_access, failed_sc, rmw;
    assign rmw = Atomics && rvfi_insn[6:0] == 7'h2f && (|rvfi_mem_rmask) && (|rvfi_mem_wmask);
    // MEM may issue a cache access for a failed SC but may not write to it.
    assign failed_sc = Atomics && rvfi_valid && !rvfi_trap &&
                       rvfi_insn[6:0] == 7'h2f && rvfi_insn[31:27] == 5'd3 &&
                       rvfi_mem_wmask == 0;
    assign rvfi_access = rvfi_valid && !rvfi_trap && (|rvfi_mem_rmask || |rvfi_mem_wmask);
    assign load_word = dmem_addr[31:2] == watched_addr ? physical_word : other_load_word;

    always @(posedge clk) begin
      if (rst) begin
        physical_word <= initial_word;
        architectural_word <= initial_word;
        written_lanes <= 0;
      end else begin
        assert (physical_word == architectural_word);
`ifdef ROCO_ATOMIC_STREAM_CHECKS
        if (formal_amo_ready && dmem_addr[31:2] == watched_addr)
          assert (trace_wdata == physical_word);
`endif
        assert (!dmem_valid || dmem_req);
        if (StallMemory && !$past(rst) && $past(dmem_req && !dmem_ready)) begin
          assert (dmem_req && $stable({dmem_valid, dmem_addr, dmem_we}));
          if (dmem_we) assert ($stable({dmem_be, dmem_wdata}));
          cover (dmem_req && dmem_we && dmem_ready);
        end
        // req is held through stalls and includes failed SC. Compare side
        // effects at the ready-qualified handshake, not at the request.
        assert ((dmem_req && dmem_ready) == (rvfi_access || failed_sc));
        assert ((dmem_valid && dmem_ready) == rvfi_access);
        if (dmem_req && dmem_ready) begin
          assert (dmem_addr[31:2] == rvfi_mem_addr[31:2]);
          assert (dmem_we == (|rvfi_mem_wmask));
          if (dmem_we) assert (dmem_be == rvfi_mem_wmask);
          // AMOs sample the old data one cycle earlier. Their read value
          // is checked against the coherent word below, not the live bus.
          if ((|rvfi_mem_rmask) && !rmw) assert (rvfi_mem_rdata == load_word);
        end
        for (integer i = 0; i < 4; i = i + 1) begin
          if (dmem_valid && dmem_ready && dmem_we && dmem_be[i]) begin
            assert (dmem_wdata[8*i+:8] == rvfi_mem_wdata[8*i+:8]);
            if (dmem_addr[31:2] == watched_addr) physical_word[8*i+:8] <= dmem_wdata[8*i+:8];
          end
          if (rvfi_access && rvfi_mem_addr[31:2] == watched_addr) begin
            if (rvfi_mem_wmask[i]) begin
              architectural_word[8*i+:8] <= rvfi_mem_wdata[8*i+:8];
              written_lanes[i] <= 1;
            end
            if (rvfi_mem_rmask[i]) assert (rvfi_mem_rdata[8*i+:8] == architectural_word[8*i+:8]);
          end
        end
        cover (rvfi_access && rvfi_mem_addr[31:2] == watched_addr &&
               |(rvfi_mem_rmask & written_lanes) && architectural_word != initial_word);
        cover ($past(
            dmem_req && !dmem_ready
        ) && rvfi_access && rvfi_mem_addr[31:2] == watched_addr &&
            |(rvfi_mem_rmask & written_lanes));
      end
    end
  end else begin : g_unconstrained_memory
    assign load_word = other_load_word;
  end

  // Restrict the *environment's fetch words*, not what the DUT retires.
  // Include a few exception cases absent from the upstream instruction model.
  function automatic logic extra_trap(input logic [31:0] word);
    extra_trap = word == 32'h0000_0073 || word == 32'h0010_0073 || word == 0;
  endfunction

  // riscv-formal's RV32I model list omits FENCE. In this single-hart,
  // in-order, always-ready memory model it has no scalar side effects.
  function automatic logic plain_fence(input logic [31:0] word);
    plain_fence = word[6:0] == 7'h0f && word[14:12] == 0 && word[31:28] == 0;
  endfunction

  function automatic logic atomic_fetch(input logic [31:0] word);
    atomic_fetch = 0;
    if (word[6:0] == 7'h2f && word[14:12] == 3'd2) begin
      case (word[31:27])
        2: atomic_fetch = word[24:20] == 0;
        0, 1, 3, 4, 8, 12, 16, 20, 24, 28: atomic_fetch = 1;
        default: atomic_fetch = 0;
      endcase
    end
  endfunction

  logic fetch_supported;
`ifdef ROCO_VECTOR_MEM_STREAM
  `include "checks/core/vector_mem_filter.svh"
  assign fetch_supported = stream_vector_word(fetch_word, formal_vec_width);
`elsif ROCO_IRQ_PIPELINE_CHECKS
  `include "checks/core/irq_fetch_filter.svh"
  assign fetch_supported = irq_fetch_allowed(fetch_word);
`elsif ROCO_FORMAL_SIMPLE_FETCH
  // A syntactic RV32I restriction for jobs that need no instruction
  // semantics: plain RV32I opcodes, FENCE without FENCE.I, SYSTEM CSR
  // accesses plus ECALL/EBREAK. Excludes M, A, vector, privilege returns,
  // and the two CSR addresses that could enable data translation. This is
  // far cheaper for the solver than instantiating the upstream models.
  function automatic logic simple_rv32i(input logic [31:0] word);
    simple_rv32i = 0;
    case (word[6:0])
      7'h37, 7'h17, 7'h6f, 7'h67, 7'h63, 7'h03, 7'h23, 7'h13: simple_rv32i = 1;
      7'b0001111: simple_rv32i = word[14:12] == 3'b000;
`ifdef ROCO_M_STREAM_CHECKS
      7'b0110011: simple_rv32i = 1;
`else
      7'b0110011: simple_rv32i = word[31:25] != 7'd1;
`endif
      7'b1110011:
      simple_rv32i =
        (word[14:12] != 3'b000 && word[31:20] != 12'h180 &&
         word[31:20] != 12'h300 && word[31:20] != 12'h302 &&
         word[31:20] != 12'h303 && word[31:20] != 12'h304 &&
         word[31:20] != 12'h344) ||
        word == 32'h0000_0073 || word == 32'h0010_0073;
      default: simple_rv32i = 0;
    endcase
  endfunction
  assign fetch_supported = simple_rv32i(fetch_word);
`else
  `ROCO_FORMAL_ISA_MODEL fetch_decode (
      .rvfi_valid(1'b1),
      .rvfi_insn(fetch_word),
      .rvfi_pc_rdata(32'd0),
      .rvfi_rs1_rdata(32'd0),
      .rvfi_rs2_rdata(32'd0),
      .rvfi_mem_rdata(32'd0),
      .spec_valid(fetch_supported),
      .spec_trap(),
      .spec_rs1_addr(),
      .spec_rs2_addr(),
      .spec_rd_addr(),
      .spec_rd_wdata(),
      .spec_pc_wdata(),
      .spec_mem_addr(),
      .spec_mem_rmask(),
      .spec_mem_wmask(),
      .spec_mem_wdata()
  );
`endif

`ifdef ROCO_RVFI_INSN_CHECKS
  // Check every live word, including queue slots not yet at the head.
  // An arbitrary stalled induction state can keep those slots unseen for
  // several cycles, so a head-only check is not an inductive invariant.
  logic [6:0] live;
  logic [223:0] words;
  assign live = {rvfi_fwd_trap_pending, rvfi_fwd_exmem_valid, rvfi_fwd_idex_valid, rvfi_queue_live};
  assign words = {rvfi_fwd_exc_instr, rvfi_fwd_exmem_instr, rvfi_fwd_idex_instr, rvfi_queue_insn};
  for (genvar slot = 0; slot < 7; slot++) begin : g_live_insn
    logic [31:0] word;
    logic supported;
    assign word = words[32*slot+:32];
    `ROCO_FORMAL_ISA_MODEL decode (
        .rvfi_valid(1'b1),
        .rvfi_insn(word),
        .rvfi_pc_rdata(32'd0),
        .rvfi_rs1_rdata(32'd0),
        .rvfi_rs2_rdata(32'd0),
        .rvfi_mem_rdata(32'd0),
        .spec_valid(supported),
        .spec_trap(),
        .spec_rs1_addr(),
        .spec_rs2_addr(),
        .spec_rd_addr(),
        .spec_rd_wdata(),
        .spec_pc_wdata(),
        .spec_mem_addr(),
        .spec_mem_rmask(),
        .spec_mem_wmask(),
        .spec_mem_wdata()
    );
    always @(posedge clk) begin
      if (!rst && live[slot])
        assert (supported || extra_trap(
            word
        ) || plain_fence(
            word
        ) || (Atomics && atomic_fetch(
            word
        )));
    end
  end
`endif

  always @(posedge clk) begin
    imem_rsp_valid <= !rst && imem_req;
    imem_rsp_addr <= imem_addr;
    imem_rsp_data <= fetch_word;
    if (!rst && imem_req) begin
`ifdef ROCO_VECTOR_MEM_STREAM
      assume (fetch_supported);
`else
      assume (fetch_supported || extra_trap(fetch_word) || plain_fence(fetch_word) ||
              (Atomics && atomic_fetch(fetch_word)));
`endif
`ifdef ROCO_RVFI_NO_DIV_CHECKS
      // Redundant with the RV32I decoder above. Keep the one forbidden
      // encoding class explicit so the frontend invariant has a small cone.
`ifndef ROCO_M_STREAM_CHECKS
      assume (!(fetch_word[6:0] == 7'h33 && fetch_word[31:25] == 1 && fetch_word[14]));
`endif
`endif
    end
  end

  // Keep these assertions independent of the ISA model so PDR can prove them
  // without tracking the register file or predicting the next retired PC.
  always @(posedge clk) begin
    if (!rst) begin
      assert (!(trace_valid && rvfi_trap));
      assert (rvfi_valid == (trace_valid || rvfi_trap));
      if (trace_valid) assert (rvfi_pc_rdata == trace_pc && rvfi_insn == trace_instr);
      if (rvfi_valid && rvfi_trap) begin
        assert (rvfi_rd_addr == 0 && rvfi_rd_wdata == 0);
        assert (rvfi_mem_rmask == 0 && rvfi_mem_wmask == 0);
      end
      if ($past(rst)) assert (rvfi_order == 0);
    end
  end

  // Prove the increment bitwise: bit n toggles iff all lower bits carry.
  // This is equivalent to a 64-bit increment modulo 2**64, without asking
  // the reachability engine to learn relationships between whole counters.
  for (genvar bit_idx = 0; bit_idx < 64; bit_idx++) begin : g_order
    logic toggle;
    if (bit_idx == 0) assign toggle = rvfi_valid;
    else assign toggle = rvfi_valid && (&rvfi_order[bit_idx-1:0]);
    always @(posedge clk) begin
      if (!rst && !$past(rst))
        assert (rvfi_order[bit_idx] == ($past(rvfi_order[bit_idx]) ^ $past(toggle)));
    end
  end

  if (!AccountingOnly || RegisterOnly) begin : g_registers
    // This check is independent of instruction semantics: every reported
    // operand must reflect the newest architectural write to that register.
    logic [31:0] tracked_value;
    always @(posedge clk) begin
      if (rst) tracked_value <= 0;
      else begin
`ifdef ROCO_RVFI_GPR_STATE
        if (tracked_reg == 0) assert (tracked_value == 0);
        // Retirement drives MEM/WB first; the array receives it one edge
        // later. Writeback bypass supplies the current value before that.
        if (!$past(rst)) begin
`ifdef ROCO_M_STREAM_CHECKS
          assert (tracked_physical_value == $past(div_watched_write ? div_wb_data : tracked_value));
`else
          assert (tracked_physical_value == $past(tracked_value));
`endif
        end else begin
          assert (tracked_physical_value == 0);
        end
`ifdef ROCO_RVFI_FORWARD_CHECKS
        // The DUT-side history and this scoreboard update identically; the
        // engines need the equality as a stated invariant for induction.
        assert (tracked_dut_hist == tracked_value);
`endif
`endif
        if (rvfi_valid) begin
          if (!StorageOnly) begin
            if (rvfi_rs1_addr == tracked_reg) assert (rvfi_rs1_rdata == tracked_value);
            if (rvfi_rs2_addr == tracked_reg) assert (rvfi_rs2_rdata == tracked_value);
          end
          if (!rvfi_trap && rvfi_rd_addr == tracked_reg && tracked_reg != 0)
            tracked_value <= rvfi_rd_wdata;
        end
`ifdef ROCO_M_STREAM_CHECKS
        if (div_watched_write) tracked_value <= div_wb_data;
`endif
      end
    end
  end

  if (!AccountingOnly) begin : g_isa
    typedef struct packed {
      logic valid, trap;
      logic [4:0] rs1, rs2, rd;
      logic [31:0] rd_data, pc, addr, wdata;
      logic [3:0] rmask, wmask;
    } expected_t;
    expected_t base_spec, atomic_spec, fence_spec, spec;
    logic waiting;
    assign waiting = StallMemory && dmem_valid && !dmem_ready;
    always_comb begin
      fence_spec = '0;
      fence_spec.valid = rvfi_valid && plain_fence(rvfi_insn);
      fence_spec.pc = rvfi_pc_rdata + 32'd4;
    end
    assign spec = atomic_spec.valid ? atomic_spec : fence_spec.valid ? fence_spec : base_spec;
    `ROCO_FORMAL_ISA_MODEL spec_model (
        .rvfi_valid(rvfi_valid || waiting),
        .rvfi_insn(rvfi_insn),
        .rvfi_pc_rdata(rvfi_pc_rdata),
        .rvfi_rs1_rdata(rvfi_rs1_rdata),
        .rvfi_rs2_rdata(rvfi_rs2_rdata),
        .rvfi_mem_rdata(waiting ? load_word : rvfi_mem_rdata),
        .spec_valid(base_spec.valid),
        .spec_trap(base_spec.trap),
        .spec_rs1_addr(base_spec.rs1),
        .spec_rs2_addr(base_spec.rs2),
        .spec_rd_addr(base_spec.rd),
        .spec_rd_wdata(base_spec.rd_data),
        .spec_pc_wdata(base_spec.pc),
        .spec_mem_addr(base_spec.addr),
        .spec_mem_rmask(base_spec.rmask),
        .spec_mem_wmask(base_spec.wmask),
        .spec_mem_wdata(base_spec.wdata)
    );
    if (Atomics) begin : g_atomic
`ifdef ROCO_ATOMIC_STREAM_CHECKS
      logic spec_reserved;
      logic [29:0] spec_reserved_word;
      always @(posedge clk) begin
        if (!rst) begin
          assert (formal_res_valid == spec_reserved);
          if (spec_reserved) assert (formal_res_word == spec_reserved_word);
        end
      end
`endif
      rvfi_rv32a_model atomic_model (
`ifdef ROCO_ATOMIC_STREAM_CHECKS
          .spec_reserved(spec_reserved),
          .spec_reserved_word(spec_reserved_word),
`endif
          .clk(clk),
          .rst(rst),
          .rvfi_valid(rvfi_valid),
          .rvfi_trap(rvfi_trap),
          .rvfi_insn(rvfi_insn),
          .rvfi_pc_rdata(rvfi_pc_rdata),
          .rvfi_rs1_rdata(rvfi_rs1_rdata),
          .rvfi_rs2_rdata(rvfi_rs2_rdata),
          .rvfi_mem_addr(rvfi_mem_addr),
          .rvfi_mem_rdata(rvfi_mem_rdata),
          .rvfi_mem_wmask(rvfi_mem_wmask),
          .spec_valid(atomic_spec.valid),
          .spec_trap(atomic_spec.trap),
          .spec_rs1(atomic_spec.rs1),
          .spec_rs2(atomic_spec.rs2),
          .spec_rd(atomic_spec.rd),
          .spec_rd_data(atomic_spec.rd_data),
          .spec_pc(atomic_spec.pc),
          .spec_addr(atomic_spec.addr),
          .spec_wdata(atomic_spec.wdata),
          .spec_rmask(atomic_spec.rmask),
          .spec_wmask(atomic_spec.wmask)
      );
    end else begin : g_no_atomic
      assign atomic_spec = '0;
    end

`ifdef ROCO_RVFI_PC_CHECKS
    // A MEM packet can wait longer than the induction window. Check its
    // decoded effects even when the commit strobe is masked by !ready.
    always @(posedge clk) begin
      if (!rst && waiting) begin
        assert (!rvfi_valid && rvfi_mode == 3);
        assert (spec.valid && !spec.trap && (|spec.rmask || |spec.wmask));
        assert (rvfi_pc_wdata == spec.pc);
        assert (rvfi_rs1_addr == spec.rs1 && rvfi_rs2_addr == spec.rs2);
        assert ((rvfi_mem_regwrite ? trace_rd : 5'd0) == spec.rd);
        if (spec.rd != 0) assert (trace_wdata == spec.rd_data);
        assert (rvfi_mem_addr == spec.addr && dmem_addr[31:2] == spec.addr[31:2]);
        assert (dmem_we == (|spec.wmask));
        if (dmem_we) begin
          assert (dmem_be == spec.wmask);
          for (integer i = 0; i < 4; i = i + 1)
          if (spec.wmask[i]) assert (dmem_wdata[8*i+:8] == spec.wdata[8*i+:8]);
        end
      end
    end
`endif

    logic [31:0] expected_pc;
    logic expected_handler;
    always @(posedge clk) begin
      if (rst) begin
        expected_pc <= BootAddr;
        expected_handler <= 0;
      end else begin
`ifdef ROCO_RVFI_PC_CHECKS
        // Keep the reference PC and handler flag anchored between reports.
        assert (rvfi_oldest_pc == expected_pc);
        assert (rvfi_intr == expected_handler);
`endif
      end
      if (!rst && rvfi_valid) begin
        assert (rvfi_pc_rdata == expected_pc);
        assert (rvfi_intr == expected_handler);
        assert (rvfi_mode == 3 && rvfi_ixl == 1);
        assert (spec.valid || extra_trap(rvfi_insn));
        assert (rvfi_trap == (spec.trap || extra_trap(rvfi_insn)));
        if (rvfi_trap) begin
          // mtvec is reset to zero, with no CSR writes or interrupts in this harness.
          assert (rvfi_pc_wdata == 0);
        end else begin
          assert (rvfi_rs1_addr == spec.rs1 && rvfi_rs2_addr == spec.rs2);
          assert (rvfi_rd_addr == spec.rd && rvfi_rd_wdata == spec.rd_data);
          assert (rvfi_pc_wdata == spec.pc);
          assert (rvfi_mem_rmask == spec.rmask && rvfi_mem_wmask == spec.wmask);
          if (|spec.rmask || |spec.wmask) assert (rvfi_mem_addr == spec.addr);
          for (integer i = 0; i < 4; i = i + 1)
          if (spec.wmask[i]) assert (rvfi_mem_wdata[8*i+:8] == spec.wdata[8*i+:8]);
        end
        expected_pc <= rvfi_pc_wdata;
        expected_handler <= rvfi_trap;
      end
    end
  end

`ifdef ROCO_FORMAL_MULTIPLY
  for (genvar op = 0; op < 4; op++) begin : g_mul_cover
    always @(posedge clk) begin
      if (!rst)
        cover (rvfi_valid && !rvfi_trap && rvfi_insn[31:25] == 7'd1 &&
                       rvfi_insn[6:0] == 7'h33 && rvfi_insn[14:12] == 3'(op) &&
                       rvfi_rd_addr != 0 && rvfi_rd_wdata != 0);
    end
  end
`endif

`ifndef ROCO_VECTOR_MEM_STREAM
  always @(posedge clk) begin
    if (!rst) begin
      cover (rvfi_valid && rvfi_order == 3);
      cover (rvfi_valid && rvfi_trap);
      cover (rvfi_valid && rvfi_intr);
      cover (rvfi_valid && |rvfi_mem_rmask);
      cover (rvfi_valid && |rvfi_mem_wmask);
      cover (rvfi_valid && !rvfi_trap && rvfi_pc_wdata != rvfi_pc_rdata + 4);
      cover (rvfi_valid && !rvfi_trap && plain_fence(rvfi_insn));
      cover (rvfi_valid && !rvfi_trap && rvfi_insn[6:0] == 7'h13 && rvfi_rd_addr != 0);
    end
  end
`endif
endmodule
`undef ROCO_FORMAL_ISA_MODEL

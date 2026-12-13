// verilog_syntax: parse-as-module-body
`ifdef ROCO_RVFI_PC_CHECKS
`define ROCO_ID_REPLAY_CHECKS
`endif
`ifdef ROCO_IRQ_PIPELINE_CHECKS
`define ROCO_ID_REPLAY_CHECKS
`endif
`ifdef ROCO_M_STREAM_CHECKS
`define ROCO_ID_REPLAY_CHECKS
`endif
`ifdef ROCO_ATOMIC_STREAM_CHECKS
`define ROCO_ID_REPLAY_ATOMICS
`endif
`ifdef ROCO_IRQ_PIPELINE_CHECKS
`define ROCO_ID_REPLAY_ATOMICS
`endif
`ifdef ROCO_SOC_ISA_MEMORY_FORMAL
`define ROCO_ID_REPLAY_CHECKS
`define ROCO_ID_REPLAY_ATOMICS
`endif
`ifdef ROCO_SOC_GPR_FORWARD_FORMAL
`define ROCO_ID_REPLAY_CHECKS
`define ROCO_ID_REPLAY_ATOMICS
`endif
`ifdef ROCO_ID_REPLAY_CHECKS
// An arbitrarily long MEM stall can hold EX past the induction window.
// Relate the registered control bits to their instruction throughout it.
logic [31:0] replay_imm;
logic [2:0] replay_funct3;
logic [3:0] replay_alu_op;
logic replay_regwrite, replay_load, replay_store, replay_illegal;
`ifdef ROCO_ID_REPLAY_ATOMICS
logic replay_amo, replay_lr, replay_sc;
logic [4:0] replay_amo_op;
`endif
logic replay_branch, replay_jal, replay_jalr, replay_ecall, replay_ebreak;
logic replay_use_rs1, replay_use_rs2, replay_a_pc, replay_b_imm;
logic replay_jump;
logic replay_mret, replay_csr;
`ifdef ROCO_SOC_GPR_FORWARD_FORMAL
logic replay_muldiv, replay_vec, replay_vset, replay_vload, replay_vstore;
logic replay_sret, replay_sfence, replay_fence_i;
logic [2:0] replay_md_op;
logic [5:0] replay_vec_funct6;
`endif
`ifdef ROCO_SOC_PC_FORMAL
logic [1:0] replay_csr_op;
logic [11:0] replay_csr_addr;
`endif
assign replay_jump = replay_jal || replay_jalr;
roco_cpu_decoder replay_decode (
    .instr(idex_instr),
    .rs1(),
    .rs2(),
    .rd(),
    .funct3(replay_funct3),
    .imm(replay_imm),
    .use_rs1(replay_use_rs1),
    .use_rs2(replay_use_rs2),
    .alu_b_imm(replay_b_imm),
    .alu_a_pc(replay_a_pc),
    .alu_op(replay_alu_op),
`ifdef ROCO_SOC_GPR_FORWARD_FORMAL
    .is_muldiv(replay_muldiv),
    .md_op(replay_md_op),
`else
    .is_muldiv(),
    .md_op(),
`endif
    .regwrite(replay_regwrite),
    .is_load(replay_load),
    .is_store(replay_store),
`ifdef ROCO_ID_REPLAY_ATOMICS
    .is_amo(replay_amo),
    .is_lr(replay_lr),
    .is_sc(replay_sc),
    .amo_op(replay_amo_op),
`else
    .is_amo(),
    .is_lr(),
    .is_sc(),
    .amo_op(),
`endif
`ifdef ROCO_SOC_GPR_FORWARD_FORMAL
    .is_vec(replay_vec),
    .is_vset(replay_vset),
    .is_vload(replay_vload),
    .is_vstore(replay_vstore),
    .vec_funct6(replay_vec_funct6),
`else
    .is_vec(),
    .is_vset(),
    .is_vload(),
    .is_vstore(),
    .vec_funct6(),
`endif
    .is_branch(replay_branch),
    .is_jal(replay_jal),
    .is_jalr(replay_jalr),
    .is_csr(replay_csr),
    .csr_uimm(),
`ifdef ROCO_SOC_PC_FORMAL
    .csr_op(replay_csr_op),
    .csr_addr(replay_csr_addr),
`else
    .csr_op(),
    .csr_addr(),
`endif
    .illegal(replay_illegal),
    .ecall(replay_ecall),
    .ebreak(replay_ebreak),
    .mret(replay_mret),
`ifdef ROCO_SOC_GPR_FORWARD_FORMAL
    .sret(replay_sret),
    .is_sfence(replay_sfence),
    .is_fence_i(replay_fence_i)
`else
    .sret(),
    .is_sfence(),
    .is_fence_i()
`endif
);
always @(posedge clk) begin
  if (!rst && idex_valid) begin
    assert (idex_funct3 == replay_funct3 && idex_imm == replay_imm);
    assert (idex_is_load == replay_load && idex_is_store == replay_store);
`ifdef ROCO_ID_REPLAY_ATOMICS
    assert (idex_is_amo == replay_amo && idex_is_lr == replay_lr && idex_is_sc == replay_sc);
    assert (idex_amo_op == replay_amo_op);
`endif
    assert (idex_is_branch == replay_branch && idex_is_jal == replay_jal && idex_is_jalr == replay_jalr);
    assert (idex_ecall == replay_ecall && idex_ebreak == replay_ebreak && idex_illegal == replay_illegal);
    assert (idex_alu_op == replay_alu_op && idex_regwrite == replay_regwrite);
    assert (idex_rd == idex_instr[11:7]);
`ifdef ROCO_SOC_GPR_FORWARD_FORMAL
    assert (idex_is_muldiv == replay_muldiv && idex_md_op == replay_md_op);
    assert (idex_is_vec == replay_vec && idex_is_vset == replay_vset);
    assert (idex_is_vload == replay_vload && idex_is_vstore == replay_vstore);
    assert (idex_vec_funct6 == replay_vec_funct6);
    assert (idex_mret == replay_mret && idex_sret == replay_sret);
    assert (idex_is_csr == replay_csr);
    assert (idex_is_sfence == replay_sfence && idex_is_fence_i == replay_fence_i);
    if (idex_ifault) assert (idex_instr == 32'h0000_0013);
`endif
`ifdef ROCO_SOC_PC_FORMAL
    assert (idex_csr_op == replay_csr_op && idex_csr_addr == replay_csr_addr);
    assert (idex_rs1 == idex_instr[19:15]);
`endif
`ifdef ROCO_IRQ_PIPELINE_CHECKS
    assert (idex_mret == replay_mret && idex_is_csr == replay_csr);
`endif
`ifdef ROCO_RVFI_PC_CHECKS
    assert (idex_wb_select == {replay_jump, 2'b00, !replay_jump});
`endif
`ifdef ROCO_ID_OPERAND_CHECKS
    assert (rvfi_idex_rs1 == (replay_use_rs1 ? idex_instr[19:15] : 5'd0));
    assert (rvfi_idex_rs2 == (replay_use_rs2 ? idex_instr[24:20] : 5'd0));
`endif
    assert (idex_alu_a_from_mem == (idex_rs1_from_mem && !replay_a_pc));
    assert (idex_alu_b_from_mem == (idex_rs2_from_mem && !replay_b_imm));
    assert (idex_alu_a_val == (replay_a_pc ? idex_pc : idex_rs1_val));
    assert (idex_alu_b_val == (replay_b_imm ? idex_imm : idex_rs2_val));
    assert (!idex_rs1_from_wb && idex_rs1_from_rf == !idex_rs1_from_mem);
    if (idex_instr[19:15] == 0) assert (!idex_rs1_from_mem && idex_rs1_val == 0);
    if (idex_instr[24:20] == 0) assert (!idex_rs2_from_mem && idex_rs2_val == 0);
    if (idex_rs1_from_mem) assert (idex_rs1_val == 0);
    if (idex_rs2_from_mem) assert (idex_rs2_val == 0);
  end
end
`endif
`undef ROCO_ID_REPLAY_CHECKS
`undef ROCO_ID_REPLAY_ATOMICS

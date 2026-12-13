// verilog_syntax: parse-as-module-body
`ifdef ROCO_RVFI_PC_CHECKS
`define ROCO_ONE_CYCLE_FETCH_PC
`endif
`ifdef ROCO_IRQ_PIPELINE_CHECKS
`define ROCO_ONE_CYCLE_FETCH_PC
`include "checks/core/irq_fetch_filter.svh"
`endif
`ifdef ROCO_ONE_CYCLE_FETCH_PC
// In the one-cycle hit environment, the response in flight is the next
// queue entry; without one, the next entry starts at the request PC.
logic [31:0] rvfi_queue_end_pc;
assign rvfi_queue_end_pc = prediction_pending ? last_req : request_pc;
always @(posedge clk) begin
  if (!rst) begin
    assert (!retry_pending && !imem_fault && !imem_busy && !imem_miss);
    assert (q_count <= 3'(DEPTH) && q_tail == q_head + q_count[1:0]);
`ifdef ROCO_IRQ_PIPELINE_CHECKS
    if (imem_rsp_valid) assert (irq_fetch_allowed(imem_rsp_data));
`endif
    assert (imem_rsp_valid == prediction_pending);
    assert (pc_if[1:0] == 0 && last_req[1:0] == 0);
    if (prediction_pending) begin
      assert (imem_rsp_addr == last_req && pc_if == last_req + 32'd4);
      assert (q_count < 3'(DEPTH));
      if (pending_pred_taken) assert (pending_pred_target[1:0] == 0);
      if (pending_pred_taken && pending_pred_direct)
        assert (pending_pred_target == last_req + {{11{pending_pred_imm[20]}}, pending_pred_imm});
    end
    if (boot_load) assert (q_empty && !prediction_pending);
  end
end
for (genvar slot = 0; slot < DEPTH; slot++) begin : g_pc_chain
  localparam int Next = (slot + 1) % DEPTH;
  logic [1:0] distance;
  logic [31:0] successor;
  assign distance = 2'(slot) - q_head;
  assign successor = q_pred_taken[slot] ? q_pred_target[slot] : q_pc[slot] + 32'd4;
  always @(posedge clk) begin
    if (!rst && 3'(distance) < q_count) begin
      assert (!q_fault[slot] && q_pc[slot][1:0] == 0);
`ifdef ROCO_IRQ_PIPELINE_CHECKS
      assert (irq_fetch_allowed(q_instr[slot]));
`endif
      if (q_pred_taken[slot]) assert (q_pred_target[slot][1:0] == 0);
      if (q_pred_taken[slot] && q_pred_direct[slot])
        assert (q_pred_target[slot] == q_pc[slot] + {{11{q_pred_imm[slot][20]}}, q_pred_imm[slot]});
      if (3'(distance) + 3'd1 == q_count) begin
        assert (successor == rvfi_queue_end_pc);
      end else begin
        assert (successor == q_pc[Next]);
      end
    end
  end
end
`endif

`undef ROCO_ONE_CYCLE_FETCH_PC

`ifdef ROCO_RVFI_NO_DIV_CHECKS
// A slot is live iff its distance from the circular head is below count.
// The payload may be arbitrary in the other slots, including after flush.
// Every encoding class the harness never fetches is excluded from live
// slots: M, vector, AMO/LR/SC, FENCE.I/SFENCE, privilege returns, and CSR
// accesses that could enable data translation. Only ECALL/EBREAK remain
// from the SYSTEM funct3-zero space, matching both fetch restriction sets.
`ifdef ROCO_ATOMIC_STREAM_CHECKS
localparam bit ExcludeAtomics = 1'b0;
`else
localparam bit ExcludeAtomics = 1'b1;
`endif
`ifdef ROCO_M_STREAM_CHECKS
localparam bit ExcludeMulDiv = 1'b0;
`else
localparam bit ExcludeMulDiv = 1'b1;
`endif
function automatic logic excluded_enc(input logic [31:0] w);
  excluded_enc =
      (ExcludeMulDiv && w[6:0] == 7'h33 && w[31:25] == 7'd1) ||
      (w[6:0] == 7'h57) ||
      (w[6:0] == 7'h07) ||
      (w[6:0] == 7'h27) ||
      (ExcludeAtomics && w[6:0] == 7'h2f) ||
      (w[6:0] == 7'h0f && w[14:12] != 3'b000) ||
      (w[6:0] == 7'h73 && w[14:12] == 3'b000 &&
       !(w == 32'h0000_0073 || w == 32'h0010_0073)) ||
      (w[6:0] == 7'h73 && w[14:12] != 3'b000 &&
       (w[31:20] == 12'h180 || w[31:20] == 12'h300 || w[31:20] == 12'h302 ||
        w[31:20] == 12'h303 || w[31:20] == 12'h304 || w[31:20] == 12'h344));
endfunction
for (genvar slot = 0; slot < DEPTH; slot++) begin : g_no_div
  logic [1:0] distance;
  assign distance = 2'(slot) - q_head;
  always @(posedge clk) begin
    if (!rst && 3'(distance) < q_count) assert (!excluded_enc(q_instr[slot]) && !q_fault[slot]);
  end
end
always @(posedge clk) begin
  if (!rst) begin
    assert (q_count <= 3'(DEPTH) && q_tail == q_head + q_count[1:0]);
    if (if_valid) assert (!excluded_enc(if_instr));
  end
end
`endif
`ifdef ROCO_VECTOR_MEM_STREAM
`include "checks/core/vector_mem_filter.svh"
always @(posedge clk) begin
  if (!rst) begin
    assert (q_count <= 3'(DEPTH) && q_tail == q_head + q_count[1:0]);
    if (imem_rsp_valid) assert (stream_vector_word(imem_rsp_data, formal_vec_width));
  end
end
for (genvar slot = 0; slot < DEPTH; slot++) begin : g_vector_stream
  logic [1:0] distance;
  assign distance = 2'(slot) - q_head;
  always @(posedge clk) begin
    if (!rst && 3'(distance) < q_count) begin
      assert (!q_fault[slot] && stream_vector_word(q_instr[slot], formal_vec_width));
    end
  end
end
`endif

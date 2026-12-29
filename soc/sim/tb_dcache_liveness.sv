`timescale 1ns / 1ps
`default_nettype none

/// @file tb_dcache_liveness.sv
/// @brief Directed checks for D-cache line liveness and replayed commits.
///
/// @details
/// A line must not stay live across a probe that drops it, a refill that
/// replaces it, or a same-edge lookup that races the revoke, and a commit may
/// name a word other than the last EX lookup. The scenarios below drive both.
/// Where a false hit is possible, the backing word is rewritten before the
/// commit, so a stale serve is detectable.
///
/// The default geometry matches the SoC instance (8 words per line, 128
/// lines). The same test is also built at the unit testbench geometry
/// (4 words per line, 256 lines).
module tb_dcache_liveness #(
    parameter int LINE_WORDS = 8,
    parameter int NUM_LINES = 128
);
  localparam int IDX_BITS = $clog2(NUM_LINES);
  localparam int OFF_BITS = $clog2(LINE_WORDS);
  localparam int IDX_LO = OFF_BITS + 2;
  // Flipping this bit changes the tag and leaves the line index alone.
  localparam int ALIAS_STRIDE = 1 << (IDX_LO + IDX_BITS);
  localparam int MEM_WORDS = 8192;

  logic clk = 1'b0;
  always #5 clk = ~clk;
  // Bound the run so a stalled cache fails instead of hanging.
  localparam int WATCHDOG_CYCLES = 100000;
  int watchdog = 0;
  always @(posedge clk) begin
    watchdog <= watchdog + 1;
    if (watchdog > WATCHDOG_CYCLES) $fatal(1, "testbench cycle budget exhausted");
  end
  logic rst = 1'b1;
  logic flush = 1'b0, flush_done;
  logic lu_valid = 1'b0;
  logic [24:2] lu_addr = '0;
  logic [1:0] lu_offset = 0;
  logic [2:0] lu_funct3 = 3'b010;
  logic cm_valid = 1'b0, cm_we = 1'b0, cm_ready;
  logic cm_amo_read = 1'b0, cm_amo_retry;
  logic [24:2] cm_addr = '0;
  logic [31:0] cm_wdata = '0, cm_rdata, cm_forward_data;
  logic [3:0] cm_be = 4'hf;
  logic mem_req, mem_we, mem_ready, mem_wvalid, mem_wready;
  logic [22:0] mem_word_addr;
  logic [3:0] mem_len, mem_wbe;
  logic [31:0] mem_wdata;
  logic mem_rvalid = 1'b0, mem_rlast = 1'b0;
  logic [31:0] mem_rdata = '0;
  logic hit_pulse, miss_pulse;
  logic snoop_valid = 1'b0;
  logic [22:0] snoop_addr = '0;
  logic snoop_dirty;
  logic snoop_invalidate = 1'b0;
  logic snoop_writeback = 1'b0, snoop_writeback_done;
  logic [22:0] miss_line;
  logic flush_busy;
  logic cm_ready_hit;
  logic cm_scalar_load = 1'b0, filling;

  dcache #(
      .LINE_WORDS(LINE_WORDS),
      .NUM_LINES(NUM_LINES)
  ) dut (
      .*
  );

  // Simple burst memory with a one-cycle read/write latency.
  logic [31:0] memory[0:MEM_WORDS-1];
  logic busy = 1'b0, write_transfer = 1'b0;
  logic [22:0] transfer_base = '0;
  int transfer_beat = 0, transfer_last = 0, delay_cycles = 0;
  int writebacks = 0;
  assign mem_ready = !busy;
  assign mem_wready = busy && write_transfer && (delay_cycles == 0);

  always @(posedge clk) begin
    mem_rvalid <= 1'b0;
    mem_rlast <= 1'b0;
    if (rst) begin
      busy <= 1'b0;
    end else if (mem_req && mem_ready) begin
      if (mem_word_addr > 23'(MEM_WORDS - LINE_WORDS) || mem_len != 4'(LINE_WORDS - 1))
        $fatal(1, "bad burst request");
      busy <= 1'b1;
      write_transfer <= mem_we;
      transfer_base <= mem_word_addr;
      transfer_beat <= 0;
      transfer_last <= int'(mem_len);
      delay_cycles <= 1;
      if (mem_we) writebacks <= writebacks + 1;
    end else if (busy) begin
      if (delay_cycles != 0) begin
        delay_cycles <= delay_cycles - 1;
      end else if (write_transfer) begin
        if (mem_wvalid && mem_wready) begin
          for (int b = 0; b < 4; b++) begin
            if (mem_wbe[b]) memory[transfer_base+transfer_beat][8*b+:8] <= mem_wdata[8*b+:8];
          end
          if (transfer_beat == transfer_last) busy <= 1'b0;
          else transfer_beat <= transfer_beat + 1;
        end
      end else begin
        mem_rvalid <= 1'b1;
        mem_rdata <= memory[transfer_base+transfer_beat];
        mem_rlast <= (transfer_beat == transfer_last);
        if (transfer_beat == transfer_last) busy <= 1'b0;
        else transfer_beat <= transfer_beat + 1;
      end
    end
  end

  task automatic lookup(input int word_addr);
    @(negedge clk);
    lu_valid = 1'b1;
    lu_addr = 23'(word_addr);
    @(negedge clk);
    lu_valid = 1'b0;
  endtask

  // A request is presented at a negedge, so poll readiness at a later
  // negedge, after the combinational path for that request has settled.
  task automatic wait_ready;
    int cycles;
    cycles = 0;
    @(negedge clk);
    while (!cm_ready && cycles < 200) begin
      @(negedge clk);
      cycles++;
    end
    if (!cm_ready) $fatal(1, "cache response timeout");
  endtask

  // Hold one MEM read request and check the committed word.
  task automatic read_word(input int word_addr, input logic [31:0] expect_data);
    cm_addr = 23'(word_addr);
    cm_amo_read = 1'b1;
    wait_ready();
    if (cm_rdata !== expect_data)
      $fatal(1, "read %0d data %08x != %08x", word_addr, cm_rdata, expect_data);
    @(negedge clk);
    cm_amo_read = 1'b0;
  endtask

  task automatic store_word(input int word_addr, input logic [31:0] data);
    cm_addr = 23'(word_addr);
    cm_wdata = data;
    cm_be = 4'hf;
    cm_valid = 1'b1;
    cm_we = 1'b1;
    wait_ready();
    @(negedge clk);
    cm_valid = 1'b0;
    cm_we = 1'b0;
  endtask

  // Fill one line through the normal EX lookup and commit its word.
  task automatic warm(input int word_addr, input logic [31:0] expect_data);
    lookup(word_addr);
    wait_ready();
    if (cm_rdata !== expect_data)
      $fatal(1, "warm %0d data %08x != %08x", word_addr, cm_rdata, expect_data);
    @(negedge clk);
  endtask

  initial begin
    for (int w = 0; w < MEM_WORDS; w++) memory[w] = 32'hc0000000 + 32'(w);
    repeat (2) @(negedge clk);
    rst = 1'b0;

    // 1. A probe writeback of the held dirty line revokes it. A held MEM
    // replay must refetch instead of serving the word left in the array.
    warm(4, 32'hc0000004);
    // A cached word must report ready from the address alone, independent of
    // the demand strobe: a failed store-conditional presents no write but
    // still needs the lookup to complete.
    cm_addr = 23'd4;
    cm_valid = 1'b0;
    cm_amo_read = 1'b0;
    cm_we = 1'b0;
    @(negedge clk);
    #1;
    if (!cm_ready_hit) $fatal(1, "cached word not ready without a demand strobe");
    store_word(4, 32'h11223344);
    if (memory[4] === 32'h11223344) $fatal(1, "store bypassed write-back policy");
    snoop_addr = 23'd4;
    snoop_valid = 1'b1;
    @(negedge clk);
    #1;
    if (!snoop_dirty) $fatal(1, "dirty line not visible to the peer");
    snoop_valid = 1'b0;
    snoop_writeback = 1'b1;
    for (int c = 0; c < 100 && !snoop_writeback_done; c++) @(negedge clk);
    if (!snoop_writeback_done) $fatal(1, "probe writeback did not finish");
    snoop_writeback = 1'b0;
    if (memory[4] !== 32'h11223344) $fatal(1, "probe writeback data");
    memory[4] = 32'hdeadbeef;
    read_word(4, 32'hdeadbeef);

    // 2. A clean invalidate on the same edge as a new lookup of that line
    // must leave the line dead.
    warm(68, 32'hc0000044);
    snoop_addr = 23'd68;
    snoop_valid = 1'b1;
    snoop_invalidate = 1'b0;
    @(negedge clk);
    lu_valid = 1'b1;
    lu_addr = 23'd68;
    snoop_invalidate = 1'b1;
    @(negedge clk);
    lu_valid = 1'b0;
    snoop_valid = 1'b0;
    snoop_invalidate = 1'b0;
    memory[68] = 32'hcafef00d;
    read_word(68, 32'hcafef00d);

    // 3. A commit may name a word that was never looked up. It must replay
    // through the arrays and reach backing memory with no further lookup.
    lookup(68);
    read_word(260, 32'hc0000104);
    if (miss_line !== (23'(260) & ~23'(LINE_WORDS - 1)))
      $fatal(1, "mismatched commit refilled line %0d", miss_line);

    // 4. A fill may replace the same index with a different tag between the
    // lookup and the commit. The old address must refetch, not read the
    // replacement line's data array.
    store_word(4, 32'h11111111);
    warm(4 + ALIAS_STRIDE, 32'hc0000000 + 32'(4 + ALIAS_STRIDE));
    if (memory[4] !== 32'h11111111) $fatal(1, "evicted line was not written back");
    memory[4] = 32'h22222222;
    read_word(4, 32'h22222222);

    // 5. A commit that names another word while EX holds a lookup must not
    // commit, and must progress once EX releases the port.
    cm_addr = 23'd388;
    cm_amo_read = 1'b1;
    lu_valid = 1'b1;
    lu_addr = 23'd132;
    repeat (3) begin
      @(negedge clk);
      #1;
      if (cm_ready_hit) $fatal(1, "commit accepted while EX owns the read port");
    end
    lu_valid = 1'b0;
    wait_ready();
    if (cm_rdata !== 32'hc0000184) $fatal(1, "concurrent-lookup replay data");
    if (miss_line !== (23'(388) & ~23'(LINE_WORDS - 1)))
      $fatal(1, "concurrent-lookup refilled line %0d", miss_line);
    @(negedge clk);
    cm_amo_read = 1'b0;

    $display("tb_dcache_liveness: PASS (%0d writebacks, %0d lines, %0d words/line)", writebacks,
             NUM_LINES, LINE_WORDS);
    $finish;
  end
endmodule

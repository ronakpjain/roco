`timescale 1ns / 1ps
`default_nettype none

module tb_dcache;
  logic clk = 1'b0;
  always #5 clk = ~clk;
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
      .NUM_LINES(256),
      .LINE_WORDS(4)
  ) dut (
      .*
  );

  // A burst memory with initial backpressure on reads and writebacks.
  logic [31:0] memory[0:2047];
  logic busy = 1'b0, write_transfer = 1'b0;
  logic [22:0] transfer_base = '0;
  int transfer_beat = 0, transfer_last = 0, delay_cycles = 0;
  int writebacks = 0;
  logic stall_fill = 1'b0;
  logic pause_after_first = 1'b0;
  assign mem_ready = !busy && (!stall_fill || mem_we);
  assign mem_wready = busy && write_transfer && (delay_cycles == 0);

  always @(posedge clk) begin
    mem_rvalid <= 1'b0;
    mem_rlast <= 1'b0;
    if (rst) begin
      busy <= 1'b0;
    end else if (mem_req && mem_ready) begin
      if (mem_word_addr > 23'd2044 || mem_len != 4'd3) $fatal(1, "bad burst request");
      busy <= 1'b1;
      write_transfer <= mem_we;
      transfer_base <= mem_word_addr;
      transfer_beat <= 0;
      transfer_last <= int'(mem_len);
      delay_cycles <= 2;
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
      end else if (!pause_after_first || transfer_beat == 0) begin
        mem_rvalid <= 1'b1;
        mem_rdata <= memory[transfer_base+transfer_beat];
        mem_rlast <= (transfer_beat == transfer_last);
        if (transfer_beat == transfer_last) busy <= 1'b0;
        else transfer_beat <= transfer_beat + 1;
      end
    end
  end

  logic [1:0] expected_offset = 0;
  logic [2:0] expected_funct3 = 3'b010;
  always @(posedge clk) begin
    if (lu_valid) begin
      expected_offset <= lu_offset;
      expected_funct3 <= lu_funct3;
    end
  end
  function automatic [31:0] expected_load(input logic [31:0] word_data, input logic [1:0] offset,
                                          input logic [2:0] funct3);
    logic [31:0] shifted;
    shifted = word_data >> (8 * offset);
    case (funct3)
      0: expected_load = {{24{shifted[7]}}, shifted[7:0]};
      1: expected_load = {{16{shifted[15]}}, shifted[15:0]};
      4: expected_load = {24'd0, shifted[7:0]};
      5: expected_load = {16'd0, shifted[15:0]};
      default: expected_load = word_data;
    endcase
  endfunction
  always @(negedge clk) begin
    if (!rst && cm_ready && (expected_load(
            cm_rdata, expected_offset, expected_funct3
        ) !== cm_forward_data))
      $fatal(1, "formatted cache mirror differs from committed data");
  end

  task automatic lookup(input int word_addr);
    @(negedge clk);
    lu_valid = 1'b1;
    lu_addr = 23'(word_addr);
    @(negedge clk);
    lu_valid = 1'b0;
  endtask

  task automatic wait_ready;
    int cycles;
    cycles = 0;
    while (!cm_ready && cycles < 200) begin
      @(negedge clk);
      cycles++;
    end
    if (!cm_ready) $fatal(1, "cache response timeout");
  endtask

  task automatic ack_read(input int word_addr);
    cm_addr = 23'(word_addr);
    cm_valid = 1'b1;
    cm_we = 1'b0;
    @(negedge clk);
    cm_valid = 1'b0;
  endtask

  initial begin
    for (int w = 0; w < 2048; w++) memory[w] = 32'hc0000000 + 32'(w);
    repeat (2) @(negedge clk);
    rst = 1'b0;

    // Stop a burst after word zero. Retire it and a different resident
    // line while the backing port cannot possibly finish the refill.
    lookup(19);
    wait_ready();
    ack_read(19);
    pause_after_first = 1'b1;
    cm_scalar_load = 1'b1;
    lookup(32);
    cm_valid = 1'b1;
    cm_addr = 23'd32;
    #1;
    wait_ready();
    if (!filling || !cm_ready_hit || cm_rdata !== 32'hc0000020) $fatal(1, "missing early restart");
    lu_valid = 1'b1;
    lu_addr = 23'd19;
    @(negedge clk);
    lu_valid = 1'b0;
    cm_addr = 23'd19;
    #1;
    if (!filling || !hit_pulse || miss_pulse || !cm_ready_hit || !cm_ready ||
        cm_rdata !== 32'hc0000013)
      $fatal(1, "resident hit blocked during refill");
    @(negedge clk);
    cm_valid = 1'b0;
    lookup(19);
    cm_scalar_load = 1'b0;
    cm_we = 1'b1;
    #1;
    if (cm_ready || cm_ready_hit) $fatal(1, "store collided with refill");
    cm_we = 1'b0;
    cm_amo_read = 1'b1;
    #1;
    if (cm_ready || cm_ready_hit) $fatal(1, "AMO accepted during refill");
    cm_amo_read = 1'b0;
    cm_scalar_load = 1'b1;
    ack_read(19);
    lookup(33);
    repeat (3) begin
      @(negedge clk);
      if (cm_ready || mem_req) $fatal(1, "unfilled word became visible");
    end
    pause_after_first = 1'b0;
    wait_ready();
    if (cm_rdata !== 32'hc0000021) $fatal(1, "wrong later refill word");
    ack_read(33);
    while (filling) @(negedge clk);

    // A conflicting second miss must wait, then replay without a new EX pulse.
    pause_after_first = 1'b1;
    lookup(40);
    wait_ready();
    ack_read(40);
    lookup(1064);
    repeat (3) begin
      @(negedge clk);
      if (!filling || cm_ready || mem_req) $fatal(1, "second miss escaped during refill");
    end
    pause_after_first = 1'b0;
    wait_ready();
    if (cm_rdata !== 32'hc0000428) $fatal(1, "conflicting miss did not replay");
    ack_read(1064);
    while (filling) @(negedge clk);
    cm_scalar_load = 1'b0;
    rst = 1'b1;
    @(negedge clk);
    rst = 1'b0;

    // A last-word miss also exercises read-during-write at the final fill beat.
    lookup(3);
    if (cm_ready) $fatal(1, "cold miss reported a hit");
    wait_ready();
    if (cm_rdata !== 32'hc0000003) $fatal(1, "first miss data");

    // Commit the recovered word and launch another miss on the same edge.
    cm_addr = 23'd3;
    cm_valid = 1'b1;
    lu_valid = 1'b1;
    lu_addr = 23'd1024;
    @(negedge clk);
    cm_valid = 1'b0;
    lu_valid = 1'b0;
    if (cm_ready) $fatal(1, "following miss reused the preceding ready flag");
    wait_ready();
    if (cm_rdata !== 32'hc0000400) $fatal(1, "following miss data");
    ack_read(1024);

    // An AMO may consume hit data without committing until a later cycle.
    lookup(1025);
    if (!cm_ready || cm_rdata !== 32'hc0000401) $fatal(1, "hit latency/data");
    repeat (2) @(negedge clk);
    if (!cm_ready) $fatal(1, "unacknowledged hit was dropped");

    // A partial store and lookup to the same word must forward on the edge.
    cm_valid = 1'b1;
    cm_we = 1'b1;
    cm_addr = 23'd1025;
    cm_wdata = 32'h11223344;
    cm_be = 4'b0101;
    lu_valid = 1'b1;
    lu_addr = 23'd1025;
    @(negedge clk);
    cm_valid = 1'b0;
    cm_we = 1'b0;
    lu_valid = 1'b0;
    if (!cm_ready || cm_rdata !== 32'hc0220444) $fatal(1, "store-to-load forwarding");
    ack_read(1025);
    if (memory[1025] !== 32'hc0000401) $fatal(1, "store bypassed write-back policy");

    // Evict the dirty alias and check that all writeback data reached memory.
    lookup(0);
    wait_ready();
    if (cm_rdata !== 32'hc0000000) $fatal(1, "dirty eviction refill data");
    if (memory[1025] !== 32'hc0220444 || writebacks != 1) $fatal(1, "dirty eviction writeback");
    ack_read(0);

    lookup(1);
    wait_ready();
    cm_valid = 1'b1;
    cm_we = 1'b1;
    cm_addr = 23'd1;
    cm_wdata = 32'h55aa55aa;
    cm_be = 4'hf;
    @(negedge clk);
    cm_valid = 1'b0;
    cm_we = 1'b0;
    flush = 1'b1;
    for (int c = 0; c < 2000 && !flush_done; c++) @(negedge clk);
    if (!flush_done || memory[1] !== 32'h55aa55aa || writebacks != 2) begin
      $fatal(1, "flush did not write the dirty line");
    end
    flush = 1'b0;
    // Every forwarding bank sees the same low address. Warm them all,
    // then reverse the order to catch a stale or truncated bank selector.
    for (int bank = 0; bank < 16; bank++) begin
      lookup(bank * 64 + 2);
      wait_ready();
      if (cm_rdata !== (32'hc0000000 + 32'(bank * 64 + 2))) $fatal(1, "bank refill data");
      ack_read(bank * 64 + 2);
    end
    for (int bank = 15; bank >= 0; bank--) begin
      lookup(bank * 64 + 2);
      if (!cm_ready || cm_forward_data !== (32'hc0000000 + 32'(bank * 64 + 2)))
        $fatal(1, "registered forwarding bank selection");
      ack_read(bank * 64 + 2);
    end
    // Matching offsets in different banks must not forward a store.
    lookup(2);
    if (!cm_ready) $fatal(1, "store bank was not warm");
    cm_valid = 1'b1;
    cm_we = 1'b1;
    cm_addr = 23'd2;
    cm_wdata = 32'hdeadbeef;
    cm_be = 4'b0101;
    lu_valid = 1'b1;
    lu_addr = 23'd962;
    @(negedge clk);
    cm_valid = 1'b0;
    cm_we = 1'b0;
    lu_valid = 1'b0;
    #1;  // Settle readiness after switching from the store to the held lookup.
    if (!cm_ready || cm_forward_data !== 32'hc00003c2) $fatal(1, "store forwarded across banks");
    ack_read(962);
    lookup(2);
    if (!cm_ready || cm_forward_data !== 32'hc0ad00ef) $fatal(1, "partial store bank data");
    ack_read(2);
    // Exercise signed/unsigned formatting at every byte offset in every
    // bank, including the word modified by the partial store above.
    for (int bank = 0; bank < 16; bank++) begin
      for (int format = 0; format < 5; format++) begin
        for (int offset = 0; offset < 4; offset++) begin
          lu_offset = 2'(offset);
          case (format)
            0: lu_funct3 = 3'b000;
            1: lu_funct3 = 3'b001;
            2: lu_funct3 = 3'b100;
            3: lu_funct3 = 3'b101;
            default: lu_funct3 = 3'b010;
          endcase
          lookup(bank * 64 + 2);
          if (!cm_ready || cm_forward_data !== expected_load(
                  bank == 0 ? 32'hc0ad00ef : 32'hc0000000 + 32'(bank * 64 + 2), lu_offset, lu_funct3
              ))
            $fatal(1, "formatted bank lookup bank=%0d offset=%0d format=%0d", bank, offset, format);
          ack_read(bank * 64 + 2);
        end
      end
    end
    // The next EX packet may change address and format while MEM retains
    // a ready response (halt or AMO preparation), or while a refill runs.
    for (int access = 0; access < 2; access ++) begin
      lu_offset = 2'd2;
      lu_funct3 = 3'b000;
      lookup(access == 0 ? 2 : 33);
      lu_addr = 23'd511;
      lu_offset = 2'd0;
      lu_funct3 = 3'b010;
      wait_ready();
      repeat (4) begin
        @(negedge clk);
        if (!cm_ready || cm_rdata !== (access == 0 ? 32'hc0ad00ef : 32'hc0000021) ||
            cm_forward_data !== (access == 0 ? 32'hffffffad : 32'd0))
          $fatal(1, "response changed without a new lookup, access=%0d", access);
      end
      ack_read(access == 0 ? 2 : 33);
    end
    // An invalidate between AMO phases must veto the store and revoke the
    // operand. The MEM read request alone can refetch, without another EX lookup.
    lookup(962);
    cm_addr = 23'd962;
    cm_amo_read = 1'b1;
    @(negedge clk);
    if (cm_amo_retry || cm_rdata !== 32'hc00003c2) $fatal(1, "initial AMO operand");
    cm_amo_read = 1'b0;
    snoop_addr = 23'd960;
    snoop_valid = 1'b1;
    snoop_invalidate = 1'b0;
    @(negedge clk);
    cm_valid = 1'b1;
    cm_we = 1'b1;
    snoop_invalidate = 1'b1;
    #1;
    if (cm_ready) $fatal(1, "store accepted on matching invalidate");
    cm_valid = 1'b0;
    @(negedge clk);
    if (!cm_amo_retry) $fatal(1, "invalidate did not revoke AMO operand");
    snoop_valid = 1'b0;
    snoop_invalidate = 1'b0;
    memory[962] = 32'd41;
    cm_amo_read = 1'b1;
    #1;
    wait_ready();
    if (cm_rdata !== 32'd41) $fatal(1, "AMO replay served stale data");
    @(negedge clk);
    if (cm_amo_retry) $fatal(1, "AMO replay did not renew operand");
    cm_amo_read = 1'b0;
    cm_valid = 1'b1;
    cm_wdata = 32'd42;
    @(negedge clk);
    cm_valid = 1'b0;
    cm_we = 1'b0;

    // A peer's writeback must run even with this cache's fill parked at
    // the hub. It must then resume that exact fill, not lose its demand.
    stall_fill = 1'b1;
    lookup(1028);
    for (int c = 0; c < 20 && !(mem_req && !mem_we); c++) @(negedge clk);
    if (!mem_req || mem_we || mem_word_addr != 23'd1028) $fatal(1, "fill did not park");
    snoop_valid = 1'b1;
    @(negedge clk);
    #1;
    if (!snoop_dirty) $fatal(1, "dirty AMO result not visible to peer");
    snoop_valid = 1'b0;
    snoop_writeback = 1'b1;
    for (int c = 0; c < 50 && !snoop_writeback_done; c++) @(negedge clk);
    if (!snoop_writeback_done || memory[962] !== 32'd42)
      $fatal(1, "parked fill blocked snoop writeback");
    if (!mem_req || mem_we || mem_word_addr != 23'd1028) $fatal(1, "parked fill not resumed");
    snoop_writeback = 1'b0;
    stall_fill = 1'b0;
    wait_ready();
    if (cm_rdata !== 32'hc0000404) $fatal(1, "resumed fill data");
    ack_read(1028);
    $display("tb_dcache: PASS");
    $finish;
  end
endmodule

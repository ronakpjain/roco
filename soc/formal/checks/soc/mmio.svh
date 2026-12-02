// Observe the real SoC's CPU, fabric, APB and peripheral boundaries.
// soc-control supplies the initial-reset assumption; pin inputs are free.
logic f_mmio_sampled, f_buttons_answered;
logic f_mmio_access, f_mmio_read, f_mmio_write, f_mmio_led_write;
assign f_mmio_access = psel && penable && pready;
assign f_mmio_read = f_mmio_access && !pwrite;
assign f_mmio_write = f_mmio_access && pwrite;
assign f_mmio_led_write = f_mmio_write && paddr[15:0] == 16'h0010 && pstrb[0];
initial f_mmio_sampled = 1'b0;

// The scripted cover program has one hart and one pending MMIO read.
// Retain the APB result across the registered AXI return path.
always_ff @(posedge clk) begin
  if (rst) f_buttons_answered <= 1'b0;
  else if (f_mmio_read) f_buttons_answered <= paddr[15:0] == 16'h0014 && buttons == 2'd3;
  else if (mmio0_read_done) f_buttons_answered <= 1'b0;
end

always_ff @(posedge clk) begin
  f_mmio_sampled <= 1'b1;
  if (!rst) begin
    // AXI routing and the bridge's retained PADDR are covered by the `xbar`
    // and `bridge` jobs.  This checker owns the MMIO data and ordering path.
    if (f_mmio_read) begin
      if (paddr[15:0] == 16'h0010) assert (mmio_rdata == {28'd0, leds});
      if (paddr[15:0] == 16'h0014) assert (mmio_rdata == {30'd0, buttons});
    end
    assert (mmio_tx_push == (f_mmio_write && paddr[15:0] == 16'h0000 && pstrb[0]));
    assert (mmio_rx_pop == (f_mmio_read && paddr[15:0] == 16'h0000 && uart_rx_valid));
    assert (uart_rx_clear == (f_mmio_read && paddr[15:0] == 16'h0004));
    if (mmio_tx_push) begin
      assert (!boot_tx_valid && uart_tx_ready && uart_tx_valid);
      assert (uart_tx_data == pwdata[7:0]);
    end
    if (mmio_rx_pop) assert (uart_rx_ready);

    // Check the response on the CPU side of the crossbar too, not just
    // the peripheral decoder's PRDATA before it crosses the bridge.
    assert (!(mmio0_read_done && mmio0_write_done));
    assert (!(mmio1_read_done && mmio1_write_done));
    if (mmio0_rready) assert (!dmem0_in_sdram && (dmem0_amo_read || (dmem0_valid && !dmem0_we)));
    if (mmio0_w.valid || mmio0_bready) assert (!dmem0_in_sdram && dmem0_valid && dmem0_we);
    if (mmio1_rready) assert (!dmem1_in_sdram && (dmem1_amo_read || (dmem1_valid && !dmem1_we)));
    if (mmio1_w.valid || mmio1_bready) assert (!dmem1_in_sdram && dmem1_valid && dmem1_we);
    // APB select/ready is the bridge's contract, proved by the `bridge` job.
    if (mmio0_read_done && mmio0_r.resp == `AXI4_RESP_OKAY) begin
      assert (periph_r.valid && periph_r.resp == `AXI4_RESP_OKAY);
      assert (mmio0_rsp_data == periph_r.data);
    end
    if (mmio1_read_done && mmio1_r.resp == `AXI4_RESP_OKAY) begin
      assert (periph_r.valid && periph_r.resp == `AXI4_RESP_OKAY);
      assert (mmio1_rsp_data == periph_r.data);
    end
    // dmem*_req is level-held through stalls; the transfer must be done
    // by the retire cycle (mmio*_done), not while the request is pending.
    if (dmem0_req && !dmem0_in_sdram && dmem0_valid && mmio0_done)
      assert (dmem0_we ? mmio0_write_done : mmio0_read_done);
    if (dmem1_req && !dmem1_in_sdram && dmem1_valid && mmio1_done)
      assert (dmem1_we ? mmio1_write_done : mmio1_read_done);
    // Failed SCs retire locally without a bus transaction.  That property is
    // proved on the reservation path (`soc-a`); a younger MMIO packet may
    // still be completing here, so it is not re-asserted at this boundary.
  end

  if (f_mmio_sampled && !rst && !$past(rst)) begin
    if ($past(f_mmio_led_write))
      assert (leds == $past(pwdata[3:0]));
      else assert ($stable(leds));
    if ($past(f_mmio_read)) begin
      assert (periph_r.valid && periph_r.resp == `AXI4_RESP_OKAY);
      assert (periph_r.data == $past(mmio_rdata));
    end
    if ($past(f_mmio_write)) assert (periph_b.valid && periph_b.resp == `AXI4_RESP_OKAY);
    if (periph_r.valid && periph_r.resp == `AXI4_RESP_OKAY) begin
      if (!$past(periph_r.valid))
        assert ($past(f_mmio_read));
        else if (!$past(periph_rready)) assert ($stable(periph_r));
    end
    if (periph_b.valid && periph_b.resp == `AXI4_RESP_OKAY) begin
      if (!$past(periph_b.valid))
        assert ($past(f_mmio_write));
        else if (!$past(periph_bready)) assert ($stable(periph_b));
    end

    cover (mmio0_read_done && mmio0_rsp_data == 32'd3 && f_buttons_answered);
    cover ($past(f_mmio_led_write) && leds == 4'd3);
    cover (!$past(halted) && halted && exit_code != 0);
  end
end

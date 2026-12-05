// Directed tests for the SPI flash byte controller and cold-boot reader.
//
// Covers:
//  - APB capability/CS/TX-RX access and mode-0 byte transfer.
//  - A valid ROCO packet streamed from the modelled W25Q128.
//  - Backpressure on the uart_boot ready/valid stream without reissuing
//    the 0x03 command.
//  - Erased, malformed, invalid-length and truncated images aborting back
//    to UART recovery without an acknowledgement.
//  - The runtime install sequence: JEDEC probe, write enable, sector erase,
//    page program, readback, and NOR program-only-clears-bits behaviour.

`timescale 1ns / 1ps

module tb_spi_flash;

  localparam int CLK_DIV = 2;
  localparam logic [23:0] FLASH_BASE = 24'hf0_0000;
  localparam int MEM_BYTES = 32768;
  localparam logic [15:0] REG_CAP = 16'h0200;
  localparam logic [15:0] REG_CS = 16'h0204;
  localparam logic [15:0] REG_DATA = 16'h0208;

  logic clk;
  logic rst;

  logic psel, penable, pwrite;
  logic [15:0] paddr;
  logic [31:0] pwdata;
  logic [3:0] pstrb;
  logic pready;
  logic [31:0] prdata;

  logic spi_cs_n, spi_sck, spi_mosi, spi_miso;

  logic boot_cs, boot_start;
  logic [7:0] boot_tx, boot_rx;
  logic boot_done, boot_busy;

  logic fb_enable, sdram_ready;
  logic [7:0] fb_rx_data;
  logic fb_rx_valid, fb_rx_ready;
  logic fb_restart, fb_tx_suppress, fb_active, fb_failed, fb_complete;

  logic ub_rx_valid, ub_rx_ready;
  logic [7:0] ub_tx_data;
  logic ub_tx_valid, ub_tx_ready;
  logic mem_req, mem_ready, mem_wvalid, mem_wready;
  logic [22:0] mem_word_addr;
  logic [31:0] mem_wdata;
  logic [3:0] mem_wbe;
  logic ub_boot_done, ub_boot_busy, ub_boot_error;
  logic [31:0] ub_boot_addr;

  logic fb_stall_en, fb_stall;
  logic ack_seen;
  integer cmd_count;
  integer errors;
  integer guard;

  logic [31:0] sdram[0:1023];
  logic [7:0] payload[0:63];
  logic [7:0] expected[0:7];
  logic [7:0] readback[0:15];

  roco_spi_flash #(
      .CLK_DIV(CLK_DIV)
  ) u_spi (
      .clk(clk),
      .rst(rst),
      .psel(psel),
      .penable(penable),
      .pwrite(pwrite),
      .paddr(paddr),
      .pwdata(pwdata),
      .pstrb(pstrb),
      .pready(pready),
      .prdata(prdata),
      .boot_cs(boot_cs),
      .boot_start(boot_start),
      .boot_tx(boot_tx),
      .boot_rx(boot_rx),
      .boot_done(boot_done),
      .boot_busy(boot_busy),
      .spi_cs_n(spi_cs_n),
      .spi_sck(spi_sck),
      .spi_mosi(spi_mosi),
      .spi_miso(spi_miso)
  );

  spi_nor_model #(
      .MEM_BYTES(MEM_BYTES),
      .MEM_BASE(FLASH_BASE)
  ) u_flash (
      .cs_n(spi_cs_n),
      .sck(spi_sck),
      .mosi(spi_mosi),
      .miso(spi_miso)
  );

  roco_flash_boot #(
      .MAX_PAYLOAD(32'h0008_0000),
      .FLASH_BASE(FLASH_BASE)
  ) u_fb (
      .clk(clk),
      .rst(rst),
      .enable(fb_enable),
      .sdram_ready(sdram_ready),
      .spi_cs(boot_cs),
      .spi_start(boot_start),
      .spi_tx(boot_tx),
      .spi_rx(boot_rx),
      .spi_done(boot_done),
      .spi_busy(boot_busy),
      .boot_rx_data(fb_rx_data),
      .boot_rx_valid(fb_rx_valid),
      .boot_rx_ready(fb_rx_ready),
      .boot_done(ub_boot_done),
      .boot_error(ub_boot_error),
      .restart_boot(fb_restart),
      .tx_suppress(fb_tx_suppress),
      .active(fb_active),
      .failed(fb_failed),
      .complete(fb_complete)
  );

  uart_boot u_boot (
      .clk(clk),
      .rst(rst),
      .restart(fb_restart),
      .rx_data(fb_rx_data),
      .rx_valid(ub_rx_valid),
      .rx_ready(ub_rx_ready),
      .tx_data(ub_tx_data),
      .tx_valid(ub_tx_valid),
      .tx_ready(ub_tx_ready),
      .mem_req(mem_req),
      .mem_ready(mem_ready),
      .mem_wvalid(mem_wvalid),
      .mem_wready(mem_wready),
      .mem_word_addr(mem_word_addr),
      .mem_wdata(mem_wdata),
      .mem_wbe(mem_wbe),
      .boot_done(ub_boot_done),
      .boot_addr(ub_boot_addr),
      .boot_busy(ub_boot_busy),
      .boot_error(ub_boot_error)
  );

  initial begin
    clk = 1'b0;
    forever #5 clk = ~clk;
  end

  // Every other cycle is a stall on the loader stream. The flash reader
  // must hold the current byte and must not restart the 0x03 command.
  always_ff @(posedge clk) begin
    if (rst) fb_stall <= 1'b0;
    else if (fb_stall_en) fb_stall <= ~fb_stall;
    else fb_stall <= 1'b0;
  end

  assign ub_rx_valid = fb_rx_valid && !fb_stall;
  assign fb_rx_ready = ub_rx_ready && !fb_stall;

  assign mem_ready = 1'b1;
  assign mem_wready = 1'b1;
  assign ub_tx_ready = 1'b1;

  always_ff @(posedge clk) begin
    if (rst) begin
      ack_seen <= 1'b0;
      cmd_count <= 0;
    end else begin
      if (mem_wvalid && mem_wready) begin
        for (int b = 0; b < 4; b++) begin
          if (mem_wbe[b]) sdram[mem_word_addr[9:0]][b*8+:8] <= mem_wdata[b*8+:8];
        end
      end
      if (ub_tx_valid && !fb_tx_suppress) ack_seen <= 1'b1;
      if (boot_start && (boot_tx == 8'h03)) cmd_count <= cmd_count + 1;
    end
  end

  function automatic logic [31:0] crc32_byte(input logic [31:0] crc, input logic [7:0] data);
    logic [31:0] c;
    c = crc ^ {24'd0, data};
    for (int k = 0; k < 8; k++) begin
      if (c[0]) c = (c >> 1) ^ 32'hEDB8_8320;
      else c = c >> 1;
    end
    return c;
  endfunction

  function automatic logic [31:0] packet_crc(input int length);
    logic [31:0] c;
    c = 32'hFFFF_FFFF;
    for (int k = 0; k < length; k++) c = crc32_byte(c, payload[k]);
    return ~c;
  endfunction

  task automatic check(input logic condition, input string message);
    if (!condition) begin
      $display("tb_spi_flash: FAIL: %s at %0t", message, $time);
      errors = errors + 1;
    end
  endtask

  task automatic apb_write(input logic [15:0] addr, input logic [31:0] data,
                           input logic [3:0] strb);
    @(negedge clk);
    psel = 1'b1;
    penable = 1'b0;
    pwrite = 1'b1;
    paddr = addr;
    pwdata = data;
    pstrb = strb;
    @(negedge clk);
    penable = 1'b1;
    @(posedge clk);
    while (!pready) begin
      @(posedge clk);
    end
    @(negedge clk);
    psel = 1'b0;
    penable = 1'b0;
    pwrite = 1'b0;
    pstrb = 4'b0;
  endtask

  task automatic apb_read(input logic [15:0] addr, output logic [31:0] data);
    @(negedge clk);
    psel = 1'b1;
    penable = 1'b0;
    pwrite = 1'b0;
    paddr = addr;
    pwdata = '0;
    pstrb = '0;
    @(negedge clk);
    penable = 1'b1;
    @(posedge clk);
    while (!pready) begin
      @(posedge clk);
    end
    data = prdata;
    @(negedge clk);
    psel = 1'b0;
    penable = 1'b0;
  endtask

  task automatic wait_idle;
    logic [31:0] status;
    do begin
      apb_read(REG_CS, status);
    end while (status[1]);
  endtask

  task automatic clear_sdram;
    for (int k = 0; k < 16; k++) sdram[k] = 32'd0;
  endtask

  task automatic erase_window(input int count);
    for (int k = 0; k < count; k++) u_flash.preload(24'(FLASH_BASE + k), 8'hff);
  endtask

  task automatic preload_header(input logic [31:0] base, input logic [31:0] length,
                                input logic [31:0] crc, input logic bad_magic);
    u_flash.preload(24'(FLASH_BASE + 0), bad_magic ? 8'h00 : 8'h52);
    u_flash.preload(24'(FLASH_BASE + 1), bad_magic ? 8'h00 : 8'h4f);
    u_flash.preload(24'(FLASH_BASE + 2), bad_magic ? 8'h00 : 8'h43);
    u_flash.preload(24'(FLASH_BASE + 3), bad_magic ? 8'h00 : 8'h4f);
    for (int k = 0; k < 4; k++) begin
      u_flash.preload(24'(FLASH_BASE + 4 + k), base[8*k+:8]);
      u_flash.preload(24'(FLASH_BASE + 8 + k), length[8*k+:8]);
      u_flash.preload(24'(FLASH_BASE + 12 + k), crc[8*k+:8]);
    end
  endtask

  task automatic preload_payload(input int count);
    for (int k = 0; k < count; k++) u_flash.preload(24'(FLASH_BASE + 16 + k), payload[k]);
  endtask

  task automatic reset_dut;
    rst = 1'b1;
    fb_enable = 1'b0;
    sdram_ready = 1'b0;
    fb_stall_en = 1'b0;
    psel = 1'b0;
    penable = 1'b0;
    pwrite = 1'b0;
    paddr = '0;
    pwdata = '0;
    pstrb = '0;
    repeat (10) @(posedge clk);
    @(negedge clk);
    rst = 1'b0;
    repeat (5) @(posedge clk);
  endtask

  task automatic wait_complete(input string name);
    guard = 0;
    while (!fb_complete && guard < 200000) begin
      @(posedge clk);
      guard = guard + 1;
    end
    if (!fb_complete) begin
      $display("tb_spi_flash: FAIL: %s timed out", name);
      errors = errors + 1;
    end
  endtask

  task automatic test_apb;
    logic [31:0] value;
    reset_dut();
    sdram_ready = 1'b1;
    expected[0] = 8'h11;
    expected[1] = 8'h22;
    expected[2] = 8'h33;
    expected[3] = 8'h44;
    erase_window(32);
    for (int k = 0; k < 4; k++) u_flash.preload(24'(FLASH_BASE + 16 + k), expected[k]);

    apb_read(REG_CAP, value);
    check(value == 32'h5246_4c31, "CAP magic");
    apb_write(REG_CS, 32'h0000_0001, 4'h1);
    apb_read(REG_CS, value);
    check(value[0] == 1'b1, "CS select readback");
    check(value[1] == 1'b0, "idle before command");

    // The command is written through lane 1 to exercise pstrb selection.
    apb_write(REG_DATA, 32'h0000_0300, 4'b0010);
    wait_idle();
    apb_write(REG_DATA, 32'h0000_00f0, 4'h1);
    wait_idle();
    apb_write(REG_DATA, 32'h0000_0000, 4'h1);
    wait_idle();
    apb_write(REG_DATA, 32'h0000_0010, 4'h1);
    wait_idle();

    for (int k = 0; k < 4; k++) begin
      apb_write(REG_DATA, 32'h0000_0000, 4'h1);
      apb_read(REG_CS, value);
      check(value[1] == 1'b1, "busy during byte");
      wait_idle();
      apb_read(REG_DATA, value);
      check(value[7:0] == expected[k], "mode-0 read byte");
    end
    check(spi_sck == 1'b0, "SCK idle low");
    apb_write(REG_CS, 32'h0000_0000, 4'h1);
    apb_read(REG_CS, value);
    check(value[0] == 1'b0, "CS deselect readback");
  endtask

  task automatic test_valid(input bit stall);
    reset_dut();
    clear_sdram();
    erase_window(64);
    payload[0] = 8'h11;
    payload[1] = 8'h22;
    payload[2] = 8'h33;
    payload[3] = 8'h44;
    payload[4] = 8'h55;
    payload[5] = 8'h66;
    payload[6] = 8'h77;
    payload[7] = 8'h88;
    preload_header(32'h1000_0000, 32'd8, packet_crc(8), 1'b0);
    preload_payload(8);
    fb_stall_en = stall;
    fb_enable = 1'b1;
    sdram_ready = 1'b1;
    wait_complete(stall ? "valid stalled" : "valid");
    check(!fb_failed, "valid image not failed");
    check(ub_boot_done, "valid image boot_done");
    check(ub_boot_addr == 32'h1000_0000, "valid image base");
    check(sdram[0] == 32'h4433_2211, "valid image word 0");
    check(sdram[1] == 32'h8877_6655, "valid image word 1");
    check(!ack_seen, "valid image no UART ack");
    check(cmd_count == 1, "exactly one 0x03 command");
  endtask

  task automatic test_erased;
    reset_dut();
    clear_sdram();
    erase_window(64);
    fb_enable = 1'b1;
    sdram_ready = 1'b1;
    wait_complete("erased image");
    repeat (2) @(posedge clk);
    check(fb_failed, "erased image failed");
    check(!ub_boot_done, "erased image not booted");
    check(!ack_seen, "erased image no UART ack");
    check(cmd_count == 1, "erased image one command");
  endtask

  task automatic test_bad_magic;
    reset_dut();
    clear_sdram();
    erase_window(64);
    preload_header(32'h1000_0000, 32'd8, 32'd0, 1'b1);
    fb_enable = 1'b1;
    sdram_ready = 1'b1;
    wait_complete("bad magic");
    repeat (2) @(posedge clk);
    check(fb_failed, "bad magic failed");
    check(!ub_boot_done, "bad magic not booted");
    check(!ack_seen, "bad magic no UART ack");
  endtask

  task automatic test_bad_length;
    reset_dut();
    clear_sdram();
    erase_window(64);
    preload_header(32'h1000_0000, 32'h0008_0001, 32'd0, 1'b0);
    fb_enable = 1'b1;
    sdram_ready = 1'b1;
    wait_complete("bad length");
    repeat (2) @(posedge clk);
    check(fb_failed, "bad length failed");
    check(!ub_boot_done, "bad length not booted");
    check(!ack_seen, "bad length no UART ack");
  endtask

  task automatic test_bad_base;
    reset_dut();
    clear_sdram();
    erase_window(64);
    preload_header(32'h2000_0000, 32'd8, 32'd0, 1'b0);
    fb_enable = 1'b1;
    sdram_ready = 1'b1;
    wait_complete("bad base");
    repeat (2) @(posedge clk);
    check(fb_failed, "bad base failed");
    check(!ub_boot_done, "bad base not booted");
    check(!ack_seen, "bad base no UART ack");
  endtask

  task automatic test_truncated;
    reset_dut();
    clear_sdram();
    erase_window(64);
    payload[0] = 8'h11;
    payload[1] = 8'h22;
    payload[2] = 8'h33;
    payload[3] = 8'h44;
    // The header declares 16 bytes but the CRC covers only the four bytes
    // that exist; the remaining flash bytes read as erased 0xff.
    preload_header(32'h1000_0000, 32'd16, packet_crc(4), 1'b0);
    preload_payload(4);
    fb_enable = 1'b1;
    sdram_ready = 1'b1;
    wait_complete("truncated image");
    repeat (2) @(posedge clk);
    check(fb_failed, "truncated image failed");
    check(!ub_boot_done, "truncated image not booted");
    check(!ack_seen, "truncated image no UART ack");
  endtask

  // One full-duplex byte through the runtime register path, as the OS
  // flash driver issues them: write TX, wait for the engine, read RX.
  task automatic spi_byte(input logic [7:0] tx, output logic [7:0] rx);
    logic [31:0] value;
    apb_write(REG_DATA, {24'd0, tx}, 4'b0001);
    wait_idle();
    apb_read(REG_DATA, value);
    rx = value[7:0];
  endtask

  task automatic spi_select(input logic on);
    apb_write(REG_CS, {31'd0, on}, 4'b0001);
    wait_idle();
  endtask

  task automatic spi_address(input logic [23:0] addr);
    logic [7:0] ignored;
    spi_byte(addr[23:16], ignored);
    spi_byte(addr[15:8], ignored);
    spi_byte(addr[7:0], ignored);
  endtask

  task automatic spi_status(output logic [7:0] status);
    logic [7:0] ignored;
    spi_select(1'b1);
    spi_byte(8'h05, ignored);
    spi_byte(8'h00, status);
    spi_select(1'b0);
  endtask

  task automatic spi_write_enable;
    logic [7:0] ignored;
    spi_select(1'b1);
    spi_byte(8'h06, ignored);
    spi_select(1'b0);
  endtask

  task automatic spi_read(input logic [23:0] addr, input int count);
    logic [7:0] ignored;
    logic [7:0] value;
    spi_select(1'b1);
    spi_byte(8'h03, ignored);
    spi_address(addr);
    for (int k = 0; k < count; k++) begin
      spi_byte(8'h00, value);
      readback[k] = value;
    end
    spi_select(1'b0);
  endtask

  // The install command sequence: probe, erase, program, read back.
  task automatic test_install;
    logic [7:0] ignored;
    logic [7:0] status;
    logic [7:0] id[0:2];
    reset_dut();
    erase_window(64);
    spi_select(1'b1);
    spi_byte(8'h9f, ignored);
    spi_byte(8'h00, id[0]);
    spi_byte(8'h00, id[1]);
    spi_byte(8'h00, id[2]);
    spi_select(1'b0);
    check(id[0] == 8'hef && id[1] == 8'h40 && id[2] == 8'h18, "JEDEC ID");

    spi_status(status);
    check(status == 8'h00, "idle status before write enable");
    spi_write_enable();
    spi_status(status);
    check(status[1] == 1'b1 && status[0] == 1'b0, "write enable latch set");

    spi_select(1'b1);
    spi_byte(8'h20, ignored);
    spi_address(FLASH_BASE);
    spi_select(1'b0);
    spi_status(status);
    check(status == 8'h00, "erase retired and cleared the latch");

    spi_write_enable();
    spi_select(1'b1);
    spi_byte(8'h02, ignored);
    spi_address(FLASH_BASE + 24'd16);
    spi_byte(8'ha5, ignored);
    spi_byte(8'h5a, ignored);
    spi_byte(8'hf0, ignored);
    spi_byte(8'h0f, ignored);
    spi_select(1'b0);
    spi_read(FLASH_BASE + 24'd16, 4);
    check(
        readback[0] == 8'ha5 && readback[1] == 8'h5a && readback[2] == 8'hf0 &&
              readback[3] == 8'h0f,
        "page program readback");

    // Programming without an erase can only clear bits.
    spi_write_enable();
    spi_select(1'b1);
    spi_byte(8'h02, ignored);
    spi_address(FLASH_BASE + 24'd16);
    spi_byte(8'h0f, ignored);
    spi_select(1'b0);
    spi_read(FLASH_BASE + 24'd16, 1);
    check(readback[0] == 8'h05, "program only clears bits");

    // A program outside the modelled window must not alias into the slot.
    spi_write_enable();
    spi_select(1'b1);
    spi_byte(8'h02, ignored);
    spi_address(24'h00_0010);
    spi_byte(8'h00, ignored);
    spi_select(1'b0);
    spi_read(FLASH_BASE + 24'd16, 1);
    check(readback[0] == 8'h05, "out-of-window program ignored");

    spi_read(FLASH_BASE, 4);
    check(
        readback[0] == 8'hff && readback[1] == 8'hff && readback[2] == 8'hff &&
              readback[3] == 8'hff,
        "erased header stays erased");
  endtask

  initial begin
    errors = 0;
    rst = 1'b1;
    fb_enable = 1'b0;
    sdram_ready = 1'b0;
    fb_stall_en = 1'b0;
    psel = 1'b0;
    penable = 1'b0;
    pwrite = 1'b0;
    paddr = '0;
    pwdata = '0;
    pstrb = '0;

    test_apb();
    test_valid(1'b0);
    test_valid(1'b1);
    test_erased();
    test_bad_magic();
    test_bad_length();
    test_bad_base();
    test_truncated();
    test_install();

    if (errors != 0) $fatal(1, "tb_spi_flash: %0d failures", errors);
    $display("tb_spi_flash: PASS");
    $finish;
  end

endmodule : tb_spi_flash

// SoC boot testbench for UART packets and the SPI flash OS slot.
//
// The SDRAM starts empty. After the controller finishes initialisation,
// the packet file (produced by scripts/boot.py --emit-hex) is shifted
// into the UART pin at the configured baud rate. The bootloader must
// reply 'K', release the CPU, and the loaded program must halt through
// the tohost register. +console bridges host stdin to UART RX after boot.

`timescale 1ns / 1ps

module tb_soc_boot #(
    parameter int CLK_HZ = 96_000_000,
    parameter bit IO_REG = 1'b0,
    parameter bit FLASH_ENABLE = 1'b0
);
  // Simulation-only rate: the UART pin is bit-banged here, so a high
  // baud is free and keeps boot plus console traffic responsive in the
  // simulator. DIV = 8 still leaves the receiver enough cycles to
  // resynchronise between back-to-back boot bytes. The board top keeps
  // its 115200 host rate.
  localparam int BAUD = CLK_HZ / 8;
  localparam int DIV  = CLK_HZ / BAUD;

  logic clk;
  logic rst;
  logic [1:0] buttons;
  logic [3:0] leds;
  logic uart_rx;
  logic uart_tx;
  logic flash_cs_n, flash_sck, flash_mosi, flash_miso;

  logic [12:0] sd_a;
  logic [1:0] sd_ba;
  logic [1:0] sd_dqm;
  logic sd_cs_n;
  logic sd_ras_n;
  logic sd_cas_n;
  logic sd_we_n;
  logic sdram_cke;
  logic sdram_clk;
  logic [15:0] sd_dq_out;
  logic sd_dq_oe;
  logic [15:0] sd_dq_in;
  logic [15:0] model_dq_out;
  logic model_dq_oe;
  logic [15:0] dq_bus;
  logic [31:0] sdram_errors;

  logic halted;
  logic [31:0] exit_code;

  // Sized for the 8 MiB UART boot limit; the OS image passed 64 KiB.
  logic [7:0] packet[0:8388607];
  logic [7:0] rx_byte;
  integer packet_len;
  integer fd;
  integer scan_ret;
  integer bit_idx;
  integer i;
  integer guard;
  int unsigned cycles;
  int unsigned max_cycles;
  bit console_on;
  import "DPI-C" function int uart_console_input();
  import "DPI-C" function void uart_console_output(input int value);
  string packet_file, reload_file, flash_file;
  integer images_accepted = 0, restarts = 0;
  logic previous_boot_done = 0;
  always @(posedge clk) begin
    previous_boot_done <= u_soc.boot_done;
    if (!rst && u_soc.boot_done && !previous_boot_done) images_accepted <= images_accepted + 1;
    if (!rst && u_soc.boot_restart) begin
      restarts <= restarts + 1;
      if (reload_file != "" && restarts != 0)
        $fatal(1, "replacement fetched stale first-image code");
    end
  end

  logic trace_on;
  initial trace_on = $test$plusargs("trace");

  always @(posedge clk) begin
    if (trace_on && u_soc.trace0_valid) begin
      $display("  retire pc=%08x instr=%08x rd=%0d data=%08x", u_soc.trace0_pc, u_soc.trace0_instr,
               u_soc.trace0_rd, u_soc.trace0_wdata);
    end
  end

  int unsigned dbg_cycles;
  initial dbg_cycles = 0;
  always @(posedge clk) begin
    dbg_cycles <= dbg_cycles + 1;
    if (trace_on && (dbg_cycles % 2000 == 0)) begin
      $display("  dbg rst=%b boot=%b rel=%b pc=%08x ireq=%b icst=%0d rd=%0d wr=%0d cst=%0d",
               u_soc.core0_rst, u_soc.boot_done, u_soc.boot_release, u_soc.u_hart0.u_cpu.u_if.pc_if,
               u_soc.u_hart0.u_cpu.imem_req, u_soc.u_hart0.u_icache.state, u_soc.u_xbar.rd[0],
               u_soc.u_xbar.wr[0], u_soc.u_sdram.state);
    end
  end

  `include "sdram_phy_model.svh"

roco_soc #(
      .CLK_HZ(CLK_HZ),
      .MEM_CLK_HZ(CLK_HZ),
      .SDRAM_IO_REG(IO_REG),
      .BAUD(BAUD),
      .BOOT_OVERRIDE(1'b0),
      .FLASH_ENABLE(FLASH_ENABLE)
  ) u_soc (
      .clk(clk),
      .rst(rst),
      .clk_mem(clk),
      .rst_mem(rst),
      .buttons(buttons),
      .leds(leds),
      .uart_rx(uart_rx),
      .uart_tx(uart_tx),
      .flash_sck(flash_sck),
      .flash_cs_n(flash_cs_n),
      .flash_mosi(flash_mosi),
      .flash_miso(flash_miso),
      .sdram_a(sd_a),
      .sdram_ba(sd_ba),
      .sdram_dqm(sd_dqm),
      .sdram_cs_n(sd_cs_n),
      .sdram_ras_n(sd_ras_n),
      .sdram_cas_n(sd_cas_n),
      .sdram_we_n(sd_we_n),
      .sdram_cke(sdram_cke),
      .sdram_clk(sdram_clk),
      .sdram_dq_out(sd_dq_out),
      .sdram_dq_oe(sd_dq_oe),
      .sdram_dq_in(sd_dq_in),
      .halted(halted),
      .exit_code(exit_code),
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

  spi_nor_model #(
      .MEM_BYTES(FLASH_ENABLE ? 1048576 : 1)
  ) u_flash (
      .cs_n(flash_cs_n),
      .sck(flash_sck),
      .mosi(flash_mosi),
      .miso(flash_miso)
  );

  sdram_model #(
      .REFRESH_MAX(CLK_HZ / 130_000 + 400),
      .CL(3),
      // The OS maps 8 MiB of SDRAM, including the filesystem at 0x10400000.
      .WORD_AW(21)
  ) u_sdram (
      .clk(device_clk),
      .cke(sdram_cke),
      .cs_n(pin_cs_n),
      .ras_n(pin_ras_n),
      .cas_n(pin_cas_n),
      .we_n(pin_we_n),
      .a(pin_a),
      .ba(pin_ba),
      .dqm(pin_dqm),
      .dq_in(dq_bus),
      .dq_out(model_dq_out),
      .dq_oe(model_dq_oe),
      .errors(sdram_errors)
  );

  initial begin
    clk = 1'b0;
    forever #(500_000_000.0 / CLK_HZ) clk = ~clk;
  end

  task automatic send_byte(input logic [7:0] value);
    integer b;
    begin
      uart_rx = 1'b0;
      repeat (DIV) @(posedge clk);
      for (b = 0; b < 8; b = b + 1) begin
        uart_rx = value[b];
        repeat (DIV) @(posedge clk);
      end
      uart_rx = 1'b1;
      repeat (DIV) @(posedge clk);
    end
  endtask

  task automatic load_packet(input string name);
    fd = $fopen(name, "r");
    if (fd == 0) begin
      $display("tb_soc_boot: cannot open %s", name);
      $fatal(1, "invalid boot packet");
    end
    packet_len = 0;
    scan_ret = $fscanf(fd, "%h\n", rx_byte);
    while (scan_ret == 1) begin
      if (packet_len == $size(packet)) $fatal(1, "boot packet exceeds testbench buffer");
      packet[packet_len] = rx_byte;
      packet_len = packet_len + 1;
      scan_ret = $fscanf(fd, "%h\n", rx_byte);
    end
    $fclose(fd);
    if (packet_len == 0) begin
      $display("tb_soc_boot: empty packet file");
      $fatal(1, "invalid boot packet");
    end
  endtask

  initial begin
    console_on = $test$plusargs("console");
    if (!$value$plusargs("packet=%s", packet_file)) packet_file = "";
    if (!$value$plusargs("flash=%s", flash_file)) flash_file = "";
    if (packet_file == "" && flash_file == "") $fatal(1, "expected +packet or +flash");
    if (!FLASH_ENABLE && flash_file != "") $fatal(1, "SPI flash is disabled");
    if (!$value$plusargs("reload=%s", reload_file)) reload_file = "";
    if (console_on && reload_file != "") $fatal(1, "+console and +reload cannot be combined");
    if (!$value$plusargs("max_cycles=%d", max_cycles)) begin
      max_cycles = console_on ? 0 : 6_000_000;
    end
    cycles = 0;
    buttons = (!FLASH_ENABLE || $test$plusargs("uart-recovery")) ? 2'b11 : 2'b00;
    uart_rx = 1'b1;
    rst = 1'b1;
    repeat (10) @(posedge clk);
    if (flash_file != "") begin
      load_packet(flash_file);
      if (packet_len > 1048576) $fatal(1, "packet exceeds flash slot");
      for (i = 0; i < packet_len; i++) u_flash.preload(24'hf00000 + 24'(i), packet[i]);
    end
    // Release away from the sampling edge to avoid simulator scheduling races.
    @(negedge clk);
    rst = 1'b0;

    // Wait for the SDRAM controller and the bootloader.
    guard = 0;
    while (!u_soc.sdram_init_done && guard < 40000) begin
      @(posedge clk);
      guard = guard + 1;
    end
    if (!u_soc.sdram_init_done) begin
      $fatal(1, "tb_soc_boot: SDRAM init timeout");
    end
    repeat (10) @(posedge clk);

    wait (!u_soc.flash_owns_boot);
    if (u_soc.boot_done) begin
      if (packet_file != "") $fatal(1, "flash booted instead of entering UART recovery");
      $display("tb_soc_boot: booted flash image");
    end else begin
      if (packet_file == "") $fatal(1, "flash image rejected with no UART recovery packet");
      load_packet(packet_file);
      $display("tb_soc_boot: %0d packet bytes", packet_len);
      for (i = 0; i < packet_len; i = i + 1) begin
        send_byte(packet[i]);
      end
      $display("tb_soc_boot: packet sent");
    end

    guard = 0;
    while (images_accepted == 0 && guard < 200000) begin
      @(posedge clk);
      guard = guard + 1;
    end
    if (images_accepted == 0) begin
      $fatal(1, "tb_soc_boot: bootloader did not accept the image");
    end
    $display("tb_soc_boot: bootloader accepted image at %0t", $time);
    if (reload_file != "") begin
      guard = 0;
      while ((restarts == 0 || !u_soc.core0_rst) && guard < 100000) begin
        @(posedge clk);
        guard++;
      end
      if (restarts != 1 || !u_soc.core0_rst) $fatal(1, "first image did not restart boot");
      load_packet(reload_file);
      for (i = 0; i < packet_len; i++) send_byte(packet[i]);
      guard = 0;
      while (images_accepted != 2 && guard < 200000) begin
        @(posedge clk);
        guard++;
      end
      if (images_accepted != 2) $fatal(1, "replacement image was not accepted");
    end

    if (console_on) begin
      int value;
      forever begin
        // Backpressure piped input so it cannot overrun the guest RX FIFO.
        repeat (DIV * 10) @(negedge clk);
        if (!halted && !u_soc.u_uart.rx_full) begin
          value = uart_console_input();
          if (value >= 0) send_byte(value[7:0]);
        end
      end
    end
  end

  // UART monitor on the transmit pin.
  initial begin
    bit first_byte = 1;
    forever begin
      @(negedge uart_tx);
      repeat (DIV + DIV / 2) @(posedge clk);
      for (bit_idx = 0; bit_idx < 8; bit_idx = bit_idx + 1) begin
        rx_byte[bit_idx] = uart_tx;
        repeat (DIV) @(posedge clk);
      end
      if (!console_on || !first_byte || rx_byte != "K") uart_console_output(int'(rx_byte));
      first_byte = 0;
    end
  end

  always @(posedge clk) begin
    if (!rst && !halted && max_cycles != 0) begin
      cycles <= cycles + 1;
      if (cycles > max_cycles) begin
        $fatal(1, "tb_soc_boot: TIMEOUT after %0d cycles", max_cycles);
      end
    end
  end

  always @(posedge clk) begin
    if (!rst && halted) begin
      repeat (5000) @(posedge clk);
      if (exit_code == 32'd1) begin
        if (sdram_errors != 0) $fatal(1, "SDRAM model reported %0d errors", sdram_errors);
        $display("tb_soc_boot: PASS (%0d sdram errors)", sdram_errors);
      end else begin
        $fatal(1, "tb_soc_boot: FAIL code=%0d (%0d sdram errors)", exit_code, sdram_errors);
      end
      $finish;
    end
  end

endmodule

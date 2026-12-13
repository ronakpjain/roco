/// @file roco_apb_peripherals.sv
/// @brief APB4 register bank and local decode for the SoC peripherals.
///
/// @details
/// Implements UART, GPIO, timer, cache counters, and system-control
/// registers at fixed offsets. Unmapped offsets retain read-zero and
/// write-ignore behavior. Byte strobes merge into the addressed byte lanes.
///
/// UART data writes wait for FIFO room in `pready`, so a stalled APB access
/// never loses the byte. Receive-side effects occur only when the access
/// completes. Cache event counters give a hit/miss event priority over a
/// same-cycle clear.
///
/// @note Halt, restart, and exit-code effects wait for the CPU to retire
/// the access; applying them during APB access would strand the AXI B
/// response. Hart1 re-parks when hart0 restarts the boot image. A full-word
/// write of a word-aligned SDRAM entry to the warm-boot register arms the
/// same maintenance window without re-arming the UART loader.
///
/// @see axi4_apb_bridge
/// @see uart
/// @see roco_soc_boot

`default_nettype none

/// @brief Peripheral register file with the legacy memory map.
///
/// @details
/// `mtime` is shared; each hart has its own compare register and software
/// interrupt-pending bit. Hart0 retains the legacy timer aliases, while
/// hart1 uses the higher register block.
module roco_apb_peripherals (
  input logic clk,  ///< Peripheral clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  /// @name APB4 slave port
  /// @{
  input logic psel,  ///< Peripheral select.
  input logic penable,  ///< Access phase enable.
  input logic pwrite,  ///< Transfer is a write.
  input logic [15:0] paddr,  ///< Register offset.
  input logic [31:0] pwdata,  ///< Write data.
  input logic [3:0] pstrb,  ///< Write byte strobes.
  output logic pready,  ///< Access completed.
  output logic [31:0] prdata,  ///< Read data.
  /// @}
  /// @name UART interface
  /// @{
  input logic [7:0] uart_rx_data,  ///< Head receive byte.
  input logic uart_rx_valid,  ///< Receive byte is available.
  input logic uart_rx_overflow,  ///< Receive FIFO dropped a byte.
  input logic uart_tx_ready,  ///< Transmit FIFO has room.
  input logic boot_tx_valid,  ///< Boot loader owns the transmitter.
  output logic uart_tx_push,  ///< Push `uart_tx_byte` into the FIFO.
  output logic uart_rx_pop,  ///< Consume the receive byte.
  output logic uart_rx_clear,  ///< Clear the receive overflow flag.
  output logic [7:0] uart_tx_byte,  ///< Byte to transmit.
  /// @}
  /// @name GPIO
  /// @{
  input logic [1:0] buttons,  ///< Board button state.
  output logic [3:0] leds,  ///< Board LED state.
  /// @}
  /// @name Timer and software interrupts
  /// @{
  output logic irq_timer0,  ///< Hart0 timer interrupt.
  output logic irq_timer1,  ///< Hart1 timer interrupt.
  output logic irq_software0,  ///< Hart0 software interrupt.
  output logic irq_software1,  ///< Hart1 software interrupt.
  /// @}
  /// @name Cache event counters
  /// @{
  input logic ic_hit,  ///< I-cache hit event.
  input logic ic_miss,  ///< I-cache miss event.
  input logic dc_hit,  ///< D-cache hit event.
  input logic dc_miss,  ///< D-cache miss event.
  /// @}
  /// @name Boot and system control
  /// @{
  input logic [3:0] boot_status,  ///< Boot loader status bits.
  input logic [31:0] boot_addr,  ///< Boot loader entry address.
  input logic mmio_commit,  ///< Hart0 retired the APB access.
  input logic mmio_commit1,  ///< Hart1 retired the APB access.
  output logic boot_restart,  ///< Restart the boot loader.
  output logic halted,  ///< Test harness requested halt.
  output logic halted_hart0,  ///< Replicated halt flag for hart0 placement.
  output logic halted_hart1,  ///< Replicated halt flag for hart1 placement.
  output logic [31:0] exit_code,  ///< Test exit code written by software.
  output logic [31:0] hart1_boot_addr,  ///< Hart1 entry address mailbox.
  output logic hart1_release,  ///< Release hart1 from reset.
  output logic [31:0] warm_entry,  ///< Committed warm-boot SDRAM entry.
  output logic warm_active,  ///< Warm entry is the effective boot image.
`ifdef ROCO_SOC_CONTROL_FORMAL
  output logic f_warm_commit,  ///< Formal observation of the committing store.
`endif
  output logic warm_restart  ///< One-cycle warm restart request.
  /// @}
);
  typedef enum logic [2:0] {
    Unmapped,
    Uart,
    Gpio,
    Timer,
    Counters,
    Syscon
  } device_t;
  device_t device;
  logic [63:0] mtime, mtimecmp, mtimecmp1;
  logic irq_timer0_q, irq_timer1_q;
  (* keep = 1 *) logic halted_hart0_q;
  (* keep = 1 *) logic halted_hart1_q;
  logic swip0, swip1;
  logic [31:0] ic_hits, ic_misses, dc_hits, dc_misses, dbg0, dbg1;
  logic [31:0] uart_data, gpio_data, timer_data, counter_data, syscon_data;
  logic ic_hit_q, ic_miss_q, dc_hit_q, dc_miss_q, clear_q;
  logic [31:0] ic_hits_q, ic_misses_q, dc_hits_q, dc_misses_q;
  logic read_fire, write_fire, uart_data_addr;

  always_comb begin
    case (paddr)
      16'h0000, 16'h0004: device = Uart;
      16'h0010, 16'h0014: device = Gpio;
      16'h0018, 16'h001c, 16'h0020, 16'h0024, 16'h0028, 16'h002c, 16'h0050, 16'h0054, 16'h0060, 16'h0064:
      device = Timer;
      16'h0030, 16'h0034, 16'h0038, 16'h003c: device = Counters;
      16'h0048, 16'h004c, 16'h0100, 16'h0104, 16'h0108, 16'h010c, 16'h0110, 16'h0114, 16'h1000:
      device = Syscon;
      default: device = Unmapped;
    endcase
  end
  always_comb begin
    case (device)
      Uart: prdata = uart_data;
      Gpio: prdata = gpio_data;
      Timer: prdata = timer_data;
      Counters: prdata = counter_data;
      Syscon: prdata = syscon_data;
      default: prdata = '0;
    endcase
  end
  assign read_fire = psel && penable && pready && !pwrite;
  assign write_fire = psel && penable && pready && pwrite && (|pstrb);

  function automatic logic [31:0] merge_bytes(
      input logic [31:0] old_word, input logic [31:0] new_word, input logic [3:0] strobes);
    for (int lane = 0; lane < 4; lane++) begin
      merge_bytes[lane*8+:8] = strobes[lane] ? new_word[lane*8+:8] : old_word[lane*8+:8];
    end
  endfunction

  // UART. A data write may wait for FIFO room; RX side effects happen
  // only when the access completes, not during setup or a stalled access.
  assign uart_data_addr = paddr == 16'h0000;
  assign pready = !(psel && pwrite && uart_data_addr && pstrb[0]) ||
                  (uart_tx_ready && !boot_tx_valid);
  assign uart_tx_push = write_fire && uart_data_addr && pstrb[0];
  assign uart_tx_byte = pwdata[7:0];
  assign uart_rx_pop = read_fire && uart_data_addr && uart_rx_valid;
  assign uart_rx_clear = read_fire && paddr == 16'h0004;
  assign uart_data = uart_data_addr ? {24'd0, uart_rx_data} :
                     {28'd0, uart_rx_overflow, 1'b0, uart_rx_valid, uart_tx_ready};

  // GPIO and timer. Hart0 keeps the legacy 0x20/0x24/0x28 aliases; hart1
  // uses 0x60/0x64/0x2c. 0x50/0x54 are hart0/hart1 software (IPI) bits.
  assign gpio_data = paddr == 16'h0010 ? {28'd0, leds} : {30'd0, buttons};
  assign irq_timer0 = irq_timer0_q;
  assign irq_timer1 = irq_timer1_q;
  assign irq_software0 = swip0;
  assign irq_software1 = swip1;
  always_comb begin
    case (paddr)
      16'h0018: timer_data = mtime[31:0];
      16'h001c: timer_data = mtime[63:32];
      16'h0020: timer_data = mtimecmp[31:0];
      16'h0024: timer_data = mtimecmp[63:32];
      16'h0028: timer_data = {31'd0, irq_timer0};
      16'h002c: timer_data = {31'd0, irq_timer1};
      16'h0050: timer_data = {31'd0, swip0};
      16'h0054: timer_data = {31'd0, swip1};
      16'h0060: timer_data = mtimecmp1[31:0];
      16'h0064: timer_data = mtimecmp1[63:32];
      default: timer_data = {31'd0, irq_timer0};
    endcase
  end
  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      leds <= '0;
      mtime <= '0;
      mtimecmp <= '0;
      mtimecmp1 <= '0;
      irq_timer0_q <= 1'b1;
      irq_timer1_q <= 1'b1;
      swip0 <= 1'b0;
      swip1 <= 1'b0;
    end else begin
      mtime <= mtime + 64'd1;
      irq_timer0_q <= (mtime >= mtimecmp);
      irq_timer1_q <= (mtime >= mtimecmp1);
      if (write_fire) begin
        case (paddr)
          16'h0010: if (pstrb[0]) leds <= pwdata[3:0];
          16'h0020: mtimecmp[31:0] <= merge_bytes(mtimecmp[31:0], pwdata, pstrb);
          16'h0024: mtimecmp[63:32] <= merge_bytes(mtimecmp[63:32], pwdata, pstrb);
          16'h0050: if (pstrb[0]) swip0 <= pwdata[0];
          16'h0054: if (pstrb[0]) swip1 <= pwdata[0];
          16'h0060: mtimecmp1[31:0] <= merge_bytes(mtimecmp1[31:0], pwdata, pstrb);
          16'h0064: mtimecmp1[63:32] <= merge_bytes(mtimecmp1[63:32], pwdata, pstrb);
          default: begin
          end
        endcase
      end
    end
  end

  // Cache events still take priority over a clear on the same cycle.
  assign ic_hits = ic_hit_q ? ic_hits_q + 32'd1 : clear_q ? 32'd0 : ic_hits_q;
  assign ic_misses = ic_miss_q ? ic_misses_q + 32'd1 : clear_q ? 32'd0 : ic_misses_q;
  assign dc_hits = dc_hit_q ? dc_hits_q + 32'd1 : clear_q ? 32'd0 : dc_hits_q;
  assign dc_misses = dc_miss_q ? dc_misses_q + 32'd1 : clear_q ? 32'd0 : dc_misses_q;
  always_comb begin
    case (paddr)
      16'h0030: counter_data = ic_hits;
      16'h0034: counter_data = ic_misses;
      16'h0038: counter_data = dc_hits;
      default: counter_data = dc_misses;
    endcase
  end
  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      {ic_hits_q, ic_misses_q, dc_hits_q, dc_misses_q} <= '0;
      {ic_hit_q, ic_miss_q, dc_hit_q, dc_miss_q, clear_q} <= '0;
    end else begin
      {ic_hits_q, ic_misses_q, dc_hits_q, dc_misses_q} <= {ic_hits, ic_misses, dc_hits, dc_misses};
      {ic_hit_q, ic_miss_q, dc_hit_q, dc_miss_q} <= {ic_hit, ic_miss, dc_hit, dc_miss};
      clear_q <= write_fire && paddr == 16'h0030;
    end
  end

  // System control and diagnostics. The bridge holds PADDR and PWRITE
  // throughout its AXI response, including after APB PSEL deasserts.
  // Either hart retiring the restart/halt address takes the effect.
  localparam logic [31:0] WARM_MAGIC = 32'h5242_5731;
  logic any_commit;
  assign any_commit = mmio_commit || mmio_commit1;
  assign boot_restart = any_commit && pwrite && (|pstrb) && paddr == 16'h0108;
  // A warm restart accepts only a committed full-word store of a
  // word-aligned entry inside the 32 MiB SDRAM window. The upper address
  // bits are the SDRAM decode used by the CPU and bootloader.
  logic warm_commit;
  assign warm_commit = any_commit && pwrite && (pstrb == 4'hF) &&
                       paddr == 16'h010c && (pwdata[1:0] == 2'b00) &&
                       (pwdata[31:25] == 7'd8);
`ifdef ROCO_SOC_CONTROL_FORMAL
  assign f_warm_commit = warm_commit;
`endif
  always_comb begin
    case (paddr)
      16'h0048: syscon_data = dbg0;
      16'h004c: syscon_data = dbg1;
      16'h0100: syscon_data = {28'd0, boot_status};
      16'h0104: syscon_data = warm_active ? warm_entry : boot_addr;
      16'h010c: syscon_data = WARM_MAGIC;
      16'h0110: syscon_data = hart1_boot_addr;
      16'h0114: syscon_data = {31'd0, hart1_release};
      16'h1000: syscon_data = exit_code;
      default: syscon_data = '0;
    endcase
  end
  assign halted_hart0 = halted_hart0_q;
  assign halted_hart1 = halted_hart1_q;
  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      halted <= 1'b0;
      halted_hart0_q <= 1'b0;
      halted_hart1_q <= 1'b0;
      {dbg0, dbg1, exit_code} <= '0;
      hart1_boot_addr <= 32'h1000_0000;
      hart1_release <= 1'b0;
      warm_entry <= '0;
      warm_active <= 1'b0;
      warm_restart <= 1'b0;
    end else begin
      if (write_fire) begin
        case (paddr)
          16'h0048: dbg0 <= merge_bytes(dbg0, pwdata, pstrb);
          16'h004c: dbg1 <= merge_bytes(dbg1, pwdata, pstrb);
          16'h0110: hart1_boot_addr <= merge_bytes(hart1_boot_addr, pwdata, pstrb);
          16'h0114: hart1_release <= 1'b1;
          16'h1000: exit_code <= merge_bytes(exit_code, pwdata, pstrb);
          default: begin
          end
        endcase
      end
      // A warm restart latches the new entry and re-parks hart1. The
      // register request is deferred one cycle so the committing store can
      // retire before both cores enter the maintenance window.
      if (boot_restart) begin
        warm_restart <= 1'b0;
        warm_entry <= '0;
        warm_active <= 1'b0;
      end else begin
        warm_restart <= warm_commit;
        if (warm_commit) begin
          warm_entry <= pwdata;
          warm_active <= 1'b1;
        end
      end
      // A boot restart reloads the image for both harts: re-park hart1
      // alongside clearing the halted state so hart0 can release it again.
      if (boot_restart) hart1_release <= 1'b0;
      if (boot_restart) begin
        halted <= 1'b0;
        halted_hart0_q <= 1'b0;
        halted_hart1_q <= 1'b0;
        exit_code <= '0;
      end else if (warm_commit) begin
        halted <= 1'b0;
        halted_hart0_q <= 1'b0;
        halted_hart1_q <= 1'b0;
        exit_code <= '0;
        hart1_release <= 1'b0;
      end else if (any_commit && pwrite && (|pstrb) && paddr == 16'h1000) begin
        halted <= 1'b1;
        halted_hart0_q <= 1'b1;
        halted_hart1_q <= 1'b1;
      end
    end
  end
`ifdef FORMAL
  always_ff @(posedge clk) begin
    if (!rst) begin
      assert (halted_hart0_q == halted);
      assert (halted_hart1_q == halted);
    end
  end
`endif
endmodule : roco_apb_peripherals

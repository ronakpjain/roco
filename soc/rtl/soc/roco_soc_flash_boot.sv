/// @file roco_soc_flash_boot.sv
/// @brief Optional SPI flash cold-boot arbitration and APB register wrapper.
///
/// @details
/// Wraps `roco_flash_boot` and `roco_spi_flash` under `FLASH_ENABLE` so
/// `roco_soc` stays free of flash-boot policy and disabled-mode stubs.
/// When enabled, button 0 is sampled once when SDRAM initialization finishes
/// to decide whether to try the reserved OS slot or enter UART recovery
/// immediately. While the one-shot flash attempt owns the bootloader stream,
/// UART RX bytes are held off and loader TX acknowledgements are suppressed.
///
/// @note APB decode for the SPI flash window (`0x8000_0200`..`0x8000_020f`)
/// lives here alongside the controller so disabled builds tie `flash_mmio`
/// low without leaking address constants into `roco_soc`.
///
/// @see roco_soc
/// @see roco_flash_boot
/// @see roco_spi_flash

`default_nettype none

/// @brief Optional SPI flash cold-boot and MMIO integration block.
///
/// @details
/// With `FLASH_ENABLE` clear, all SPI outputs idle safely, `flash_owns_boot`
/// stays low, and `flash_mmio` stays low so APB accesses fall through to the
/// standard peripheral block.
module roco_soc_flash_boot #(
    /// Expose the SPI flash controller and try the OS slot on cold start.
    parameter bit FLASH_ENABLE = 1'b0,
    /// Skip image loading and boot directly from SDRAM.
    parameter bit BOOT_OVERRIDE = 1'b0
) (
  input logic clk,  ///< Core and peripheral clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  input logic button0,  ///< Recovery button 0; asserted skips flash boot.
  input logic sdram_ready,  ///< Synchronized SDRAM initialization done.
  /// @name APB4 slave port
  /// @{
  input logic psel,  ///< Peripheral select from APB bridge.
  input logic penable,  ///< APB access phase enable.
  input logic pwrite,  ///< Transfer is a write.
  input logic [15:0] paddr,  ///< Register offset.
  input logic [31:0] pwdata,  ///< Write data.
  input logic [3:0] pstrb,  ///< Write byte strobes.
  output logic flash_mmio,  ///< Offset targets the SPI flash register window.
  output logic pready,  ///< Flash APB access completed.
  output logic [31:0] prdata,  ///< Flash APB read data.
  /// @}
  /// @name Bootloader byte-stream interface
  /// @{
  input logic boot_rx_ready,  ///< Bootloader accepts the next stream byte.
  input logic boot_done,  ///< Bootloader verified and accepted an image.
  input logic boot_error,  ///< Bootloader rejected the stream.
  output logic flash_owns_boot,  ///< Flash reader owns the bootloader RX mux.
  output logic [7:0] flash_rx_data,  ///< Byte streamed from flash to loader.
  output logic flash_rx_valid,  ///< `flash_rx_data` is valid.
  output logic flash_restart,  ///< Reset the bootloader after a bad flash slot.
  output logic flash_suppress_tx,  ///< Mask UART TX replies during flash boot.
  /// @}
  /// @name SPI flash device pins
  /// @{
  output logic flash_sck,  ///< SPI serial clock.
  output logic flash_cs_n,  ///< SPI chip select, active low.
  output logic flash_mosi,  ///< SPI master-out serial data.
  input logic flash_miso  ///< SPI master-in serial data.
  /// @}
);

  if (FLASH_ENABLE) begin : g_flash
    logic decided, try_flash, flash_active, flash_complete;
    logic unused_flash_failed;
    logic boot_cs, boot_start, spi_done, spi_busy;
    logic [7:0] spi_tx, spi_rx;

    // Hold UART input until the one flash attempt has finished. Sampling
    // button 0 once at SDRAM ready prevents a later release from starting
    // flash in the middle of a UART upload or a running program.
    always_ff @(posedge clk or posedge rst) begin
      if (rst) begin
        decided <= 1'b0;
        try_flash <= 1'b0;
      end else if (!decided && sdram_ready) begin
        decided <= 1'b1;
        try_flash <= !button0 && !BOOT_OVERRIDE;
      end
    end

    assign flash_owns_boot = !BOOT_OVERRIDE &&
                             (!decided || (try_flash && !flash_complete) || flash_active);
    assign flash_mmio = paddr[15:4] == 12'h020;

    roco_flash_boot u_flash_boot (
        .clk(clk),
        .rst(rst),
        .enable(try_flash),
        .sdram_ready(sdram_ready),
        .spi_cs(boot_cs),
        .spi_start(boot_start),
        .spi_tx(spi_tx),
        .spi_rx(spi_rx),
        .spi_done(spi_done),
        .spi_busy(spi_busy),
        .boot_rx_data(flash_rx_data),
        .boot_rx_valid(flash_rx_valid),
        .boot_rx_ready(boot_rx_ready),
        .boot_done(boot_done),
        .boot_error(boot_error),
        .restart_boot(flash_restart),
        .tx_suppress(flash_suppress_tx),
        .active(flash_active),
        .failed(unused_flash_failed),
        .complete(flash_complete)
    );

    roco_spi_flash u_flash (
        .clk(clk),
        .rst(rst),
        .psel(psel && flash_mmio),
        .penable(penable),
        .pwrite(pwrite),
        .paddr(paddr),
        .pwdata(pwdata),
        .pstrb(pstrb),
        .pready(pready),
        .prdata(prdata),
        .boot_cs(boot_cs),
        .boot_start(boot_start),
        .boot_tx(spi_tx),
        .boot_rx(spi_rx),
        .boot_done(spi_done),
        .boot_busy(spi_busy),
        .spi_cs_n(flash_cs_n),
        .spi_sck(flash_sck),
        .spi_mosi(flash_mosi),
        .spi_miso(flash_miso)
    );
  end else begin : g_no_flash
    logic unused_inputs;
    assign unused_inputs = ^{
      clk, rst, button0, sdram_ready, psel, penable, pwrite, paddr, pwdata, pstrb,
      boot_rx_ready, boot_done, boot_error, flash_miso, BOOT_OVERRIDE
    };
    assign flash_sck = 1'b0;
    assign flash_cs_n = 1'b1;
    assign flash_mosi = 1'b0;
    assign flash_owns_boot = 1'b0;
    assign flash_suppress_tx = 1'b0;
    assign flash_restart = 1'b0;
    assign flash_rx_data = 8'd0;
    assign flash_rx_valid = 1'b0;
    assign flash_mmio = 1'b0;
    assign pready = 1'b0;
    assign prdata = 32'd0;
  end

endmodule : roco_soc_flash_boot

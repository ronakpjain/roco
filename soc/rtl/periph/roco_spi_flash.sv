/// @file roco_spi_flash.sv
/// @brief Mode-0 SPI byte engine and MMIO controller for a W25Q128 NOR.
///
/// @details
/// The controller exposes a small APB-style register window at page
/// offsets `0x0200`..`0x0208` plus a direct byte port used by the
/// cold-boot stream source. Both users share one mode-0 (CPOL=0,
/// CPHA=0) byte engine, so only one transaction can be active at a time.
///
/// Register map:
/// - `0x0200` read-only capability `0x5246_4c31` (`RFL1`).
/// - `0x0204` CS/status: bit0 selects the flash (active-high select,
///   driven low on `spi_cs_n`), bit1 reports the byte engine busy.
/// - `0x0208` TX/RX byte: a write with any asserted strobe starts one
///   byte transaction and takes the byte from the lowest asserted lane;
///   a read returns the most recently received byte in lane 0.
///
/// The direct port is intended for the cold-boot reader. It always takes
/// priority over an APB access; the SoC keeps the CPU in reset while the
/// cold-boot reader owns the flash. The controller never issues a flash
/// program or erase command by itself; it only shifts the bytes supplied
/// by its caller.
///
/// @note `CLK_DIV` is the number of core clocks in each SCK half-period.
/// At the 48 MHz core clock the default divides SCK to 6 MHz, below the
/// W25Q128 03h read limit of 50 MHz.
///
/// @see roco_flash_boot
/// @see uart_boot

`default_nettype none

// The byte engine and its APB wrapper are one integration unit. Keep them
// together so the peripheral can be added with a single new RTL file.
/* verilator lint_off DECLFILENAME */
/// @brief Mode-0 SPI byte shifter.
///
/// @details
/// `start` is accepted only while `busy` is low. `done` is a one-cycle
/// pulse with the received byte on `rx_data`; `busy` remains high for that
/// completion cycle and falls when the engine returns to idle. MOSI
/// changes on the falling SCK edge and MISO is sampled on the rising
/// edge, matching SPI mode 0.
module roco_spi_byte_ctrl #(
    /// Core clocks per SCK half-period.
    parameter int CLK_DIV = 4
) (
  input logic clk,  ///< Core clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  input logic start,  ///< Begin one byte transaction.
  input logic [7:0] tx_data,  ///< Byte to shift out, MSB first.
  output logic [7:0] rx_data,  ///< Byte shifted in, MSB first.
  output logic busy,  ///< Engine cannot accept `start`.
  output logic done,  ///< One-cycle completion pulse.
  output logic sck,  ///< SPI clock, idle low.
  output logic mosi,  ///< SPI data out.
  input logic miso  ///< SPI data in.
);

  localparam int HALF = (CLK_DIV < 1) ? 1 : CLK_DIV;

  typedef enum logic [2:0] {
    IDLE,
    SETUP,
    LEAD,
    TRAIL,
    FINISH
  } state_t;

  state_t state;
  logic [6:0] tx_shift;
  logic [7:0] rx_shift;
  logic [2:0] bit_idx;
  logic [15:0] div_cnt;
  logic sck_q, mosi_q, busy_q, done_q;

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      state <= IDLE;
      tx_shift <= '0;
      rx_shift <= '0;
      bit_idx <= '0;
      div_cnt <= '0;
      sck_q <= 1'b0;
      mosi_q <= 1'b0;
      busy_q <= 1'b0;
      done_q <= 1'b0;
    end else begin
      case (state)
        IDLE: begin
          sck_q <= 1'b0;
          mosi_q <= 1'b0;
          done_q <= 1'b0;
          busy_q <= 1'b0;
          if (start) begin
            tx_shift <= tx_data[6:0];
            rx_shift <= '0;
            bit_idx <= '0;
            div_cnt <= 16'(HALF - 1);
            mosi_q <= tx_data[7];
            busy_q <= 1'b1;
            state <= SETUP;
          end
        end
        SETUP: begin
          if (div_cnt == 16'd0) begin
            div_cnt <= 16'(HALF - 1);
            sck_q <= 1'b1;
            state <= LEAD;
          end else begin
            div_cnt <= div_cnt - 16'd1;
          end
        end
        LEAD: begin
          if (div_cnt == 16'd0) begin
            rx_shift <= {rx_shift[6:0], miso};
            div_cnt <= 16'(HALF - 1);
            sck_q <= 1'b0;
            if (bit_idx != 3'd7) begin
              tx_shift <= {tx_shift[5:0], 1'b0};
              mosi_q <= tx_shift[6];
            end
            state <= TRAIL;
          end else begin
            div_cnt <= div_cnt - 16'd1;
          end
        end
        TRAIL: begin
          if (div_cnt == 16'd0) begin
            div_cnt <= 16'(HALF - 1);
            if (bit_idx == 3'd7) begin
              done_q <= 1'b1;
              state <= FINISH;
            end else begin
              bit_idx <= bit_idx + 1'b1;
              sck_q <= 1'b1;
              state <= LEAD;
            end
          end else begin
            div_cnt <= div_cnt - 16'd1;
          end
        end
        FINISH: begin
          done_q <= 1'b0;
          busy_q <= 1'b0;
          sck_q <= 1'b0;
          mosi_q <= 1'b0;
          state <= IDLE;
        end
        default: state <= IDLE;
      endcase
    end
  end

  assign rx_data = rx_shift;
  assign busy = busy_q;
  assign done = done_q;
  assign sck = sck_q;
  assign mosi = mosi_q;

endmodule : roco_spi_byte_ctrl
/* verilator lint_on DECLFILENAME */

/// @brief APB-facing SPI flash controller.
///
/// @details
/// The APB and direct-boot ports share the byte engine. An APB register
/// write that needs the engine is held off through `pready` until the
/// engine is idle. A direct-boot request has priority, so the controller
/// must only be used by one owner at a time; the SoC holds the CPU in
/// reset while cold-boot reads are in progress.
module roco_spi_flash #(
    /// Core clocks per SCK half-period.
    parameter int CLK_DIV = 4
) (
  input logic clk,  ///< Core clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  /// @name APB4 slave port
  /// @{
  input logic psel,  ///< Register window selected.
  input logic penable,  ///< Access phase.
  input logic pwrite,  ///< Transfer is a write.
  input logic [15:0] paddr,  ///< Peripheral page offset.
  input logic [31:0] pwdata,  ///< Write data.
  input logic [3:0] pstrb,  ///< Write byte strobes.
  output logic pready,  ///< Access completed.
  output logic [31:0] prdata,  ///< Read data.
  /// @}
  /// @name Direct cold-boot byte port
  /// @{
  input logic boot_cs,  ///< Boot owner selects the flash.
  input logic boot_start,  ///< Begin one byte transaction.
  input logic [7:0] boot_tx,  ///< Byte to shift out.
  output logic [7:0] boot_rx,  ///< Byte shifted in.
  output logic boot_done,  ///< One-cycle completion pulse.
  output logic boot_busy,  ///< Byte engine busy.
  /// @}
  /// @name SPI pins
  /// @{
  output logic spi_cs_n,  ///< Flash chip select, active low.
  output logic spi_sck,  ///< Flash clock, mode 0, idle low.
  output logic spi_mosi,  ///< Flash data out.
  input logic spi_miso  ///< Flash data in.
  /// @}
);

  localparam logic [15:0] REG_CAP = 16'h0200;
  localparam logic [15:0] REG_CS = 16'h0204;
  localparam logic [15:0] REG_DATA = 16'h0208;
  localparam logic [31:0] CAP_MAGIC = 32'h5246_4c31;

  logic cs_sel;
  logic [7:0] rx_byte;
  logic engine_start, engine_busy, engine_done;
  logic [7:0] engine_tx, engine_rx;
  logic write_fire, apb_start, tx_write, cs_write, cs_eff;
  logic [7:0] strobe_byte;

  function automatic logic [7:0] pick_strobe_byte(input logic [31:0] data, input logic [3:0] strb);
    if (strb[0]) pick_strobe_byte = data[7:0];
    else if (strb[1]) pick_strobe_byte = data[15:8];
    else if (strb[2]) pick_strobe_byte = data[23:16];
    else if (strb[3]) pick_strobe_byte = data[31:24];
    else pick_strobe_byte = 8'h00;
  endfunction

  assign write_fire = psel && penable && pready && pwrite && (|pstrb);
  assign tx_write = psel && pwrite && (paddr == REG_DATA) && (|pstrb);
  assign cs_write = psel && pwrite && (paddr == REG_CS) && (|pstrb);
  assign strobe_byte = pick_strobe_byte(pwdata, pstrb);

  // The direct-boot reader owns the engine while its chip select is
  // asserted. Otherwise an APB data/control write waits for the engine.
  assign pready = !((tx_write || cs_write) && (engine_busy || boot_cs));
  assign apb_start = write_fire && (paddr == REG_DATA) && (|pstrb) &&
                     cs_sel && !boot_cs && !engine_busy;
  assign engine_start = !engine_busy && (boot_start || apb_start);
  assign engine_tx = boot_start ? boot_tx : strobe_byte;
  assign cs_eff = boot_cs | cs_sel;
  assign spi_cs_n = ~cs_eff;
  assign boot_rx = engine_rx;
  assign boot_done = engine_done;
  assign boot_busy = engine_busy;

  roco_spi_byte_ctrl #(
      .CLK_DIV(CLK_DIV)
  ) u_byte (
      .clk(clk),
      .rst(rst),
      .start(engine_start),
      .tx_data(engine_tx),
      .rx_data(engine_rx),
      .busy(engine_busy),
      .done(engine_done),
      .sck(spi_sck),
      .mosi(spi_mosi),
      .miso(spi_miso)
  );

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      cs_sel <= 1'b0;
      rx_byte <= 8'h00;
    end else begin
      if (write_fire && (paddr == REG_CS) && (|pstrb)) begin
        cs_sel <= strobe_byte[0];
      end
      if (engine_done) begin
        rx_byte <= engine_rx;
      end
    end
  end

  always_comb begin
    case (paddr)
      REG_CAP: prdata = CAP_MAGIC;
      REG_CS: prdata = {30'd0, engine_busy, cs_eff};
      REG_DATA: prdata = {24'd0, rx_byte};
      default: prdata = '0;
    endcase
  end

endmodule : roco_spi_flash

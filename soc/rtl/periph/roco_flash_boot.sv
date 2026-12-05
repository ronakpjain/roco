/// @file roco_flash_boot.sv
/// @brief Cold-boot ROCO packet source read from the W25Q128.
///
/// @details
/// After reset, when enabled and after the SDRAM controller has finished
/// initialisation, the reader issues exactly one W25Q128 `0x03` read
/// command at `FLASH_BASE` (the reserved OS offset `0x00f0_0000`). It
/// buffers and validates the 16-byte ROCO header, then forwards that
/// exact header and the declared payload to the existing `uart_boot`
/// parser through its ready/valid receive stream. No flash program or
/// erase command is ever generated, and the low FPGA configuration
/// region below `FLASH_BASE` is never addressed.
///
/// The loader's CRC and SDRAM pacing remain the sole authority for image
/// acceptance: this module only checks the magic, length, base and the
/// flash-window bounds early enough to avoid streaming an impossible
/// packet. If the header is erased or malformed, the declared length is
/// outside the last MiB, or `uart_boot` reports an error, the reader
/// aborts, pulses `restart_boot`, and releases the receive path so the
/// normal UART loader can recover.
///
/// @note The SoC must gate the `uart_boot` transmit byte with
/// `tx_suppress` so a flash attempt never emits `K` or `E` on the UART.
/// `restart_boot` must be ORed with the normal boot-restart strobe.
///
/// @see roco_spi_flash
/// @see uart_boot

`default_nettype none

/// @brief Bounded cold-boot packet reader.
///
/// @details
/// One attempt is made after reset. `complete` remains asserted after
/// success or failure; `failed` distinguishes an aborted attempt.
module roco_flash_boot #(
    /// Maximum accepted payload length.
    parameter int MAX_PAYLOAD = 32'h0008_0000,
    /// Reserved OS image offset in the W25Q128.
    parameter logic [23:0] FLASH_BASE = 24'hf0_0000
) (
  input logic clk,  ///< Core clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  input logic enable,  ///< Allow the one cold-boot attempt.
  input logic sdram_ready,  ///< SDRAM controller initialisation complete.
  /// @name Direct SPI byte engine
  /// @{
  output logic spi_cs,  ///< Flash select, active high.
  output logic spi_start,  ///< Begin one byte transaction.
  output logic [7:0] spi_tx,  ///< Byte to shift out.
  input logic [7:0] spi_rx,  ///< Byte shifted in.
  input logic spi_done,  ///< Byte transaction completed.
  input logic spi_busy,  ///< Byte engine busy.
  /// @}
  /// @name uart_boot receive stream
  /// @{
  output logic [7:0] boot_rx_data,  ///< Byte for the loader.
  output logic boot_rx_valid,  ///< Byte is valid.
  input logic boot_rx_ready,  ///< Loader accepted the byte.
  /// @}
  /// @name Loader status and recovery
  /// @{
  input logic boot_done,  ///< Loader verified the image.
  input logic boot_error,  ///< Loader rejected the image.
  output logic restart_boot,  ///< One-cycle loader restart pulse.
  output logic tx_suppress,  ///< Gate the loader's UART acknowledgement.
  output logic active,  ///< Flash attempt owns the boot stream.
  output logic failed,  ///< Attempt was abandoned.
  output logic complete  ///< Attempt finished (success or failure).
  /// @}
);

  localparam logic [31:0] IMAGE_BASE = 32'h1000_0000;
  localparam logic [32:0] FLASH_LIMIT = 33'h0100_0000;
  localparam logic [7:0] CMD_READ = 8'h03;

  typedef enum logic [3:0] {
    S_IDLE,
    S_CS_SETUP,
    S_ISSUE,
    S_WAIT_BYTE,
    S_HDR_CHECK,
    S_FEED_HEADER,
    S_PAYLOAD_ISSUE,
    S_PAYLOAD_FEED,
    S_WAIT_RESULT,
    S_ABORT,
    S_DONE
  } state_t;

  typedef enum logic [1:0] {
    P_CMD,
    P_ADDR,
    P_HDR,
    P_PAYLOAD
  } phase_t;

  state_t state;
  phase_t phase;
  logic [7:0] hdr_data[0:15];
  logic [1:0] addr_idx;
  logic [3:0] hdr_idx;
  logic [3:0] feed_idx;
  logic [31:0] payload_left;
  logic [7:0] payload_byte;
  logic [31:0] header_base, header_len;
  logic [32:0] flash_end;
  logic header_ok;
  logic tried, failed_q, complete_q, restart_q;
  logic spi_cs_q;
  integer i;

  assign flash_end = 33'(FLASH_BASE) + 33'd16 + {1'b0, header_len};

  always_comb begin
    header_base = {hdr_data[7], hdr_data[6], hdr_data[5], hdr_data[4]};
    header_len = {hdr_data[11], hdr_data[10], hdr_data[9], hdr_data[8]};
    header_ok = (hdr_data[0] == 8'h52) && (hdr_data[1] == 8'h4f) &&
                (hdr_data[2] == 8'h43) && (hdr_data[3] == 8'h4f) &&
                (header_len != 32'd0) &&
                (header_len <= 32'(MAX_PAYLOAD)) &&
                (header_base == IMAGE_BASE) &&
                (flash_end <= FLASH_LIMIT);
  end

  always_comb begin
    spi_tx = 8'h00;
    case (phase)
      P_CMD: spi_tx = CMD_READ;
      P_ADDR: begin
        case (addr_idx)
          2'd2: spi_tx = FLASH_BASE[23:16];
          2'd1: spi_tx = FLASH_BASE[15:8];
          default: spi_tx = FLASH_BASE[7:0];
        endcase
      end
      default: spi_tx = 8'h00;
    endcase
  end

  // The loader's transmit byte must be discarded while a flash attempt
  // owns the receiver, including the abort cycle that restarts it.
  assign tx_suppress = ((state != S_IDLE) && (state != S_DONE)) || restart_q;
  assign active = ((state != S_IDLE) && (state != S_DONE)) || restart_q;
  assign failed = failed_q;
  assign complete = complete_q;
  assign restart_boot = restart_q;
  assign spi_cs = spi_cs_q;
  assign spi_start = (state == S_ISSUE) && !spi_busy;

  always_comb begin
    boot_rx_data = 8'h00;
    if (state == S_FEED_HEADER) boot_rx_data = hdr_data[feed_idx];
    else if (state == S_PAYLOAD_FEED) boot_rx_data = payload_byte;
  end

  assign boot_rx_valid = (state == S_FEED_HEADER) || (state == S_PAYLOAD_FEED);

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      state <= S_IDLE;
      phase <= P_CMD;
      addr_idx <= '0;
      hdr_idx <= '0;
      feed_idx <= '0;
      payload_left <= '0;
      payload_byte <= '0;
      failed_q <= 1'b0;
      complete_q <= 1'b0;
      restart_q <= 1'b0;
      spi_cs_q <= 1'b0;
      tried <= 1'b0;
      for (i = 0; i < 16; i = i + 1) begin
        hdr_data[i] <= 8'h00;
      end
    end else begin
      restart_q <= 1'b0;
      spi_cs_q <= (state == S_CS_SETUP) || (state == S_ISSUE) ||
                  (state == S_WAIT_BYTE) || (state == S_HDR_CHECK) ||
                  (state == S_FEED_HEADER) || (state == S_PAYLOAD_ISSUE) ||
                  (state == S_PAYLOAD_FEED);
      if ((state != S_IDLE) && (state != S_DONE) && (state != S_ABORT) && boot_error) begin
        failed_q <= 1'b1;
        state <= S_ABORT;
      end else begin
        case (state)
          S_IDLE: begin
            if (!tried && enable && sdram_ready) begin
              tried <= 1'b1;
              phase <= P_CMD;
              addr_idx <= 2'd2;
              hdr_idx <= '0;
              feed_idx <= '0;
              payload_left <= '0;
              state <= S_CS_SETUP;
            end
          end
          S_CS_SETUP: state <= S_ISSUE;
          S_ISSUE: begin
            if (!spi_busy) state <= S_WAIT_BYTE;
          end
          S_WAIT_BYTE: begin
            if (spi_done) begin
              case (phase)
                P_CMD: begin
                  phase <= P_ADDR;
                  addr_idx <= 2'd2;
                  state <= S_ISSUE;
                end
                P_ADDR: begin
                  if (addr_idx == 2'd0) begin
                    phase <= P_HDR;
                    hdr_idx <= '0;
                  end else begin
                    addr_idx <= addr_idx - 1'b1;
                  end
                  state <= S_ISSUE;
                end
                P_HDR: begin
                  hdr_data[hdr_idx] <= spi_rx;
                  if (hdr_idx == 4'd15) state <= S_HDR_CHECK;
                  else begin
                    hdr_idx <= hdr_idx + 1'b1;
                    state <= S_ISSUE;
                  end
                end
                default: begin
                  payload_byte <= spi_rx;
                  state <= S_PAYLOAD_FEED;
                end
              endcase
            end
          end
          S_HDR_CHECK: begin
            if (header_ok) begin
              payload_left <= header_len;
              feed_idx <= '0;
              state <= S_FEED_HEADER;
            end else begin
              failed_q <= 1'b1;
              state <= S_ABORT;
            end
          end
          S_FEED_HEADER: begin
            if (boot_rx_ready) begin
              if (feed_idx == 4'd15) state <= S_PAYLOAD_ISSUE;
              else feed_idx <= feed_idx + 1'b1;
            end
          end
          S_PAYLOAD_ISSUE: begin
            if (payload_left == 32'd0) state <= S_WAIT_RESULT;
            else begin
              phase <= P_PAYLOAD;
              state <= S_ISSUE;
            end
          end
          S_PAYLOAD_FEED: begin
            if (boot_rx_ready) begin
              if (payload_left == 32'd1) begin
                payload_left <= '0;
                state <= S_WAIT_RESULT;
              end else begin
                payload_left <= payload_left - 32'd1;
                state <= S_PAYLOAD_ISSUE;
              end
            end
          end
          S_WAIT_RESULT: begin
            if (boot_done) begin
              complete_q <= 1'b1;
              state <= S_DONE;
            end
          end
          S_ABORT: begin
            restart_q <= 1'b1;
            complete_q <= 1'b1;
            state <= S_DONE;
          end
          S_DONE: begin
            restart_q <= 1'b0;
          end
          default: state <= S_IDLE;
        endcase
      end
    end
  end

endmodule : roco_flash_boot

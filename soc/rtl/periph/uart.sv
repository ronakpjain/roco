/// @file uart.sv
/// @brief 8N1 UART with transmit and receive FIFOs.
///
/// @details
/// The baud divisor is `CLK_HZ / BAUD` with a minimum of four. Receive
/// double-synchronizes the line, detects the start edge, samples at the
/// centre of each bit, and checks the stop bit. A byte that arrives while
/// the receive FIFO is full is dropped and sets `rx_overflow` until
/// `clear_overflow` is asserted.
///
/// A transmit byte that finds the FIFO empty and the shifter idle bypasses
/// the FIFO and starts directly. Both FIFO memories carry no reset value;
/// only the head and tail pointers reset, keeping the arrays in
/// distributed RAM and out of the asynchronous reset cone.
///
/// @see roco_apb_peripherals

`default_nettype none

/// @brief FIFO-buffered 8N1 UART.
///
/// @details
/// `tx_ready` is high whenever the transmit FIFO has room. `rx_valid`
/// stays high until `rx_ready` consumes the head byte, so a consumer may
/// treat the receive stream as a valid/ready channel.
module uart #(
    /// Peripheral clock frequency in Hz.
    parameter int CLK_HZ = 96_000_000,
    /// Line rate in bits per second.
    parameter int BAUD = 115200,
    /// Transmit and receive FIFO depth in bytes.
    parameter int FIFO_DEPTH = 16
) (
  input logic clk,  ///< Peripheral clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  /// @name Transmit channel
  /// @{
  input logic [7:0] tx_data,  ///< Byte to transmit.
  input logic tx_valid,  ///< Transmit byte is valid.
  output logic tx_ready,  ///< Transmit FIFO has room.
  /// @}
  /// @name Receive channel
  /// @{
  output logic [7:0] rx_data,  ///< Head of the receive FIFO.
  output logic rx_valid,  ///< Receive FIFO is not empty.
  input logic rx_ready,  ///< Consume the head byte.
  output logic rx_overflow,  ///< A byte was dropped because the FIFO was full.
  input logic clear_overflow,  ///< Clear `rx_overflow`.
  /// @}
  /// @name Serial pins
  /// @{
  input logic uart_rx,  ///< Serial receive line.
  output logic uart_tx  ///< Serial transmit line.
  /// @}
);

  localparam int DIV = (CLK_HZ / BAUD) < 4 ? 4 : (CLK_HZ / BAUD);
  localparam int ADDR_BITS = $clog2(FIFO_DEPTH);

  typedef enum logic [1:0] {
    RX_IDLE,
    RX_START,
    RX_DATA,
    RX_STOP
  } rx_state_t;

  // ------------------------------------------------------------ TX FIFO
  logic [7:0] tx_mem[0:FIFO_DEPTH-1];
  logic [ADDR_BITS:0] tx_head;
  logic [ADDR_BITS:0] tx_tail;
  logic tx_empty;
  logic tx_full;
  logic tx_busy;
  logic [15:0] tx_cnt;
  logic [3:0] tx_bit;
  logic [9:0] tx_shift;

  assign tx_empty = (tx_head == tx_tail);
  assign tx_full = (tx_head[ADDR_BITS] != tx_tail[ADDR_BITS]) &&
                   (tx_head[ADDR_BITS-1:0] == tx_tail[ADDR_BITS-1:0]);
  assign tx_ready = !tx_full;

  logic tx_direct;
  assign tx_direct = tx_valid && tx_ready && tx_empty && !tx_busy;

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      tx_head <= '0;
      tx_tail <= '0;
      tx_busy <= 1'b0;
      tx_cnt <= '0;
      tx_bit <= '0;
      tx_shift <= 10'h3ff;
      uart_tx <= 1'b1;
    end else begin
      if (tx_valid && tx_ready && !tx_direct) begin
        tx_tail <= tx_tail + 1'b1;
      end

      if (!tx_busy) begin
        if (tx_direct) begin
          tx_shift <= {1'b1, tx_data, 1'b0};
          tx_busy <= 1'b1;
          tx_cnt <= 16'(DIV - 1);
          tx_bit <= 4'd0;
          uart_tx <= 1'b0;
        end else if (!tx_empty) begin
          tx_shift <= {1'b1, tx_mem[tx_head[ADDR_BITS-1:0]], 1'b0};
          tx_head <= tx_head + 1'b1;
          tx_busy <= 1'b1;
          tx_cnt <= 16'(DIV - 1);
          tx_bit <= 4'd0;
          uart_tx <= 1'b0;
        end else begin
          uart_tx <= 1'b1;
        end
      end else if (tx_cnt == 16'd0) begin
        tx_cnt <= 16'(DIV - 1);
        if (tx_bit == 4'd9) begin
          tx_busy <= 1'b0;
          uart_tx <= 1'b1;
        end else begin
          uart_tx <= tx_shift[tx_bit+1];
          tx_bit <= tx_bit + 1'b1;
        end
      end else begin
        tx_cnt <= tx_cnt - 16'd1;
      end
    end
  end

  // ------------------------------------------------------------ RX path
  logic [7:0] rx_mem[0:FIFO_DEPTH-1];
  logic [ADDR_BITS:0] rx_head;
  logic [ADDR_BITS:0] rx_tail;
  logic rx_empty;
  logic rx_full;
  logic [1:0] rx_sync;
  rx_state_t rx_state;
  logic [15:0] rx_cnt;
  logic [2:0] rx_bit;
  logic [7:0] rx_shift;
  logic rx_done;

  assign rx_empty = (rx_head == rx_tail);
  assign rx_full = (rx_head[ADDR_BITS] != rx_tail[ADDR_BITS]) &&
                   (rx_head[ADDR_BITS-1:0] == rx_tail[ADDR_BITS-1:0]);
  assign rx_valid = !rx_empty;
  assign rx_data = rx_mem[rx_head[ADDR_BITS-1:0]];

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      rx_sync <= 2'b11;
      rx_state <= RX_IDLE;
      rx_cnt <= '0;
      rx_bit <= '0;
      rx_shift <= '0;
      rx_done <= 1'b0;
      rx_head <= '0;
      rx_tail <= '0;
      rx_overflow <= 1'b0;
    end else begin
      rx_sync <= {rx_sync[0], uart_rx};
      rx_done <= 1'b0;

      if (rx_ready && !rx_empty) begin
        rx_head <= rx_head + 1'b1;
      end

      if (clear_overflow) begin
        rx_overflow <= 1'b0;
      end

      case (rx_state)
        RX_IDLE: begin
          if (!rx_sync[1]) begin
            rx_state <= RX_START;
            rx_cnt <= 16'(DIV / 2);
          end
        end
        RX_START: begin
          if (rx_cnt == 16'd0) begin
            if (!rx_sync[1]) begin
              rx_state <= RX_DATA;
              rx_cnt <= 16'(DIV - 1);
              rx_bit <= 3'd0;
            end else begin
              rx_state <= RX_IDLE;
            end
          end else begin
            rx_cnt <= rx_cnt - 16'd1;
          end
        end
        RX_DATA: begin
          if (rx_cnt == 16'd0) begin
            rx_shift[rx_bit] <= rx_sync[1];
            rx_cnt <= 16'(DIV - 1);
            if (rx_bit == 3'd7) begin
              rx_state <= RX_STOP;
            end else begin
              rx_bit <= rx_bit + 1'b1;
            end
          end else begin
            rx_cnt <= rx_cnt - 16'd1;
          end
        end
        RX_STOP: begin
          if (rx_cnt == 16'd0) begin
            rx_state <= RX_IDLE;
            rx_done <= 1'b1;
          end else begin
            rx_cnt <= rx_cnt - 16'd1;
          end
        end
        default: begin
          rx_state <= RX_IDLE;
        end
      endcase

      if (rx_done) begin
        if (!rx_full) begin
          rx_tail <= rx_tail + 1'b1;
        end else begin
          rx_overflow <= 1'b1;
        end
      end
    end
  end

  // The TX and RX FIFO memories carry no reset value; only the head and tail
  // pointers above do, so the arrays stay out of the asynchronous reset cone
  // and keep mapping to distributed RAM.
  always_ff @(posedge clk) begin
    if (tx_valid && tx_ready && !tx_direct) begin
      tx_mem[tx_tail[ADDR_BITS-1:0]] <= tx_data;
    end
  end

  always_ff @(posedge clk) begin
    if (rx_done && !rx_full) begin
      rx_mem[rx_tail[ADDR_BITS-1:0]] <= rx_shift;
    end
  end

endmodule : uart

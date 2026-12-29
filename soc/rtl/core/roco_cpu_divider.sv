/// @file roco_cpu_divider.sv
/// @brief Decoupled iterative divider for the M extension.
///
/// @details
/// The execute stage starts the divide and moves on; the core scoreboard
/// holds only an instruction that needs the pending destination register.
/// Up to sixteen two-bit quotient digits use parallel subtracts against
/// registered divisor multiples. Magnitude setup and final sign
/// correction each take a cycle, so independent instructions continue to
/// issue while the divider runs.
///
/// The start cycle only latches the raw operands, which keeps the operand
/// forwarding path free of the magnitude negation. The sign fixup and the
/// final quotient and remainder are registered before `done` is asserted,
/// so the result does not depend on later execute-stage contents.
///
/// @note The sign-correction result is visible for one cycle with `done`;
/// `busy` stays high on that cycle so the core cannot restart the unit
/// before the result is consumed.
///
/// @see roco_cpu_ex_stage

`default_nettype none
`include "roco_cpu_defs.svh"

/// @brief Iterative radix-four RV32M divide and remainder unit.
///
/// @details
/// `op` selects DIV, DIVU, REM, or REMU using the `RV32_MD_*` encodings.
/// Division by zero returns all ones for the quotient and the dividend for
/// the remainder, matching the RISC-V specification.
module roco_cpu_divider (
  input logic clk,  ///< Core clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  input logic halt,  ///< Freeze the state machine; the result holds.
  /// @name Execute-stage operands
  /// @{
  input logic [2:0] op,  ///< `RV32_MD_*` operation selector.
  input logic [31:0] a,  ///< Dividend, latched on `start`.
  input logic [31:0] b,  ///< Divisor, latched on `start`.
  /// @}
  input logic start,  ///< Pulse: latch operands and begin a divide.
  /// @name Status and result
  /// @{
  output logic busy,  ///< Operation in progress or result pending.
  output logic done,  ///< One-cycle pulse with `div_result` valid.
  output logic [31:0] div_result  ///< Registered quotient or remainder.
  /// @}
);

  localparam int CHUNK_BITS = 2;
  localparam int CHUNKS = 32 / CHUNK_BITS;
  localparam logic [4:0] FIRST_CHUNK = 5'(CHUNKS);
  localparam logic [4:0] LAST_CHUNK = 5'd1;

  logic fsm_busy;
  logic loading, preparing, finishing;
  logic done_q;
  logic [4:0] div_chunks;

  logic [31:0] start_a;
  logic [31:0] start_b;
  logic [2:0] start_op;

  logic op_signed_a;
  logic op_signed_b;
  logic mag_neg_a;
  logic mag_neg_b;
  logic [31:0] mag_a;
  logic [31:0] mag_b;
  logic mag_neg;
  logic is_rem;
  logic is_zero;

  logic [31:0] div_dividend;
  logic [31:0] div_divisor;
  logic [33:0] div_triple;
  logic [31:0] div_quot;
  logic [31:0] div_rem;
  logic [31:0] div_result_q;
  logic div_is_rem;
  logic div_sign;
  logic div_a_neg;
  logic div_by_zero;

  logic [33:0] digit_dividend;
  logic [34:0] digit_diff1, digit_diff2, digit_diff3;
  logic unused_digit_high_bits;
  assign unused_digit_high_bits = ^{digit_diff1[33:32], digit_diff2[33:32], digit_diff3[33:32]};
  logic [1:0] quotient_digit;
  logic [31:0] remainder_next;
  logic [31:0] quotient_next;
  logic [31:0] result_mag;
  logic result_neg;
  logic [31:0] div_final;

  // ------------------------------------------------ Sign fixup in a cycle
  // The magnitudes are computed from the latched operands, so the
  // forwarding path in the start cycle stays flop to flop.
  assign op_signed_a = (start_op == `RV32_MD_DIV) || (start_op == `RV32_MD_REM);
  assign op_signed_b = op_signed_a;
  assign mag_neg_a = op_signed_a && start_a[31];
  assign mag_neg_b = op_signed_b && start_b[31];
  assign mag_a = mag_neg_a ? -start_a : start_a;
  assign mag_b = mag_neg_b ? -start_b : start_b;
  assign mag_neg = mag_neg_a ^ mag_neg_b;
  assign is_rem = (start_op == `RV32_MD_REM) || (start_op == `RV32_MD_REMU);
  assign is_zero = (mag_b == 32'd0);

  // -------------------------------------------------------------- Divide
  // Choose the largest digit whose subtraction has no borrow. All three
  // subtracts start at registers; no digit depends on another subtract.
  assign digit_dividend = {div_rem[31:0], div_dividend[31:30]};
  assign digit_diff1 = {1'b0, digit_dividend} - {3'b0, div_divisor};
  assign digit_diff2 = {1'b0, digit_dividend} - {2'b0, div_divisor, 1'b0};
  assign digit_diff3 = {1'b0, digit_dividend} - {1'b0, div_triple};
  always_comb begin
    quotient_digit = 2'b00;
    remainder_next = digit_dividend[31:0];
    if (!digit_diff3[34]) begin
      quotient_digit = 2'b11;
      remainder_next = digit_diff3[31:0];
    end else if (!digit_diff2[34]) begin
      quotient_digit = 2'b10;
      remainder_next = digit_diff2[31:0];
    end else if (!digit_diff1[34]) begin
      quotient_digit = 2'b01;
      remainder_next = digit_diff1[31:0];
    end
  end
  assign quotient_next = {div_quot[29:0], quotient_digit};

  // Completion uses the registered last digit, keeping sign correction
  // out of the restoring-division feedback path.
  // Only one result is consumed. Share its negator and keep the original
  // dividend in the input latch until completion for REM by zero.
  assign result_mag = div_is_rem ? div_rem : div_quot;
  assign result_neg = div_is_rem ? div_a_neg : div_sign;
  assign div_final = div_by_zero ? (div_is_rem ? start_a : 32'hffff_ffff) :
                     result_neg ? -result_mag : result_mag;

  assign busy = fsm_busy || done_q;
  assign done = done_q;
  assign div_result = div_result_q;

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      fsm_busy <= 1'b0;
      loading <= 1'b0;
      preparing <= 1'b0;
      finishing <= 1'b0;
      done_q <= 1'b0;
      div_chunks <= '0;
      start_a <= '0;
      start_b <= '0;
      start_op <= `RV32_MD_DIV;
      div_dividend <= '0;
      div_divisor <= '0;
      div_triple <= '0;
      div_quot <= '0;
      div_rem <= '0;
      div_result_q <= '0;
      div_is_rem <= 1'b0;
      div_sign <= 1'b0;
      div_a_neg <= 1'b0;
      div_by_zero <= 1'b0;
    end else if (!halt) begin
      done_q <= 1'b0;
      if (!fsm_busy) begin
        if (start) begin
          fsm_busy <= 1'b1;
          loading <= 1'b1;
          preparing <= 1'b0;
          finishing <= 1'b0;
          start_a <= a;
          start_b <= b;
          start_op <= op;
        end
      end else if (loading) begin
        loading <= 1'b0;
        preparing <= 1'b1;
        div_chunks <= FIRST_CHUNK;
        div_dividend <= mag_a;
        div_divisor <= mag_b;
        div_quot <= '0;
        div_rem <= '0;
        div_is_rem <= is_rem;
        div_sign <= mag_neg;
        div_a_neg <= mag_neg_a;
        div_by_zero <= is_zero;
      end else if (preparing) begin
        preparing <= 1'b0;
        div_triple <= {2'b0, div_divisor} + {1'b0, div_divisor, 1'b0};
        // A prefix smaller than the divisor produces only zero quotient
        // digits. Seed the remainder with that prefix and skip whole bytes.
        // Keep the comparisons off the iterative subtraction path.
        if (div_divisor == 32'd1) begin
          // Includes signed INT_MIN / -1; RV32 wraps to INT_MIN.
          div_quot <= div_dividend;
          finishing <= 1'b1;
        end else if (div_by_zero || div_dividend < div_divisor) begin
          div_rem <= div_dividend;
          finishing <= 1'b1;
        end else if ({8'b0, div_dividend[31:8]} < div_divisor) begin
          div_rem <= {8'b0, div_dividend[31:8]};
          div_dividend <= div_dividend << 24;
          div_chunks <= 5'd4;
        end else if ({16'b0, div_dividend[31:16]} < div_divisor) begin
          div_rem <= {16'b0, div_dividend[31:16]};
          div_dividend <= div_dividend << 16;
          div_chunks <= 5'd8;
        end else if ({24'b0, div_dividend[31:24]} < div_divisor) begin
          div_rem <= {24'b0, div_dividend[31:24]};
          div_dividend <= div_dividend << 8;
          div_chunks <= 5'd12;
        end
      end else if (finishing) begin
        finishing <= 1'b0;
        fsm_busy <= 1'b0;
        done_q <= 1'b1;
        div_result_q <= div_final;
      end else begin
        div_dividend <= div_dividend << CHUNK_BITS;
        div_quot <= quotient_next;
        div_rem <= remainder_next;
        if (div_chunks == LAST_CHUNK) finishing <= 1'b1;
        else div_chunks <= div_chunks - 1'b1;
      end
    end
  end

`ifdef ROCO_DIVIDER_FORMAL
  `include "checks/core/rv32m_divider.svh"
`endif
endmodule : roco_cpu_divider

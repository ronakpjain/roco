/// @file roco_cpu_redirect.sv
/// @brief Registered redirect address and enable for the fetch stage.
///
/// @details
/// EX resolves a redirect combinationally, but the payload and enable are
/// registered before they reach fetch. That one-cycle boundary keeps the
/// branch/trap selection out of the front-end hold cone and lets the pending
/// redirect cancel the one younger EX instruction.
///
/// The address is formed by an add of a registered base and offset.
/// Fall-through redirects add four instead; JALR targets have bit zero
/// masked after the sum. A MEM-side fence redirect clears the pending EX
/// redirect instead of adding another.
///
/// @see roco_cpu
/// @see roco_cpu_if_stage
/// @see roco_cpu_ex_stage

`default_nettype none

/// @brief Two-stage redirect pipeline.
///
/// @details
/// Only `ex_redirect_pc` and `ex_redirect_en` leave the block. The payload
/// registers have no reset value; the enable flop gates their visibility.
module roco_cpu_redirect (
  input logic clk,  ///< Core clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  input logic mem_redirect,  ///< MEM fence redirect wins this cycle.
  input logic ex_redirect_raw,  ///< EX resolved a redirect.
  input logic [31:0] redirect_base_raw,  ///< Redirect base from EX.
  input logic [31:0] redirect_offset_raw,  ///< Redirect offset from EX.
  input logic redirect_fallthrough_raw,  ///< Redirect to base + 4.
  input logic redirect_mask_raw,  ///< Clear bit zero of the sum.
  output logic ex_redirect_en,  ///< Registered redirect enable.
  output logic [31:0] ex_redirect_pc  ///< Registered redirect address.
);

  logic [31:0] redirect_base_q;
  logic [31:0] redirect_offset_q;
  logic redirect_fallthrough_q;
  logic redirect_mask_q;
  logic [31:0] redirect_sum;

  always_ff @(posedge clk) begin
    redirect_base_q <= redirect_base_raw;
    redirect_offset_q <= redirect_offset_raw;
    redirect_fallthrough_q <= redirect_fallthrough_raw;
    redirect_mask_q <= redirect_mask_raw;
  end

  roco_cpu_addsub u_redirect_add (
      .a(redirect_base_q),
      .b(redirect_fallthrough_q ? 32'd4 : redirect_offset_q),
      .subtract(1'b0),
      .result(redirect_sum)
  );

  assign ex_redirect_pc = {redirect_sum[31:1], redirect_sum[0] && !redirect_mask_q};

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      ex_redirect_en <= 1'b0;
    end else if (mem_redirect) begin
      ex_redirect_en <= 1'b0;
    end else begin
      ex_redirect_en <= ex_redirect_raw;
    end
  end

endmodule : roco_cpu_redirect

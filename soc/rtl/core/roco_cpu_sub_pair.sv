/// @file roco_cpu_sub_pair.sv
/// @brief Paired subtractors for branch-target prediction checks.
///
/// @details
/// Prediction validation needs both `a - b` and `a - b - 1`. Computing
/// them as two carry-select subtractors lets the second result share the
/// byte datapath and avoids a serial successor increment on the branch
/// resolution path.
///
/// @see roco_cpu_addsub
/// @see roco_cpu_ex_stage

`default_nettype none

/// @brief Two subtractors with a shared carry-select structure.
///
/// @details
/// `difference` is `a - b`; `predecessor` is `a - b - 1`. Both are
/// combinational.
module roco_cpu_sub_pair (
  input logic [31:0] a,  ///< Minuend.
  input logic [31:0] b,  ///< Subtrahend.
  output logic [31:0] difference,  ///< `a - b`.
  output logic [31:0] predecessor  ///< `a - b - 1`.
);
  roco_cpu_addsub u_difference (
      .a(a),
      .b(b),
      .subtract(1'b1),
      .result(difference)
  );
  roco_cpu_addsub #(
      .INITIAL_CARRY(0)
  ) u_predecessor (
      .a(a),
      .b(b),
      .subtract(1'b1),
      .result(predecessor)
  );
endmodule : roco_cpu_sub_pair

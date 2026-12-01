/// @file roco_cpu_vec_reduce.sv
/// @brief Vector reduction tree.
///
/// @details
/// Builds an SEW-specific carry-save tree for the reduction forms. All
/// arithmetic is modulo the selected element width, so unused high bits
/// never enter the tree. The tree is combinational and designed to fit a
/// single EX cycle; the formal checks in `formal/vector_regs_contract.sv`
/// and the `ROCO_VECTOR_REDUCE_FORMAL` assertions verify that every
/// compression level conserves the partial sum.
///
/// @see roco_cpu_vec_execute

`default_nettype none

/// @brief Carry-save reduction tree for e8, e16 and e32 lanes.
///
/// @details
/// The seed is inserted as one additional term. A three-to-two compressor
/// reduces the lane values in six levels; the final two terms are added
/// in the selected width. The reduction is only meaningful when `vl`
/// elements are active; inactive lanes contribute zero.
module roco_cpu_vec_reduce (
  input logic [127:0] source,  ///< Register bytes to reduce.
  input logic [31:0] seed,  ///< Initial scalar value (vs1[31:0]).
  input logic [4:0] vl,  ///< Number of active elements, 0..16.
  input logic [2:0] sew,  ///< Selected element width: 0=e8, 1=e16, 2=e32.
  output logic [31:0] result  ///< Reduction result, zero-extended.
);
  function automatic integer term_count(input integer initial_count, input integer level);
    integer count;
    count = initial_count;
    for (integer k = 0; k < level; k = k + 1) count = 2 * (count / 3) + count % 3;
    term_count = count;
  endfunction

  logic [31:0] sums[0:2];
  for (genvar size = 0; size < 3; size = size + 1) begin : g_size
    localparam integer WIDTH = 8 << size;
    localparam integer LANES = 128 / WIDTH;
    logic [WIDTH-1:0] terms[0:6][0:LANES];
    for (genvar lane = 0; lane < LANES; lane = lane + 1) begin : g_lane
      assign terms[0][lane] = (5'(lane) < vl) ? source[WIDTH*lane+:WIDTH] : '0;
`ifdef ROCO_VECTOR_REDUCE_FORMAL
      always @* assert (terms[0][lane] == ((vl > 5'(lane)) ? source[WIDTH*lane+:WIDTH] : '0));
`endif
    end
    assign terms[0][LANES] = seed[WIDTH-1:0];
    for (genvar level = 0; level < 6; level = level + 1) begin : g_level
      localparam integer INPUTS  = term_count(LANES + 1, level);
      localparam integer GROUPS  = INPUTS / 3;
      localparam integer OUTPUTS = 2 * GROUPS + INPUTS % 3;
      for (genvar g = 0; g < GROUPS; g = g + 1) begin : g_compress
        logic [WIDTH-1:0] a;
        logic [WIDTH-1:0] b;
        logic [WIDTH-1:0] c;
        assign a = terms[level][3*g];
        assign b = terms[level][3*g+1];
        assign c = terms[level][3*g+2];
        assign terms[level+1][2*g] = a ^ b ^ c;
        assign terms[level+1][2*g+1] = ((a & b) | (a & c) | (b & c)) << 1;
`ifdef ROCO_VECTOR_REDUCE_FORMAL
        // Each CSA group conserves the total modulo SEW. With the
        // ungrouped terms preserved, this telescopes across all levels.
        always @*
          assert ((terms[level+1][2*g] + terms[level+1][2*g+1]) ==
                          (terms[level][3*g] + terms[level][3*g+1] + terms[level][3*g+2]));
`endif
      end
      for (genvar k = 0; k < INPUTS % 3; k = k + 1) begin : g_remainder
        assign terms[level+1][2*GROUPS+k] = terms[level][3*GROUPS+k];
`ifdef ROCO_VECTOR_REDUCE_FORMAL
        always @* assert (terms[level+1][2*GROUPS+k] == terms[level][3*GROUPS+k]);
`endif
      end
      for (genvar k = OUTPUTS; k < LANES + 1; k = k + 1) begin : g_unused
        assign terms[level+1][k] = '0;
      end
    end
    logic [WIDTH-1:0] sum;
    assign sum = terms[6][0] + terms[6][1];
    assign sums[size] = 32'(sum);
`ifdef ROCO_VECTOR_REDUCE_FORMAL
    always @* begin
      assert (terms[0][LANES] == seed[WIDTH-1:0]);
      assert (term_count(LANES + 1, 6) == 2);
      if (sew == 3'(size)) assert (result == 32'(WIDTH'(terms[6][0] + terms[6][1])));
    end
`endif
  end
  assign result = (sew == 3'd0) ? sums[0] : (sew == 3'd1) ? sums[1] : sums[2];
endmodule : roco_cpu_vec_reduce

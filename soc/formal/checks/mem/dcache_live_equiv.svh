// FORMAL-only shadow of the pre-retiming read_live_q flop.
//
// Production registers the three candidate liveness bits and a one-hot
// selector independently, then reconstitutes read_live_q with a masked OR.
// This shadow samples the original muxed value with the original
// asynchronous reset, so the equivalence assertion covers the reset cycle
// and every post-reset cycle.
logic f_read_live_shadow_q;
always_ff @(posedge clk or posedge rst) begin
  if (rst) f_read_live_shadow_q <= 1'b0;
  else f_read_live_shadow_q <= lu_valid ? ex_line_live : (demand ? cm_line_live : luq_line_live);
end

// The selectors are loaded one-hot on every non-reset edge. Track that one
// edge has happened so the reset value (all zero) is not reported as a hold.
logic f_selector_valid_q;
always_ff @(posedge clk or posedge rst) begin
  if (rst) f_selector_valid_q <= 1'b0;
  else f_selector_valid_q <= 1'b1;
end

always_ff @(posedge clk) begin
  assert (read_live_q == f_read_live_shadow_q);
  if (!rst && f_selector_valid_q) begin
    // Exactly one selector is driven, so no cycle can hold a stale candidate.
    assert (sel_lu_q || sel_cm_q || sel_luq_q);
    assert (!(sel_lu_q && sel_cm_q));
    assert (!(sel_lu_q && sel_luq_q));
    assert (!(sel_cm_q && sel_luq_q));
  end
end

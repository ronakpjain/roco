`include "axi4_defs.svh"
`default_nettype none

// Same single-step clock/reset contract as the integrated memory checker.
// AW and W are independent. Neither sink is required to make progress.
module axi_cdc_contract (
  input logic clk
);
  (* anyseq *) logic rst, aw_ready, w_ready;
  (* anyseq *) axi4_aw_t aw;
  (* anyseq *) axi4_w_t w;
  axi4_aw_t out_aw, saved_aw;
  axi4_w_t out_w, saved_w;
  logic take_aw, take_w, aw_waiting, w_waiting;
  initial assume (rst);

  axi_cdc_bridge dut (
      .clk_s(clk),
      .clk_f(clk),
      .rst_s(rst),
      .rst_f(rst),
      .s_aw(aw),
      .s_aw_ready(take_aw),
      .s_w(w),
      .s_w_ready(take_w),
      .m_aw(out_aw),
      .m_aw_ready(aw_ready),
      .m_w(out_w),
      .m_w_ready(w_ready),
      .s_ar('0),
      .s_r_ready(1'b1),
      .s_b_ready(1'b1),
      .m_ar_ready(1'b1),
      .m_r('0),
      .m_b('0),
      // The inactive channels never accept a payload in this harness.
      .f_ar_waiting(1'b0),
      .f_r_waiting(1'b0),
      .f_b_waiting(1'b0),
      .f_saved_ar('0),
      .f_saved_r('0),
      .f_saved_b('0),
      .f_aw_waiting(aw_waiting),
      .f_w_waiting(w_waiting),
      .f_saved_aw(saved_aw),
      .f_saved_w(saved_w)
  );

  always_ff @(posedge clk) begin
    if (rst) begin
      aw_waiting <= 0;
      w_waiting <= 0;
    end else begin
      if (aw.valid && take_aw) begin
        assert (!aw_waiting);
        aw_waiting <= 1;
        saved_aw <= aw;
      end
      if (w.valid && take_w) begin
        assert (!w_waiting);
        w_waiting <= 1;
        saved_w <= w;
      end
      if (out_aw.valid) begin
        assert (aw_waiting && out_aw == saved_aw);
        if (aw_ready) aw_waiting <= 0;
      end
      if (out_w.valid) begin
        assert (w_waiting && out_w == saved_w);
        if (w_ready) w_waiting <= 0;
      end
      cover (out_aw.valid && !aw_ready && out_w.valid && w_ready);
      cover (out_w.valid && !w_ready && out_aw.valid && aw_ready);
    end
  end
endmodule

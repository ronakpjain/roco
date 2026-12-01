/// @file roco_cpu_reservation.sv
/// @brief LR/SC reservation state and store-conditional match.
///
/// @details
/// The reservation covers one word. `lr.w` sets it, any local store to the
/// same word clears it, and `sc.w` always clears it. A trap also clears it,
/// and a remote hart's committed store to the same word clears it through
/// the SoC snoop path.
///
/// The EX lookup compares its word address with the reservation one cycle
/// ahead of MEM commit, so `sc_ok` starts at a register. The match is kept
/// live by rechecking `res_valid`: a peer can revoke the reservation while
/// MEM waits to reacquire the line.
///
/// @see roco_cpu_mem_stage
/// @see roco_soc

`default_nettype none

/// @brief Single-word LR/SC reservation tracker.
///
/// @details
/// `sc_ok` is only meaningful for an SC in MEM. A failed SC still completes
/// its cache lookup, but the memory stage suppresses the bus transaction.
module roco_cpu_reservation (
  input logic clk,  ///< Core clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  input logic lookup_valid,  ///< EX issued a cache lookup this cycle.
  input logic [29:0] lookup_addr,  ///< EX lookup word address.
  input logic trap_taken,  ///< Any trap cancels the reservation.
  input logic res_remote_valid,  ///< Remote hart committed a store.
  input logic [29:0] res_remote_addr,  ///< Remote store word address.
  input logic commit_now,  ///< MEM instruction commits this cycle.
  input logic is_lr,  ///< Committing instruction is load-reserved.
  input logic is_sc,  ///< Committing instruction is store-conditional.
  input logic store_now,  ///< Committing instruction writes memory.
  input logic [29:0] store_addr,  ///< Committing store word address.
  output logic res_valid,  ///< A reservation is held.
  output logic [29:0] res_addr,  ///< Reserved word address.
  output logic sc_ok  ///< Store-conditional matches a live reservation.
);

  logic sc_match_q;

  always_ff @(posedge clk or posedge rst) begin
    if (rst) sc_match_q <= 1'b0;
    else if (lookup_valid) sc_match_q <= res_valid && (res_addr == lookup_addr);
  end

  assign sc_ok = sc_match_q && res_valid;

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      res_valid <= 1'b0;
      res_addr <= '0;
    end else if (trap_taken) begin
      res_valid <= 1'b0;
    end else if (res_remote_valid && (res_remote_addr == res_addr) && res_valid) begin
      res_valid <= 1'b0;
    end else if (commit_now) begin
      if (is_lr) begin
        res_valid <= 1'b1;
        res_addr <= store_addr;
      end else if (is_sc) begin
        res_valid <= 1'b0;
      end else if (store_now && (store_addr == res_addr)) begin
        res_valid <= 1'b0;
      end
    end
  end

endmodule : roco_cpu_reservation

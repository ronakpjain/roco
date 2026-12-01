/// @file roco_cpu_hazard_unit.sv
/// @brief Pipeline hazard detection.
///
/// @details
/// Two events stall the front end: a load-use dependency inserts one
/// bubble, and an incomplete data-memory operation holds everything behind
/// MEM. A redirect is only allowed when neither event is active so older
/// instructions always retire first. The unit is intentionally
/// combinational; its output feeds the ID/EX valid and enable cone.
///
/// @see roco_cpu

`default_nettype none

/// @brief Load-use and memory-wait hazard detector.
///
/// @details
/// `stall` holds IF and ID. The core separately inserts a bubble when
/// `load_use` is high, because only the dependent instruction must be
/// suppressed, not the whole front end.
module roco_cpu_hazard_unit (
  input logic idex_valid,  ///< ID/EX holds a live instruction.
  input logic idex_is_load,  ///< ID/EX instruction is a load.
  input logic [4:0] idex_rd,  ///< ID/EX destination register.
  input logic if_valid,  ///< IF/ID holds a live instruction.
  input logic dec_use_rs1,  ///< Decoded instruction reads rs1.
  input logic dec_use_rs2,  ///< Decoded instruction reads rs2.
  input logic [4:0] dec_rs1,  ///< Decoded rs1 index.
  input logic [4:0] dec_rs2,  ///< Decoded rs2 index.
  input logic mem_wait,  ///< MEM has an outstanding memory transaction.
  output logic load_use,  ///< Load followed by a dependent instruction.
  output logic stall  ///< Hold IF and ID for this cycle.
);

  assign load_use = idex_valid && idex_is_load && (idex_rd != 5'd0) && if_valid &&
                    ((dec_use_rs1 && (dec_rs1 == idex_rd)) ||
                     (dec_use_rs2 && (dec_rs2 == idex_rd)));
  assign stall = mem_wait || load_use;

endmodule : roco_cpu_hazard_unit

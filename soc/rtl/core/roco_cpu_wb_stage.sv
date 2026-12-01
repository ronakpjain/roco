/// @file roco_cpu_wb_stage.sv
/// @brief Register-file writeback stage.
///
/// @details
/// Converts the MEM/WB pipeline register into the register-file write
/// port and the WB forwarding source. A halt suppresses the write without
/// disturbing the pipeline register, so execution resumes cleanly.
///
/// @see roco_cpu

`default_nettype none

/// @brief Writeback selection and halt qualification.
///
/// @details
/// The write enable is the registered instruction's write intent qualified
/// by validity and the halt input. Data and destination index pass through
/// unchanged so the register file and forwarding muxes share one source.
module roco_cpu_wb_stage (
  input logic halt,  ///< Freeze architectural writes.
  input logic memwb_valid,  ///< MEM/WB holds a live instruction.
  input logic memwb_regwrite,  ///< Instruction writes a register.
  input logic [4:0] memwb_rd,  ///< Destination register.
  input logic [31:0] memwb_data,  ///< Value to write.
  output logic wb_we,  ///< Qualified register-file write enable.
  output logic [4:0] wb_rd,  ///< Register-file write index.
  output logic [31:0] wb_data  ///< Register-file write data.
);

  assign wb_data = memwb_data;
  assign wb_we = memwb_valid && memwb_regwrite && !halt;
  assign wb_rd = memwb_rd;

endmodule : roco_cpu_wb_stage

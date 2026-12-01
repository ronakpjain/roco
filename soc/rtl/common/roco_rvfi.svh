/// @file roco_rvfi.svh
/// @brief RISC-V formal interface metadata shared by the core and SoC.
///
/// @details
/// Defines the `roco_rvfi_meta_t` bundle carried between pipeline stages
/// when `ROCO_RVFI` is enabled. The struct records the instruction, PC,
/// next PC, memory virtual address, operand register indices and values,
/// and privilege mode for one retirement or exception report.
///
/// @note The file only defines the type when `ROCO_RVFI` is set; the
/// `ROCO_RVFI_IRQ_METADATA` macro is derived from the formal jobs that
/// consume interrupt metadata.
///
/// @see roco_cpu
/// @see roco_cpu_ex_stage

`ifndef ROCO_RVFI_SVH
`define ROCO_RVFI_SVH

`ifdef ROCO_RVFI
typedef struct packed {
  logic [31:0] instr, pc, next_pc, vaddr;
  logic [31:0] rs1_data, rs2_data;
  logic [4:0] rs1, rs2;
  logic [1:0] mode;
} roco_rvfi_meta_t;
`ifdef ROCO_IRQ_PIPELINE_CHECKS
`define ROCO_RVFI_IRQ_METADATA
`endif
`ifdef ROCO_SOC_PC_FORMAL
`define ROCO_RVFI_IRQ_METADATA
`endif
`endif

`endif

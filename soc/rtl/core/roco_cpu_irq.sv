/// @file roco_cpu_irq.sv
/// @brief Machine and supervisor interrupt selection.
///
/// @details
/// Merges the software-writable pending bits with the platform interrupt
/// lines, masks them with `mie`, and applies delegation and privilege
/// rules. Machine interrupts require `mstatus.MIE` only while running in M
/// mode; a less privileged mode always allows them. Supervisor interrupts
/// require delegation plus `mstatus.SIE` when running in S mode.
///
/// Target privilege wins before cause priority: a nondelegated machine
/// interrupt outranks a delegated supervisor interrupt. Within the chosen
/// privilege the priority follows the RISC-V order
/// MEI, MSI, MTI, SEI, SSI, STI.
///
/// @note This module is combinational; EX decides whether an interrupt can
/// be taken this cycle after checking for outstanding CSR, divide, memory,
/// and vector work.
///
/// @see roco_cpu_csr
/// @see roco_cpu_ex_stage

`default_nettype none
`include "roco_cpu_defs.svh"

/// @brief Pending-interrupt filter, delegator, and priority encoder.
///
/// @details
/// Only SSIP, MSIP, STIP, MTIP, SEIP, and MEIP are implemented. These are
/// the bits selected by `MIE_MASK`; writes to `mie` and `mip` are masked to
/// the same implemented set by the CSR file.
module roco_cpu_irq (
  input logic [31:0] mip_q,  ///< Software-writable pending bits.
  input logic irq_timer,  ///< Platform timer interrupt line.
  input logic irq_external,  ///< Platform external interrupt line.
  input logic irq_software,  ///< Platform software interrupt line.
  input logic [31:0] mie_q,  ///< Machine interrupt-enable bits.
  input logic [31:0] mideleg_q,  ///< Delegated supervisor interrupt bits.
  input logic mstatus_mie,  ///< Machine interrupt enable.
  input logic mstatus_sie,  ///< Supervisor interrupt enable.
  input logic [1:0] priv_q,  ///< Current privilege mode.
  output logic [31:0] mip_value,  ///< Pending value including platform lines.
  output logic irq_req,  ///< At least one enabled interrupt is pending.
  output logic [4:0] irq_code  ///< Highest-priority interrupt cause code.
);

  localparam logic [31:0] MIE_MASK = 32'h0000_0aaa;

  logic [31:0] irq_cand;
  logic [31:0] irq_eligible, irq_m_eligible, irq_s_eligible;
  logic irq_m_allowed;
  logic irq_s_allowed;

  assign mip_value = mip_q | (irq_timer ? 32'h0000_0080 : 32'd0) |
                     (irq_external ? 32'h0000_0800 : 32'd0) |
                     (irq_software ? 32'h0000_0008 : 32'd0);
  assign irq_cand = mip_value & mie_q & MIE_MASK;

  assign irq_m_allowed = mstatus_mie || (priv_q != `RV32_PRIV_M);
  assign irq_s_allowed = (priv_q != `RV32_PRIV_M) && (mstatus_sie || (priv_q != `RV32_PRIV_S));
  assign irq_m_eligible = irq_cand & ~mideleg_q & {32{irq_m_allowed}};
  assign irq_s_eligible = irq_cand & mideleg_q & {32{irq_s_allowed}};
  assign irq_eligible = (|irq_m_eligible) ? irq_m_eligible : irq_s_eligible;

  always_comb begin
    irq_req = |irq_eligible;
    irq_code = 5'd0;
    if (irq_eligible[11]) begin
      irq_code = 5'd11;
    end else if (irq_eligible[3]) begin
      irq_code = 5'd3;
    end else if (irq_eligible[7]) begin
      irq_code = 5'd7;
    end else if (irq_eligible[9]) begin
      irq_code = 5'd9;
    end else if (irq_eligible[1]) begin
      irq_code = 5'd1;
    end else if (irq_eligible[5]) begin
      irq_code = 5'd5;
    end
  end

endmodule : roco_cpu_irq

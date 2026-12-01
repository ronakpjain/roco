/// @file roco_cpu_decoder.sv
/// @brief RV32I instruction decoder.
///
/// @details
/// Pure combinational logic: an instruction word in, a control bundle out.
/// The decoder also recognizes the implemented Zve32x vector, RV32M,
/// atomic, privileged, and fence encodings. CSR existence and write
/// permission are checked in EX, where the architectural CSR read data
/// and current privilege are available.
///
/// @note Only unmasked unit-stride vector memory operations and LMUL=m1
/// are accepted. Any encoding outside the implemented subset sets
/// `illegal` so EX raises an illegal-instruction trap.
///
/// @see roco_cpu_id_stage
/// @see roco_cpu_csr

`default_nettype none
`include "roco_cpu_defs.svh"

/// @brief Combinational RV32 instruction decoder.
///
/// @details
/// Outputs are defaults unless the case branch for `instr[6:0]` overrides
/// them. `imm` is sign-extended and formatted for the selected instruction
/// class. `illegal` is a sticky classification for this instruction and is
/// consumed by EX together with the CSR permission checks.
module roco_cpu_decoder (
  input logic [31:0] instr,  ///< Instruction word.
  /// @name Instruction fields
  /// @{
  output logic [4:0] rs1,  ///< `instr[19:15]`.
  output logic [4:0] rs2,  ///< `instr[24:20]`.
  output logic [4:0] rd,  ///< `instr[11:7]`.
  output logic [2:0] funct3,  ///< `instr[14:12]`.
  output logic [31:0] imm,  ///< Decoded and sign-extended immediate.
  /// @}
  /// @name ALU control
  /// @{
  output logic use_rs1,  ///< Instruction reads the first source register.
  output logic use_rs2,  ///< Instruction reads the second source register.
  output logic alu_b_imm,  ///< ALU operand B is `imm` rather than rs2.
  output logic alu_a_pc,  ///< ALU operand A is the PC rather than rs1.
  output logic [3:0] alu_op,  ///< `RV32_ALU_*` operation selector.
  /// @}
  /// @name Multiply/divide control
  /// @{
  output logic is_muldiv,  ///< OP instruction from the M extension.
  output logic [2:0] md_op,  ///< `RV32_MD_*` operation selector.
  /// @}
  /// @name Register writeback
  /// @{
  output logic regwrite,  ///< Instruction writes `rd`.
  /// @}
  /// @name Memory and atomics
  /// @{
  output logic is_load,  ///< Scalar load.
  output logic is_store,  ///< Scalar store.
  output logic is_amo,  ///< AMO read-modify-write.
  output logic is_lr,  ///< Load-reserved.
  output logic is_sc,  ///< Store-conditional.
  output logic [4:0] amo_op,  ///< `instr[31:27]` AMO selector.
  /// @}
  /// @name Vector operations
  /// @{
  output logic is_vec,  ///< OP-V instruction.
  output logic is_vset,  ///< vsetvli/vsetivli/vsetvl.
  output logic is_vload,  ///< Unit-stride vector load.
  output logic is_vstore,  ///< Unit-stride vector store.
  output logic [5:0] vec_funct6,  ///< `instr[31:26]` vector operation.
  /// @}
  /// @name Control transfer
  /// @{
  output logic is_branch,  ///< Conditional branch.
  output logic is_jal,  ///< JAL.
  output logic is_jalr,  ///< JALR with a valid funct3.
  /// @}
  /// @name CSR and system
  /// @{
  output logic is_csr,  ///< CSR read/modify/write instruction.
  output logic csr_uimm,  ///< CSR source is a five-bit immediate.
  output logic [1:0] csr_op,  ///< `RV32_CSR_*` operation selector.
  output logic [11:0] csr_addr,  ///< `instr[31:20]` CSR address.
  output logic illegal,  ///< Encoding is not implemented.
  output logic ecall,  ///< ECALL.
  output logic ebreak,  ///< EBREAK.
  output logic mret,  ///< MRET.
  output logic sret,  ///< SRET.
  output logic is_sfence,  ///< SFENCE.VMA.
  output logic is_fence_i  ///< FENCE.I.
  /// @}
);

  always_comb begin
    rs1 = instr[19:15];
    rs2 = instr[24:20];
    rd = instr[11:7];
    funct3 = instr[14:12];
    imm = '0;
    use_rs1 = 1'b0;
    use_rs2 = 1'b0;
    alu_b_imm = 1'b0;
    alu_a_pc = 1'b0;
    alu_op = `RV32_ALU_ADD;
    is_muldiv = 1'b0;
    md_op = instr[14:12];
    regwrite = 1'b0;
    is_load = 1'b0;
    is_store = 1'b0;
    is_amo = 1'b0;
    is_lr = 1'b0;
    is_sc = 1'b0;
    amo_op = instr[31:27];
    is_vec = 1'b0;
    is_vset = 1'b0;
    is_vload = 1'b0;
    is_vstore = 1'b0;
    vec_funct6 = instr[31:26];
    is_branch = 1'b0;
    is_jal = 1'b0;
    is_jalr = 1'b0;
    is_csr = 1'b0;
    csr_uimm = 1'b0;
    csr_op = `RV32_CSR_RW;
    csr_addr = instr[31:20];
    illegal = 1'b0;
    ecall = 1'b0;
    ebreak = 1'b0;
    mret = 1'b0;
    sret = 1'b0;
    is_sfence = 1'b0;
    is_fence_i = 1'b0;

    case (instr[6:0])
      7'b0110111: begin  // LUI
        imm = {instr[31:12], 12'b0};
        regwrite = 1'b1;
        alu_b_imm = 1'b1;
        alu_op = `RV32_ALU_PASS_B;
      end
      7'b0010111: begin  // AUIPC
        imm = {instr[31:12], 12'b0};
        regwrite = 1'b1;
        alu_b_imm = 1'b1;
        alu_a_pc = 1'b1;
        alu_op = `RV32_ALU_ADD;
      end
      7'b1101111: begin  // JAL
        imm = {{11{instr[31]}}, instr[31], instr[19:12], instr[20], instr[30:21], 1'b0};
        regwrite = 1'b1;
        is_jal = 1'b1;
        alu_b_imm = 1'b1;
        alu_a_pc = 1'b1;
        alu_op = `RV32_ALU_ADD;
      end
      7'b1100111: begin  // JALR
        imm = {{20{instr[31]}}, instr[31:20]};
        use_rs1 = 1'b1;
        alu_b_imm = 1'b1;
        alu_op = `RV32_ALU_ADD;
        if (instr[14:12] == 3'b000) begin
          regwrite = 1'b1;
          is_jalr = 1'b1;
        end else begin
          illegal = 1'b1;
        end
      end
      7'b1100011: begin  // branches
        imm = {{19{instr[31]}}, instr[31], instr[7], instr[30:25], instr[11:8], 1'b0};
        use_rs1 = 1'b1;
        use_rs2 = 1'b1;
        case (instr[14:12])
          3'b000, 3'b001: begin
            alu_op = `RV32_ALU_SUB;
          end
          3'b100, 3'b101: begin
            alu_op = `RV32_ALU_SLT;
          end
          3'b110, 3'b111: begin
            alu_op = `RV32_ALU_SLTU;
          end
          default: begin
            illegal = 1'b1;
          end
        endcase
        if (!illegal) begin
          is_branch = 1'b1;
        end
      end
      7'b0000011: begin  // loads
        imm = {{20{instr[31]}}, instr[31:20]};
        use_rs1 = 1'b1;
        alu_b_imm = 1'b1;
        alu_op = `RV32_ALU_ADD;
        if ((instr[14:12] == 3'b011) || (instr[14:12] == 3'b110) || (instr[14:12] == 3'b111)) begin
          illegal = 1'b1;
        end else begin
          regwrite = 1'b1;
          is_load = 1'b1;
        end
      end
      7'b0100011: begin  // stores
        imm = {{20{instr[31]}}, instr[31:25], instr[11:7]};
        use_rs1 = 1'b1;
        use_rs2 = 1'b1;
        alu_b_imm = 1'b1;
        alu_op = `RV32_ALU_ADD;
        if (instr[14:12] > 3'b010) begin
          illegal = 1'b1;
        end else begin
          is_store = 1'b1;
        end
      end
      7'b1010111: begin  // OP-V
        is_vec = 1'b1;
        imm = {{27{instr[19]}}, instr[19:15]};
        case (instr[14:12])
          3'b111: begin  // vsetvli / vsetivli / vsetvl
            is_vset = 1'b1;
            regwrite = 1'b1;
            // vsetvl reads both AVL and vtype from GPRs. The immediate
            // AVL form reads neither; vsetvli reads only rs1.
            use_rs2 = instr[31:25] == 7'b1000000;
            use_rs1 = !instr[31] || use_rs2;
            alu_op = `RV32_ALU_ADD;
          end
          3'b000: begin  // .vv
          end
          3'b011: begin  // .vi: rs1 field contains an immediate
          end
          3'b100: begin  // .vx
            use_rs1 = 1'b1;
          end
          3'b010: begin  // vmv.x.s / vredsum
            if (instr[31:26] == `RV32_VOP_SCALAR) begin
              regwrite = 1'b1;
            end
          end
          3'b110: begin  // vmv.s.x
            use_rs1 = 1'b1;
          end
          default: begin
            illegal = 1'b1;
          end
        endcase
        if (!illegal && (instr[14:12] != 3'b111) && (instr[25] == 1'b0)) begin
          // Masked forms are not implemented yet.
          illegal = 1'b1;
        end
      end
      7'b0000111, 7'b0100111: begin  // vector load and store
        // Only unmasked unit-stride accesses are implemented.
        if ((instr[14:12] != 3'b000) && (instr[14:12] != 3'b101) && (instr[14:12] != 3'b110)) begin
          illegal = 1'b1;
        end else if ((instr[31:29] != 3'b000) || (instr[28] != 1'b0) ||
                     (instr[27:26] != 2'b00) || (instr[25] != 1'b1) ||
                     (instr[24:20] != 5'd0)) begin
          illegal = 1'b1;
        end else begin
          use_rs1 = 1'b1;
          alu_b_imm = 1'b1;
          alu_op = `RV32_ALU_ADD;
          if (instr[6:0] == 7'b0000111) begin
            is_vload = 1'b1;
          end else begin
            is_vstore = 1'b1;
          end
        end
      end
      7'b0101111: begin  // AMO
        // aq/rl need no extra decode state: the blocking MEM pipeline
        // orders all data operations, including every atomic encoding.
        imm = 32'd0;
        use_rs1 = 1'b1;
        alu_b_imm = 1'b1;
        alu_op = `RV32_ALU_ADD;
        if (instr[14:12] != 3'b010) begin
          illegal = 1'b1;
        end else begin
          regwrite = 1'b1;
          case (instr[31:27])
            5'b00010: begin  // LR.W reserves the rs2 field as zero
              is_lr = instr[24:20] == 0;
              illegal = !is_lr;
            end
            5'b00011: begin  // SC.W
              is_sc = 1'b1;
              use_rs2 = 1'b1;
            end
            5'b00000, 5'b00001, 5'b00100, 5'b01000, 5'b01100,
            5'b10000, 5'b10100, 5'b11000, 5'b11100: begin
              is_amo = 1'b1;
              use_rs2 = 1'b1;
            end
            default: begin
              illegal = 1'b1;
            end
          endcase
        end
      end
      7'b0010011: begin  // OP-IMM
        imm = {{20{instr[31]}}, instr[31:20]};
        use_rs1 = 1'b1;
        alu_b_imm = 1'b1;
        regwrite = 1'b1;
        case (instr[14:12])
          3'b000: begin
            alu_op = `RV32_ALU_ADD;
          end
          3'b010: begin
            alu_op = `RV32_ALU_SLT;
          end
          3'b011: begin
            alu_op = `RV32_ALU_SLTU;
          end
          3'b100: begin
            alu_op = `RV32_ALU_XOR;
          end
          3'b110: begin
            alu_op = `RV32_ALU_OR;
          end
          3'b111: begin
            alu_op = `RV32_ALU_AND;
          end
          3'b001: begin
            alu_op = `RV32_ALU_SLL;
            if (instr[31:25] != 7'b0) begin
              illegal = 1'b1;
            end
          end
          3'b101: begin
            if (instr[31:25] == 7'b0) begin
              alu_op = `RV32_ALU_SRL;
            end else if (instr[31:25] == 7'h20) begin
              alu_op = `RV32_ALU_SRA;
            end else begin
              illegal = 1'b1;
            end
          end
          default: begin
            illegal = 1'b1;
          end
        endcase
      end
      7'b0110011: begin  // OP
        use_rs1 = 1'b1;
        use_rs2 = 1'b1;
        regwrite = 1'b1;
        if (instr[31:25] == 7'b0000001) begin
          is_muldiv = 1'b1;
        end else begin
          case (instr[14:12])
            3'b000: begin
              alu_op = (instr[31:25] == 7'h20) ? `RV32_ALU_SUB : `RV32_ALU_ADD;
            end
            3'b001: begin
              alu_op = `RV32_ALU_SLL;
            end
            3'b010: begin
              alu_op = `RV32_ALU_SLT;
            end
            3'b011: begin
              alu_op = `RV32_ALU_SLTU;
            end
            3'b100: begin
              alu_op = `RV32_ALU_XOR;
            end
            3'b101: begin
              alu_op = (instr[31:25] == 7'h20) ? `RV32_ALU_SRA : `RV32_ALU_SRL;
            end
            3'b110: begin
              alu_op = `RV32_ALU_OR;
            end
            3'b111: begin
              alu_op = `RV32_ALU_AND;
            end
            default: begin
              illegal = 1'b1;
            end
          endcase
          if (!((instr[31:25] == 7'h00) ||
              ((instr[31:25] == 7'h20) &&
               ((instr[14:12] == 3'b000) || (instr[14:12] == 3'b101))))) begin
            illegal = 1'b1;
          end
        end
      end
      7'b0001111: begin  // FENCE is a NOP; FENCE.I flushes the I-cache
        if (instr[14:12] == 3'b001) begin
          is_fence_i = 1'b1;
        end else if (instr[14:12] != 3'b000) begin
          illegal = 1'b1;
        end
      end
      7'b1110011: begin  // SYSTEM
        if (instr[14:12] == 3'b000) begin
          case (instr[31:20])
            12'h000: begin
              ecall = 1'b1;
            end
            12'h001: begin
              ebreak = 1'b1;
            end
            12'h102: begin
              sret = 1'b1;
            end
            12'h105: begin
              // WFI is a hint; retire it as a no-op.
            end
            12'h302: begin
              mret = 1'b1;
            end
            default: begin
              if (instr[31:25] == 7'b0001001) begin
                is_sfence = 1'b1;
              end else begin
                illegal = 1'b1;
              end
            end
          endcase
        end else if (instr[14:12] == 3'b100) begin
          illegal = 1'b1;
        end else begin
          is_csr = 1'b1;
          regwrite = 1'b1;
          use_rs1 = 1'b1;
          csr_uimm = instr[14];
          // funct3[1:0]: 01 = CSRRW, 10 = CSRRS, 11 = CSRRC.
          if (instr[13:12] == 2'b01) begin
            csr_op = `RV32_CSR_RW;
          end else if (instr[13:12] == 2'b10) begin
            csr_op = `RV32_CSR_RS;
          end else begin
            csr_op = `RV32_CSR_RC;
          end
        end
      end
      default: begin
        illegal = 1'b1;
      end
    endcase
  end

endmodule : roco_cpu_decoder

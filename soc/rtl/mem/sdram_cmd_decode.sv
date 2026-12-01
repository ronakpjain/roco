/// @file sdram_cmd_decode.sv
/// @brief SDR SDRAM command and data-pin formatter.
///
/// @details
/// Converts the controller's current phase and transaction fields into the
/// SDRAM command pins. Commands use active-low CS/RAS/CAS/WE; address bits
/// carry the row, column, mode-register value, or precharge-all flag.
///
/// Read commands are issued on even pipeline ticks while the issued count
/// is within the burst. Writes drive two halfword beats from one 32-bit
/// word: the low half in phase 1 and the high half in phase 2. DQM masks
/// the corresponding byte lanes.
///
/// @see sdram_ctrl

`default_nettype none

/// @brief Pure combinational SDRAM pin encoder.
///
/// @details
/// Exactly one phase input should be high. The defaults leave the device
/// deselected and the data bus released.
module sdram_cmd_decode (
  input logic precharge_phase,  ///< Initialization or demand precharge.
  input logic refresh_phase,  ///< Initialization or periodic refresh.
  input logic mrs_phase,  ///< Mode-register set.
  input logic act_phase,  ///< Row activate.
  input logic read_phase,  ///< Read burst in progress.
  input logic write_phase,  ///< Write burst in progress.
  input logic [1:0] cmd_bank,  ///< Selected bank.
  input logic [12:0] cmd_row,  ///< Selected row.
  input logic [7:0] cmd_col,  ///< Selected column.
  input logic [5:0] rd_t,  ///< Read pipeline tick.
  input logic [4:0] rd_issue,  ///< Read commands issued so far.
  input logic [3:0] cmd_len,  ///< Burst beats minus one.
  input logic [1:0] wr_phase,  ///< Write halfword phase.
  input logic [3:0] wr_beat,  ///< Write word index within the burst.
  input logic [31:0] wr_word,  ///< Write word.
  input logic [3:0] wr_be,  ///< Write byte enables.
  input logic [12:0] mrs_value,  ///< Mode-register value.
  output logic [12:0] sd_a,  ///< Address and command bits.
  output logic [1:0] sd_ba,  ///< Bank address.
  output logic sd_cs_n,  ///< Chip select, active low.
  output logic sd_ras_n,  ///< Row address strobe, active low.
  output logic sd_cas_n,  ///< Column address strobe, active low.
  output logic sd_we_n,  ///< Write enable, active low.
  output logic [1:0] sd_dqm,  ///< Byte data masks.
  output logic [15:0] sd_dq_out,  ///< Write data.
  output logic sd_dq_oe  ///< Data output enable.
);

  logic unused_rd_t;
  assign unused_rd_t = ^rd_t[5:1];

  always_comb begin
    sd_cs_n = 1'b1;
    sd_ras_n = 1'b1;
    sd_cas_n = 1'b1;
    sd_we_n = 1'b1;
    sd_a = 13'd0;
    sd_ba = cmd_bank;
    sd_dqm = 2'b00;
    sd_dq_out = 16'd0;
    sd_dq_oe = 1'b0;
    if (precharge_phase) begin
      sd_cs_n = 1'b0;
      sd_ras_n = 1'b0;
      sd_cas_n = 1'b1;
      sd_we_n = 1'b0;
      sd_a[10] = 1'b1;  // precharge all banks
    end else if (refresh_phase) begin
      sd_cs_n = 1'b0;
      sd_ras_n = 1'b0;
      sd_cas_n = 1'b0;
      sd_we_n = 1'b1;
    end else if (mrs_phase) begin
      sd_cs_n = 1'b0;
      sd_ras_n = 1'b0;
      sd_cas_n = 1'b0;
      sd_we_n = 1'b0;
      sd_ba = 2'b00;
      sd_a = mrs_value;
    end else if (act_phase) begin
      sd_cs_n = 1'b0;
      sd_ras_n = 1'b0;
      sd_cas_n = 1'b1;
      sd_we_n = 1'b1;
      sd_ba = cmd_bank;
      sd_a = cmd_row;
    end else if (read_phase) begin
      if ((rd_t[0] == 1'b0) && (rd_issue <= {1'b0, cmd_len})) begin
        sd_cs_n = 1'b0;
        sd_ras_n = 1'b1;
        sd_cas_n = 1'b0;
        sd_we_n = 1'b1;
        sd_ba = cmd_bank;
        sd_a[8:0] = {cmd_col + {3'b0, rd_issue}, 1'b0};
      end
    end else if (write_phase) begin
      sd_ba = cmd_bank;
      if (wr_phase == 2'd1) begin
        sd_cs_n = 1'b0;
        sd_ras_n = 1'b1;
        sd_cas_n = 1'b0;
        sd_we_n = 1'b0;
        sd_a[8:0] = {cmd_col + {4'b0, wr_beat}, 1'b0};
        sd_dq_out = wr_word[15:0];
        sd_dq_oe = 1'b1;
        sd_dqm = ~wr_be[1:0];
      end else if (wr_phase == 2'd2) begin
        // Second half of the BL=2 write; no new command.
        sd_dq_out = wr_word[31:16];
        sd_dq_oe = 1'b1;
        sd_dqm = ~wr_be[3:2];
      end
    end
  end

endmodule : sdram_cmd_decode

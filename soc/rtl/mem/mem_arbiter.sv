/// @file mem_arbiter.sv
/// @brief SDRAM controller client arbiter.
///
/// @details
/// Shares the single SDRAM controller between the instruction cache, data
/// cache, UART boot loader, and MMU page-table walker. One transaction is
/// granted at a time and the grant is held until the final read or write
/// beat, so a cache fill or writeback is never interleaved with another
/// client. Round-robin priority prevents starvation.
///
/// The owner is locked only at the command handshake. A client may
/// withdraw its request before acceptance, for example when a page walk is
/// canceled; the arbiter then re-arbitrates instead of retaining it.
///
/// @see sdram_ctrl
/// @see dcache
/// @see icache

`default_nettype none

/// @brief Round-robin arbiter for four SDRAM clients.
///
/// @details
/// Because the grant is registered, a late request from one client cannot
/// appear in another client's ready path. The page-table walker always
/// issues single-word reads regardless of its `len` input.
module mem_arbiter (
  input logic clk,  ///< Controller clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  /// @name Instruction cache client (read-only)
  /// @{
  input logic i_req,  ///< Request is valid.
  input logic i_we,  ///< Expected to be low; forwarded for symmetry.
  input logic [22:0] i_word_addr,  ///< Word address.
  input logic [3:0] i_len,  ///< Beats minus one.
  output logic i_ready,  ///< Request accepted.
  input logic i_wvalid,  ///< Write beat is valid (unused).
  input logic [31:0] i_wdata,  ///< Write data (unused).
  input logic [3:0] i_wbe,  ///< Write byte enables (unused).
  output logic i_rvalid,  ///< Read beat is valid.
  output logic [31:0] i_rdata,  ///< Read data.
  output logic i_rlast,  ///< Final read beat.
  /// @}
  /// @name Data cache client
  /// @{
  input logic d_req,  ///< Request is valid.
  input logic d_we,  ///< Request is a writeback.
  input logic [22:0] d_word_addr,  ///< Word address.
  input logic [3:0] d_len,  ///< Beats minus one.
  output logic d_ready,  ///< Request accepted.
  output logic d_wready,  ///< Write beat accepted.
  input logic d_wvalid,  ///< Write beat is valid.
  input logic [31:0] d_wdata,  ///< Write data.
  input logic [3:0] d_wbe,  ///< Write byte enables.
  output logic d_rvalid,  ///< Read beat is valid.
  output logic [31:0] d_rdata,  ///< Read data.
  output logic d_rlast,  ///< Final read beat.
  /// @}
  /// @name Boot loader client (write-only)
  /// @{
  input logic b_req,  ///< Request is valid.
  input logic b_we,  ///< Request is a write.
  input logic [22:0] b_word_addr,  ///< Word address.
  input logic [3:0] b_len,  ///< Beats minus one.
  output logic b_ready,  ///< Request accepted.
  output logic b_wready,  ///< Write beat accepted.
  input logic b_wvalid,  ///< Write beat is valid.
  input logic [31:0] b_wdata,  ///< Write data.
  input logic [3:0] b_wbe,  ///< Write byte enables.
  /// @}
  /// @name Page-table walker client (read-only, one word)
  /// @{
  input logic p_req,  ///< Request is valid.
  input logic [22:0] p_word_addr,  ///< PTE word address.
  output logic p_ready,  ///< Request accepted.
  output logic p_rvalid,  ///< PTE word is valid.
  output logic [31:0] p_rdata,  ///< PTE word.
  output logic p_rlast,  ///< Final (only) read beat.
  /// @}
  /// @name SDRAM controller port
  /// @{
  output logic c_req,  ///< Transaction request.
  input logic c_ready,  ///< Controller accepted the request.
  output logic c_we,  ///< Transaction is a write.
  output logic [22:0] c_word_addr,  ///< Word address.
  output logic [3:0] c_len,  ///< Beats minus one.
  input logic c_wready,  ///< Write beat accepted.
  output logic c_wvalid,  ///< Write beat is valid.
  output logic [31:0] c_wdata,  ///< Write data.
  output logic [3:0] c_wbe,  ///< Write byte enables.
  input logic c_rvalid,  ///< Read beat is valid.
  input logic [31:0] c_rdata,  ///< Read data.
  input logic c_rlast  ///< Final read beat.
  /// @}
);

  localparam logic [2:0] OWN_NONE = 3'd0;
  localparam logic [2:0] OWN_I = 3'd1;
  localparam logic [2:0] OWN_D = 3'd2;
  localparam logic [2:0] OWN_B = 3'd3;
  localparam logic [2:0] OWN_P = 3'd4;

  logic [2:0] owner;
  logic [2:0] pick;
  logic [2:0] sel;
  logic [2:0] rr;
  logic locked;
  logic [3:0] wr_rem;

  // Choose a client before the command handshake. The registered grant
  // keeps one client's late request out of another client's ready path.
  assign sel = owner;

  always_comb begin
    pick = OWN_NONE;
    case (rr)
      3'd0: begin
        if (i_req) begin
          pick = OWN_I;
        end else if (d_req) begin
          pick = OWN_D;
        end else if (p_req) begin
          pick = OWN_P;
        end else if (b_req) begin
          pick = OWN_B;
        end
      end
      3'd1: begin
        if (d_req) begin
          pick = OWN_D;
        end else if (p_req) begin
          pick = OWN_P;
        end else if (b_req) begin
          pick = OWN_B;
        end else if (i_req) begin
          pick = OWN_I;
        end
      end
      3'd2: begin
        if (p_req) begin
          pick = OWN_P;
        end else if (b_req) begin
          pick = OWN_B;
        end else if (i_req) begin
          pick = OWN_I;
        end else if (d_req) begin
          pick = OWN_D;
        end
      end
      3'd3: begin
        if (b_req) begin
          pick = OWN_B;
        end else if (i_req) begin
          pick = OWN_I;
        end else if (d_req) begin
          pick = OWN_D;
        end else if (p_req) begin
          pick = OWN_P;
        end
      end
      default: begin
        if (i_req) begin
          pick = OWN_I;
        end else if (d_req) begin
          pick = OWN_D;
        end else if (p_req) begin
          pick = OWN_P;
        end else if (b_req) begin
          pick = OWN_B;
        end
      end
    endcase
  end

  always_comb begin
    c_req = 1'b0;
    c_we = 1'b0;
    c_word_addr = 23'd0;
    c_len = 4'd0;
    c_wvalid = 1'b0;
    c_wdata = 32'd0;
    c_wbe = 4'd0;
    i_ready = 1'b0;
    i_rvalid = 1'b0;
    i_rdata = 32'd0;
    i_rlast = 1'b0;
    d_ready = 1'b0;
    d_wready = 1'b0;
    d_rvalid = 1'b0;
    d_rdata = 32'd0;
    d_rlast = 1'b0;
    b_ready = 1'b0;
    b_wready = 1'b0;
    p_ready = 1'b0;
    p_rvalid = 1'b0;
    p_rdata = 32'd0;
    p_rlast = 1'b0;
    case (sel)
      OWN_I: begin
        c_req = i_req;
        c_we = i_we;
        c_word_addr = i_word_addr;
        c_len = i_len;
        c_wvalid = i_wvalid;
        c_wdata = i_wdata;
        c_wbe = i_wbe;
        i_ready = c_ready && i_req;
        i_rvalid = c_rvalid;
        i_rdata = c_rdata;
        i_rlast = c_rlast;
      end
      OWN_D: begin
        c_req = d_req;
        c_we = d_we;
        c_word_addr = d_word_addr;
        c_len = d_len;
        c_wvalid = d_wvalid;
        c_wdata = d_wdata;
        c_wbe = d_wbe;
        d_ready = c_ready && d_req;
        d_wready = c_wready;
        d_rvalid = c_rvalid;
        d_rdata = c_rdata;
        d_rlast = c_rlast;
      end
      OWN_B: begin
        c_req = b_req;
        c_we = b_we;
        c_word_addr = b_word_addr;
        c_len = b_len;
        c_wvalid = b_wvalid;
        c_wdata = b_wdata;
        c_wbe = b_wbe;
        b_ready = c_ready && b_req;
        b_wready = c_wready;
      end
      OWN_P: begin
        c_req = p_req;
        c_we = 1'b0;
        c_word_addr = p_word_addr;
        c_len = 4'd0;
        c_wvalid = 1'b0;
        c_wdata = 32'd0;
        c_wbe = 4'd0;
        p_ready = c_ready && p_req;
        p_rvalid = c_rvalid;
        p_rdata = c_rdata;
        p_rlast = c_rlast;
      end
      default: begin
      end
    endcase
  end

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      locked <= 1'b0;
      owner <= OWN_NONE;
      rr <= 3'd0;
      wr_rem <= 4'd0;
    end else if (!locked) begin
      if (owner == OWN_NONE || !c_req) begin
        // A client may withdraw a request before acceptance (for example
        // a canceled page walk). Re-arbitrate instead of retaining it.
        owner <= pick;
      end else if (c_req && c_ready) begin
        locked <= 1'b1;
        owner <= sel;
        wr_rem <= c_len;
        case (sel)
          OWN_I: begin
            rr <= 3'd1;
          end
          OWN_D: begin
            rr <= 3'd2;
          end
          OWN_B: begin
            rr <= 3'd0;
          end
          OWN_P: begin
            rr <= 3'd3;
          end
          default: begin
            rr <= 3'd0;
          end
        endcase
      end
    end else begin
      if (c_rvalid && c_rlast) begin
        locked <= 1'b0;
        owner <= OWN_NONE;
      end
      if (c_wvalid && c_wready) begin
        if (wr_rem == 4'd0) begin
          locked <= 1'b0;
          owner <= OWN_NONE;
        end else begin
          wr_rem <= wr_rem - 4'd1;
        end
      end
    end
  end

endmodule : mem_arbiter

/// @file spi_nor_model.sv
/// @brief Directed mode-0 SPI NOR fixture for the flash boot tests.
///
/// @details
/// Implements the W25Q128 commands used by the cold-boot reader and the
/// kernel flash installer over a sparse window of the 16 MiB address
/// space:
/// - `0x03` Read Data (24-bit address, streamed bytes)
/// - `0x05` Read Status Register 1 (WIP always clear, WEL modelled)
/// - `0x06` Write Enable
/// - `0x9f` JEDEC ID (`ef 40 18`)
/// - `0x20` Sector Erase (4 KiB, committed when CS deasserts)
/// - `0x02` Page Program (bytes sampled MSB first, committed on CS)
///
/// Addresses outside the modelled window read as `0xff`, which gives the
/// cold-boot reader realistic erased behaviour without allocating the
/// full device in simulation. The model samples MOSI on the rising SCK
/// edge and changes MISO on the falling edge, matching SPI mode 0.
///
/// @note This is a simulation fixture, not synthesisable RTL.
///
/// @see tb_spi_flash

`default_nettype none

/// @brief Small behavioural SPI NOR flash.
module spi_nor_model #(
    /// Number of modelled bytes.
    parameter int MEM_BYTES = 32768,
    /// First byte address of the modelled window.
    parameter logic [23:0] MEM_BASE = 24'hf0_0000
) (
  input logic cs_n,  ///< Chip select, active low.
  input logic sck,  ///< SPI clock.
  input logic mosi,  ///< Data from master.
  output logic miso  ///< Data to master.
);

  localparam int ADDR_W = (MEM_BYTES <= 1) ? 1 : $clog2(MEM_BYTES);

  localparam logic [7:0] CMD_READ = 8'h03;
  localparam logic [7:0] CMD_STATUS = 8'h05;
  localparam logic [7:0] CMD_WRITE_ENABLE = 8'h06;
  localparam logic [7:0] CMD_JEDEC_ID = 8'h9f;
  localparam logic [7:0] CMD_PAGE_PROGRAM = 8'h02;
  localparam logic [7:0] CMD_SECTOR_ERASE = 8'h20;

  localparam logic [ 7:0] STATUS_WEL = 8'h02;
  localparam logic [23:0] JEDEC_ID   = 24'hef_4018;

  typedef enum logic [3:0] {
    CMD,
    ADDR,
    READ,
    STATUS,
    ID,
    PROGRAM,
    ERASE,
    IGNORE
  } state_t;

  logic [7:0] mem[0:MEM_BYTES-1];
  state_t state;
  logic [7:0] cmd_shift;
  logic [7:0] cmd_lat;
  logic [2:0] bit_cnt;
  logic [23:0] addr_shift;
  logic [1:0] addr_bytes;
  logic [23:0] read_addr;
  logic [23:0] sector_base;
  logic [7:0] tx_shift;
  logic [2:0] data_bit;
  logic data_load;
  logic [23:0] id_shift;
  logic id_load;
  logic [7:0] write_shift;
  logic [7:0] status_byte;
  logic wel;
  logic pending_erase;
  logic miso_q;
  integer i;
  integer e;

  function automatic logic [7:0] read_byte(input logic [23:0] addr);
    if (({1'b0, addr} >= {1'b0, MEM_BASE}) && ({1'b0, addr} < ({1'b0, MEM_BASE} + MEM_BYTES)))
      read_byte = mem[addr-MEM_BASE];
    else read_byte = 8'hff;
  endfunction

  function automatic logic in_window(input logic [23:0] addr);
    in_window = ({1'b0, addr} >= {1'b0, MEM_BASE}) &&
                ({1'b0, addr} < ({1'b0, MEM_BASE} + MEM_BYTES));
  endfunction

  task automatic preload(input logic [23:0] addr, input logic [7:0] data);
    if (({1'b0, addr} >= {1'b0, MEM_BASE}) && ({1'b0, addr} < ({1'b0, MEM_BASE} + MEM_BYTES)))
      mem[addr-MEM_BASE] = data;
  endtask

  initial begin
    for (i = 0; i < MEM_BYTES; i = i + 1) mem[i] = 8'hff;
    state = CMD;
    bit_cnt = '0;
    cmd_shift = '0;
    cmd_lat = '0;
    addr_shift = '0;
    addr_bytes = '0;
    read_addr = '0;
    sector_base = '0;
    tx_shift = '0;
    data_bit = '0;
    data_load = 1'b0;
    id_shift = '0;
    id_load = 1'b0;
    write_shift = '0;
    wel = 1'b0;
    pending_erase = 1'b0;
    miso_q = 1'b1;
  end

  assign status_byte = {6'd0, wel, 1'b0};

  always @(posedge cs_n or negedge cs_n or posedge sck or negedge sck) begin
    if (cs_n) begin
      // A deasserted chip select commits a pending erase and ends any
      // program operation; the WEL latch is cleared by both, as on the
      // real device. A standalone write-enable leaves WEL set.
      if (pending_erase && wel) begin
        for (e = 0; e < 4096; e = e + 1) begin
          if (({1'b0, sector_base} + {13'd0, e[11:0]}) >=
                  {1'b0, MEM_BASE} &&
              ({1'b0, sector_base} + {13'd0, e[11:0]}) <
                  ({1'b0, MEM_BASE} + MEM_BYTES))
            mem[(sector_base+e[11:0])-MEM_BASE] <= 8'hff;
        end
      end
      if ((state == PROGRAM || state == ERASE) && wel) begin
        wel <= 1'b0;
      end
      state <= CMD;
      bit_cnt <= '0;
      cmd_shift <= '0;
      cmd_lat <= '0;
      addr_shift <= '0;
      addr_bytes <= '0;
      data_bit <= '0;
      data_load <= 1'b0;
      id_load <= 1'b0;
      pending_erase <= 1'b0;
      write_shift <= '0;
      miso_q <= 1'b1;
    end else if (sck) begin
      // Rising edge: sample MOSI.
      case (state)
        CMD: begin
          cmd_shift <= {cmd_shift[6:0], mosi};
          bit_cnt <= bit_cnt + 1'b1;
          if (bit_cnt == 3'd7) begin
            bit_cnt <= '0;
            cmd_lat <= {cmd_shift[6:0], mosi};
            case ({
              cmd_shift[6:0], mosi
            })
              CMD_READ: begin
                state <= ADDR;
                addr_shift <= '0;
                addr_bytes <= '0;
              end
              CMD_STATUS: begin
                state <= STATUS;
                data_bit <= '0;
                data_load <= 1'b1;
              end
              CMD_WRITE_ENABLE: begin
                wel <= 1'b1;
                state <= IGNORE;
              end
              CMD_JEDEC_ID: begin
                state <= ID;
                id_shift <= JEDEC_ID;
                id_load <= 1'b1;
              end
              CMD_PAGE_PROGRAM: begin
                state <= ADDR;
                addr_shift <= '0;
                addr_bytes <= '0;
              end
              CMD_SECTOR_ERASE: begin
                state <= ADDR;
                addr_shift <= '0;
                addr_bytes <= '0;
              end
              default: state <= IGNORE;
            endcase
          end
        end
        ADDR: begin
          addr_shift <= {addr_shift[22:0], mosi};
          bit_cnt <= bit_cnt + 1'b1;
          if (bit_cnt == 3'd7) begin
            bit_cnt <= '0;
            if (addr_bytes == 2'd2) begin
              read_addr <= {addr_shift[22:0], mosi};
              data_bit <= '0;
              case (cmd_lat)
                CMD_READ: begin
                  state <= READ;
                  data_load <= 1'b1;
                end
                CMD_PAGE_PROGRAM: begin
                  state <= PROGRAM;
                  write_shift <= '0;
                end
                CMD_SECTOR_ERASE: begin
                  sector_base <= {addr_shift[22:11], 12'h000};
                  pending_erase <= 1'b1;
                  state <= ERASE;
                end
                default: state <= IGNORE;
              endcase
            end else begin
              addr_bytes <= addr_bytes + 1'b1;
            end
          end
        end
        READ: begin
          if (data_bit == 3'd7) begin
            data_bit <= '0;
            read_addr <= read_addr + 1'b1;
            data_load <= 1'b1;
          end else begin
            data_bit <= data_bit + 1'b1;
          end
        end
        STATUS: begin
          if (data_bit == 3'd7) begin
            data_bit <= '0;
            data_load <= 1'b1;
          end else begin
            data_bit <= data_bit + 1'b1;
          end
        end
        ID: begin
          if (id_load) id_load <= 1'b0;
        end
        PROGRAM: begin
          write_shift <= {write_shift[6:0], mosi};
          bit_cnt <= bit_cnt + 1'b1;
          if (bit_cnt == 3'd7) begin
            bit_cnt <= '0;
            if (wel && in_window(read_addr)) begin
              mem[read_addr-MEM_BASE] <= mem[read_addr-MEM_BASE] & {write_shift[6:0], mosi};
            end
            read_addr <= read_addr + 1'b1;
          end
        end
        default: begin
        end
      endcase
    end else begin
      // Falling edge: change MISO. Read, status and ID stream MSB first.
      case (state)
        READ: begin
          if (data_load) begin
            tx_shift <= read_byte(read_addr);
            miso_q <= read_byte(read_addr) >> 7;
            data_load <= 1'b0;
          end else begin
            tx_shift <= {tx_shift[6:0], 1'b0};
            miso_q <= tx_shift[6];
          end
        end
        STATUS: begin
          if (data_load) begin
            tx_shift <= status_byte;
            miso_q <= status_byte[7];
            data_load <= 1'b0;
          end else begin
            tx_shift <= {tx_shift[6:0], 1'b0};
            miso_q <= tx_shift[6];
          end
        end
        ID: begin
          if (id_load) begin
            miso_q <= id_shift[23];
          end else begin
            id_shift <= {id_shift[22:0], 1'b0};
            miso_q <= id_shift[22];
          end
        end
        default: miso_q <= 1'b0;
      endcase
    end
  end

  assign miso = miso_q;

endmodule : spi_nor_model

/// @file machine.h
/// @brief Machine state and device interfaces for the roco software model.
///
/// @details
/// A `machine_t` owns the two harts, the 32 MiB SDRAM backing store, the
/// shared `mtime` counter, and the APB device state. The machine schedules
/// one instruction at a time and owns every side effect that is not
/// architectural CPU state: bus decoding, RAM, UART, timer registers, and
/// the boot/tohost mailbox.
///
/// The execution side (`hart_step()` in src/hart.c) reads and writes
/// memory only through `bus_fetch()`, `bus_read()`, and `bus_write()`. This
/// header therefore also declares the internal RAM and peripheral helpers
/// used by src/bus.c. Those helpers are public to the model translation
/// units but are not part of the architectural contract.
///
/// @see arch.h
/// @see hart.h

#ifndef ROCO_MODEL_MACHINE_H
#define ROCO_MODEL_MACHINE_H

#include <stddef.h>
#include <stdint.h>

#include "roco_model/arch.h"
#include "roco_model/hart.h"

/// @brief Receive FIFO capacity, one slot left unused by head/tail maths.
#define ROCO_UART_FIFO_SIZE 256u

/// @brief Callback that consumes one UART transmit byte.
/// @param ctx Opaque context supplied with the sink.
/// @param byte Byte to transmit; may be zero.
typedef void (*roco_uart_sink_t)(void *ctx, uint8_t byte);

/// @brief UART receive FIFO, transmit sink, and host input state.
typedef struct {
  uint8_t fifo[ROCO_UART_FIFO_SIZE]; ///< Receive FIFO storage.
  unsigned head;                     ///< Index of the next FIFO write.
  unsigned tail;                     ///< Index of the next FIFO read.
  unsigned count;                    ///< Number of bytes currently queued.
  int overflow;                      ///< A push was dropped; cleared by a status read.
  int eof_seen;                      ///< End-of-input marker has been delivered once.
  const char *script;                ///< Script-driven receive source, or NULL.
  size_t script_pos;                 ///< Next byte in @ref script.
  roco_uart_sink_t sink;             ///< Transmit byte consumer.
  void *sink_ctx;                    ///< Context passed to @ref sink.
} uart_state_t;

/// @brief Per-hart timer and software-interrupt register state.
typedef struct {
  uint64_t mtimecmp[2]; ///< Per-hart compare values.
  uint32_t swip[2];     ///< Per-hart software interrupt pending bits.
} timer_state_t;

/// @brief SPI NOR command parser and optional slot backing store.
///
/// @details
/// Only the 1 MiB OS slot is modelled. The parser accepts one byte per
/// `0x208` write while chip select is asserted and returns the full-duplex
/// receive byte. It answers JEDEC ID (`0x9f`) as Winbond W25Q128 so an
/// installer can confirm the 16 MiB device before touching the slot.
/// Destructive commands commit when chip select is deasserted,
/// matching the W25Q128 command framing. Erase and program timing is
/// instantaneous, so status WIP is always clear; WEL is set by `0x06` and
/// cleared when a program or erase command retires.
typedef struct {
  uint8_t *slot;              ///< 1 MiB slot image, or NULL when absent.
  char *path;                 ///< Backing file path, or NULL when absent.
  int present;                ///< Nonzero when `--flash` attached the device.
  int dirty;                  ///< Slot differs from the backing file.
  int cs;                     ///< Chip select is asserted.
  int wel;                    ///< Write-enable latch is set.
  uint8_t rx;                 ///< Most recently received byte.
  uint8_t command;            ///< Command byte latched for this selection.
  uint8_t phase;              ///< Command, address, data, or ignore phase.
  unsigned address_bytes;     ///< Address bytes shifted in so far.
  uint32_t address;           ///< Latched 24-bit command address.
  uint32_t read_address;      ///< Next byte for an active read command.
  unsigned id_index;          ///< Next JEDEC ID byte for an active probe.
  int address_valid;          ///< Latched address lies inside the OS slot.
  uint8_t program_data[ROCO_FLASH_PAGE_SIZE]; ///< Latched page-program bytes.
  unsigned program_len;       ///< Bytes clocked into the page program.
} flash_state_t;

/// @brief Boot loader status, image base, and hart 1 mailbox registers.
typedef struct {
  uint32_t status;        ///< Boot status bits; bit 0 is "image loaded".
  uint32_t base;          ///< Address the flat image was loaded at.
  uint32_t hart1_addr;    ///< Hart 1 entry address mailbox.
  int hart1_release;      ///< Nonzero once hart 1 has been released.
  int restart_pending;    ///< A restart write retires after the current step.
  uint32_t warm_entry;    ///< Committed warm-boot SDRAM entry.
  int warm_active;        ///< Warm entry is the effective boot image.
  int warm_restart_pending; ///< A warm write retires after the current step.
} boot_state_t;

/// @brief Complete state of the fast Roco model.
///
/// @note The state is laid out with harts, memory, time, scheduling, and
///       halt fields first. Device fields follow the prescribed ordering
///       so the execution side can rely on `harts`, `ram`, `mtime`,
///       `current`, `halted`, and `exit_code` without knowing about
///       peripheral layout.
struct machine {
  hart_t harts[2];      ///< Hart 0 and hart 1 architectural state.
  uint8_t *ram;         ///< 32 MiB SDRAM backing store.
  uint64_t mtime;       ///< Shared machine-time counter.
  int current;          ///< Hart scheduled for the next step.
  int halted;           ///< Nonzero once a `tohost` write halted the machine.
  uint32_t exit_code;   ///< Value accumulated from `tohost` writes.
  uart_state_t uart;    ///< UART device state.
  timer_state_t timer;  ///< Timer and software interrupt state.
  flash_state_t flash;  ///< Optional SPI NOR OS-slot state.
  boot_state_t boot;    ///< Boot and hart 1 mailbox state.
  int trace;            ///< Nonzero to trace each step to stderr.
};

/// @brief Zero and initialize a machine.
/// @param m Machine to initialize.
void machine_init(machine_t *m);

/// @brief Release every resource owned by a machine.
/// @param m Machine to free; safe to call more than once.
void machine_free(machine_t *m);

/// @brief Load a flat binary image into SDRAM.
/// @param m Machine to load into.
/// @param path Host path of the raw binary.
/// @param base SDRAM address at which the first byte is placed.
/// @return Zero on success, or -1 when the file is unreadable, the base is
///         outside SDRAM, or the image does not fit.
///
/// A successful load programs the boot base, marks the boot status done,
/// resets the harts to their reset PCs (hart 1 parked), and clears the
/// previous halt and exit state.
int machine_load_bin(machine_t *m, const char *path, uint32_t base);

/// @brief Reset both harts and boot registers for an image at a new base.
/// @param m Machine to reset.
/// @param base Word-aligned SDRAM entry address.
///
/// Clears both harts, records @p base as the loaded image, marks boot status
/// done, parks hart 1, and clears any pending restart or warm-boot state.
void machine_set_image(machine_t *m, uint32_t base);

/// @brief Attach a host file as the 1 MiB flash OS-slot backing store.
/// @param m Machine receiving the flash device.
/// @param path Host path used for the slot image.
/// @return Zero on success, or -1 on an unreadable file, an oversized file,
///         or allocation failure.
///
/// A missing file is treated as an erased slot and is not created until a
/// command changes the slot and the model saves it. An existing file is a
/// raw slot image of up to 1 MiB; bytes beyond end of file read erased.
int machine_load_flash(machine_t *m, const char *path);

/// @brief Save the flash slot to its backing file if it has changed.
/// @param m Machine whose flash device is saved.
/// @return Zero on success or when nothing changed, or -1 on a write error.
///
/// The image is written to a temporary file in the destination directory,
/// flushed, and renamed over the backing path. This gives an ordinary
/// atomic-replacement save; it is not a model of NOR power-loss behaviour.
int machine_save_flash(machine_t *m);

/// @brief Cold-boot from a validated ROCO packet in flash slot offset zero.
/// @param m Machine to boot.
/// @return Zero when a valid packet was loaded, or -1 when the slot is
///         blank, malformed, outside the slot, or fails its payload CRC.
///
/// The packet must declare base `0x10000000` and a payload of at most
/// `0x80000` bytes. On success the payload is copied to SDRAM and both harts
/// are reset as by `machine_load_bin()`.
int machine_boot_flash(machine_t *m);

/// @brief Execute one instruction and advance machine time.
/// @param m Machine to step.
/// @return Nonzero when every hart is halted.
///
/// Exactly one instruction runs on the current hart through `hart_step()`.
/// `mtime` advances by one regardless of which hart ran. The scheduler then
/// round-robins to the next runnable hart, skipping halted harts and hart 1
/// while it remains parked.
int machine_step(machine_t *m);

/// @brief Return the architectural hart identifier for a hart pointer.
/// @param m Machine that owns the hart.
/// @param h Hart whose identifier is requested.
/// @return Zero for hart 0, one for hart 1.
int machine_hart_id(const machine_t *m, const hart_t *h);

/// @brief Report whether every hart has halted.
/// @param m Machine to inspect.
/// @return Nonzero when no hart can execute.
int machine_all_halted(const machine_t *m);

/// @brief Publish the mailbox entry and release hart 1 from reset.
/// @param m Machine whose hart 1 should start.
void machine_release_hart1(machine_t *m);

/// @brief Restart the loaded image: clear halt/exit and re-park hart 1.
/// @param m Machine to restart.
void machine_restart(machine_t *m);

/// @brief Warm-restart at a committed SDRAM entry in M-mode.
/// @param m Machine to restart.
///
/// Clears halt/exit and the hart 1 release, resets both harts to their
/// architectural reset state, and starts hart 0 at @c boot.warm_entry.
/// Timer and UART state is retained, and hart 1 stays parked until the
/// mailbox is written again.
void machine_warm_restart(machine_t *m);

/// @name Privilege, traps, and interrupts
/// @{

/// @brief Deliver a synchronous exception or interrupt to a hart.
/// @param m Machine owning the hart.
/// @param h Hart taking the trap.
/// @param cause Trap cause; bit 31 set for interrupts.
/// @param tval Value written to `mtval`/`stval`.
/// @param epc PC written to `mepc`/`sepc` (low two bits cleared).
///
/// Applies delegation (`medeleg`/`mideleg`), saves the interrupt-enable
/// stack in `mstatus`, switches to the target privilege, and redirects the
/// hart to the (optionally vectored) `mtvec`/`stvec` entry. Intended for
/// the execution core and for the MMU, which reports page faults here.
void hart_take_trap(machine_t *m, hart_t *h, uint32_t cause, uint32_t tval,
                    uint32_t epc);

/// @brief Select the highest-priority interrupt a hart may take.
/// @param m Machine owning the hart.
/// @param h Hart to inspect.
/// @param cause Receives `0x8000_0000 | code` when an interrupt is eligible.
/// @return Nonzero when an interrupt is pending and enabled.
///
/// Implements the `roco_cpu_irq` filter: pending = `mip` plus the wired
/// timer and software lines, masked by `mie & 0xAAA`; machine candidates
/// win over supervisor candidates; within the winning set the order is
/// MEI, MSI, MTI, SEI, SSI, STI.
int hart_pending_interrupt(const machine_t *m, const hart_t *h,
                           uint32_t *cause);

/// @}

/// @name SDRAM backing store
/// @{

/// @brief Allocate and clear the 32 MiB SDRAM backing store.
/// @param m Machine receiving the allocation.
/// @return Zero on success, or -1 when allocation fails.
int ram_init(machine_t *m);

/// @brief Free the SDRAM backing store.
/// @param m Machine whose RAM is released.
void ram_free(machine_t *m);

/// @brief Fetch one instruction word, returning zero outside SDRAM.
/// @param m Machine owning the memory.
/// @param addr Byte address to fetch.
/// @return Little-endian instruction word, or zero when unmapped.
uint32_t ram_fetch(const machine_t *m, uint32_t addr);

/// @brief Load 1, 2, or 4 bytes from SDRAM.
/// @param m Machine owning the memory.
/// @param addr Byte address to read.
/// @param size Access size in bytes.
/// @return Zero-extended little-endian value, or zero when out of range.
uint32_t ram_load(const machine_t *m, uint32_t addr, unsigned size);

/// @brief Store 1, 2, or 4 bytes to SDRAM.
/// @param m Machine owning the memory.
/// @param addr Byte address to write.
/// @param size Access size in bytes.
/// @param value Value whose low @p size bytes are written.
void ram_store(machine_t *m, uint32_t addr, unsigned size, uint32_t value);

/// @}

/// @name Bus interface used by the execution files
/// @{

/// @brief Fetch an instruction word from SDRAM.
/// @param m Machine owning the memory.
/// @param addr Byte address to fetch.
/// @return Instruction word, or zero for any address outside SDRAM.
uint32_t bus_fetch(machine_t *m, uint32_t addr);

/// @brief Read a byte, half-word, or word through the bus.
/// @param m Machine owning the bus.
/// @param addr Byte address to read.
/// @param size Access size in bytes (1, 2, or 4).
/// @return Zero-extended value; unmapped APB offsets and out-of-range
///         SDRAM reads return zero.
uint32_t bus_read(machine_t *m, uint32_t addr, unsigned size);

/// @brief Write a byte, half-word, or word through the bus.
/// @param m Machine owning the bus.
/// @param addr Byte address to write.
/// @param size Access size in bytes (1, 2, or 4).
/// @param value Value whose low @p size bytes are written.
void bus_write(machine_t *m, uint32_t addr, unsigned size, uint32_t value);

/// @}

/// @name UART device
/// @{

/// @brief Initialize the UART, installing the stdout transmit sink.
/// @param m Machine owning the UART.
void uart_init(machine_t *m);

/// @brief Replace the transmit byte consumer.
/// @param m Machine owning the UART.
/// @param sink Callback invoked once per transmitted byte.
/// @param ctx Context passed to @p sink.
void uart_set_tx_sink(machine_t *m, roco_uart_sink_t sink, void *ctx);

/// @brief Select a string as the receive source instead of stdin.
/// @param m Machine owning the UART.
/// @param script NUL-terminated script, or NULL to restore stdin input.
///
/// The string must remain valid for the lifetime of the machine.
void uart_set_rx_script(machine_t *m, const char *script);

/// @brief Push one byte into the receive FIFO.
/// @param m Machine owning the UART.
/// @param byte Byte to enqueue; dropped and flagged when the FIFO is full.
void uart_rx_feed(machine_t *m, uint8_t byte);

/// @brief Poll host stdin or the script without blocking.
/// @param m Machine owning the UART.
///
/// At end of input, a single EOT (0x04) byte is queued, matching the
/// Verilator console bridge.
void uart_poll_stdin(machine_t *m);

/// @brief Read a UART register word.
/// @param m Machine owning the UART.
/// @param offset Word-aligned APB offset.
/// @return Register word; data reads pop the FIFO and status reads clear
///         the overflow flag.
uint32_t uart_read(machine_t *m, uint32_t offset);

/// @brief Write a UART register word.
/// @param m Machine owning the UART.
/// @param offset Word-aligned APB offset.
/// @param value Value shifted into its original byte lanes.
/// @param strobes Active byte strobes.
void uart_write(machine_t *m, uint32_t offset, uint32_t value, uint8_t strobes);

/// @}

/// @name Timer and software interrupt registers
/// @{

/// @brief Clear shared time, compare values, and software pending bits.
/// @param m Machine owning the timer.
void timer_init(machine_t *m);

/// @brief Advance shared machine time by one tick.
/// @param m Machine owning the timer.
void timer_tick(machine_t *m);

/// @brief Read the shared machine time.
/// @param m Machine owning the timer.
/// @return Current `mtime` value.
uint64_t timer_mtime(const machine_t *m);

/// @brief Report a hart's timer pending state.
/// @param m Machine owning the timer.
/// @param hart Hart index (0 or 1).
/// @return Nonzero when `mtime >= mtimecmp[hart]`.
///
/// The condition is level-sensitive and visible through the pending
/// registers; taking it as an interrupt is the execution side's decision.
int timer_pending(const machine_t *m, int hart);

/// @brief Read a timer or software-interrupt register word.
/// @param m Machine owning the timer.
/// @param offset Word-aligned APB offset.
/// @return Register word, or zero for an unmapped offset.
uint32_t timer_read(const machine_t *m, uint32_t offset);

/// @brief Write a timer or software-interrupt register word.
/// @param m Machine owning the timer.
/// @param offset Word-aligned APB offset.
/// @param value Value shifted into its original byte lanes.
/// @param strobes Active byte strobes.
void timer_write(machine_t *m, uint32_t offset, uint32_t value,
                 uint8_t strobes);

/// @}

/// @name Boot, exit, and hart 1 mailbox
/// @{

/// @brief Initialize boot status, image base, and the hart 1 mailbox.
/// @param m Machine owning the boot registers.
void boot_init(machine_t *m);

/// @brief Read a boot, mailbox, or tohost register word.
/// @param m Machine owning the registers.
/// @param offset Word-aligned APB offset.
/// @return Register word, or zero for an unmapped offset.
uint32_t boot_read(const machine_t *m, uint32_t offset);

/// @brief Write a boot, mailbox, or tohost register word.
/// @param m Machine owning the registers.
/// @param offset Word-aligned APB offset.
/// @param value Value shifted into its original byte lanes.
/// @param strobes Active byte strobes.
void boot_write(machine_t *m, uint32_t offset, uint32_t value,
                uint8_t strobes);

/// @}

/// @name SPI NOR OS-slot device
/// @{

/// @brief Clear the optional flash parser and backing-store state.
/// @param m Machine owning the flash device.
void flash_init(machine_t *m);

/// @brief Save a changed slot and release the flash backing store.
/// @param m Machine whose flash device is released.
void flash_free(machine_t *m);

/// @brief Read an SPI flash controller register word.
/// @param m Machine owning the flash device.
/// @param offset Word-aligned APB offset.
/// @return Capability, chip-select/busy, or last received byte.
uint32_t flash_read(machine_t *m, uint32_t offset);

/// @brief Write an SPI flash controller register word.
/// @param m Machine owning the flash device.
/// @param offset Word-aligned APB offset.
/// @param value Value shifted into its original byte lanes.
/// @param strobes Active byte strobes.
void flash_write(machine_t *m, uint32_t offset, uint32_t value,
                 uint8_t strobes);

/// @}

/// @brief Merge write bytes selected by strobes into an old word.
/// @param old_value Current register value.
/// @param new_value Value shifted into its original byte lanes.
/// @param strobes Active byte strobes.
/// @return Word with selected byte lanes replaced.
static inline uint32_t roco_merge_strobes(uint32_t old_value,
                                          uint32_t new_value,
                                          uint8_t strobes) {
  uint32_t merged = old_value;
  for (unsigned lane = 0; lane < 4u; lane++) {
    if (strobes & (uint8_t)(1u << lane)) {
      const unsigned shift = lane * 8u;
      merged = (merged & ~(0xFFu << shift)) |
               (new_value & (0xFFu << shift));
    }
  }
  return merged;
}

#endif

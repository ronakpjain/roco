/// @file arch.h
/// @brief Architectural constants for the roco software model.
///
/// @details
/// This header is the single source of truth for the values the fast model
/// shares with the RTL description: the `misa` value, machine-mode trap
/// causes, implemented CSR numbers, the SDRAM and APB memory maps, and the
/// APB register offsets. The offsets match
/// `soc/rtl/periph/roco_apb_peripherals.sv`; the APB window aliases every
/// register through the low 16 address bits, so software may reach a
/// register through any address whose low half-word matches.
///
/// The CSR numbers are listed here so all execution files share the same
/// definitions rather than restating the architecture.
///
/// @see machine.h
/// @see hart.h

#ifndef ROCO_MODEL_ARCH_H
#define ROCO_MODEL_ARCH_H

#include <stdint.h>

/// @name Machine identity
/// @{
/// Value returned by `misa`, matching the RTL constant.
#define ROCO_MISA 0x40341101u ///< RV32 with A/I/M/S/U/V and 32-bit MXL.
/// @}
/// @name Machine-mode trap causes
/// @{
#define ROCO_CAUSE_INSTR_MISALIGNED 0u  ///< Instruction address misaligned.
#define ROCO_CAUSE_ILLEGAL 2u           ///< Illegal instruction.
#define ROCO_CAUSE_BREAKPOINT 3u        ///< Breakpoint (`EBREAK`).
#define ROCO_CAUSE_LOAD_MISALIGNED 4u   ///< Load address misaligned.
#define ROCO_CAUSE_STORE_MISALIGNED 6u  ///< Store address misaligned.
#define ROCO_CAUSE_ECALL_U 8u           ///< Environment call from U-mode.
#define ROCO_CAUSE_ECALL_S 9u           ///< Environment call from S-mode.
#define ROCO_CAUSE_ECALL_M 11u          ///< Environment call from M-mode.
#define ROCO_CAUSE_INSTR_PAGE_FAULT 12u ///< Instruction page fault.
#define ROCO_CAUSE_LOAD_PAGE_FAULT 13u  ///< Load page fault.
#define ROCO_CAUSE_STORE_PAGE_FAULT 15u ///< Store page fault.
/// @}

/// @name Implemented CSR numbers
/// @{
#define ROCO_CSR_VSTART 0x008u     ///< Vector start index.
#define ROCO_CSR_SSTATUS 0x100u    ///< Supervisor status.
#define ROCO_CSR_SIE 0x104u        ///< Supervisor interrupt enable.
#define ROCO_CSR_STVEC 0x105u      ///< Supervisor trap vector.
#define ROCO_CSR_SCOUNTEREN 0x106u ///< Supervisor counter enable.
#define ROCO_CSR_SSCRATCH 0x140u   ///< Supervisor scratch.
#define ROCO_CSR_SEPC 0x141u       ///< Supervisor exception PC.
#define ROCO_CSR_SCAUSE 0x142u     ///< Supervisor trap cause.
#define ROCO_CSR_STVAL 0x143u      ///< Supervisor trap value.
#define ROCO_CSR_SIP 0x144u        ///< Supervisor interrupt pending.
#define ROCO_CSR_SATP 0x180u       ///< Supervisor address translation.
#define ROCO_CSR_MSTATUS 0x300u    ///< Machine status.
#define ROCO_CSR_MISA 0x301u       ///< Machine ISA.
#define ROCO_CSR_MEDELEG 0x302u    ///< Machine exception delegation.
#define ROCO_CSR_MIDELEG 0x303u    ///< Machine interrupt delegation.
#define ROCO_CSR_MIE 0x304u        ///< Machine interrupt enable.
#define ROCO_CSR_MTVEC 0x305u      ///< Machine trap vector.
#define ROCO_CSR_MCOUNTEREN 0x306u ///< Machine counter enable.
#define ROCO_CSR_MSTATUSH 0x310u   ///< Machine status high half.
#define ROCO_CSR_MSCRATCH 0x340u   ///< Machine scratch.
#define ROCO_CSR_MEPC 0x341u       ///< Machine exception PC.
#define ROCO_CSR_MCAUSE 0x342u     ///< Machine trap cause.
#define ROCO_CSR_MTVAL 0x343u      ///< Machine trap value.
#define ROCO_CSR_MIP 0x344u        ///< Machine interrupt pending.
#define ROCO_CSR_MCYCLE 0xB00u     ///< Machine cycle counter.
#define ROCO_CSR_MINSTRET 0xB02u   ///< Machine instruction counter.
#define ROCO_CSR_MCYCLEH 0xB80u    ///< Machine cycle counter high half.
#define ROCO_CSR_MINSTRETH 0xB82u  ///< Machine instruction counter high half.
#define ROCO_CSR_CYCLE 0xC00u      ///< User cycle counter.
#define ROCO_CSR_INSTRET 0xC02u    ///< User instruction counter.
#define ROCO_CSR_VL 0xC20u         ///< Vector length.
#define ROCO_CSR_VTYPE 0xC21u      ///< Vector type.
#define ROCO_CSR_VLENB 0xC22u      ///< Vector register length in bytes.
#define ROCO_CSR_MVENDORID 0xF11u  ///< Vendor identifier.
#define ROCO_CSR_MARCHID 0xF12u    ///< Architecture identifier.
#define ROCO_CSR_MIMPID 0xF13u     ///< Implementation identifier.
#define ROCO_CSR_MHARTID 0xF14u    ///< Hart identifier.
/// @}

/// @name Memory map
/// @{
#define ROCO_SDRAM_BASE 0x10000000u ///< SDRAM window base.
#define ROCO_SDRAM_SIZE 0x02000000u ///< SDRAM window size (32 MiB).
#define ROCO_SDRAM_END (ROCO_SDRAM_BASE + ROCO_SDRAM_SIZE) ///< First address after SDRAM.
#define ROCO_APB_BASE 0x80000000u   ///< Canonical APB peripheral base.
#define ROCO_APB_OFFSET_MASK 0xFFFFu ///< APB aliases every register by low 16 bits.
/// @}

/// @name APB register offsets
/// @{
#define ROCO_APB_UART_DATA 0x0000u       ///< UART RX data (read) / TX data (write).
#define ROCO_APB_UART_STATUS 0x0004u     ///< UART status bits.
#define ROCO_APB_LEDS 0x0010u            ///< LED register.
#define ROCO_APB_BUTTONS 0x0014u         ///< Button register.
#define ROCO_APB_MTIME_LO 0x0018u        ///< Shared `mtime` low half.
#define ROCO_APB_MTIME_HI 0x001Cu        ///< Shared `mtime` high half.
#define ROCO_APB_MTIMECMP0_LO 0x0020u    ///< Hart 0 `mtimecmp` low half.
#define ROCO_APB_MTIMECMP0_HI 0x0024u    ///< Hart 0 `mtimecmp` high half.
#define ROCO_APB_TIMER_PENDING0 0x0028u  ///< Hart 0 timer pending.
#define ROCO_APB_TIMER_PENDING1 0x002Cu  ///< Hart 1 timer pending.
#define ROCO_APB_SWIP0 0x0050u           ///< Hart 0 software interrupt pending.
#define ROCO_APB_SWIP1 0x0054u           ///< Hart 1 software interrupt pending.
#define ROCO_APB_MTIMECMP1_LO 0x0060u    ///< Hart 1 `mtimecmp` low half.
#define ROCO_APB_MTIMECMP1_HI 0x0064u    ///< Hart 1 `mtimecmp` high half.
#define ROCO_APB_BOOT_STATUS 0x0100u     ///< Boot loader status.
#define ROCO_APB_BOOT_BASE 0x0104u       ///< Loaded image base.
#define ROCO_APB_BOOT_RESTART 0x0108u    ///< Write to restart the boot loader.
#define ROCO_APB_WARM_BOOT 0x010Cu       ///< Warm-boot capability/entry.
#define ROCO_APB_HART1_ADDR 0x0110u      ///< Hart 1 entry mailbox.
#define ROCO_APB_HART1_RELEASE 0x0114u   ///< Write to release hart 1.
#define ROCO_APB_FLASH_CAP 0x0200u       ///< SPI flash capability (`RFL1`).
#define ROCO_APB_FLASH_CS 0x0204u        ///< SPI flash chip select and busy.
#define ROCO_APB_FLASH_DATA 0x0208u      ///< SPI flash transmit/receive byte.
#define ROCO_APB_TOHOST 0x1000u          ///< Test exit code; write halts both harts.
/// @}

/// @name SPI NOR flash slot
/// The model backs only the 1 MiB OS slot in the final MiB of the W25Q128.
/// The FPGA configuration region below it is never modelled or written.
/// @{
#define ROCO_FLASH_SLOT_BASE 0x00F00000u  ///< First byte of the OS slot.
#define ROCO_FLASH_SLOT_SIZE 0x00100000u  ///< OS slot size (1 MiB).
#define ROCO_FLASH_SLOT_END (ROCO_FLASH_SLOT_BASE + ROCO_FLASH_SLOT_SIZE) ///< End.
#define ROCO_FLASH_PAGE_SIZE 256u         ///< Page-program unit.
#define ROCO_FLASH_SECTOR_SIZE 4096u      ///< Sector-erase unit.
#define ROCO_FLASH_HEADER_BYTES 16u       ///< ROCO packet header size.
#define ROCO_FLASH_MAX_PAYLOAD 0x00080000u ///< Largest accepted payload.
#define ROCO_FLASH_CAP_MAGIC 0x52464C31u  ///< Capability value (`RFL1`).
#define ROCO_FLASH_CS_SELECTED 0x1u       ///< Chip select is asserted.
#define ROCO_FLASH_CS_BUSY 0x2u           ///< Byte engine busy (always clear).
#define ROCO_FLASH_STATUS_WIP 0x1u        ///< Write in progress.
#define ROCO_FLASH_STATUS_WEL 0x2u        ///< Write-enable latch is set.
/// @}

/// @name Warm boot
/// @{
#define ROCO_WARM_BOOT_MAGIC 0x52425731u ///< Capability value read at `0x10c`.
/// @}

/// @name UART status bits
/// @{
#define ROCO_UART_TX_READY (1u << 0)  ///< Transmit FIFO has room.
#define ROCO_UART_RX_VALID (1u << 1)  ///< Receive FIFO has a byte.
#define ROCO_UART_RX_OVERFLOW (1u << 3) ///< Receive FIFO dropped a byte.
/// @}

/// @brief Test whether an address falls in the SDRAM window.
/// @param addr Byte address to classify.
/// @return Nonzero when @p addr is inside the 32 MiB SDRAM window.
static inline int roco_addr_in_sdram(uint32_t addr) {
  return (uint32_t)(addr - ROCO_SDRAM_BASE) < ROCO_SDRAM_SIZE;
}

/// @brief Test whether an address falls in the modelled flash OS slot.
/// @param addr Byte address to classify.
/// @return Nonzero when @p addr is inside the 1 MiB OS slot.
static inline int roco_addr_in_flash_slot(uint32_t addr) {
  return (uint32_t)(addr - ROCO_FLASH_SLOT_BASE) < ROCO_FLASH_SLOT_SIZE;
}

#endif

/// @file timer.c
/// @brief Shared machine timer and software-interrupt register model.
///
/// @details
/// `mtime` is a 64-bit counter shared by both harts and advanced by
/// `machine_step()`. Each hart has an independent 64-bit compare register
/// and a software interrupt pending bit. The timer pending registers expose
/// the same comparison the RTL uses (`mtime >= mtimecmp`), but milestone 1
/// does not deliver interrupts into the harts.
///
/// Writes to either half of a compare register merge only the byte lanes
/// selected by the APB strobes.
///
/// @see machine.h
/// @see arch.h

#include "roco_model/machine.h"

/* Clear shared time, compare values, and software pending bits. */
void timer_init(machine_t *m) {
  m->mtime = 0;
  m->timer.mtimecmp[0] = 0;
  m->timer.mtimecmp[1] = 0;
  m->timer.swip[0] = 0;
  m->timer.swip[1] = 0;
}

/* Advance shared machine time by one tick. */
void timer_tick(machine_t *m) { m->mtime++; }

/* Read the shared machine time. */
uint64_t timer_mtime(const machine_t *m) { return m->mtime; }

/* Report a hart's timer pending state. */
int timer_pending(const machine_t *m, int hart) {
  if ((hart < 0) || (hart > 1)) {
    return 0;
  }
  return (m->mtime >= m->timer.mtimecmp[hart]) ? 1 : 0;
}

/// @brief Merge one write into a 64-bit compare register.
/// @param compare Register being updated.
/// @param value Value shifted into its original byte lanes.
/// @param strobes Active byte strobes.
static void timer_merge_compare(uint64_t *compare, uint32_t value,
                                uint8_t strobes) {
  const uint32_t low =
      roco_merge_strobes((uint32_t)(*compare & 0xFFFFFFFFu), value, strobes);
  *compare = ((*compare & 0xFFFFFFFF00000000ull) | (uint64_t)low);
}

/* Read a timer or software-interrupt register word. */
uint32_t timer_read(const machine_t *m, uint32_t offset) {
  switch (offset) {
  case ROCO_APB_MTIME_LO:
    return (uint32_t)(m->mtime & 0xFFFFFFFFu);
  case ROCO_APB_MTIME_HI:
    return (uint32_t)(m->mtime >> 32);
  case ROCO_APB_MTIMECMP0_LO:
    return (uint32_t)(m->timer.mtimecmp[0] & 0xFFFFFFFFu);
  case ROCO_APB_MTIMECMP0_HI:
    return (uint32_t)(m->timer.mtimecmp[0] >> 32);
  case ROCO_APB_TIMER_PENDING0:
    return (uint32_t)timer_pending(m, 0);
  case ROCO_APB_TIMER_PENDING1:
    return (uint32_t)timer_pending(m, 1);
  case ROCO_APB_SWIP0:
    return m->timer.swip[0] & 0x1u;
  case ROCO_APB_SWIP1:
    return m->timer.swip[1] & 0x1u;
  case ROCO_APB_MTIMECMP1_LO:
    return (uint32_t)(m->timer.mtimecmp[1] & 0xFFFFFFFFu);
  case ROCO_APB_MTIMECMP1_HI:
    return (uint32_t)(m->timer.mtimecmp[1] >> 32);
  default:
    return 0;
  }
}

/* Write a timer or software-interrupt register word. */
void timer_write(machine_t *m, uint32_t offset, uint32_t value,
                 uint8_t strobes) {
  switch (offset) {
  case ROCO_APB_MTIMECMP0_LO:
    timer_merge_compare(&m->timer.mtimecmp[0], value, strobes);
    break;
  case ROCO_APB_MTIMECMP0_HI: {
    const uint32_t low = (uint32_t)(m->timer.mtimecmp[0] & 0xFFFFFFFFu);
    const uint32_t high = roco_merge_strobes(
        (uint32_t)(m->timer.mtimecmp[0] >> 32), value, strobes);
    m->timer.mtimecmp[0] = ((uint64_t)high << 32) | low;
    break;
  }
  case ROCO_APB_MTIMECMP1_LO:
    timer_merge_compare(&m->timer.mtimecmp[1], value, strobes);
    break;
  case ROCO_APB_MTIMECMP1_HI: {
    const uint32_t low = (uint32_t)(m->timer.mtimecmp[1] & 0xFFFFFFFFu);
    const uint32_t high = roco_merge_strobes(
        (uint32_t)(m->timer.mtimecmp[1] >> 32), value, strobes);
    m->timer.mtimecmp[1] = ((uint64_t)high << 32) | low;
    break;
  }
  case ROCO_APB_SWIP0:
    if ((strobes & 0x1u) != 0u) {
      m->timer.swip[0] = value & 0x1u;
    }
    break;
  case ROCO_APB_SWIP1:
    if ((strobes & 0x1u) != 0u) {
      m->timer.swip[1] = value & 0x1u;
    }
    break;
  default:
    break;
  }
}

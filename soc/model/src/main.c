/// @file main.c
/// @brief Command-line driver for the fast Roco model.
///
/// @details
/// Loads a flat binary into SDRAM, runs one instruction at a time until a
/// `tohost` write halts both harts or the step limit is reached, and reports
/// `roco-model: PASS exit=...` or `roco-model: FAIL exit=...` on stderr.
/// The process exits with status zero only for a PASS.
///
/// @see machine.h
/// @see arch.h

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "roco_model/machine.h"

/// @brief Print the accepted command line.
/// @param program Program name from `argv[0]`.
static void usage(const char *program) {
  (void)fprintf(
      stderr,
      "usage: %s --bin FILE [--base ADDR] [--max-steps N] [--trace]\n",
      program);
}

/// @brief Parse an unsigned integer using the C literal syntax.
/// @param text Text to parse.
/// @param value Output value.
/// @return Zero on success, or -1 when the text is not a valid integer.
static int parse_u64(const char *text, uint64_t *value) {
  char *end = NULL;
  errno = 0;
  const unsigned long long parsed = strtoull(text, &end, 0);
  if ((errno != 0) || (end == text) || (*end != '\0')) {
    return -1;
  }
  *value = (uint64_t)parsed;
  return 0;
}

/// @brief Load, run, and report a flat binary image.
/// @param argc Argument count.
/// @param argv Argument vector.
/// @return Zero for a PASS, one for any failure.
int main(int argc, char *argv[]) {
  const char *binary = NULL;
  uint32_t base = ROCO_SDRAM_BASE;
  uint64_t max_steps = UINT64_MAX;
  int trace = 0;

  for (int index = 1; index < argc; index++) {
    if (strcmp(argv[index], "--bin") == 0) {
      if (++index >= argc) {
        usage(argv[0]);
        return 1;
      }
      binary = argv[index];
    } else if (strcmp(argv[index], "--base") == 0) {
      uint64_t parsed = 0;
      if ((++index >= argc) || (parse_u64(argv[index], &parsed) != 0) ||
          (parsed > UINT32_MAX)) {
        usage(argv[0]);
        return 1;
      }
      base = (uint32_t)parsed;
    } else if (strcmp(argv[index], "--max-steps") == 0) {
      if ((++index >= argc) || (parse_u64(argv[index], &max_steps) != 0)) {
        usage(argv[0]);
        return 1;
      }
    } else if (strcmp(argv[index], "--trace") == 0) {
      trace = 1;
    } else {
      usage(argv[0]);
      return 1;
    }
  }

  if (binary == NULL) {
    usage(argv[0]);
    return 1;
  }

  machine_t machine;
  machine_init(&machine);
  machine.trace = trace;

  if (machine_load_bin(&machine, binary, base) != 0) {
    (void)fprintf(stderr, "roco-model: cannot load %s at 0x%08" PRIx32 "\n",
                  binary, base);
    machine_free(&machine);
    return 1;
  }

  int done = 0;
  for (uint64_t step = 0; step < max_steps; step++) {
    if (machine_step(&machine) != 0) {
      done = 1;
      break;
    }
  }

  const int passed = (done != 0) && (machine.halted != 0) &&
                     (machine.exit_code == 1u);
  (void)fprintf(stderr, "roco-model: %s exit=%" PRIu32 "\n",
                passed ? "PASS" : "FAIL", machine.exit_code);
  machine_free(&machine);
  return passed ? 0 : 1;
}

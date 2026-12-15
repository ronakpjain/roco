/// @file uart.c
/// @brief UART register model with a host transmit sink and nonblocking input.
///
/// @details
/// Transmit bytes are delivered synchronously to a settable sink. The
/// default sink writes to stdout and flushes after every byte, so bytes are
/// never dropped, including NUL. The status register always reports
/// `tx_ready`, matching a model that has no baud timing.
///
/// Receive input comes from either a host-provided script string or
/// nonblocking stdin. Stdin is polled, never read blockingly, and a single
/// EOT byte is queued at end of input, mirroring `soc/sim/uart_console.cpp`.
/// A status read reports and clears the overflow flag; a data read pops the
/// oldest queued byte.
///
/// @see machine.h
/// @see arch.h

/* poll(), read(), and STDIN_FILENO are POSIX, not strict ISO C11. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "roco_model/machine.h"

/// @brief Default transmit sink: write one byte to stdout and flush.
/// @param ctx Unused context.
/// @param byte Byte to write, including NUL.
static void uart_stdout_sink(void *ctx, uint8_t byte) {
  (void)ctx;
  (void)fputc((int)byte, stdout);
  (void)fflush(stdout);
}

/* Initialize the UART and install the stdout sink. */
void uart_init(machine_t *m) {
  memset(&m->uart, 0, sizeof(m->uart));
  m->uart.sink = uart_stdout_sink;
  m->uart.sink_ctx = NULL;
}

/* Replace the transmit byte consumer. */
void uart_set_tx_sink(machine_t *m, roco_uart_sink_t sink, void *ctx) {
  m->uart.sink = (sink != NULL) ? sink : uart_stdout_sink;
  m->uart.sink_ctx = (sink != NULL) ? ctx : NULL;
}

/* Select a string as the receive source instead of stdin. */
void uart_set_rx_script(machine_t *m, const char *script) {
  m->uart.script = script;
  m->uart.script_pos = 0;
}

/* Push one byte into the receive FIFO. */
void uart_rx_feed(machine_t *m, uint8_t byte) {
  uart_state_t *uart = &m->uart;
  if (uart->count >= ROCO_UART_FIFO_SIZE) {
    uart->overflow = 1;
    return;
  }
  uart->fifo[uart->head] = byte;
  uart->head = (uart->head + 1u) % ROCO_UART_FIFO_SIZE;
  uart->count++;
}

/// @brief Fill the receive FIFO from the script, if one is selected.
/// @param m Machine owning the UART.
static void uart_poll_script(machine_t *m) {
  uart_state_t *uart = &m->uart;
  while ((uart->script[uart->script_pos] != '\0') &&
         (uart->count < ROCO_UART_FIFO_SIZE)) {
    uart_rx_feed(m, (uint8_t)uart->script[uart->script_pos]);
    uart->script_pos++;
  }
}

/* Poll host stdin without blocking and queue an EOT at end of input. */
void uart_poll_stdin(machine_t *m) {
  uart_state_t *uart = &m->uart;
  if (uart->script != NULL) {
    uart_poll_script(m);
    return;
  }

  while (uart->count < ROCO_UART_FIFO_SIZE) {
    struct pollfd input;
    input.fd = STDIN_FILENO;
    input.events = POLLIN;
    input.revents = 0;

    const int ready = poll(&input, 1, 0);
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      return;
    }
    if (ready == 0) {
      return;
    }
    if ((input.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) == 0) {
      return;
    }

    unsigned char byte = 0;
    const ssize_t received = read(STDIN_FILENO, &byte, 1);
    if (received == 1) {
      uart_rx_feed(m, (uint8_t)byte);
      continue;
    }
    if (received == 0) {
      if (!uart->eof_seen) {
        uart->eof_seen = 1;
        uart_rx_feed(m, 0x04u);
      }
      return;
    }
    if (errno == EINTR) {
      continue;
    }
    if ((input.revents & (POLLERR | POLLNVAL)) != 0) {
      if (!uart->eof_seen) {
        uart->eof_seen = 1;
        uart_rx_feed(m, 0x04u);
      }
      return;
    }
    return;
  }
}

/* Read a UART register word. */
uint32_t uart_read(machine_t *m, uint32_t offset) {
  uart_state_t *uart = &m->uart;
  if (offset == ROCO_APB_UART_DATA) {
    uart_poll_stdin(m);
    if (uart->count == 0u) {
      return 0;
    }
    const uint8_t byte = uart->fifo[uart->tail];
    uart->tail = (uart->tail + 1u) % ROCO_UART_FIFO_SIZE;
    uart->count--;
    return (uint32_t)byte;
  }
  if (offset == ROCO_APB_UART_STATUS) {
    uart_poll_stdin(m);
    uint32_t status = ROCO_UART_TX_READY;
    if (uart->count != 0u) {
      status |= ROCO_UART_RX_VALID;
    }
    if (uart->overflow != 0) {
      status |= ROCO_UART_RX_OVERFLOW;
    }
    uart->overflow = 0;
    return status;
  }
  return 0;
}

/* Write a UART register word. */
void uart_write(machine_t *m, uint32_t offset, uint32_t value,
                uint8_t strobes) {
  if ((offset == ROCO_APB_UART_DATA) && ((strobes & 0x1u) != 0u)) {
    if (m->uart.sink != NULL) {
      m->uart.sink(m->uart.sink_ctx, (uint8_t)(value & 0xFFu));
    }
  }
}

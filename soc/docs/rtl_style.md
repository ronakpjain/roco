# RTL documentation style

The SystemVerilog sources are the primary reference for the design. This
page defines the comment convention, the generated reference, and the
review checklist that keeps the two in sync.

## Why a project-specific convention

Doxygen has no SystemVerilog parser. Rather than depend on a third-party
filter, `scripts/gen_rtl_docs.py` reads a small, documented subset of
Doxygen-style comments directly from the RTL and emits Markdown. Doxygen
then renders those pages together with the architecture notes. The same
script runs in `--check` mode from `make`, so a module cannot lose its
interface documentation without failing the normal build.

The convention is deliberately close to Doxygen so editors and future
tools can reuse the tags:

| Tag | Use |
|---|---|
| `@file` | File name in the first comment block. Required. |
| `@brief` | One-sentence purpose. Required for the file and every module. |
| `@details` | Behaviour, protocol, timing, and invariants. Required for modules. |
| `@note` | A hazard, limit, or synthesis constraint. |
| `@see` | Related modules or documents. |
| `@name` / `@{` / `@}` | Document a group of related ports once. |

## File header

Every `.sv` and `.svh` file starts with:

```systemverilog
/// @file roco_example.sv
/// @brief One-line purpose of this file.
///
/// @details
/// What the file contains and why it is separate. Mention the clock and
/// reset domains, the external protocol, and any ordering rule a reader
/// must know before changing the implementation.
///
/// @see roco_related_module
```

The header comes before `` `default_nettype none`` and any includes.

## Module header

The module doc block sits immediately above the `module` keyword. Keep a
blank line between the file header and this block so the generator can
associate it with the module rather than the file.

```systemverilog
/// @brief Five-stage RV32I execute unit.
///
/// @details
/// Resolves branches in EX, owns the CSR file, and presents the data-cache
/// lookup address. A redirect is emitted only while the pipeline is not
/// stalled, so older instructions commit first.
///
/// @note The EX/MEM payload advances every cycle; only its valid bit is
/// qualified by a stall or cancel.
///
/// @see roco_cpu_id_stage
module roco_cpu_ex_stage #(
    /// Pipeline width in bits.
    parameter int XLEN = 32
) (
    /// Core clock.
    input logic clk,
    ...
);
```

Document the *contract*, not the type: who drives a signal, when it is
valid, what a stall means, and which side owns a handshake. The port
widths are already in the declaration and are extracted automatically.

## Parameters and ports

Use a trailing `///<` comment for a one-line description:

```systemverilog
  input logic clk,  ///< Core clock.
  input logic rst,  ///< Synchronous, active-high reset.
```

Use a preceding `///` comment for a longer description, or a group for a
bus whose members share one contract:

```systemverilog
  /// @name AXI4 read-address channel
  /// @{
  input axi4_ar_t ar,
  output logic ar_ready,
  /// @}

  /// @name AXI4 read-data channel
  /// @{
  input axi4_r_t r,
  output logic r_ready,
  /// @}
```

Every port must have either its own comment or membership in a documented
`@name` group. `` `ifdef`` blocks inside a port list are marked as
conditional in the generated tables, so formal-only hooks stay visible
without cluttering the main interface.

## What belongs in the comments

* **Clock and reset**: which domain, edge, and reset style.
* **Handshakes**: who asserts valid, when payload is stable, and what a
  ready or stall means.
* **Ordering**: which events are mutually exclusive and which must
  complete before another starts.
* **Latency**: registered versus combinational paths when it matters.
* **Resource mapping**: block RAM, DSP, carry-chain, or LUT-RAM choices
  that the code shape depends on.
* **Invariants**: properties a future editor must not break, especially
  where formal checks rely on the structure.
* **Limits**: unimplemented modes, excluded addresses, or protocol
  restrictions.

Avoid restating the code. A comment such as "increment the counter" on
`counter <= counter + 1` adds no information; explain why the counter is
there, what it bounds, and what happens at the boundary.

## Generated reference

```sh
make docs          # generate Markdown, then run Doxygen
make docs_check    # verify headers, parameters, and port coverage
```

The generated pages live in `build/docs/rtl/` and are not checked in.
`make docs_check` runs as part of `make`, so a missing module header or
undocumented port fails the same gate as formatting and lint.

## Refactoring guidance

* Keep one public module per file, named after the file.
* Keep the top-level board wrapper (`roco_top`) free of SoC policy. Board
  pins, PLLs, and reset synchronizers live there; bus and cache policy
  live below `roco_soc`.
* Put SoC integration blocks such as the coherence hub and fence
  sequencer in `rtl/soc/`. A block that owns a protocol state machine
  should have its own module, its own header, and its own unit test.
* Preserve signal names referenced by `formal/*.svh`: those checks are
  included inside the module and read its internal state directly.
* When a comment and the code disagree, treat the comment as a bug report
  until the intended contract is confirmed.

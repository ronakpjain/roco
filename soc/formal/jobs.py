"""Manifest of every formal verification job.

This file is the single source of truth for a job's top module, sources,
defines, parameters, bounds, mode overrides, and CI coverage.  Execution
details live in `runner.py`; this module should read like a table.

Conventions
-----------
* `sources` are relative to `soc/`.
* `defines` select checker fragments inside the RTL.  Each job names every
  feature it relies on explicitly instead of inheriting hidden defaults.
* `depth` bounds direct `bmc`/`cover` runs and `bmc-fast`.
* `engine`, `proof_depth` and `lowering` configure `prove`.
* `cover` and `prove` overrides only state what differs from the base.
* `riscv_formal` names upstream reference files the runner appends.
"""

from __future__ import annotations

from dataclasses import replace

from runner import (
    CiCase,
    CoverConfig,
    Job,
    ProveConfig,
    RiscvFormal,
    default_soc_sources,
    glob_sources,
)

JOBS: dict[str, Job] = {}


def _p(**kwargs: object) -> tuple[tuple[str, str], ...]:
    return tuple((name, str(value)) for name, value in kwargs.items())


def _job(name: str, top: str, sources: tuple[str, ...], **kwargs: object) -> Job:
    return Job(name=name, top=top, sources=sources, **kwargs)


def _add(job: Job) -> None:
    if job.name in JOBS:
        raise SystemExit(f"duplicate job: {job.name}")
    JOBS[job.name] = job


CORE_RTL = glob_sources("rtl/core/*.sv")
SOC_RTL = default_soc_sources()
RVFI_SOURCES = CORE_RTL + ("formal/harness/core/rvfi_rv32i.sv", "formal/harness/core/rvfi_rv32a_model.sv")

RVFI_BASE = (
    "ROCO_RVFI",
    "ROCO_RVFI_RV32I_CHECKS",
    "RISCV_FORMAL_XLEN=32",
    "RISCV_FORMAL_ILEN=32",
    "RISCV_FORMAL_ALIGNED_MEM",
)
RVFI_ISA_EXTRA = (
    "ROCO_RVFI_GPR_STATE",
    "ROCO_RVFI_GPR_WRITEBACK_CHECKS",
    "ROCO_RVFI_FORWARD_CHECKS",
    "ROCO_RVFI_INSN_CHECKS",
    "ROCO_RVFI_NO_DIV_CHECKS",
    "ROCO_RVFI_PC_CHECKS",
)

SOC_CONTROL = ("ROCO_SOC_CONTROL_FORMAL",)
SOC_MMIO = SOC_CONTROL + ("ROCO_SOC_MMIO_FORMAL",)
SOC_RAM = (
    "ROCO_SOC_RAM_FORMAL",
    "ROCO_SOC_FENCE_FORMAL",
)
SOC_DC_CLIENT = SOC_RAM + ("ROCO_SOC_DC_CLIENT_FORMAL",)
SOC_SDRAM = SOC_DC_CLIENT + (
    "ROCO_SOC_SDRAM_MEMORY_FORMAL",
    "ROCO_SDRAM_ADAPTER_FORMAL",
    "ROCO_SDRAM_PIN_FORMAL",
    "ROCO_SDRAM_LINK_FORMAL",
    "ROCO_SDRAM_MEMORY_FORMAL",
)
SOC_DCACHE = SOC_SDRAM + (
    "ROCO_DCACHE_MEMORY_FORMAL",
    "ROCO_SOC_DCACHE_MEMORY_FORMAL",
)
SOC_ICACHE = SOC_DCACHE + (
    "ROCO_ICACHE_FORMAL",
    "ROCO_SOC_ICACHE_MEMORY_FORMAL",
)
SOC_FETCH = SOC_ICACHE + ("ROCO_SOC_FETCH_MEMORY_FORMAL",)
SOC_RETIRE = SOC_FETCH + ("ROCO_SOC_RETIRE_MEMORY_FORMAL",)

# Cover-only fast boot: no boot image, short SDRAM power-up, two-line caches.
FAST_COVER = _p(
    BOOT_OVERRIDE=1,
    CLK_HZ=520000,
    SDRAM_POWERUP=8,
    ICACHE_LINES=2,
    DCACHE_LINES=2,
)


def _fast_cover() -> CoverConfig:
    return CoverConfig(fast_parameters=FAST_COVER, fast_depth=80)


def _scripted_cover(
    *,
    keep: tuple[str, ...],
    program: str | None = None,
) -> CoverConfig:
    """Cover configuration for the short external MMIO programs.

    The program parameter is cover-only; the production proof keeps the normal
    boot path.  These programs run on hart 0, so hart-1 cover targets are
    excluded from the selection.
    """

    params = _p(SdramPowerup=8, MmioOnly=1)
    if program is not None:
        params += ((program, "1"),)
    return CoverConfig(
        top="soc_mmio_memory",
        add_sources=("formal/harness/soc/soc_mmio_memory.sv",),
        parameters=params,
        depth=160,
        keep_checkers=keep,
    )


# --------------------------------------------------------------- core RVFI
# All RVFI-stream cover searches share one bound (18 cycles) in the old
# runner; keep that policy in one place instead of repeating it per job.
RVFI_COVER = CoverConfig(depth=18)
_add(
    _job(
        "core",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE,
        depth=9,
        family="core",
        riscv_formal=RiscvFormal(),
        description="bounded RV32I instruction semantics on the bare core",
    )
)
_add(
    _job(
        "core-accounting",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE,
        parameters=_p(AccountingOnly=1),
        depth=9,
        family="core",
        riscv_formal=RiscvFormal(),
        description="retirement order, trap exclusion and event accounting",
    )
)
_add(
    _job(
        "core-memory",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE,
        parameters=_p(CoherentMemory=1, StallMemory=1),
        depth=9,
        family="core",
        riscv_formal=RiscvFormal(),
        cover=RVFI_COVER,
        description="RVFI data-port handshake, address/mask and one-word store history",
    )
)
_add(
    _job(
        "core-memory-port",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE,
        parameters=_p(CoherentMemory=1, AccountingOnly=1),
        depth=9,
        family="core",
        riscv_formal=RiscvFormal(),
        description="data-port handshake and retirement accounting without ISA semantics",
    )
)
_add(
    _job(
        "core-atomic",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE + ("ROCO_RVFI_RV32A_CHECKS",),
        parameters=_p(CoherentMemory=1, Atomics=1),
        depth=10,
        family="core",
        riscv_formal=RiscvFormal(),
        description="bounded LR/SC and AMO effects on the core",
    )
)
_add(
    _job(
        "core-atomic-stream",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE
        + ("ROCO_RVFI_RV32A_CHECKS",)
        + RVFI_ISA_EXTRA
        + ("ROCO_ATOMIC_STREAM_CHECKS",),
        parameters=_p(CoherentMemory=1, Atomics=1),
        depth=9,
        family="core",
        riscv_formal=RiscvFormal(),
        engine="smtbmc bitwuzla",
        proof_depth=6,
        lowering="memory_map -rom-only; opt",
        description="unbounded mixed RV32I/A streams with reservations",
    )
)
_add(
    _job(
        "core-irq",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE + ("ROCO_IRQ_PIPELINE_CHECKS",),
        parameters=_p(AccountingOnly=1, StallMemory=1),
        depth=52,
        family="core",
        riscv_formal=RiscvFormal(),
        engine="smtbmc bitwuzla",
        proof_depth=7,
        lowering="memory_map -rom-only; opt",
        description="interrupt entry precision on the real pipeline",
    )
)
_add(
    _job(
        "core-gpr",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE
        + (
            "ROCO_RVFI_GPR_WRITEBACK_CHECKS",
            "ROCO_RVFI_NO_DIV_CHECKS",
            "ROCO_RVFI_GPR_STATE",
        ),
        parameters=_p(AccountingOnly=1, RegisterOnly=1),
        depth=9,
        family="core",
        riscv_formal=RiscvFormal(),
        prove=ProveConfig(
            add_defines=(
                "ROCO_FORMAL_SIMPLE_FETCH",
                "ROCO_RVFI_NO_DIV_INDUCTION",
                "ROCO_RVFI_FORWARD_CHECKS",
            ),
            engine="smtbmc bitwuzla",
            depth=8,
            lowering="",
        ),
        description="architectural register operand scoreboard",
    )
)
_add(
    _job(
        "core-gpr-writeback",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE + ("ROCO_RVFI_GPR_WRITEBACK_CHECKS",),
        parameters=_p(AccountingOnly=1),
        depth=9,
        family="core",
        riscv_formal=RiscvFormal(),
        description="WB-stage writes match the previous RVFI retirement",
    )
)
_add(
    _job(
        "core-gpr-storage",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE
        + (
            "ROCO_RVFI_GPR_WRITEBACK_CHECKS",
            "ROCO_RVFI_NO_DIV_CHECKS",
            "ROCO_RVFI_GPR_STATE",
        ),
        parameters=_p(AccountingOnly=1, RegisterOnly=1, StorageOnly=1),
        depth=9,
        family="core",
        riscv_formal=RiscvFormal(),
        prove=ProveConfig(
            add_defines=(
                "ROCO_FORMAL_SIMPLE_FETCH",
                "ROCO_RVFI_NO_DIV_INDUCTION",
                "ROCO_RVFI_FORWARD_CHECKS",
            ),
            engine="smtbmc bitwuzla",
            depth=8,
            lowering="",
        ),
        description="physical GPR storage against the RVFI write history",
    )
)
_add(
    _job(
        "core-no-divide",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE
        + ("ROCO_RVFI_NO_DIV_CHECKS", "ROCO_RVFI_NO_DIV_INDUCTION"),
        parameters=_p(AccountingOnly=1),
        depth=9,
        family="core",
        riscv_formal=RiscvFormal(),
        engine="smtbmc bitwuzla",
        proof_depth=6,
        lowering="memory_map -rom-only; opt",
        description="RV32I fetch set cannot issue a divide or start the divider",
    )
)
_add(
    _job(
        "core-forward",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE
        + (
            "ROCO_RVFI_GPR_WRITEBACK_CHECKS",
            "ROCO_RVFI_NO_DIV_CHECKS",
            "ROCO_RVFI_GPR_STATE",
            "ROCO_RVFI_FORWARD_CHECKS",
            "ROCO_FORMAL_SIMPLE_FETCH",
        ),
        parameters=_p(AccountingOnly=1, RegisterOnly=1),
        depth=9,
        family="core",
        riscv_formal=RiscvFormal(),
        engine="smtbmc bitwuzla",
        proof_depth=6,
        lowering="",
        description="unbounded operand forwarding against architectural state",
    )
)
_add(
    _job(
        "core-isa",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE + RVFI_ISA_EXTRA,
        parameters=_p(CoherentMemory=1),
        depth=9,
        family="core",
        riscv_formal=RiscvFormal(),
        engine="smtbmc bitwuzla",
        proof_depth=6,
        lowering="",
        description="unbounded RV32I semantics, registers, PC and data port",
    )
)
_add(
    _job(
        "core-isa-stall",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE + RVFI_ISA_EXTRA + ("ROCO_RVFI_STALL_CHECKS",),
        parameters=_p(CoherentMemory=1, StallMemory=1),
        depth=9,
        family="core",
        riscv_formal=RiscvFormal(),
        engine="smtbmc bitwuzla",
        proof_depth=6,
        lowering="",
        description="RV32I semantics under arbitrary data-port backpressure",
    )
)
_add(
    _job(
        "core-multiply",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE + ("ROCO_FORMAL_MULTIPLY",),
        depth=9,
        family="core",
        riscv_formal=RiscvFormal(
            extra_models=("formal/harness/core/rvfi_isa_rv32i_mul.sv",),
            extra_insns=("mul", "mulh", "mulhsu", "mulhu"),
        ),
        description="mixed streams with real upstream RV32M multiply models",
    )
)
_add(
    _job(
        "core-m-stream",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE
        + (
            "ROCO_M_STREAM_CHECKS",
            "ROCO_RVFI_DIV_CHECKS",
            "ROCO_DIVIDER_FORMAL",
            "ROCO_RVFI_GPR_STATE",
            "ROCO_RVFI_GPR_WRITEBACK_CHECKS",
            "ROCO_RVFI_FORWARD_CHECKS",
            "ROCO_RVFI_NO_DIV_CHECKS",
            "ROCO_FORMAL_SIMPLE_FETCH",
        ),
        parameters=_p(AccountingOnly=1, RegisterOnly=1, StallMemory=1),
        depth=40,
        family="core",
        riscv_formal=RiscvFormal(),
        engine="smtbmc bitwuzla",
        proof_depth=7,
        lowering="memory_map -rom-only; opt",
        description="unbounded mixed RV32I/M streams and deferred divide writeback",
    )
)
_add(
    _job(
        "core-vector-mem-stream",
        "rvfi_rv32i",
        RVFI_SOURCES,
        defines=RVFI_BASE
        + (
            "ROCO_VECTOR_MEM_STREAM",
            "ROCO_VECTOR_REG_STATE",
            "ROCO_RVFI_GPR_STATE",
            "ROCO_RVFI_GPR_WRITEBACK_CHECKS",
        ),
        parameters=_p(AccountingOnly=1, RegisterOnly=1, StorageOnly=1, StallMemory=1),
        depth=24,
        family="core",
        riscv_formal=RiscvFormal(),
        engine="smtbmc bitwuzla",
        proof_depth=6,
        lowering="memory_map -rom-only; opt",
        description="unbounded vector memory streams with arbitrary stalls",
    )
)

# --------------------------------------------------- whole-core fixed programs
_add(
    _job(
        "core-csr-trap",
        "core_csr_trap",
        CORE_RTL + ("formal/harness/core/core_csr_trap.sv",),
        defines=("ROCO_RVFI",),
        depth=48,
        description="fixed CSR/ECALL/MRET program",
    )
)
_add(
    _job(
        "core-sv32-load",
        "core_sv32_load",
        CORE_RTL + ("formal/harness/core/core_sv32_load.sv",),
        defines=("ROCO_RVFI",),
        depth=55,
        description="fixed Sv32 MPRV load and execute-only fault",
    )
)
_add(
    _job(
        "core-vector-copy",
        "core_vector_copy",
        CORE_RTL + ("formal/harness/core/core_vector_copy.sv",),
        defines=("ROCO_RVFI",),
        depth=20,
        description="fixed vector load/copy/store program at all EEWs",
    )
)
_add(
    _job(
        "core-divide-interlock",
        "core_divide_interlock",
        CORE_RTL + ("formal/harness/core/core_divide_interlock.sv",),
        defines=("ROCO_RVFI", "ROCO_RVFI_DIV_CHECKS"),
        depth=45,
        description="fixed divide program against the real divider",
    )
)
_add(
    _job(
        "core-divide-cutpoint",
        "core_divide_interlock",
        tuple(s for s in CORE_RTL if not s.endswith("roco_cpu_divider.sv"))
        + ("formal/harness/core/divider_cutpoint.sv", "formal/harness/core/core_divide_interlock.sv"),
        defines=("ROCO_RVFI", "ROCO_RVFI_DIV_CHECKS", "ROCO_FORMAL_DIV_CUTPOINT"),
        depth=45,
        description="fixed divide program with a proved divider cutpoint",
    )
)

# ------------------------------------------------------------- unit contracts
_add(
    _job(
        "csr-trap",
        "csr_trap_contract",
        (
            "rtl/core/roco_cpu_counters.sv",
            "rtl/core/roco_cpu_csr.sv",
            "rtl/core/roco_cpu_irq.sv",
            "formal/harness/units/csr_trap_contract.sv",
        ),
        depth=12,
        description="CSR trap, delegation and interrupt priority contract",
    )
)
_add(
    _job(
        "mul-prod",
        "mul_prod_contract",
        ("rtl/core/roco_cpu_mul_prod.sv", "formal/harness/units/mul_prod_contract.sv"),
        depth=2,
        description="signed partial products from the four DSP multipliers",
    )
)
_add(
    _job(
        "mul-recombine",
        "mul_recombine_contract",
        (
            "rtl/core/roco_cpu_mul_term.sv",
            "rtl/core/roco_cpu_mul_sum.sv",
            "formal/harness/units/mul_recombine_contract.sv",
        ),
        depth=2,
        description="carry-save recombination and low/high selection",
    )
)
_add(
    _job(
        "divider",
        "rv32m_divider_contract",
        ("rtl/core/roco_cpu_divider.sv", "formal/harness/units/rv32m_divider_contract.sv"),
        defines=("ROCO_DIVIDER_FORMAL",),
        depth=24,
        engine="smtbmc bitwuzla",
        proof_depth=4,
        lowering="",
        description="radix-2 DIV/REM reference for all operands",
    )
)
_add(
    _job(
        "atomic-mem",
        "rv32a_mem_contract",
        (
            "rtl/core/roco_cpu_mem_stage.sv",
            "rtl/core/roco_cpu_addsub.sv",
            "rtl/core/roco_cpu_amo.sv",
            "rtl/core/roco_cpu_reservation.sv",
            "rtl/core/roco_cpu_mul_sum.sv",
            "formal/harness/units/rv32a_mem_contract.sv",
        ),
        depth=12,
        description="MEM-stage atomics against a coherent two-word model",
    )
)
_add(
    _job(
        "scalar-regs",
        "roco_cpu_regfile",
        ("rtl/core/roco_cpu_regfile.sv",),
        defines=("ROCO_REGFILE_FORMAL",),
        depth=7,
        engine="smtbmc bitwuzla",
        proof_depth=4,
        lowering="",
        description="physical GPR file, read ports and write priority",
    )
)
_add(
    _job(
        "vector-regs",
        "vector_regs_contract",
        ("rtl/core/roco_cpu_vec.sv", "formal/harness/units/vector_regs_contract.sv"),
        depth=9,
        engine="smtbmc bitwuzla",
        proof_depth=4,
        lowering="",
        description="vector register file read/write semantics",
    )
)
_add(
    _job(
        "vector-execute",
        "roco_cpu_vec_execute",
        (
            "rtl/core/roco_cpu_vec_execute.sv",
            "rtl/core/roco_cpu_vec_alu.sv",
            "rtl/core/roco_cpu_vec_reduce.sv",
        ),
        defines=("ROCO_VECTOR_EXECUTE_FORMAL", "ROCO_VECTOR_REDUCE_FORMAL"),
        depth=2,
        engine="smtbmc bitwuzla",
        proof_depth=2,
        lowering="memory_map -rom-only; opt",
        description="combinational vector lane arithmetic and reductions",
    )
)
_add(
    _job(
        "sv32",
        "roco_cpu_mmu",
        ("rtl/core/roco_cpu_mmu.sv",),
        defines=("ROCO_SV32_FORMAL",),
        depth=24,
        engine="smtbmc bitwuzla",
        proof_depth=5,
        lowering="",
        description="Sv32 page walks, permissions, TLBs and flushes",
    )
)
_add(
    _job(
        "icache",
        "icache",
        ("rtl/mem/icache.sv",),
        defines=("ROCO_ICACHE_FORMAL",),
        depth=28,
        engine="smtbmc bitwuzla",
        proof_depth=4,
        lowering="",
        description="I-cache lookup, refill, invalidation and backing protocol",
    )
)
_add(
    _job(
        "if-cache",
        "if_cache_contract",
        (
            "rtl/mem/icache.sv",
            "rtl/core/roco_cpu_if_stage.sv",
            "formal/harness/mem/if_cache_contract.sv",
        ),
        defines=("ROCO_FETCH_PROTOCOL_CHECKS",),
        depth=27,
        engine="smtbmc bitwuzla",
        proof_depth=6,
        lowering="",
        description="fetch queue and I-cache PC stream contract",
    )
)
_add(
    _job(
        "dcache-memory",
        "dcache",
        ("rtl/mem/dcache.sv",),
        defines=("ROCO_DCACHE_MEMORY_FORMAL", "ROCO_DCACHE_LIVE_EQUIV_FORMAL"),
        parameters=_p(LINE_WORDS=8, NUM_LINES=128),
        depth=64,
        engine="smtbmc bitwuzla",
        proof_depth=6,
        lowering="opt_clean",
        cover=CoverConfig(parameters=_p(LINE_WORDS=8, NUM_LINES=4)),
        description="write-back D-cache coherence at one arbitrary word",
    )
)
_add(
    _job(
        "dcache-snoop",
        "dcache",
        ("rtl/mem/dcache.sv",),
        defines=("ROCO_DCACHE_SNOOP_FORMAL", "ROCO_DCACHE_LIVE_EQUIV_FORMAL"),
        parameters=_p(LINE_WORDS=8, NUM_LINES=128),
        depth=64,
        engine="smtbmc bitwuzla",
        proof_depth=6,
        lowering="opt_clean",
        cover=CoverConfig(parameters=_p(LINE_WORDS=8, NUM_LINES=4)),
        description="D-cache metadata safety under arbitrary snoops",
    )
)
_add(
    _job(
        "sdram-pins",
        "sdram_ctrl",
        ("rtl/mem/sdram_ctrl.sv", "rtl/mem/sdram_cmd_decode.sv"),
        defines=("ROCO_SDRAM_PIN_FORMAL",),
        depth=8,
        engine="smtbmc bitwuzla",
        proof_depth=8,
        lowering="opt_clean",
        cover=CoverConfig(
            parameters=_p(T_POWERUP=8, REFRESH_CYCLES=64),
            depth=180,
        ),
        description="SDRAM command pins, bursts, refresh and read assembly",
    )
)
_add(
    _job(
        "axi-cdc-writes",
        "axi_cdc_contract",
        ("rtl/bus/axi_cdc_bridge.sv", "formal/harness/bus/axi_cdc_contract.sv"),
        defines=("ROCO_SOC_SDRAM_MEMORY_FORMAL",),
        depth=16,
        engine="smtbmc bitwuzla",
        description="single-clock AXI CDC write slot accounting under backpressure",
    )
)
_add(
    _job(
        "axi-mem-master",
        "axi_mem_master_contract",
        ("rtl/bus/axi4_mem_master.sv", "formal/harness/bus/axi_mem_master_contract.sv"),
        depth=12,
        description="AXI memory master handshake and response conversion",
    )
)
_add(
    _job(
        "bridge",
        "axi_apb_contract",
        ("rtl/bus/axi4_apb_bridge.sv", "formal/harness/bus/axi_apb_contract.sv"),
        depth=10,
        description="AXI4 to APB4 bridge protocol and scoreboard",
    )
)
_add(
    _job(
        "bridge-invariant",
        "axi_apb_contract",
        ("rtl/bus/axi4_apb_bridge.sv", "formal/harness/bus/axi_apb_contract.sv"),
        defines=("ROCO_APB_BRIDGE_INVARIANT_FORMAL",),
        depth=10,
        description="bridge state invariants under the single-beat input contract",
    )
)
_add(
    _job(
        "xbar",
        "axi_xbar_contract",
        (
            "rtl/bus/axi4_xbar.sv",
            "rtl/bus/axi4_register_slice.sv",
            "formal/harness/bus/axi_xbar_contract.sv",
        ),
        depth=12,
        proof_timeout=900,
        description="five-master, two-slave AXI4 crossbar routing",
    )
)
_add(
    _job(
        "sdram-adapter",
        "axi_sdram_contract",
        ("rtl/bus/axi4_sdram_adapter.sv", "formal/harness/bus/axi_sdram_contract.sv"),
        defines=("ROCO_SDRAM_ADAPTER_FORMAL",),
        depth=36,
        engine="smtbmc bitwuzla",
        proof_depth=5,
        lowering="opt_clean",
        cover=CoverConfig(
            deep_defines=("ROCO_SDRAM_DEEP_COVER",),
            deep_depth=260,
        ),
        description="AXI4 SDRAM adapter burst, buffer and error handling",
    )
)
_add(
    _job(
        "sdram-link",
        "axi_sdram_contract",
        (
            "rtl/bus/axi4_sdram_adapter.sv",
            "rtl/mem/sdram_ctrl.sv",
            "rtl/mem/sdram_cmd_decode.sv",
            "formal/harness/bus/axi_sdram_contract.sv",
        ),
        defines=(
            "ROCO_SDRAM_ADAPTER_FORMAL",
            "ROCO_SDRAM_PIN_FORMAL",
            "ROCO_SDRAM_LINK_FORMAL",
        ),
        depth=36,
        engine="smtbmc bitwuzla",
        proof_depth=8,
        lowering="opt_clean",
        cover=CoverConfig(parameters=_p(PowerupCycles=8), depth=261),
        description="AXI adapter and SDRAM controller composition up to the pins",
    )
)
_add(
    _job(
        "sdram-memory",
        "axi_sdram_contract",
        (
            "rtl/bus/axi4_sdram_adapter.sv",
            "rtl/mem/sdram_ctrl.sv",
            "rtl/mem/sdram_cmd_decode.sv",
            "formal/harness/bus/axi_sdram_contract.sv",
        ),
        defines=(
            "ROCO_SDRAM_ADAPTER_FORMAL",
            "ROCO_SDRAM_PIN_FORMAL",
            "ROCO_SDRAM_LINK_FORMAL",
            "ROCO_SDRAM_MEMORY_FORMAL",
        ),
        depth=104,
        engine="smtbmc bitwuzla",
        proof_depth=10,
        lowering="opt_clean",
        cover=CoverConfig(parameters=_p(PowerupCycles=8), depth=164),
        description="AXI-to-SDRAM word coherence through the pin-level memory model",
    )
)

# ---------------------------------------------------------------- whole SoC
_add(
    _job(
        "soc-control",
        "roco_soc",
        SOC_RTL,
        defines=SOC_CONTROL,
        depth=8,
        engine="smtbmc bitwuzla",
        proof_depth=5,
        lowering="opt_clean",
        cover=_fast_cover(),
        description="boot release, halt, restart, APB and syscon control invariants",
    )
)
_add(
    _job(
        "soc-fence",
        "roco_soc",
        SOC_RTL,
        defines=("ROCO_SOC_FENCE_FORMAL",),
        depth=8,
        engine="smtbmc bitwuzla",
        proof_depth=5,
        lowering="opt_clean",
        cover=_fast_cover(),
        description="FENCE.I/SFENCE.VMA sequencing and cache maintenance",
    )
)
_add(
    _job(
        "soc-ram",
        "roco_soc",
        SOC_RTL,
        defines=SOC_RAM,
        depth=8,
        engine="smtbmc bitwuzla",
        proof_depth=5,
        lowering="opt_clean",
        cover=_fast_cover(),
        description="SDRAM AXI ingress shape, ownership and stall stability",
    )
)
_add(
    _job(
        "soc-dcache-client",
        "roco_soc",
        SOC_RTL,
        defines=SOC_DC_CLIENT,
        depth=8,
        engine="smtbmc bitwuzla",
        proof_depth=5,
        lowering="opt_clean",
        cover=_fast_cover(),
        description="D-cache caller ownership and backing-read transport",
    )
)
_add(
    _job(
        "soc-sdram-memory",
        "roco_soc",
        SOC_RTL,
        defines=SOC_SDRAM,
        depth=8,
        engine="smtbmc bitwuzla",
        proof_depth=10,
        lowering="opt_clean",
        cover=_fast_cover(),
        description="native cache/boot traffic through fabric to SDRAM pins",
    )
)
_add(
    _job(
        "soc-dcache-memory",
        "roco_soc",
        SOC_RTL,
        defines=SOC_DCACHE,
        depth=8,
        engine="smtbmc bitwuzla",
        proof_depth=10,
        lowering="opt_clean",
        cover=_fast_cover(),
        description="CPU data port through D-cache and fabric to SDRAM",
    )
)
_add(
    _job(
        "soc-fence-memory",
        "roco_soc",
        SOC_RTL,
        defines=SOC_ICACHE,
        depth=8,
        engine="smtbmc bitwuzla",
        proof_depth=10,
        lowering="opt_clean",
        cover=_fast_cover(),
        description="I-cache response data after FENCE.I",
    )
)
_add(
    _job(
        "soc-fetch-memory",
        "roco_soc",
        SOC_RTL,
        defines=SOC_FETCH,
        depth=8,
        engine="smtbmc bitwuzla",
        proof_depth=10,
        lowering="opt_clean",
        cover=_fast_cover(),
        description="CPU fetch queue and MMU after FENCE.I",
    )
)
_add(
    _job(
        "soc-retire-memory",
        "roco_soc",
        SOC_RTL,
        defines=SOC_RETIRE + ("ROCO_RVFI",),
        depth=8,
        engine="smtbmc bitwuzla",
        proof_depth=10,
        lowering="opt_clean",
        cover=CoverConfig(
            add_defines=("ROCO_SOC_RETIRE_COVER",),
            keep_checkers=("checks/soc/retire_memory.svh",),
            fast_parameters=FAST_COVER,
            fast_depth=80,
        ),
        description="retirement provenance for fetched instruction bytes",
    )
)
_add(
    _job(
        "soc-isa-memory",
        "roco_soc",
        SOC_RTL,
        defines=SOC_RETIRE
        + (
            "ROCO_RVFI",
            "ROCO_SOC_ISA_MEMORY_FORMAL",
            "RISCV_FORMAL_XLEN=32",
            "RISCV_FORMAL_ILEN=32",
            "RISCV_FORMAL_ALIGNED_MEM",
            "ROCO_RVFI_IRQ_METADATA",
        ),
        depth=8,
        engine="smtbmc bitwuzla",
        proof_depth=10,
        lowering="opt_clean",
        prove=ProveConfig(lowering="memory_map -rom-only; opt_clean"),
        cover=CoverConfig(
            add_defines=("ROCO_SOC_RETIRE_COVER",),
            keep_checkers=(
                "checks/soc/retire_memory.svh",
                "checks/soc/isa_memory.svh",
            ),
            fast_parameters=FAST_COVER,
            fast_depth=80,
        ),
        riscv_formal=RiscvFormal(),
        description="RV32I retirement effects on the full memory system",
    )
)
_add(
    _job(
        "soc-mmio",
        "roco_soc",
        SOC_RTL,
        defines=SOC_MMIO + SOC_RAM,
        depth=12,
        engine="smtbmc bitwuzla",
        proof_depth=8,
        lowering="opt_clean",
        prove=ProveConfig(
            add_defines=("ROCO_SOC_MMIO_PHASE_CONTRACT",),
            lowering="memory_map -rom-only; opt_clean",
        ),
        cover=CoverConfig(
            top="soc_mmio_memory",
            add_sources=("formal/harness/soc/soc_mmio_memory.sv",),
            defines=SOC_MMIO,
            parameters=_p(SdramPowerup=8, MmioOnly=1),
            depth=160,
            keep_checkers=("checks/soc/mmio.svh",),
        ),
        description="MMIO decode, UART/GPIO/syscon data and APB ordering",
    )
)
_add(
    _job(
        "soc-mmio-phase",
        "soc_mmio_phase",
        (
            "rtl/bus/axi4_xbar.sv",
            "rtl/bus/axi4_register_slice.sv",
            "rtl/bus/axi4_apb_bridge.sv",
            "rtl/bus/axi4_mem_master.sv",
            "formal/harness/soc/soc_mmio_phase.sv",
        ),
        defines=("ROCO_SOC_MMIO_FORMAL",),
        depth=16,
        engine="abc pdr",
        proof_depth=16,
        proof_timeout=900,
        description="crossbar phase and owner contract while the APB bridge selects",
    )
)
_add(
    _job(
        "soc-mmio-bmc",
        "soc_mmio_memory",
        SOC_RTL + ("formal/harness/soc/soc_mmio_memory.sv",),
        defines=SOC_MMIO,
        parameters=_p(SdramPowerup=8, MmioOnly=1),
        depth=160,
        family="soc",
        description="bounded asserted MMIO data and response ordering",
    )
)
_add(
    _job(
        "soc-mmio-memory",
        "soc_mmio_memory",
        SOC_RTL + ("formal/harness/soc/soc_mmio_memory.sv",),
        depth=422,
        description="bounded end-to-end GPIO/store/FENCE.I/refetch program",
    )
)


def _soc_rvfi_job(
    name: str,
    *,
    extra_defines: tuple[str, ...],
    cover: CoverConfig,
    proof_depth: int = 8,
    proof_timeout: int | None = None,
    description: str,
) -> Job:
    return _job(
        name,
        "roco_soc",
        SOC_RTL,
        defines=("ROCO_SOC_CONTROL_FORMAL", "ROCO_RVFI") + extra_defines,
        depth=12,
        engine="smtbmc bitwuzla",
        proof_depth=proof_depth,
        proof_timeout=proof_timeout,
        lowering="memory_map -rom-only; opt_clean",
        cover=cover,
        description=description,
    )


SOC_GPR_DEFINES = ("ROCO_RVFI_GPR_STATE", "ROCO_SOC_GPR_FORMAL")
SOC_FORWARD_DEFINES = SOC_GPR_DEFINES + (
    "ROCO_RVFI_FORWARD_CHECKS",
    "ROCO_SOC_GPR_FORWARD_FORMAL",
)
SOC_TRAP_DEFINES = ("ROCO_SOC_TRAP_FORMAL",)

_add(
    _soc_rvfi_job(
        "soc-gpr",
        extra_defines=SOC_GPR_DEFINES,
        cover=_scripted_cover(keep=("checks/soc/gpr.svh",)),
        description="scalar register storage across halt, reset and fences",
    )
)
_add(
    _soc_rvfi_job(
        "soc-gpr-forward",
        extra_defines=SOC_FORWARD_DEFINES,
        cover=_scripted_cover(
            program="ForwardProgram", keep=("checks/soc/gpr_forward.svh",)
        ),
        description="scalar operand forwarding on the production SoC",
    )
)
_add(
    _soc_rvfi_job(
        "soc-trap",
        extra_defines=SOC_TRAP_DEFINES,
        cover=_scripted_cover(
            program="TrapProgram", keep=("checks/soc/trap_ex.svh",)
        ),
        description="synchronous trap entry and retirement ordering",
    )
)
_add(
    _soc_rvfi_job(
        "soc-a",
        extra_defines=SOC_FORWARD_DEFINES + SOC_TRAP_DEFINES + ("ROCO_SOC_A_FORMAL",),
        cover=_scripted_cover(program="AProgram", keep=("checks/soc/a.svh",)),
        description="LR/SC and AMO effects and physical reservations",
    )
)
_add(
    _soc_rvfi_job(
        "soc-v",
        extra_defines=SOC_FORWARD_DEFINES
        + SOC_TRAP_DEFINES
        + ("ROCO_SOC_VECTOR_MEMORY_FORMAL", "ROCO_VECTOR_REG_STATE"),
        cover=_scripted_cover(
            program="VProgram",
            keep=(
                "checks/soc/vector_memory.svh",
                "checks/soc/vector_memory_ex.svh",
            ),
        ),
        description="vector unit-stride memory effects and arithmetic",
    )
)
_add(
    _soc_rvfi_job(
        "soc-m",
        extra_defines=SOC_FORWARD_DEFINES
        + SOC_TRAP_DEFINES
        + (
            "ROCO_SOC_M_FORMAL",
            "ROCO_M_STREAM_CHECKS",
            "ROCO_RVFI_DIV_CHECKS",
            "ROCO_DIVIDER_FORMAL",
        ),
        cover=_scripted_cover(
            program="MProgram",
            keep=("checks/soc/m.svh", "checks/soc/m_ex.svh"),
        ),
        description="RV32M multiplier and divider effects on the SoC",
    )
)
_add(
    _soc_rvfi_job(
        "soc-pc",
        extra_defines=SOC_FORWARD_DEFINES
        + SOC_TRAP_DEFINES
        + ("ROCO_SOC_PC_FORMAL",),
        proof_depth=6,
        proof_timeout=1800,
        cover=_scripted_cover(
            program="PcProgram",
            keep=("checks/soc/pc.svh", "checks/soc/pc_ex.svh"),
        ),
        description="retirement PC chain and interrupt entry",
    )
)

# Every RVFI instruction-stream job shares the same bounded cover search,
# except the streaming jobs, whose deeper base bound is intentional.
for _name, _job in list(JOBS.items()):
    if _job.top == "rvfi_rv32i" and _job.cover is None:
        JOBS[_name] = replace(_job, cover=RVFI_COVER)
for _name in ("core-irq", "core-m-stream", "core-vector-mem-stream"):
    JOBS[_name] = replace(JOBS[_name], cover=CoverConfig(depth=JOBS[_name].depth))

# ---------------------------------------------------------------------- suites
SUITES: dict[str, tuple[str, ...]] = {
    "soc-system": (
        "soc-isa-memory",
        "soc-gpr",
        "soc-gpr-forward",
        "soc-trap",
        "soc-a",
        "soc-v",
        "soc-pc",
        "soc-m",
        "soc-mmio",
        "bridge",
        "xbar",
        "sv32",
        "dcache-memory",
        "axi-mem-master",
        "sdram-memory",
        "mul-prod",
        "mul-recombine",
    ),
}

# The CI gate is deliberately a subset: every entry must close within the
# runner budget.  Jobs omitted here remain available through `run.sh`.
CI_CASES: dict[str, tuple[CiCase, ...]] = {
    "bridge": (CiCase("prove"), CiCase("cover")),
    "icache": (CiCase("prove"), CiCase("cover")),
    "if-cache": (CiCase("prove"), CiCase("cover")),
    "sv32": (CiCase("prove"), CiCase("cover")),
    "core-accounting": (CiCase("prove"), CiCase("cover")),
    "core-gpr-writeback": (CiCase("prove"), CiCase("cover")),
    "core-no-divide": (CiCase("prove"),),
    "core-forward": (CiCase("prove"), CiCase("cover")),
    "csr-trap": (CiCase("prove"), CiCase("cover")),
    "core-irq": (CiCase("prove"),),
    "divider": (CiCase("prove"), CiCase("cover")),
    "core-m-stream": (CiCase("prove"),),
    "core-isa": (CiCase("prove"),),
    "core-isa-stall": (CiCase("prove"),),
    "core-atomic-stream": (CiCase("prove"),),
    "atomic-mem": (CiCase("prove"), CiCase("cover")),
    "core-vector-mem-stream": (CiCase("prove"), CiCase("cover")),
    "scalar-regs": (CiCase("prove"), CiCase("cover")),
    "vector-regs": (CiCase("prove"), CiCase("cover")),
    "vector-execute": (CiCase("prove"), CiCase("cover")),
    "mul-prod": (CiCase("prove"), CiCase("cover")),
    "mul-recombine": (CiCase("prove"), CiCase("cover")),
    "core": (CiCase("bmc-fast", depth=9), CiCase("cover")),
    "core-gpr": (
        CiCase("prove"),
        CiCase("bmc-fast", depth=12),
        CiCase("cover"),
    ),
    "core-gpr-storage": (CiCase("prove"),),
    "core-memory-port": (CiCase("bmc-fast", depth=11),),
    "core-atomic": (CiCase("bmc-fast", depth=12),),
    "core-vector-copy": (CiCase("bmc-fast", depth=20), CiCase("cover")),
    "core-divide-interlock": (CiCase("bmc", depth=45),),
    "core-csr-trap": (CiCase("bmc-fast", depth=48),),
    "core-sv32-load": (CiCase("bmc-fast", depth=55),),
    "axi-mem-master": (CiCase("prove"), CiCase("cover")),
    "sdram-adapter": (CiCase("prove"), CiCase("cover")),
    "sdram-pins": (CiCase("prove"), CiCase("cover")),
    "sdram-link": (CiCase("prove"),),
    "sdram-memory": (CiCase("prove"), CiCase("cover")),
    "dcache-memory": (CiCase("prove"), CiCase("cover")),
    "xbar": (CiCase("cover"),),
}

# Jobs that are not in the automatic gate but are expected to run locally.
# The case list uses the same mode/depth tuple as CI; `--local` selects the
# cases matching the requested mode.
LOCAL_CASES: dict[str, tuple[CiCase, ...]] = {
    "core-memory": (CiCase("bmc"), CiCase("cover")),
    "core-multiply": (CiCase("bmc"), CiCase("cover")),
    "core-divide-cutpoint": (CiCase("bmc-fast"),),
    "dcache-snoop": (CiCase("prove"),),
    "bridge-invariant": (CiCase("prove"),),
    "xbar": (CiCase("prove"),),
    "soc-control": (CiCase("prove"),),
    "soc-fence": (CiCase("prove"),),
    "soc-gpr": (CiCase("prove"),),
    "soc-gpr-forward": (CiCase("prove"),),
    "soc-trap": (CiCase("prove"),),
    "soc-a": (CiCase("prove"),),
    "soc-v": (CiCase("prove"),),
    "soc-m": (CiCase("prove"),),
    "soc-pc": (CiCase("prove"),),
    "soc-ram": (CiCase("prove"),),
    "soc-dcache-client": (CiCase("prove"),),
    "soc-sdram-memory": (CiCase("prove"),),
    "soc-dcache-memory": (CiCase("prove"),),
    "soc-fence-memory": (CiCase("prove"),),
    "soc-fetch-memory": (CiCase("prove"),),
    "soc-retire-memory": (CiCase("prove"),),
    "soc-isa-memory": (CiCase("prove"),),
    "soc-mmio": (CiCase("prove"),),
    "soc-mmio-phase": (CiCase("prove"),),
    "soc-mmio-bmc": (CiCase("bmc"),),
    "soc-mmio-memory": (CiCase("bmc-fast"),),
}

for _name, _cases in LOCAL_CASES.items():
    if _name not in JOBS:
        raise SystemExit(f"local case references unknown job: {_name}")
    JOBS[_name] = replace(JOBS[_name], local=_cases)

for _name, _cases in CI_CASES.items():
    if _name not in JOBS:
        raise SystemExit(f"CI case references unknown job: {_name}")
    JOBS[_name] = replace(JOBS[_name], ci=_cases)

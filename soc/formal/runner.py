"""Execution model for the SoC formal verification jobs.

A job is a pure description of *what* to verify: a top module, source files,
preprocessor defines, parameters, bounds, and optional per-mode overrides.
`run.py` turns that description into either an `sby` configuration or a direct
Yosys/SMTBMC invocation. Keeping jobs separate from the engine makes the
manifest easy to audit and lets one job serve bmc, bmc-fast, cover and prove.
"""

from __future__ import annotations

import os
import shlex
import shutil
import subprocess
import sys
from dataclasses import dataclass, field, replace
from pathlib import Path

SOC_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_BUILD_DIR = SOC_ROOT / "build" / "formal"

DEFAULT_LOWERING = "memory_map; techmap; opt; setundef -anyseq"
DEFAULT_ENGINE = "abc pdr"
DEFAULT_PROOF_DEPTH = 20
DEFAULT_TIMEOUT = 300

MODE_BMC = "bmc"
MODE_BMC_FAST = "bmc-fast"
MODE_COVER = "cover"
MODE_PROVE = "prove"
MODES = (MODE_BMC, MODE_BMC_FAST, MODE_COVER, MODE_PROVE)
DIRECT_MODES = (MODE_BMC, MODE_COVER)
SBY_MODES = (MODE_BMC_FAST, MODE_PROVE)


class FormalError(RuntimeError):
    """A configuration or environment problem the user can fix."""


@dataclass(frozen=True)
class RiscvFormal:
    """External riscv-formal reference files needed by a job."""

    isa: str = "isa_rv32i"
    extra_models: tuple[str, ...] = ()
    extra_insns: tuple[str, ...] = ()


@dataclass(frozen=True)
class CoverConfig:
    """Overrides applied in cover mode.

    ``None`` means "inherit the job value".  ``add_*`` fields extend the base
    configuration instead of replacing it.  ``defines`` and ``parameters``
    replace their base values when set.
    """

    top: str | None = None
    add_sources: tuple[str, ...] = ()
    defines: tuple[str, ...] | None = None
    add_defines: tuple[str, ...] = ()
    parameters: tuple[tuple[str, str], ...] | None = None
    depth: int | None = None
    keep_checkers: tuple[str, ...] = ()
    hart0_only: bool = True
    fast_parameters: tuple[tuple[str, str], ...] = ()
    fast_depth: int | None = None
    deep_defines: tuple[str, ...] = ()
    deep_depth: int | None = None


@dataclass(frozen=True)
class ProveConfig:
    """Overrides applied in prove mode."""

    add_defines: tuple[str, ...] = ()
    engine: str | None = None
    depth: int | None = None
    lowering: str | None = None


@dataclass(frozen=True)
class CiCase:
    """One matrix entry for the automatic CI gate."""

    mode: str
    depth: int | None = None
    solver: str | None = None


@dataclass(frozen=True)
class Job:
    """A named formal verification obligation."""

    name: str
    top: str
    sources: tuple[str, ...]
    defines: tuple[str, ...] = ()
    parameters: tuple[tuple[str, str], ...] = ()
    depth: int = 12
    engine: str = DEFAULT_ENGINE
    proof_depth: int = DEFAULT_PROOF_DEPTH
    proof_timeout: int | None = None
    lowering: str = DEFAULT_LOWERING
    family: str = "component"
    riscv_formal: RiscvFormal | None = None
    cover: CoverConfig | None = None
    prove: ProveConfig | None = None
    ci: tuple[CiCase, ...] = ()
    local: tuple[CiCase, ...] = ()
    description: str = ""


@dataclass(frozen=True)
class RunSpec:
    """Fully resolved inputs for one job in one mode."""

    job: str
    mode: str
    top: str
    sources: tuple[str, ...]
    defines: tuple[str, ...]
    parameters: tuple[tuple[str, str], ...]
    depth: int
    engine: str
    lowering: str
    timeout: int = DEFAULT_TIMEOUT
    cover_select: str = ""
    description: str = ""


def _env_flag(env: dict[str, str], name: str) -> bool:
    value = env.get(name, "").strip().lower()
    if value in ("", "0", "false", "off", "no"):
        return False
    if value in ("1", "true", "on", "yes"):
        return True
    raise FormalError(f"{name} must be one of 0/1/true/false/on/off/yes/no, got {value!r}")


@dataclass
class RunEnv:
    """Process environment and command-line knobs, captured once."""

    root: Path = SOC_ROOT
    build_dir: Path = DEFAULT_BUILD_DIR
    depth: int | None = None
    solver: str = "bitwuzla"
    timeout: int | None = None
    sby: str = "sby"
    yosys: str = "yosys"
    smtbmc: str = "yosys-smtbmc"
    riscv_formal_dir: str | None = None
    cover_fast: bool = False
    cover_deep: bool = False
    force_pdr: bool = False
    no_trace: bool = False

    @classmethod
    def from_environ(cls) -> "RunEnv":
        env = os.environ
        build_dir = env.get("FORMAL_BUILD_DIR")
        depth = int(env["DEPTH"]) if env.get("DEPTH") else None
        if depth is not None and depth <= 0:
            raise FormalError(f"DEPTH must be positive, got {depth}")
        timeout = int(env["PROOF_TIMEOUT"]) if env.get("PROOF_TIMEOUT") else None
        if timeout is not None and timeout <= 0:
            raise FormalError(f"PROOF_TIMEOUT must be positive, got {timeout}")
        riscv_formal_dir = env.get("RISCV_FORMAL_DIR")
        if riscv_formal_dir:
            path = Path(riscv_formal_dir)
            riscv_formal_dir = str(path if path.is_absolute() else SOC_ROOT / path)
        return cls(
            build_dir=Path(build_dir).resolve() if build_dir else DEFAULT_BUILD_DIR,
            depth=depth,
            solver=env.get("SOLVER") or "bitwuzla",
            timeout=timeout,
            sby=env.get("SBY") or "sby",
            yosys=env.get("YOSYS") or "yosys",
            smtbmc=env.get("SMTBMC") or "yosys-smtbmc",
            riscv_formal_dir=riscv_formal_dir,
            cover_fast=_env_flag(env, "COVER_FAST"),
            cover_deep=_env_flag(env, "COVER_DEEP"),
            force_pdr=_env_flag(env, "ROCO_FORMAL_PDR"),
            no_trace=_env_flag(env, "ROCO_NO_TRACE"),
        )


def _quoted(paths: tuple[str, ...]) -> str:
    return " ".join(f'"{p}"' for p in paths)


def glob_sources(pattern: str) -> tuple[str, ...]:
    """Return sorted, repo-relative paths matching a glob under `soc/`."""

    return tuple(
        str(path.relative_to(SOC_ROOT)) for path in sorted(SOC_ROOT.glob(pattern))
    )


def default_soc_sources() -> tuple[str, ...]:
    """All RTL needed to elaborate the production SoC."""

    return (
        glob_sources("rtl/core/*.sv")
        + glob_sources("rtl/bus/*.sv")
        + glob_sources("rtl/mem/*.sv")
        + glob_sources("rtl/periph/*.sv")
        + glob_sources("rtl/soc/*.sv")
        + ("rtl/roco_soc.sv",)
    )


def _define_flags(defines: tuple[str, ...]) -> str:
    return " ".join(f"-D{d}" for d in defines)


def _chparam(top: str, parameters: tuple[tuple[str, str], ...]) -> str:
    if not parameters:
        return ""
    sets = " ".join(f"-set {name} {value}" for name, value in parameters)
    return f"chparam {sets} {top};"


def _riscv_formal_sources(job: Job, env: RunEnv) -> tuple[str, ...]:
    ref = job.riscv_formal
    if ref is None:
        return ()
    root = Path(env.riscv_formal_dir or SOC_ROOT / "third_party" / "riscv-formal")
    insn_list = root / "insns" / f"{ref.isa}.txt"
    if not insn_list.is_file():
        raise FormalError(
            f"missing {insn_list}; set RISCV_FORMAL_DIR to a riscv-formal checkout "
            "(see docs/formal.md)"
        )
    insns = tuple(line.strip() for line in insn_list.read_text().splitlines())
    sources = [str(root / "insns" / f"{ref.isa}.v")]
    sources.extend(str(root / "insns" / f"insn_{name}.v") for name in insns)
    sources.extend(ref.extra_models)
    sources.extend(str(root / "insns" / f"insn_{name}.v") for name in ref.extra_insns)
    return tuple(sources)


def resolve(job: Job, mode: str, env: RunEnv) -> RunSpec:
    """Combine a job's base configuration with its mode overrides."""

    if mode not in MODES:
        raise FormalError(f"unknown mode '{mode}'; choose from {', '.join(MODES)}")

    top = job.top
    sources = list(job.sources)
    defines = list(job.defines)
    parameters = job.parameters
    depth = job.depth
    engine = job.engine
    lowering = job.lowering
    cover_select = ""

    if mode == MODE_COVER and job.cover is not None:
        cover = job.cover
        cover_params = cover.parameters
        if cover_params is None:
            cover_params = parameters
        if env.cover_fast and cover.fast_parameters:
            cover_params = cover.fast_parameters
        if env.cover_deep and cover.deep_defines:
            defines.extend(cover.deep_defines)
        if cover.defines is not None:
            defines = list(cover.defines)
        top = cover.top or top
        sources.extend(cover.add_sources)
        defines.extend(cover.add_defines)
        parameters = cover_params
        depth = cover.depth or depth
        if env.cover_fast and cover.fast_depth:
            depth = cover.fast_depth
        if env.cover_deep and cover.deep_depth:
            depth = cover.deep_depth
        if cover.keep_checkers:
            selectors = " ".join(
                f"a:src=*{name}*" for name in cover.keep_checkers
            )
            if len(cover.keep_checkers) > 1:
                selectors += " %u"
            cover_select = (
                f"chformal -cover -remove {selectors} %n; "
                "chformal -assert -remove; opt_clean -purge;"
            )
            if cover.hart0_only:
                cover_select = (
                    "chformal -cover -remove c:*u_hart1.*; " + cover_select
                )

    if mode == MODE_PROVE:
        depth = job.proof_depth

    if mode == MODE_PROVE and job.prove is not None:
        prove = job.prove
        defines.extend(prove.add_defines)
        engine = prove.engine or engine
        depth = prove.depth or depth
        lowering = prove.lowering if prove.lowering is not None else lowering

    if env.force_pdr and mode == MODE_PROVE and job.family == "core":
        engine = DEFAULT_ENGINE
        depth = DEFAULT_PROOF_DEPTH
        lowering = DEFAULT_LOWERING

    sources.extend(_riscv_formal_sources(job, env))

    if env.depth is not None and mode in (MODE_BMC, MODE_BMC_FAST, MODE_COVER):
        depth = env.depth

    return RunSpec(
        job=job.name,
        mode=mode,
        top=top,
        sources=tuple(sources),
        defines=tuple(defines),
        parameters=parameters,
        depth=depth,
        engine=engine,
        lowering=lowering,
        timeout=env.timeout or job.proof_timeout or DEFAULT_TIMEOUT,
        cover_select=cover_select,
        description=job.description,
    )


def _sby_headers(root: Path) -> tuple[tuple[str, str], ...]:
    """Headers copied into the sby work directory.

    Checker fragments keep their domain path so relative includes resolve;
    shared RTL headers stay flat because production sources include them by
    bare name.  Every header is copied, so adding a checker include never
    requires a matching runner edit.
    """

    headers: list[tuple[str, str]] = []
    for path in sorted(root.glob("formal/checks/**/*.svh")):
        source = str(path.relative_to(root))
        destination = str(path.relative_to(root / "formal"))
        headers.append((destination, source))
    for path in sorted(root.glob("rtl/common/*.svh")):
        relative = str(path.relative_to(root))
        headers.append((path.name, relative))
    return tuple(headers)


def _no_trace_smtbmc(env: RunEnv) -> str:
    """Return a wrapper that drops sby's expensive trace-dump arguments."""

    wrapper = env.build_dir / "no_trace_smtbmc.py"
    real = shutil.which(env.smtbmc) or env.smtbmc
    wrapper.write_text(
        "#!/usr/bin/env python3\n"
        "import os, sys\n"
        f"real = {real!r}\n"
        "drop = {'--dump-vcd', '--dump-yw', '--dump-vlogtb', '--dump-smtc',\n"
        "        '--dump-smt2'}\n"
        "args, skip = [], False\n"
        "for arg in sys.argv[1:]:\n"
        "    if skip:\n"
        "        skip = False\n"
        "    elif arg in drop:\n"
        "        skip = True\n"
        "    else:\n"
        "        args.append(arg)\n"
        "os.execv(real, [real] + args)\n"
    )
    wrapper.chmod(0o755)
    return str(wrapper)


def _sby_config(spec: RunSpec, env: RunEnv) -> tuple[str, str]:
    if spec.mode == MODE_PROVE:
        sby_mode = "prove"
        depth = spec.depth
        engine = spec.engine
        lowering = spec.lowering
    else:
        sby_mode = "bmc"
        depth = spec.depth
        engine = "abc bmc3"
        lowering = DEFAULT_LOWERING

    absolute_sources = tuple(str((env.root / s).resolve()) if not s.startswith("/") else s for s in spec.sources)
    files = _quoted(absolute_sources)
    headers = "\n".join(
        f"{destination} {source}" for destination, source in _sby_headers(env.root)
    )
    config = f"""[options]
mode {sby_mode}
depth {depth}
timeout {spec.timeout}
aigsmt {env.solver}
{'vcd off' if env.no_trace else ''}

[engines]
{engine}

[script]
read_verilog -formal -sv -DSYNTHESIS {_define_flags(spec.defines)} -I. {files}
{_chparam(spec.top, spec.parameters)}
prep -top {spec.top} -flatten
# Apply engine/job-specific lowering (including symbolic undef for PDR).
{lowering}

[files]
{headers}
"""
    out = env.build_dir / spec.job / spec.mode
    return str(out), config


def _direct_commands(spec: RunSpec, env: RunEnv) -> tuple[list[str], list[str]]:
    out = env.build_dir / spec.job / spec.mode
    files = _quoted(tuple(spec.sources))
    yosys_script = (
        f"read_verilog -formal -sv -DSYNTHESIS {_define_flags(spec.defines)} "
        f"-Irtl/common -Iformal {files}; "
        f"{_chparam(spec.top, spec.parameters)} "
        f"prep -top {spec.top} -flatten; "
        f"{spec.cover_select} "
        f"setundef -undriven -anyseq; async2sync; dffunmap; "
        f'write_smt2 -wires "{out / "design.smt2"}";'
    )
    yosys_cmd = [
        env.yosys,
        "-Qq",
        "-l",
        str(out / "yosys.log"),
        "-p",
        yosys_script,
    ]
    smtbmc_cmd = [
        env.smtbmc,
        "-s",
        env.solver,
        "-t",
        str(spec.depth),
        "--noprogress",
        "--dump-vcd",
        str(out / f"{spec.mode}-%.vcd"),
        str(out / "design.smt2"),
    ]
    if spec.mode == MODE_COVER:
        smtbmc_cmd.insert(5, "-c")
    return yosys_cmd, smtbmc_cmd


def _run(
    cmd: list[str],
    cwd: Path,
    stdin: str | None = None,
    timeout: int | None = None,
) -> int:
    try:
        result = subprocess.run(
            cmd,
            cwd=cwd,
            input=stdin,
            text=True,
            check=False,
            timeout=timeout,
        )
    except FileNotFoundError as exc:
        raise FormalError(f"required tool not found: {cmd[0]}") from exc
    except subprocess.TimeoutExpired:
        print(f"error: {cmd[0]} exceeded {timeout}s", file=sys.stderr)
        return 124
    return result.returncode


def dry_run(spec: RunSpec, env: RunEnv) -> str:
    """Return a shell-shaped description of the commands for this spec."""

    if spec.mode in SBY_MODES:
        out, config = _sby_config(spec, env)
        return (
            f"# output: {out}\n"
            f"{shlex.join([env.sby, '--yosys', env.yosys, '-f', '-d', out])} <<'SBY'\n"
            f"{config}SBY"
        )
    yosys_cmd, smtbmc_cmd = _direct_commands(spec, env)
    return (
        f"{shlex.join(yosys_cmd)}\n"
        f"{shlex.join(smtbmc_cmd)}"
    )


def execute(spec: RunSpec, env: RunEnv) -> int:
    """Run one resolved job, returning the tool's exit status."""

    out = env.build_dir / spec.job / spec.mode
    out.mkdir(parents=True, exist_ok=True)
    print(f"=== {spec.job} {spec.mode}: {spec.description or spec.top} ===", flush=True)
    try:
        shown = out.relative_to(env.root)
    except ValueError:
        shown = out
    print(f"    proof: {spec.top}, depth {spec.depth}, output {shown}", flush=True)

    if spec.mode in SBY_MODES:
        _, config = _sby_config(spec, env)
        if env.no_trace:
            os.environ["SMTBMC"] = _no_trace_smtbmc(env)
        return _run(
            [env.sby, "--yosys", env.yosys, "-f", "-d", str(out)],
            cwd=env.root,
            stdin=config,
        )

    yosys_cmd, smtbmc_cmd = _direct_commands(spec, env)
    if env.no_trace:
        smtbmc_cmd[0] = _no_trace_smtbmc(env)
    status = _run(yosys_cmd, cwd=env.root, timeout=spec.timeout)
    if status != 0:
        return status
    return _run(smtbmc_cmd, cwd=env.root, timeout=spec.timeout)

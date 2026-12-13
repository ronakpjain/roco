#!/usr/bin/env python3
"""Evaluate routed ECP5 timing over the fixed nextpnr seed set.

Seeds 1, 7, 42, 77 and 96 route one netlist with router2, HeAP timing weight
100 and criticality exponent 4, without timing-driven ripup. A temporary LPF
raises only clk_core to the 64 MHz probe target; clk_mem stays at its real
96 MHz PLL constraint. Core is a probe because the board PLL still outputs
48 MHz on CLKOS. Every seed must meet 64 MHz core and 96 MHz memory.

Reports, logs and provenance stay per seed. Missing, failed, timed-out, stale,
nonfinite, mixed or unparseable inputs fail closed with no partial average.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import math
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

SOC_ROOT = Path(__file__).resolve().parent.parent
REPO_ROOT = SOC_ROOT.parent
DEFAULT_NEXTPNR = "nextpnr-ecp5"
DEFAULT_NETLIST = SOC_ROOT / "build" / "roco.json"
DEFAULT_LPF = SOC_ROOT / "constraints" / "roco.lpf"
SEEDS = (1, 7, 42, 77, 96)
CORE_PROBE_MHZ, CORE_REAL_PLL_MHZ, MEM_REAL_PLL_MHZ = 64.0, 48.0, 96.0
TOLERANCE_MHZ = 0.1
DEVICE_FLAGS = ("--85k", "--package", "CABGA381", "--speed", "6")
FIXED_FLAGS = ("--router", "router2", "--placer-heap-timingweight", "100",
               "--placer-heap-critexp", "4")
FORBIDDEN_FLAGS = ("--tmg-ripup", "--router2-tmg-ripup")
DEFAULT_JOBS, DEFAULT_TIMEOUT = 2, 1800.0
CORE_LINE = re.compile(
    r'(?m)^(\s*FREQUENCY\s+NET\s+"clk_core"\s+)([0-9.]+)(\s*MHz\s*;)')
MEM_LINE = re.compile(
    r'(?m)^\s*FREQUENCY\s+NET\s+"clk_mem"\s+([0-9.]+)\s*MHz\s*;')


class EvalError(RuntimeError):
    """A configuration, run or report problem that must fail the evaluation."""


def _number(value: object, path: Path, name: str) -> float:
    if not isinstance(value, (int, float)) or not math.isfinite(value) or value <= 0:
        raise EvalError(f"{path}: {name} is not a positive finite frequency")
    return float(value)


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _write_json(path: Path, payload: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n")
    temporary.replace(path)


def _pick(fmax: dict[str, object], domain: str, path: Path) -> str:
    patterns = ("clk_core",) if domain == "core" else ("sdram_clk", "clk_mem")
    keys = list(dict.fromkeys(k for p in patterns for k in fmax if p in k))
    if len(keys) != 1:
        raise EvalError(f"{path}: expected one {domain} clock, found {keys or 'none'}")
    return keys[0]


def parse_report(path: Path) -> dict[str, dict[str, object]]:
    """Read a final routed report. Only the core-64 / memory-96 probe passes."""
    try:
        report = json.loads(path.read_text())
    except (OSError, json.JSONDecodeError) as exc:
        raise EvalError(f"{path}: cannot read timing report: {exc}") from exc
    fmax = report.get("fmax")
    if not isinstance(fmax, dict) or not fmax:
        raise EvalError(f"{path}: timing report has no fmax data")
    readings: dict[str, dict[str, object]] = {}
    for domain, target, real in (("core", CORE_PROBE_MHZ, CORE_REAL_PLL_MHZ),
                                 ("mem", MEM_REAL_PLL_MHZ, MEM_REAL_PLL_MHZ)):
        key = _pick(fmax, domain, path)
        entry = fmax.get(key)
        if not isinstance(entry, dict):
            raise EvalError(f"{path}: malformed fmax entry for {key}")
        achieved = _number(entry.get("achieved"), path, f"{key} achieved")
        constraint = _number(entry.get("constraint"), path, f"{key} constraint")
        if abs(constraint - target) > TOLERANCE_MHZ:
            kind = "probe" if domain == "core" else "real PLL"
            raise EvalError(f"{path}: {key} constraint {constraint:.2f} MHz is not "
                            f"the {target:g} MHz {kind}")
        readings[domain] = {
            "domain": domain, "key": key, "achieved_mhz": achieved,
            "constraint_mhz": constraint, "target_mhz": target,
            "real_pll_mhz": real, "kind": "probe" if domain == "core" else "real_pll",
        }
    return readings


def make_probe_lpf(source: Path, destination: Path) -> dict[str, float]:
    text = source.read_text()
    matches = CORE_LINE.findall(text)
    if len(matches) != 1:
        raise EvalError(f"{source}: expected one clk_core frequency line")
    source_core = float(matches[0][1])
    if abs(source_core - CORE_REAL_PLL_MHZ) > TOLERANCE_MHZ:
        raise EvalError(f"{source}: clk_core is not the real 48 MHz PLL")
    mem = MEM_LINE.search(text)
    if not mem or abs(float(mem.group(1)) - MEM_REAL_PLL_MHZ) > TOLERANCE_MHZ:
        raise EvalError(f"{source}: clk_mem is not the real 96 MHz PLL")
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(CORE_LINE.sub(
        lambda m: f"{m.group(1)}{CORE_PROBE_MHZ:g}{m.group(3)}", text, count=1))
    return {"source_core_mhz": source_core, "source_mem_mhz": float(mem.group(1))}


def evaluate(readings: dict[int, dict[str, dict[str, object]]]) -> dict[str, object]:
    if set(readings) != set(SEEDS):
        raise EvalError(f"fixed seed set required: {list(SEEDS)}")
    rows = [{"seed": s, "core": readings[s]["core"], "mem": readings[s]["mem"]}
            for s in SEEDS]
    clocks: dict[str, object] = {}
    for domain, target, label in (("core", CORE_PROBE_MHZ, "core"),
                                  ("mem", MEM_REAL_PLL_MHZ, "memory")):
        values = [float(row[domain]["achieved_mhz"]) for row in rows]
        clocks[domain] = {
            "label": label, "kind": rows[0][domain]["kind"], "target_mhz": target,
            "real_pll_mhz": rows[0][domain]["real_pll_mhz"], "values_mhz": values,
            "mean_mhz": sum(values) / len(values), "worst_mhz": min(values),
            "pass": all(value >= target for value in values),
        }
    return {
        "seeds": list(SEEDS), "paired": True,
        "thresholds_mhz": {"core": CORE_PROBE_MHZ, "mem": MEM_REAL_PLL_MHZ},
        "rows": rows, "clocks": clocks,
        "mean": {d: clocks[d]["mean_mhz"] for d in clocks},
        "worst": {d: clocks[d]["worst_mhz"] for d in clocks},
        "verdict": "PASS" if all(c["pass"] for c in clocks.values()) else "FAIL",
        "complete": True, "errors": [],
    }


def _command(seed: int, netlist: Path, lpf: Path, seed_dir: Path, nextpnr: str) -> list[str]:
    return [nextpnr, *DEVICE_FLAGS, *FIXED_FLAGS, "--json", str(netlist),
            "--lpf", str(lpf), "--seed", str(seed),
            "--report", str(seed_dir / "report.json"),
            "--log", str(seed_dir / "route.log"),
            "--detailed-timing-report", "--timing-allow-fail"]


def _output(command: list[str]) -> str | None:
    try:
        result = subprocess.run(command, capture_output=True, text=True, timeout=15)
    except (OSError, subprocess.TimeoutExpired):
        return None
    return ((result.stdout + result.stderr).strip()) or None


def _provenance(mode: str, args: argparse.Namespace,
                nextpnr: str | None) -> dict[str, object]:
    return {
        "tool": "soc/scripts/timing_eval.py", "mode": mode,
        "started_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "git": {"commit": _output(["git", "-C", str(REPO_ROOT), "rev-parse", "HEAD"])},
        "nextpnr": None if nextpnr is None else {
            "command": nextpnr, "version": _output([nextpnr, "--version"])},
        "flags": {"device": list(DEVICE_FLAGS), "fixed": list(FIXED_FLAGS),
                  "forbidden": list(FORBIDDEN_FLAGS)},
        "seeds": list(SEEDS),
        "bounded": {"jobs": min(args.jobs, len(SEEDS)), "timeout_s": args.timeout},
    }


def _run_seed(seed: int, netlist: Path, lpf: Path, out: Path,
              nextpnr: str, timeout: float) -> dict[str, object]:
    seed_dir = out / f"seed{seed}"
    seed_dir.mkdir(parents=True)
    command = _command(seed, netlist, lpf, seed_dir, nextpnr)
    timed_out = False
    started = time.monotonic()
    try:
        with (seed_dir / "nextpnr.stdout.log").open("w") as stream:
            process = subprocess.Popen(
                command, cwd=SOC_ROOT, stdout=stream, stderr=subprocess.STDOUT,
                start_new_session=True)
            try:
                returncode = process.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                timed_out = True
                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except OSError:
                    pass
                try:
                    returncode = process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    returncode = None
    except OSError as exc:
        returncode, error = None, f"cannot start {nextpnr}: {exc}"
    else:
        error = None
    report, log = seed_dir / "report.json", seed_dir / "route.log"
    errors: list[str] = []
    status = "pass"
    if timed_out:
        status, errors = "timeout", [f"seed {seed} exceeded {timeout:g} s"]
    elif error:
        status, errors = "failed", [error]
    elif returncode != 0:
        status, errors = "failed", [f"seed {seed} exited with status {returncode}"]
    if not report.is_file():
        status = "failed" if status == "pass" else status
        errors.append(f"seed {seed} produced no report")
    if not log.is_file():
        status = "failed" if status == "pass" else status
        errors.append(f"seed {seed} produced no log")
    readings = None
    if report.is_file() and log.is_file():
        try:
            readings = parse_report(report)
        except EvalError as exc:
            status, errors = "failed", errors + [str(exc)]
    meta = {"seed": seed, "status": status, "command": command,
            "returncode": returncode, "timed_out": timed_out,
            "elapsed_s": time.monotonic() - started, "report": str(report),
            "log": str(log), "errors": errors}
    if readings:
        meta["clocks"] = readings
    return meta


def _prepare_out(out: Path) -> None:
    if out.exists() and (not out.is_dir() or any(out.iterdir())):
        raise EvalError(f"refusing stale output path: {out}")
    out.mkdir(parents=True, exist_ok=True)


def _seed_report(value: str) -> tuple[int, Path]:
    seed_text, separator, path_text = value.partition("=")
    if not separator or not seed_text or not path_text:
        raise argparse.ArgumentTypeError("expected SEED=PATH")
    return int(seed_text), Path(path_text)


def _summary_error(errors: list[str]) -> dict[str, object]:
    return {"seeds": list(SEEDS), "paired": False, "rows": [], "clocks": {},
            "mean": {}, "worst": {}, "verdict": "ERROR", "complete": False,
            "errors": errors}


def _print_summary(summary: dict[str, object], out: Path) -> None:
    for row in summary.get("rows", []):
        print(f"{row['seed']:>3} core {row['core']['achieved_mhz']:7.2f} "
              f"mem {row['mem']['achieved_mhz']:7.2f}")
    clocks = summary.get("clocks", {})
    for domain in ("core", "mem"):
        if clock := clocks.get(domain):
            print(f"{domain}: {clock['kind']} {clock['mean_mhz']:.2f} mean, "
                  f"{clock['worst_mhz']:.2f} worst, target {clock['target_mhz']:.0f}: "
                  f"{'PASS' if clock['pass'] else 'FAIL'}")
    for error in summary.get("errors", []):
        print(f"error: {error}", file=sys.stderr)
    print(f"verdict: {summary['verdict']}; artifacts: {out}")


def _run_reports(args: argparse.Namespace, out: Path,
                 reports: dict[int, Path]) -> int:
    if set(reports) != set(SEEDS):
        raise EvalError(f"fixed seed set required: {list(SEEDS)}")
    paths = [reports[seed].resolve() for seed in SEEDS]
    if len(set(paths)) != len(paths):
        raise EvalError("duplicate input report paths")
    for seed, path in zip(SEEDS, paths):
        if not path.is_file():
            raise EvalError(f"seed {seed}: report not found: {path}")
    hashes = {seed: _sha256(path) for seed, path in zip(SEEDS, paths)}
    if len(set(hashes.values())) != len(hashes):
        raise EvalError("duplicate input report contents")
    _prepare_out(out)
    provenance = _provenance("reports", args, None)
    provenance["reports"] = {str(s): {"path": str(p), "sha256": hashes[s]}
                             for s, p in zip(SEEDS, paths)}
    try:
        summary = evaluate({s: parse_report(p) for s, p in zip(SEEDS, paths)})
        exit_code = 0 if summary["verdict"] == "PASS" else 1
    except EvalError as exc:
        summary, exit_code = _summary_error([str(exc)]), 2
    _write_json(out / "provenance.json", provenance)
    _write_json(out / "summary.json", summary)
    _print_summary(summary, out)
    return exit_code


def _run_sweep(args: argparse.Namespace, out: Path) -> int:
    netlist, lpf = args.netlist.resolve(), args.lpf.resolve()
    if not netlist.is_file():
        raise EvalError(f"netlist not found: {netlist}")
    if not lpf.is_file():
        raise EvalError(f"LPF not found: {lpf}")
    nextpnr = args.nextpnr
    if os.path.sep in nextpnr:
        nextpnr = str(Path(nextpnr).resolve())
        if not Path(nextpnr).is_file():
            raise EvalError(f"nextpnr not found: {nextpnr}")
    elif shutil.which(nextpnr) is None:
        raise EvalError(f"nextpnr not found on PATH: {nextpnr}")
    _prepare_out(out)
    source_hash = _sha256(netlist)
    snapshot = out / "netlist" / netlist.name
    try:
        snapshot.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(netlist, snapshot)
    except OSError as exc:
        raise EvalError(f"cannot snapshot netlist: {exc}") from exc
    snapshot_hash = _sha256(snapshot)
    if snapshot_hash != source_hash or _sha256(netlist) != source_hash:
        raise EvalError(f"netlist changed while snapshotting: {netlist}")
    snapshot.chmod(0o444)
    probe_lpf = out / "constraints" / "roco_probe64.lpf"
    probe = make_probe_lpf(lpf, probe_lpf)
    provenance = _provenance("sweep", args, nextpnr)
    provenance["netlist"] = {
        "source": str(netlist), "source_sha256": source_hash,
        "snapshot": str(snapshot), "snapshot_sha256": snapshot_hash,
        "size": snapshot.stat().st_size}
    provenance["constraints"] = {
        "source": str(lpf), "source_sha256": _sha256(lpf),
        "probe": str(probe_lpf), "probe_sha256": _sha256(probe_lpf), "core": probe}
    print(f"timing-eval: jobs={min(args.jobs, len(SEEDS))}, "
          f"timeout={args.timeout:g}s, netlist sha256={snapshot_hash[:12]}")
    try:
        with concurrent.futures.ThreadPoolExecutor(
                max_workers=min(args.jobs, len(SEEDS))) as pool:
            results = list(pool.map(
                lambda seed: _run_seed(
                    seed, snapshot, probe_lpf, out, nextpnr, args.timeout), SEEDS))
    except Exception as exc:
        raise EvalError(f"route worker failed: {exc}") from exc
    provenance["runs"] = results
    _write_json(out / "provenance.json", provenance)
    errors = [error for meta in results if meta["status"] != "pass"
              for error in (meta["errors"] or [f"seed {meta['seed']} failed"])]
    if errors:
        summary, exit_code = _summary_error(errors), 2
    else:
        summary = evaluate({int(meta["seed"]): meta["clocks"] for meta in results})
        exit_code = 0 if summary["verdict"] == "PASS" else 1
    _write_json(out / "summary.json", summary)
    _print_summary(summary, out)
    return exit_code


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--netlist", type=Path, default=DEFAULT_NETLIST)
    parser.add_argument("--lpf", type=Path, default=DEFAULT_LPF)
    parser.add_argument("--nextpnr", default=os.environ.get("NEXTPNR", DEFAULT_NEXTPNR))
    parser.add_argument("--out", type=Path, required=True, help="fresh artifact directory")
    parser.add_argument("--jobs", type=int, default=DEFAULT_JOBS)
    parser.add_argument("--timeout", type=float, default=DEFAULT_TIMEOUT)
    parser.add_argument("--report", action="append", type=_seed_report, default=[],
                        metavar="SEED=JSON")
    args = parser.parse_args(argv)
    if args.jobs < 1 or not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("--jobs and --timeout must be positive finite numbers")
    reports: dict[int, Path] = {}
    for seed, path in args.report:
        if seed in reports:
            parser.error(f"duplicate --report for seed {seed}")
        reports[seed] = path
    out = args.out.resolve()
    try:
        return _run_reports(args, out, reports) if reports else _run_sweep(args, out)
    except EvalError as exc:
        print(f"timing-eval: {exc}", file=sys.stderr)
        return 2

if __name__ == "__main__":
    sys.exit(main())

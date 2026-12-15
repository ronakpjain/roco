#!/usr/bin/env python3
"""Command-line entry point for the SoC formal verification jobs.

Compatibility: ``bash formal/run.sh <job> <mode>`` still works; the wrapper
executes this script.  New conveniences are `--list`, `--check`,
`--ci-matrix` and `--dry-run`.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import sys
from collections import Counter, defaultdict
from dataclasses import replace
from pathlib import Path

import jobs
import runner
from runner import FormalError, MODES, RunEnv, resolve


def _job_names() -> list[str]:
    return sorted(jobs.JOBS)


def _print_list(as_json: bool = False) -> None:
    if as_json:
        data = {
            name: {
                "top": job.top,
                "depth": job.depth,
                "description": job.description,
                "ci": [
                    {
                        "mode": case.mode,
                        **({"depth": case.depth} if case.depth else {}),
                        **({"solver": case.solver} if case.solver else {}),
                    }
                    for case in job.ci
                ],
            }
            for name, job in sorted(jobs.JOBS.items())
        }
        print(json.dumps(data, indent=2, sort_keys=True))
        return

    print(f"{'job':28s} {'top':26s} {'depth':>5s}  {'ci modes':18s} description")
    print("-" * 110)
    for name, job in sorted(jobs.JOBS.items()):
        ci = ",".join(case.mode for case in job.ci) or "-"
        print(
            f"{name:28s} {job.top:26s} {job.depth:5d}  {ci:18s} {job.description}"
        )
    print()
    print("suites:", ", ".join(sorted(jobs.SUITES)))


def _ci_matrix() -> None:
    matrix: list[dict[str, object]] = []
    for name, job in sorted(jobs.JOBS.items()):
        for case in job.ci:
            entry: dict[str, object] = {"job": name, "mode": case.mode}
            if case.depth is not None:
                entry["depth"] = case.depth
            if case.solver is not None:
                entry["solver"] = case.solver
            if job.riscv_formal is not None:
                entry["riscv-formal"] = True
            matrix.append(entry)
    print(json.dumps(matrix, indent=2, sort_keys=False))


def _ci_batches() -> dict[str, list[tuple[str, runner.CiCase]]]:
    """Schedule long witnesses first; share tool setup for shorter cases."""
    batches = defaultdict(list)
    core = []
    components = defaultdict(list)
    for name, job in sorted(jobs.JOBS.items()):
        for case in job.ci:
            # Core and memory covers can each take several minutes. Most
            # component checks finish faster than the CAD suite installation.
            is_core = name == "core" or name.startswith("core-")
            if case.mode == runner.MODE_COVER and (
                is_core or name in {"dcache-memory", "sdram-memory", "sdram-pins"}
            ):
                batches[f"{name}-cover"].append((name, case))
            elif is_core:
                core.append((name, case))
            else:
                components[f"component-{case.mode}"].append((name, case))

    # Pair opposite ends of the list to separate related expensive proofs.
    for index in range((len(core) + 1) // 2):
        group = batches[f"core-pair-{index + 1}"]
        group.append(core[index])
        if index < len(core) - 1 - index:
            group.append(core[-1 - index])
    batches.update(components)
    return dict(batches)


def _ci_batches_json() -> None:
    payload = [
        {
            "batch": name,
            "riscv-formal": any(jobs.JOBS[job].riscv_formal is not None for job, _ in cases),
        }
        for name, cases in _ci_batches().items()
    ]
    print(json.dumps(payload, separators=(",", ":")))


def _check_manifest() -> int:
    errors: list[str] = []
    root = runner.SOC_ROOT

    for name, job in jobs.JOBS.items():
        if not job.top:
            errors.append(f"{name}: empty top module")
        if not job.sources:
            errors.append(f"{name}: no sources")
        for source in job.sources:
            if source.startswith("/"):
                continue
            if not (root / source).is_file():
                errors.append(f"{name}: missing source {source}")
        if job.cover is not None:
            for checker in job.cover.keep_checkers:
                if not (root / "formal" / checker).is_file():
                    errors.append(f"{name}: missing cover checker {checker}")
        for case in job.ci:
            if case.mode not in MODES:
                errors.append(f"{name}: invalid CI mode {case.mode}")
        if job.riscv_formal:
            for model in job.riscv_formal.extra_models:
                if not (root / model).is_file():
                    errors.append(f"{name}: missing ISA model {model}")

    for suite, members in jobs.SUITES.items():
        for member in members:
            if member not in jobs.JOBS:
                errors.append(f"{suite}: unknown member {member}")

    referenced = {
        source
        for job in jobs.JOBS.values()
        for source in job.sources + (
            job.riscv_formal.extra_models if job.riscv_formal else ()
        )
        if source.startswith("formal/") and source.endswith(".sv")
    }
    for harness in sorted((root / "formal" / "harness").rglob("*.sv")):
        relative = str(harness.relative_to(root))
        if relative not in referenced:
            errors.append(f"unreferenced harness: {relative}")

    expected = Counter((name, case) for name, job in jobs.JOBS.items() for case in job.ci)
    actual = Counter(item for batch in _ci_batches().values() for item in batch)
    if actual != expected:
        errors.append("CI batches do not cover every CI case exactly once")

    if errors:
        for error in errors:
            print(f"error: {error}", file=sys.stderr)
        return 1
    ci_cases = sum(len(cases) for cases in jobs.CI_CASES.values())
    print(
        f"manifest ok: {len(jobs.JOBS)} jobs, {len(jobs.CI_CASES)} CI jobs, "
        f"{ci_cases} CI cases"
    )
    return 0


def _run_one(
    name: str,
    mode: str,
    env: RunEnv,
    dry_run: bool,
    case: runner.CiCase | None = None,
) -> int:
    if case is not None:
        env = replace(
            env,
            depth=case.depth if case.depth is not None else env.depth,
            solver=case.solver or env.solver,
        )
    if name in jobs.SUITES:
        if mode not in (runner.MODE_PROVE, runner.MODE_COVER):
            raise FormalError(f"suite {name} supports prove or cover, not {mode}")
        suite_env = replace(env, cover_fast=True) if mode == runner.MODE_COVER else env
        failed: list[str] = []
        for member in jobs.SUITES[name]:
            print()
            status = _run_one(member, mode, suite_env, dry_run)
            if status != 0:
                failed.append(member)
        if failed:
            print(
                f"\n{name} {mode} did not pass: {' '.join(failed)}",
                file=sys.stderr,
            )
            return 1
        return 0

    job = jobs.JOBS.get(name)
    if job is None:
        raise FormalError(f"unknown job '{name}'")
    spec = resolve(job, mode, env)
    if dry_run:
        print(runner.dry_run(spec, env))
        return 0
    return runner.execute(spec, env)


def _parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Run or inspect roco formal verification jobs.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "Examples:\n"
            "  bash formal/run.sh bridge prove\n"
            "  python3 formal/run.py core cover\n"
            "  python3 formal/run.py soc-system prove\n"
            "  python3 formal/run.py --list\n"
            "  python3 formal/run.py --ci-matrix\n"
        ),
    )
    parser.add_argument("job", nargs="?", help="job or suite name")
    parser.add_argument(
        "mode",
        nargs="?",
        default=None,
        choices=MODES,
        help="verification mode (default: bmc for a job, all cases for filters)",
    )
    parser.add_argument(
        "--mode",
        dest="mode_option",
        choices=MODES,
        default=None,
        help="mode for --all (same values as the positional mode)",
    )
    parser.add_argument("--list", action="store_true", help="list jobs and suites")
    parser.add_argument(
        "--list-json", action="store_true", help="list jobs as JSON"
    )
    parser.add_argument(
        "--ci-matrix",
        action="store_true",
        help="emit the GitHub Actions matrix for gated jobs",
    )
    parser.add_argument(
        "--ci-batches",
        action="store_true",
        help="emit the compact GitHub Actions batch matrix for CI cases",
    )
    parser.add_argument(
        "--check", action="store_true", help="validate the job manifest"
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="print the generated sby/Yosys commands without running them",
    )
    group = parser.add_mutually_exclusive_group()
    group.add_argument(
        "--all",
        action="store_true",
        help="run every job (not suites) in the selected mode",
    )
    group.add_argument(
        "--ci",
        action="store_true",
        help="run only jobs with a CI case in the selected mode",
    )
    group.add_argument(
        "--local",
        action="store_true",
        help="run only documented local-only cases in the selected mode",
    )
    group.add_argument(
        "--ci-batch",
        metavar="NAME",
        help="run all CI cases assigned to batch NAME (see --ci-batches)",
    )
    parser.add_argument(
        "--parallel",
        type=int,
        default=1,
        metavar="N",
        help="run N jobs concurrently with --all (default: 1)",
    )
    return parser


def _run_cases(
    cases: list[tuple[str, runner.CiCase | None]],
    env: RunEnv,
    mode: str | None,
    parallel: int,
    dry_run: bool,
) -> int:
    results: list[tuple[str, int]] = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=parallel) as pool:
        futures = {}
        for name, case in cases:
            run_mode = mode or (case.mode if case else runner.MODE_BMC)
            label = name if case is None else f"{name} {run_mode}"
            futures[pool.submit(_run_one, name, run_mode, env, dry_run, case)] = label
        for future in concurrent.futures.as_completed(futures):
            label = futures[future]
            try:
                status = future.result()
            except FormalError as exc:
                print(f"error: {label}: {exc}", file=sys.stderr)
                status = 2
            results.append((label, status))
    failed = [label for label, status in sorted(results) if status != 0]
    print(f"\n{len(results) - len(failed)}/{len(results)} cases passed")
    if failed:
        print("failed:", " ".join(failed), file=sys.stderr)
        return 1
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = _parser()
    args = parser.parse_args(argv)

    if args.check:
        return _check_manifest()
    if args.list or args.list_json:
        _print_list(as_json=args.list_json)
        return 0
    if args.ci_matrix:
        _ci_matrix()
        return 0
    if args.ci_batches:
        _ci_batches_json()
        return 0
    if args.all or args.ci or args.local:
        env = RunEnv.from_environ()
        mode = args.mode_option or args.mode
        cases: list[tuple[str, runner.CiCase | None]] = []
        if args.ci:
            cases = [
                (name, case)
                for name, job in sorted(jobs.JOBS.items())
                for case in job.ci
                if mode is None or case.mode == mode
            ]
        elif args.local:
            cases = [
                (name, case)
                for name, job in sorted(jobs.JOBS.items())
                for case in job.local
                if mode is None or case.mode == mode
            ]
        else:
            cases = [(name, None) for name in sorted(jobs.JOBS)]
        return _run_cases(cases, env, mode, args.parallel, args.dry_run)
    if args.ci_batch is not None:
        if args.job or args.mode or args.mode_option:
            print(
                "error: --ci-batch runs a whole batch; omit job/mode arguments",
                file=sys.stderr,
            )
            return 2
        env = RunEnv.from_environ()
        batches = _ci_batches()
        if args.ci_batch not in batches:
            available = ", ".join(batches)
            print(
                f"error: unknown CI batch '{args.ci_batch}'; "
                f"choose from: {available}",
                file=sys.stderr,
            )
            return 2
        return _run_cases(batches[args.ci_batch], env, None, args.parallel, args.dry_run)
    if not args.job:
        parser.print_help()
        return 2

    env = RunEnv.from_environ()
    try:
        return _run_one(
            args.job,
            args.mode_option or args.mode or runner.MODE_BMC,
            env,
            args.dry_run,
        )
    except FormalError as exc:
        print(f"error: {exc}", file=sys.stderr)
        if str(exc).startswith("unknown job"):
            print(
                "run 'python3 formal/run.py --list' for available jobs",
                file=sys.stderr,
            )
        return 2


if __name__ == "__main__":
    sys.exit(main())

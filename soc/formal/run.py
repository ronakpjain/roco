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
from collections import Counter
from dataclasses import dataclass, replace
from pathlib import Path

import jobs
import runner
from runner import FormalError, MODES, RunEnv, resolve

# Structural thresholds for CI batch planning.  They describe manifest shape,
# not a table of per-job timings: whole-core/RVFI harnesses and deep covers
# run alone, as do broadly-defined or deep memory-mapped RVFI proofs.
_SOLO_COVER_SOURCES = 20
_SOLO_COVER_DEPTH = 60
_SOLO_PROOF_DEFINES = 11
_SOLO_PROOF_DEPTH = 7
_RVFI_BOUNDED_CHUNK = 2


@dataclass(frozen=True)
class _CiBatch:
    name: str
    cases: tuple[tuple[str, runner.CiCase], ...]
    riscv_formal: bool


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


def _cover_depth(job: runner.Job) -> int:
    if job.cover is not None and job.cover.depth is not None:
        return job.cover.depth
    return job.depth


def _prove_depth(job: runner.Job) -> int:
    if job.prove is not None and job.prove.depth is not None:
        return job.prove.depth
    return job.proof_depth


def _prove_lowering(job: runner.Job) -> str:
    if job.prove is not None and job.prove.lowering is not None:
        return job.prove.lowering
    return job.lowering


def _is_solo_cover(job: runner.Job, case: runner.CiCase) -> bool:
    return case.mode == runner.MODE_COVER and (
        len(job.sources) >= _SOLO_COVER_SOURCES
        or _cover_depth(job) >= _SOLO_COVER_DEPTH
    )


def _is_solo_proof(job: runner.Job, case: runner.CiCase) -> bool:
    if case.mode != runner.MODE_PROVE or job.riscv_formal is None:
        return False
    return len(job.defines) >= _SOLO_PROOF_DEFINES or (
        _prove_depth(job) == _SOLO_PROOF_DEPTH
        and _prove_lowering(job).startswith("memory_map")
    )


def _case_kind(job: runner.Job) -> str:
    if job.riscv_formal is not None:
        return "rvfi"
    if len(job.sources) >= _SOLO_COVER_SOURCES:
        return "fixed-core"
    return "component"


def _mode_kind(mode: str) -> str:
    if mode == runner.MODE_PROVE:
        return "prove"
    if mode == runner.MODE_COVER:
        return "cover"
    return "bounded"


def _ci_batches() -> list[_CiBatch]:
    solo_covers: list[tuple[str, runner.Job, runner.CiCase]] = []
    solo_proofs: list[tuple[str, runner.Job, runner.CiCase]] = []
    groups: dict[tuple[str, str], list[tuple[str, runner.Job, runner.CiCase]]] = {}
    for name, job in sorted(jobs.JOBS.items()):
        for case in job.ci:
            item = (name, job, case)
            if _is_solo_cover(job, case):
                solo_covers.append(item)
            elif _is_solo_proof(job, case):
                solo_proofs.append(item)
            else:
                groups.setdefault((_case_kind(job), _mode_kind(case.mode)), []).append(
                    item
                )

    # Heavy cases first so a limited runner pool starts them immediately.
    solo_covers.sort(
        key=lambda item: (-len(item[1].sources), -_cover_depth(item[1]), item[0])
    )
    solo_proofs.sort(
        key=lambda item: (-len(item[1].defines), -_prove_depth(item[1]), item[0])
    )

    batches: list[_CiBatch] = []

    def add(
        name: str, items: list[tuple[str, runner.Job, runner.CiCase]]
    ) -> None:
        batches.append(
            _CiBatch(
                name=name,
                cases=tuple((job_name, case) for job_name, _, case in items),
                riscv_formal=any(job.riscv_formal is not None for _, job, _ in items),
            )
        )

    for name, job, case in solo_covers + solo_proofs:
        add(f"{name}-{case.mode}", [(name, job, case)])

    order = (
        ("rvfi", "bounded"),
        ("rvfi", "prove"),
        ("fixed-core", "bounded"),
        ("component", "prove"),
        ("component", "cover"),
    )
    keys = list(order) + sorted(key for key in groups if key not in order)
    for key in keys:
        items = groups.get(key)
        if not items:
            continue
        kind, mode_kind = key
        chunks = [items]
        if kind == "rvfi" and mode_kind == "bounded":
            chunks = [
                items[index : index + _RVFI_BOUNDED_CHUNK]
                for index in range(0, len(items), _RVFI_BOUNDED_CHUNK)
            ]
        base = f"{kind}-{mode_kind}"
        for index, chunk in enumerate(chunks, 1):
            name = base if len(chunks) == 1 else f"{base}-{index}"
            add(name, chunk)

    names = [batch.name for batch in batches]
    if len(names) != len(set(names)):
        raise FormalError("duplicate CI batch names")
    return batches


def _ci_batches_json() -> None:
    payload = [
        {"batch": batch.name, "riscv-formal": batch.riscv_formal}
        for batch in _ci_batches()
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

    try:
        batches = _ci_batches()
    except FormalError as exc:
        errors.append(str(exc))
    else:
        expected = Counter(
            (name, case)
            for name, job in sorted(jobs.JOBS.items())
            for case in job.ci
        )
        actual = Counter(
            item for batch in batches for item in batch.cases
        )
        if actual != expected:
            errors.append("CI batches do not cover every CI case exactly once")
        if len(batches) != len({batch.name for batch in batches}):
            errors.append("duplicate CI batch name")
        for batch in batches:
            if not batch.cases:
                errors.append(f"{batch.name}: empty CI batch")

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
        try:
            batches = _ci_batches()
        except FormalError as exc:
            print(f"error: {exc}", file=sys.stderr)
            return 2
        batch = next((item for item in batches if item.name == args.ci_batch), None)
        if batch is None:
            available = ", ".join(item.name for item in batches)
            print(
                f"error: unknown CI batch '{args.ci_batch}'; "
                f"choose from: {available}",
                file=sys.stderr,
            )
            return 2
        cases = list(batch.cases)
        return _run_cases(cases, env, None, args.parallel, args.dry_run)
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

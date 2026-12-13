#!/usr/bin/env python3
"""Compare one workload at 48/96 and 64/96 MHz core/memory ratios.

Three separate Verilator binaries are built with matching top-level
parameters: CLK_HZ=48/MEM_CLK_HZ=96, CLK_HZ=64/MEM_CLK_HZ=96, and the
default 96/96 reference. The 48 and 64 binaries pass +dual_clock; the clock
generator uses a common 384 MHz tick, so the 48:96 and 64:96 edge
relationships are exact. Reset release is synchronized separately in each
domain, as in roco_top; the SDRAM model and refresh use clk_mem, and the UART,
timer and all core-side checks use clk_core.

Cycle counts are core-domain cycles. Device elapsed time is derived exactly
as cycles / core_mhz; wall time is the simulator runtime and is only a
sanity check. Percent time reduction is (1 - new/old) * 100, distinct from
speedup = old/new. The CPI windows use the same
+cpi_skip=8/+cpi_count=128 contract as run_cpi_tests.py, so the
cache/TLB/predictor preload visits are excluded identically in every mode.
"""
import argparse
import re
import shlex
import subprocess
import time
from pathlib import Path

MODES = (
    ('48/96', 'sim48', ['+dual_clock'], 48, 96),
    ('64/96', 'sim64', ['+dual_clock'], 64, 96),
    ('96/96*', 'sim96', [], 96, 96),
)

CPI_CASES = {
    'cpi_jalr': ('cpi_target_a', 'cpi_target_b'),
    'cpi_vm': ('cpi_vm',),
    'cpi_forward': ('cpi_load', 'cpi_load_control', 'cpi_mul', 'cpi_lrsc', 'cpi_amo',
                    'cpi_atomic_order'),
    'cpi_vector': ('cpi_reduce8', 'cpi_reduce16', 'cpi_reduce32', 'cpi_vec_alu'),
}

PHASES = {
    'cold': (0, 'bench_cold_start', 'bench_cold_end'),
    'preload': (2, 'mem_stream', 'stride_no_marker'),
    'steady': (1, 'bench_steady_start', 'bench_steady_end'),
}


def symbols(path):
    out = {}
    in_symbols = False
    for line in Path(path).read_text().splitlines():
        if line.strip() == 'symbols:':
            in_symbols = True
            continue
        if not in_symbols:
            continue
        fields = line.split()
        if len(fields) == 2 and fields[0].startswith('0x'):
            out[fields[1]] = int(fields[0], 16)
    return out


def run(sim, image, extra, timeout):
    cmd = [*sim, f'+hex=build/{image}.hex', '+max_cycles=2000000', *extra]
    start = time.perf_counter()
    result = subprocess.run(cmd, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, timeout=timeout)
    elapsed = time.perf_counter() - start
    if result.returncode != 0 or 'tb_soc: PASS' not in result.stdout:
        raise SystemExit(f'FAILED: {" ".join(cmd)}\n{result.stdout}')
    text = result.stdout
    clock = re.search(
        r'tb_soc: clock dual=(\d+) core_mhz=(\d+) mem_mhz=(\d+) .*?'
        r'ticks=(\d+) core_cycles=(\d+) mem_cycles=(\d+) startup_cycles=(\d+) '
        r'execution_cycles=(\d+) retired0=(\d+) retired1=(\d+)', text)
    bench = re.search(r'tb_soc: bench cycles=(\d+) instret=(\d+)', text)
    reset = re.search(r'rst_core_hold=(\d+) rst_mem_hold=(\d+)', text)
    cpi = re.search(r'CPI (\d+)\.(\d+) \((\d+) instructions, (\d+) cycles,', text)
    phases = {
        int(n): (int(c), int(r))
        for n, c, r in re.findall(r'tb_soc: phase(\d+) cycles=(\d+) retired=(\d+)', text)
    }
    return {
        'text': text, 'wall': elapsed, 'clock': tuple(int(x) for x in clock.groups()),
        'bench': tuple(int(x) for x in bench.groups()),
        'reset': tuple(int(x) for x in reset.groups()),
        'cpi': (int(cpi.group(4)), int(cpi.group(1)), int(cpi.group(2))) if cpi else None,
        'phases': phases,
    }


def ns(cycles, mhz):
    return cycles * 1000.0 / mhz


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--sim48', default='build/vl_tb_soc_clk48/tb_soc_clk48_vl')
    parser.add_argument('--sim64', default='build/vl_tb_soc_clk64/tb_soc_clk64_vl')
    parser.add_argument('--sim96', default='build/vl_tb_soc/tb_soc_vl')
    parser.add_argument('--timeout', type=int, default=120)
    args = parser.parse_args()
    sims = {
        'sim48': shlex.split(args.sim48),
        'sim64': shlex.split(args.sim64),
        'sim96': shlex.split(args.sim96),
    }

    rows = []
    failures = []

    perf_sym = symbols('build/perf_mem.map')
    phases = []
    for name, (idx, start, end) in PHASES.items():
        phases += [f'+phase{idx}_start={perf_sym[start]:08x}',
                   f'+phase{idx}_end={perf_sym[end]:08x}']
    perf_extra = phases + [f'+cpi_pc={perf_sym["mem_stream"]:08x}',
                           '+cpi_skip=8', '+cpi_count=128']
    perf_runs = {}
    for label, sim_key, extra, core_mhz, mem_mhz in MODES:
        r = run(sims[sim_key], 'perf_mem', extra + perf_extra, args.timeout)
        perf_runs[label] = (r, core_mhz, mem_mhz)
    base = perf_runs['48/96'][0]
    startup_us = {label: ns(r['clock'][6], mhz) / 1000.0
                  for label, (r, mhz, _) in perf_runs.items()}
    if max(startup_us.values()) - min(startup_us.values()) > 1.0:
        failures.append(f'startup time differs by more than 1 us: {startup_us}')
    for label, (r, core_mhz, mem_mhz) in perf_runs.items():
        if label != '96/96*' and r['reset'] != (3, 3):
            failures.append(f'reset synchronizer depth is {r["reset"]} in {label}')
        if r['clock'][8] != base['clock'][8]:
            failures.append(f'perf_mem retired count differs in {label}')
        if r['bench'] != base['bench']:
            failures.append(f'perf_mem checksums differ in {label}')
        for idx in (0, 1, 2):
            if r['phases'][idx][1] != base['phases'][idx][1]:
                failures.append(f'perf_mem phase{idx} retired count differs in {label}')
        rows.append((
            'perf_mem', 'whole', label, core_mhz, mem_mhz,
            r['clock'][4], ns(r['clock'][4], core_mhz), r['wall']))
        rows.append((
            'perf_mem', 'startup', label, core_mhz, mem_mhz,
            r['clock'][6], ns(r['clock'][6], core_mhz), r['wall']))
        rows.append((
            'perf_mem', 'execution', label, core_mhz, mem_mhz,
            r['clock'][7], ns(r['clock'][7], core_mhz), r['wall']))
        for pname, (idx, _, _) in PHASES.items():
            cycles = r['phases'][idx][0]
            rows.append((
                'perf_mem', pname, label, core_mhz, mem_mhz,
                cycles, ns(cycles, core_mhz), r['wall']))
        cycles, _, _ = r['cpi']
        rows.append((
            'perf_mem', 'cpi_window', label, core_mhz, mem_mhz,
            cycles, ns(cycles, core_mhz), r['wall']))

    cpi_runs = {}
    for image, windows in CPI_CASES.items():
        sym = symbols(f'build/{image}.map')
        for symbol in windows:
            key = f'{image}:{symbol}'
            cpi_runs[key] = {}
            for label, sim_key, extra, core_mhz, mem_mhz in MODES:
                r = run(sims[sim_key], image,
                        extra + [f'+cpi_pc={sym[symbol]:08x}',
                                 '+cpi_skip=8', '+cpi_count=128'], args.timeout)
                cpi_runs[key][label] = (r, core_mhz, mem_mhz)
    for key, per_mode in cpi_runs.items():
        base = per_mode['48/96'][0]
        for label, (r, core_mhz, mem_mhz) in per_mode.items():
            if r['clock'][8] != base['clock'][8]:
                failures.append(f'{key} retired count differs in {label}')
            if r['bench'] != base['bench']:
                failures.append(f'{key} debug results differ in {label}')
            cycles, _, _ = r['cpi']
            rows.append((key, 'cpi_window', label, core_mhz, mem_mhz,
                         cycles, ns(cycles, core_mhz), r['wall']))

    print('| workload | phase | mode | core MHz | mem MHz | core cycles | device us | wall s |')
    print('|---|---|---|---|---|---|---|---|')
    for workload, phase, label, core_mhz, mem_mhz, cycles, dev_ns, wall in rows:
        print(f'| {workload} | {phase} | {label} | {core_mhz} | {mem_mhz} | '
              f'{cycles} | {dev_ns / 1000.0:.3f} | {wall:.2f} |')

    print()
    print('| phase | 48/96 us | 64/96 us | time reduction | speedup |')
    print('|---|---:|---:|---:|---:|')
    for pname in ('startup', 'whole', 'execution', 'cold', 'preload', 'steady',
                  'cpi_window'):
        def find(mode):
            for row in rows:
                if row[0] == 'perf_mem' and row[1] == pname and row[2] == mode:
                    return row[6]
            raise KeyError((pname, mode))
        old_us = find('48/96')
        new_us = find('64/96')
        reduction = (1.0 - new_us / old_us) * 100.0
        print(f'| {pname} | {old_us / 1000.0:.3f} | {new_us / 1000.0:.3f} | '
              f'{reduction:.1f}% | {old_us / new_us:.3f}x |')

    print()
    for label, (r, core_mhz, _) in perf_runs.items():
        print(f'perf_mem {label}: reset={r["reset"]} retired0={r["clock"][8]} '
              f'dbg0={r["bench"][0]} dbg1={r["bench"][1]} '
              f'CPI={r["cpi"][1]}.{r["cpi"][2]:03d} cpi_cycles={r["cpi"][0]}')
    if failures:
        print('\nFAIL:')
        for failure in failures:
            print(' -', failure)
        raise SystemExit(1)


if __name__ == '__main__':
    main()

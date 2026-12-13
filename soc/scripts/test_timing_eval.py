#!/usr/bin/env python3
"""Focused tests for the fixed-seed timing evaluation."""

import contextlib
import io
import json
import tempfile
import unittest
from pathlib import Path

import timing_eval as te


def payload(core=65.0, mem=100.0, core_constraint=64.0, mem_constraint=96.006):
    return {"fmax": {
        "$glbnet$clk_core": {"achieved": core, "constraint": core_constraint},
        "$glbnet$sdram_clk$TRELLIS_IO_OUT": {
            "achieved": mem, "constraint": mem_constraint},
    }}


def reading(domain, value):
    return {
        "domain": domain,
        "key": "$glbnet$clk_core" if domain == "core"
        else "$glbnet$sdram_clk$TRELLIS_IO_OUT",
        "achieved_mhz": value,
        "constraint_mhz": 64.0 if domain == "core" else 96.006,
        "target_mhz": 64.0 if domain == "core" else 96.0,
        "real_pll_mhz": 48.0 if domain == "core" else 96.0,
        "kind": "probe" if domain == "core" else "real_pll",
    }


def readings(core=65.0, mem=100.0):
    return {seed: {"core": reading("core", core + seed / 100),
                   "mem": reading("mem", mem + seed / 100)} for seed in te.SEEDS}


class ParseTests(unittest.TestCase):
    def write(self, directory, data, name="report.json"):
        path = Path(directory) / name
        path.write_text(json.dumps(data))
        return path

    def test_probe_and_real_pll(self):
        with tempfile.TemporaryDirectory() as directory:
            result = te.parse_report(self.write(directory, payload()))
        self.assertEqual(result["core"]["kind"], "probe")
        self.assertEqual(result["core"]["real_pll_mhz"], 48.0)
        self.assertEqual(result["mem"]["kind"], "real_pll")
        self.assertEqual(result["mem"]["target_mhz"], 96.0)

    def test_non_probe_core_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaises(te.EvalError):
                te.parse_report(self.write(directory, payload(core_constraint=48.0)))

    def test_wrong_memory_constraint_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaises(te.EvalError):
                te.parse_report(self.write(directory, payload(mem_constraint=64.0)))

    def test_missing_clock_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            data = payload()
            del data["fmax"]["$glbnet$sdram_clk$TRELLIS_IO_OUT"]
            with self.assertRaises(te.EvalError):
                te.parse_report(self.write(directory, data))

    def test_ambiguous_clock_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            data = payload()
            data["fmax"]["$glbnet$clk_core_extra"] = {
                "achieved": 60.0, "constraint": 64.0}
            with self.assertRaises(te.EvalError):
                te.parse_report(self.write(directory, data))

    def test_nonfinite_and_missing_values_are_rejected(self):
        for value in (float("nan"), float("inf"), 0.0, None):
            with self.subTest(value=value), tempfile.TemporaryDirectory() as directory:
                with self.assertRaises(te.EvalError):
                    te.parse_report(self.write(directory, payload(core=value)))


class ProbeLpfTests(unittest.TestCase):
    def source(self, directory, core=48, mem=96):
        path = Path(directory) / "roco.lpf"
        path.write_text(f'FREQUENCY NET "clk_core" {core} MHz;\n'
                        f'FREQUENCY NET "clk_mem" {mem} MHz;\n')
        return path

    def test_only_core_is_raised(self):
        with tempfile.TemporaryDirectory() as directory:
            destination = Path(directory) / "probe.lpf"
            result = te.make_probe_lpf(self.source(directory), destination)
            text = destination.read_text()
        self.assertIn('FREQUENCY NET "clk_core" 64 MHz;', text)
        self.assertIn('FREQUENCY NET "clk_mem" 96 MHz;', text)
        self.assertEqual(result["source_core_mhz"], 48.0)

    def test_already_probed_or_wrong_memory_is_rejected(self):
        for core, mem in ((64, 96), (48, 64)):
            with self.subTest(core=core, mem=mem), tempfile.TemporaryDirectory() as d:
                with self.assertRaises(te.EvalError):
                    te.make_probe_lpf(self.source(d, core, mem), Path(d) / "probe.lpf")


class EvaluateTests(unittest.TestCase):
    def test_mean_and_worst(self):
        summary = te.evaluate(readings())
        self.assertEqual(summary["verdict"], "PASS")
        self.assertAlmostEqual(summary["mean"]["core"], 65.446)
        self.assertAlmostEqual(summary["worst"]["core"], 65.01)
        self.assertEqual(summary["clocks"]["core"]["kind"], "probe")
        self.assertEqual(summary["clocks"]["mem"]["kind"], "real_pll")

    def test_every_seed_must_pass(self):
        data = readings()
        data[42]["core"] = reading("core", 63.0)
        summary = te.evaluate(data)
        self.assertEqual(summary["verdict"], "FAIL")
        self.assertFalse(summary["clocks"]["core"]["pass"])

    def test_missing_seed_fails_closed(self):
        data = readings()
        del data[77]
        with self.assertRaises(te.EvalError):
            te.evaluate(data)


class CommandLineTests(unittest.TestCase):
    def run_cli(self, arguments):
        with contextlib.redirect_stdout(io.StringIO()), \
                contextlib.redirect_stderr(io.StringIO()):
            return te.main(arguments)

    def reports(self, directory, distinct=True):
        result = {}
        for seed in te.SEEDS:
            path = Path(directory) / f"seed{seed}.json"
            core = 65.0 + (seed / 100 if distinct else 0)
            path.write_text(json.dumps(payload(core=core)))
            result[seed] = path
        return result

    def arguments(self, out, reports):
        args = ["--out", str(out)]
        for seed, path in reports.items():
            args += ["--report", f"{seed}={path}"]
        return args

    def test_report_mode_writes_json(self):
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory) / "out"
            self.assertEqual(self.run_cli(self.arguments(
                out, self.reports(directory))), 0)
            summary = json.loads((out / "summary.json").read_text())
            provenance = json.loads((out / "provenance.json").read_text())
            self.assertEqual(summary["verdict"], "PASS")
            self.assertIsNone(provenance["nextpnr"])

    def test_duplicate_paths_and_contents_fail(self):
        with tempfile.TemporaryDirectory() as directory:
            reports = self.reports(directory)
            reports[7] = reports[1]
            self.assertEqual(self.run_cli(self.arguments(
                Path(directory) / "paths", reports)), 2)
        with tempfile.TemporaryDirectory() as directory:
            reports = self.reports(directory, distinct=False)
            self.assertEqual(self.run_cli(self.arguments(
                Path(directory) / "contents", reports)), 2)

    def test_missing_seed_or_report_fails(self):
        with tempfile.TemporaryDirectory() as directory:
            reports = self.reports(directory)
            del reports[96]
            self.assertEqual(self.run_cli(self.arguments(
                Path(directory) / "missing-seed", reports)), 2)
        with tempfile.TemporaryDirectory() as directory:
            reports = self.reports(directory)
            reports[96] = Path(directory) / "does-not-exist.json"
            self.assertEqual(self.run_cli(self.arguments(
                Path(directory) / "missing-file", reports)), 2)

    def test_stale_output_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory) / "out"
            out.mkdir()
            (out / "old.json").write_text("{}\n")
            self.assertEqual(self.run_cli(self.arguments(
                out, self.reports(directory))), 2)

    def test_nonfinite_timeout_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            for value in ("nan", "inf", "-inf"):
                with self.subTest(value=value), \
                        contextlib.redirect_stdout(io.StringIO()), \
                        contextlib.redirect_stderr(io.StringIO()):
                    with self.assertRaises(SystemExit) as raised:
                        te.main(["--out", str(Path(directory) / value),
                                 "--timeout", value])
                    self.assertEqual(raised.exception.code, 2)

    def test_sweep_snapshots_netlist_and_requests_detailed_report(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            netlist = root / "netlist.json"
            netlist.write_text("{}\n")
            lpf = root / "roco.lpf"
            lpf.write_text('FREQUENCY NET "clk_core" 48 MHz;\n'
                           'FREQUENCY NET "clk_mem" 96 MHz;\n')
            fake = root / "nextpnr.py"
            fake.write_text('''#!/usr/bin/env python3
import json, sys
from pathlib import Path
args = sys.argv[1:]
if "--version" in args:
    print("fake nextpnr")
    raise SystemExit(0)
def value(flag):
    return Path(args[args.index(flag) + 1])
seed = int(args[args.index("--seed") + 1])
value("--report").write_text(json.dumps({"fmax": {
    "$glbnet$clk_core": {"achieved": 65.0 + seed / 100, "constraint": 64.0},
    "$glbnet$sdram_clk$TRELLIS_IO_OUT": {
        "achieved": 100.0 + seed / 100, "constraint": 96.006},
}}))
value("--log").write_text("")
''')
            fake.chmod(0o755)
            out = root / "out"
            self.assertEqual(self.run_cli([
                "--netlist", str(netlist), "--lpf", str(lpf),
                "--nextpnr", str(fake), "--out", str(out),
                "--jobs", "5", "--timeout", "10"]), 0)
            provenance = json.loads((out / "provenance.json").read_text())
            snapshot = Path(provenance["netlist"]["snapshot"])
            self.assertEqual(provenance["netlist"]["source_sha256"],
                             provenance["netlist"]["snapshot_sha256"])
            self.assertTrue(snapshot.is_file())
            for run in provenance["runs"]:
                self.assertIn("--detailed-timing-report", run["command"])
                self.assertEqual(Path(run["command"][
                    run["command"].index("--json") + 1]), snapshot)


if __name__ == "__main__":
    unittest.main()

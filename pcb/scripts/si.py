"""First-order transmission-line and local bypass screening. See docs/si.md."""

import argparse
import csv
import json
import math
import re
import zipfile
from functools import cache
from pathlib import Path

import numpy as np
from shapely.geometry import MultiLineString, Polygon

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("profile", nargs="?", default="bringup", choices=["bringup", "performance"])
selected = parser.parse_args().profile
out = Path(__file__).resolve().parents[1] / "build/si"
nets = json.loads((out / "board.json").read_text())
with zipfile.ZipFile(out.parent / "ecp.zip") as z:
    ibis = z.read(next(n for n in z.namelist() if n.endswith("/ecp5u.ibs"))).decode(
        "latin1"
    )
assert "FPGA-MD-02094  ver. 3.0" in ibis
pkg = ibis.split("|caBGA381", 1)[1]
rpkg, lpkg, cpkg = [
    float(re.search(r"\|" + key + r"_pkg\s+([\d.]+)", pkg)[1]) * scale
    for key, scale in zip("RLC", [1e-3, 1e-9, 1e-12])
]


@cache
def driver(mode, edge, corner=0):
    block = ibis.split("[Model] lvc330" + mode + "0eaaaaaaaio", 1)[1].split(
        "[Model]", 1
    )[0]
    curve = block.split("[Pullup]" if edge == "r" else "[Pulldown]")[1].split("[", 1)[0]

    def column(text, pattern):
        return re.search(pattern + r"\s+(.+)", text, re.MULTILINE)[1].split()[corner]

    ma = float(column(curve, r"^ *0\.40V").removesuffix("mA"))
    ramp = float(column(block, "dV/dt_" + edge).split("/")[1].removesuffix("n"))
    cap = float(column(block, "C_comp").removesuffix("pF"))
    voltage = float(column(block, r"\[Voltage Range\]").removesuffix("V"))
    return abs(400 / ma), ramp, cap, voltage


# Frequency-domain ABCD cascade, evaluated backwards from a unit receiver voltage.
# The derivative of the incident edge is a Gaussian; integrate after inverse FFT.
N = 4096
dt = 0.01  # ns
ns = np.arange(N) * dt - 5
s = 2j * np.pi * np.fft.rfftfreq(N, dt * 1e-9)


def line(net):
    delay = resistance = length = 0
    for layer, width, x, y, u, v in net["tracks"]:
        mm = math.hypot(x - u, y - v)
        inner = layer.startswith("In")
        length += mm
        delay += mm * math.sqrt(4.3 if inner else 3.15) / 0.299792458  # ps
        resistance += 1.72e-5 * mm / (width * (0.0152 if inner else 0.035))
    return length, delay, resistance, len(net["vias"])


lines = {name: line(net) for name, net in nets.items()}
memclk = next(n for n in nets if n.endswith("/SDRAM_CLK_MEM"))


def response(name, r, ramp, cin, load, z, read=False, fpga=True, term=0):
    v, i = 1.0, s * load * 1e-12 + (1 / term if term else 0)
    if read:
        v = v + (rpkg + s * lpkg) * i
        i = i + s * cpkg * v
    for section in [memclk, name] if name == "sdram_clk" else [name]:
        _, ps, dc, vias = lines[section]
        # Split via parasitics equally at each end of an equivalent uniform line.
        for end in range(2):
            if end:
                h = s * ps * 1e-12
                c, sh = np.cosh(h), np.sinh(h)
                v, i = c * v + z * sh * i, sh * v / z + c * i
            v = v + (dc / 2 + s * 0.35e-9 * vias) * i
            i = i + s * 0.125e-12 * vias * v
        if section == memclk:
            v = v + 22 * i
    if fpga and not read:
        i = i + s * cpkg * v
        v = v + (rpkg + s * lpkg) * i
    i = i + s * cin * 1e-12 * v
    sigma = ramp * 1e-9 / 1.68324  # Gaussian 20 to 80 percent
    impulse = np.exp(0.5 * (s * sigma) ** 2 - s * 5e-9) / (v + r * i)
    return np.cumsum(np.fft.irfft(impulse, n=N))


def metrics(y):
    assert np.isfinite(y).all() and abs(y[-1] - 1) < 0.002 and abs(y[0]) < 0.002
    crossing = np.flatnonzero(np.diff(y >= 0.5))
    unsettled = np.flatnonzero(abs(y - 1) > 0.1)
    return [
        round(float(x), 5)
        for x in (y.max(), ns[crossing[0]], ns[unsettled[-1] + 1], len(crossing))
    ]


def write(name, header, values):
    with (out / name).open("w", newline="") as f:
        w = csv.writer(f)
        w.writerow(header.split())
        w.writerows(values)


def threshold_window(y, voltage, edge):
    low, high = 0.8 / voltage, 2.0 / voltage
    enter, leave = (low, high) if edge == "r" else (1 - high, 1 - low)
    early = ns[np.flatnonzero(y >= enter)[0] - 1]
    late = ns[np.flatnonzero(y < leave)[-1] + 1]
    return edge, early, late


inventory, rows, waves = [], [], {}
arrivals = {}
for name, net in nets.items():
    group = net["group"]
    length, ps, _, vias = lines[name]
    kind = "geometry"
    result = []
    if group == "sdram":
        kind = "SDRAM"
    elif "Power" not in net["funcs"] and "Switch" not in net["funcs"] and length:
        # A normalized test pulse on each routed section, not device stimulus.
        usb = group == "usb"
        kind = "matched leg" if usb else "unit edge"
        y = response(
            name,
            45 if usb else 35,
            0.5,
            2,
            2 if usb else 5,
            45 if usb else 50,
            fpga=False,
            term=45 if usb else 0,
        )
        result = metrics(y / y[-1])
    inventory.append(
        [name, group, kind, round(length, 4), round(ps, 2), vias, *(result or [""] * 4)]
    )
    if group != "sdram" or name == memclk:
        continue
    dq = name.startswith("sdram_dq[")
    cap = 6.5 if dq else 3.5 if name == "sdram_clk" else 3.8
    for mode in ["s04", "s08", "f08", "f12", "f16"] + (
        ["read25", "read50"] if dq else []
    ):
        read = mode.startswith("read")
        for edge in "rf":
            r, ramp, cin, volts = (
                (int(mode[4:]), 0.6, cap, 3.3) if read else driver(mode, edge)
            )
            for z in (40, 50, 60):
                y = response(name, r, ramp, cin, 5 if read else cap, z, read)
                peak, t50, t90, cross = metrics(y)
                if read or mode == ("s08" if name == "sdram_clk" else "s04"):
                    # Last time in the invalid region and first departure
                    # from the old level; allow both switching polarities.
                    windows = arrivals.setdefault((name, read), [])
                    windows.append(threshold_window(y, volts, edge))
                    if not read:
                        for corner in (1, 2):
                            rc, slope, comp, vcc = driver(mode, edge, corner)
                            yc = response(name, rc, slope, comp, cap, z)
                            metrics(yc)
                            windows.append(threshold_window(yc, vcc, edge))
                rows.append(
                    [
                        name,
                        mode,
                        edge,
                        z,
                        round(r, 3),
                        ramp,
                        round(3.3 * (peak - 1), 4),
                        t50,
                        t90,
                        cross,
                    ]
                )
                if z == 50 and edge == "r":
                    waves[name + ":" + mode] = y[500:1301] * 3.3
write(
    "inventory.csv",
    "net group model mm trace_ps vias peak_ratio t50_ns settle10_ns crossings",
    inventory,
)
write(
    "sdram.csv",
    "net drive edge Z_ohm R_ohm ramp_ns excursion_V t50_ns settle10_ns crossings",
    rows,
)
np.savez(out / "waves.npz", **waves)

# Conditional budgets, not pad timing. Test the full VIL..VIH interval
# for the clock, and apply W9825G6KH §9 notes 8/9 for slower transitions.
clock = arrivals.pop(("sdram_clk", False))
clk_min = min(a for edge, a, b in clock if edge == "r")
clk_max = max(b for edge, a, b in clock if edge == "r")
clk_extra = max(0, max(b - a for edge, a, b in clock if edge == "r") - 1)
rtl = (out.parents[2] / "soc/rtl/roco_top.sv").read_text()
timing_rows = []
for profile, block in zip(
    ("bringup", "performance"), rtl.split("`ifdef ROCO_BRINGUP", 1)[1].split("`else", 1)
):
    settings = dict(re.findall(r"localparam int (\w+) = ([\d_]+);", block))
    period = 1e9 / int(settings["MEM_CLK_HZ"])
    phase = (
        period
        * (int(settings["FORWARD_PHASE"]) + int(settings["FORWARD_FINE"]) / 8)
        / int(settings["MEM_DIV"])
    )
    for (net, read), cases in arrivals.items():
        earliest = min(a for _, a, b in cases)
        latest = max(b for _, a, b in cases)
        if read:
            # Stress case: add the full edge response to CL3 tAC, which
            # already includes the device's test load. Never credit extra
            # flight time on minimum tOH.
            setup = period - phase - clk_max - 5 - clk_extra / 2 - latest - 0.85
            hold = phase + clk_min + 3 - 0.98
        else:
            extra = max(0, max(b - a for _, a, b in cases) - 1, clk_extra)
            setup = phase + clk_min - latest - 1.5 - extra
            hold = period - phase + earliest - clk_max - 0.8 - extra
        timing_rows.append(
            [profile, net, "read" if read else "write", round(setup, 3), round(hold, 3)]
        )
    for direction in ("write", "read"):
        group = [r for r in timing_rows if r[0] == profile and r[2] == direction]
        print(
            profile,
            direction,
            "min residual setup/hold ns:",
            min(r[3] for r in group),
            min(r[4] for r in group),
        )
write("timing.csv", "profile net direction setup_ns hold_ns", timing_rows)
if len(timing_rows) != 108:
    raise ValueError("Expected 38 writes and 16 reads per profile")
for profile in ("bringup", "performance"):
    if any(min(r[3:]) <= 0 for r in timing_rows if r[0] == profile):
        print(f"HOLD {profile}: nonpositive SDRAM timing budget")
        if profile == selected:
            raise SystemExit(f"{profile} fails the external SDRAM screen")
for m in sorted({row[1] for row in rows}):
    subset = [row for row in rows if row[1] == m]
    print(
        m,
        "worst excursion:",
        max(subset, key=lambda row: row[6]),
        "last settling:",
        max(row[8] for row in subset),
    )

# Local capacitor bank only, deliberately excluding unknown regulator/plane models.
f = np.geomspace(1e5, 1e9, 401)
w = 2j * np.pi * f
banks = []
for name, net in nets.items():
    if "Power" not in net["funcs"] or not net["caps"]:
        continue
    for derate in (1.0, 0.5):
        admittance = sum(
            1 / (0.02 + w * 0.8e-9 + 1 / (w * c * derate)) for c in net["caps"]
        )
        banks.extend(
            [name, len(net["caps"]), derate, round(freq), float(ohm)]
            for freq, ohm in zip(f, abs(1 / admittance))
        )
write("bypass.csv", "rail count C_fraction Hz Z_ohm", banks)
print(
    len(inventory),
    "nets;",
    len(rows),
    "SDRAM cases;",
    len(banks) // 802,
    "local bypass banks",
)

# Geometric review only. Multiple islands along the projection do not by
# themselves prove a return discontinuity: In1 also carries return current.
planes = [
    (rail, Polygon(points).buffer(0))
    for rail, points in json.loads((out / "in3.json").read_text())
]
projections = []
for name, net in nets.items():
    paths = [
        [(x, y), (u, v)] for layer, _, x, y, u, v in net["tracks"] if layer == "In2.Cu"
    ]
    if not paths or not net["group"]:
        continue
    trace = MultiLineString(paths)
    rails = {}
    for rail, copper in planes:
        length = trace.intersection(copper).length
        if length > 0:
            rails[rail] = rails.get(rail, 0) + length
    projections.append(
        [
            name,
            round(trace.length, 3),
            len(rails),
            "; ".join(f"{r}: {v:.3f}" for r, v in rails.items()),
        ]
    )
write("in2.csv", "net mm rails projected_mm", projections)
print("In2 over multiple In3 nets:", [r[0] for r in projections if r[2] > 1])

# Check that the expected pad registers survived mapping. Routing delay to
# these endpoints excludes the analog pad-to-device part of the path.
for profile, directory in [("bringup", "bringup"), ("performance", "")]:
    report = out.parents[2] / "soc/build" / directory / "roco_timing.json"
    result = out / f"{profile}-io.csv"
    result.unlink(missing_ok=True)
    if not report.exists():
        continue
    timing = json.loads(report.read_text())
    endpoints = []
    for net in timing["detailed_net_timings"]:
        for pin in net["endpoints"]:
            if pin["cell"].endswith("$IOL") and pin["port"] in ("TXDATA0", "TSDATA0"):
                endpoints.append(
                    [pin["cell"], pin["port"], round(max(pin["delay"]), 3)]
                )
            if net["driver"].endswith("$IOL") and net["port"] == "INFF":
                endpoints.append(
                    [net["driver"], net["port"], round(max(pin["delay"]), 3)]
                )
    for port, expected in [("TXDATA0", 37), ("TSDATA0", 16), ("INFF", 16)]:
        paths = [row for row in endpoints if row[1] == port]
        assert len({row[0] for row in paths}) == expected, (
            report,
            port,
            "check pad packing",
        )
        print(profile, port, "max internal delay ns", max(row[2] for row in paths))
    write(result.name, "pad port reported_ns", sorted(endpoints, key=lambda r: -r[2]))

"""Independent adverse DC corners, using fitted values and routed sheet drops."""

import json
import re
from pathlib import Path

root = Path(__file__).resolve().parents[1] / "build/si"
values = json.loads((root / "resistors.json").read_text())
mv = json.loads((root / "drops.json").read_text())


def ohms(ref, sign):
    match = re.fullmatch(r"([\d.]+)k ([\d.]+)%", values[ref])
    if not match:
        raise ValueError(f"{ref}: expected kΩ value with explicit tolerance")
    k, percent = map(float, match.groups())
    return k * 1000 * (1 + sign * percent / 100)


def divider(top, bottom, reference, sign, leakage=100e-9):
    # KCL at FB/SENSE. Budget leakage in either direction.
    r = ohms(top, sign)
    return reference * (1 + r / ohms(bottom, -sign)) + sign * leakage * r


def drop(net, end, start):
    return (mv[net][end] - mv[net][start]) / 1000


def bounds(top, bottom, lo, hi):
    return divider(top, bottom, lo, -1), divider(top, bottom, hi, 1)


checks = {}


def check(label, actual, limit, lower=True):
    margin = (actual - limit) * (1 if lower else -1)
    checks[label] = margin
    print(f"{label:28s} {actual:.4f} V   limit {limit:.4f} V   {margin * 1000:+7.2f} mV")


# TPS62130 §7, initial PWM accuracy; light-load PSM spec is for 22 µF.
core_lo, core_hi = bounds("R50", "R51", 0.7856, 0.8144)
for amps in (1.5, 3.0):
    # Supply drop from the sense tap plus the modeled ground return.
    loss = (drop("+1V1", "U1", "R50") + drop("GND", "U1", "U53")) * amps / 1.5
    check(f"U1 core PWM {amps:g} A", core_lo - loss, 1.045)
check("U1 core PWM high", core_hi, 1.155, False)
check("U1 core PSM high proxy", divider("R50", "R51", 0.8224, 1), 1.155, False)
aux_lo, aux_hi = bounds("R60", "R61", 0.7816, 0.8224)
aux_loss = drop("+2V5_REG", "FB1", "R60") + drop("+2V5", "U1", "FB1")
check("U1 AUX PSM proxy 100 mA", aux_lo - aux_loss - 0.1 * 0.05, 2.375)
check("U1 AUX PSM high proxy", aux_hi, 2.625, False)

# TPS63070 PWM ±1%; TPS3808G01 falling ±2%, rising adds up to 3%.
io_lo, io_hi = bounds("R70", "R71", 0.792, 0.808)
check("U1 LVCMOS33 loaded", io_lo - drop("+3V3", "U1", "R70"), 3.135)
check("U1 LVCMOS33 high", io_hi, 3.465, False)
release = divider("R25", "R26", 0.405 * 1.02 * 1.03, 1, 25e-9)
check("U52 reset release", io_lo - drop("+3V3", "R25", "R70"), release)

# TPS2553 DBV, 135 mΩ max at 125 °C, including the discharge load.
host_lo, host_hi = bounds("R80", "R81", 0.792, 0.808)
loss = drop("+5V_HOST", "U22", "R80") + 0.506 * 0.135
loss += drop("/USB full-speed host/HOST_VBUS", "J20", "U22")
check("J20 VBUS 500 mA", host_lo - loss, 4.75)
check("J20 VBUS high", host_hi, 5.25, False)

(root / "margins.json").write_text(json.dumps(checks, indent=2))
if not all(m >= 0 for m in checks.values()):
    raise SystemExit("Outside modeled voltage window; see docs/si.md")

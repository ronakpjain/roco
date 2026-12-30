"""Pin each SDRAM DQ capture register beside its pad (nextpnr --pre-place).

The DQ input registers moved to clk_forward for source-synchronous read
capture. nextpnr will not pack them into the IOLOGIC holding the clk_mem
output registers, so they sit in fabric slices. The pad-to-register route
is asynchronous, and the timing-driven placer otherwise parks the
registers next to the controller: 1.2-5.4 ns of untimed routing that
comes straight out of read setup. Fixing each register at the slice row
nearest its PIO keeps that route under about a nanosecond; the SI screen
(pcb/scripts/si.py) checks the routed delay per net.

PIO locations are the LPF-constrained TQFP/CABGA381 placements (the pack
log prints the same map). If a DQ pin moves in the LPF, update PIO_LOC.
"""

PIO_LOC = {
    0: (0, 35),
    1: (11, 0),
    2: (0, 17),
    3: (11, 0),
    4: (15, 0),
    5: (63, 0),
    6: (15, 0),
    7: (60, 0),
    8: (58, 0),
    9: (58, 0),
    10: (18, 0),
    11: (60, 0),
    12: (0, 35),
    13: (18, 0),
    14: (0, 38),
    15: (0, 35),
}

cells = {kv.first: kv.second for kv in ctx.cells}
candidates = []
for bel in ctx.getBels():
    if not bel:
        continue
    name = str(bel)
    try:
        if ctx.getBelType(name) != "TRELLIS_FF":
            continue
        loc = ctx.getBelLocation(name)
    except Exception:
        continue
    candidates.append((name, loc.x, loc.y))
if not candidates:
    raise SystemExit("place_dq_capture: no TRELLIS_FF bels found")

used = set()
for i in range(16):
    cell = cells.get(f"g_dq[{i}].rx_TRELLIS_FF_DI")
    if cell is None:
        raise SystemExit(f"place_dq_capture: no capture cell for DQ{i}")
    px, py = PIO_LOC[i]
    bel = min(
        (c for c in candidates if c[0] not in used),
        key=lambda c: (abs(c[1] - px) + abs(c[2] - py), c[0]),
    )
    if not ctx.checkBelAvail(bel[0]):
        raise SystemExit(f"place_dq_capture: {bel[0]} not available")
    used.add(bel[0])
    ctx.bindBel(bel[0], cell, type(cell.belStrength).STRENGTH_FIXED)
    print(f"DQ{i} capture at {bel[0]} (PIO {px},{py})")

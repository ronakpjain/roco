"""Board-specific routing checks beyond KiCad DRC. Run with KiCad Python."""

from collections import defaultdict
from pathlib import Path
import sys

import pcbnew as pcb


def check(board):
    errors = []
    vias = defaultdict(list)
    lengths = defaultdict(float)
    seen = set()
    for item in board.GetTracks():
        net = item.GetNetname()
        if item.GetClass() == "PCB_VIA":
            vias[net].append(item)
        else:
            lengths[net] += pcb.ToMM(item.GetLength())
            if item.GetClass() == "PCB_TRACK":
                endpoints = tuple(sorted((tuple(item.GetStart()), tuple(item.GetEnd()))))
                key = net, item.GetLayer(), endpoints
                if key in seen or endpoints[0] == endpoints[1]:
                    errors.append(f"{net}: duplicate or zero-length trace at {item.GetStart()}")
                seen.add(key)

    def require(ok, message):
        if not ok:
            errors.append(message)

    def pad(ref, number):
        return board.FindFootprintByReference(ref).FindPadByNumber(str(number))

    def inside(net, *lands):
        return [v for v in vias[net] if all(
            p.HitTest(v.GetPosition()) and p.GetNetname() == net for p in lands)]

    for ref, number, minimum in (("U30", 37, 6), ("U53", 17, 2), ("U54", 17, 4)):
        count = len(inside("GND", pad(ref, number)))
        require(count >= minimum, f"{ref}.{number}: {count} GND vias, need {minimum}")

    def common_fill(net, layer, points):
        # Require one continuous saved copper island, not just a zone outline.
        for zone in board.Zones():
            if zone.GetNetname() != net or not zone.HasFilledPolysForLayer(layer):
                continue
            polys = zone.GetFilledPolysList(layer)
            for i in range(polys.OutlineCount()):
                yield {(p.x, p.y) for p in points if polys.Contains(p, i)}

    source = pad("L1", 2).GetPosition()
    feed = [v.GetPosition() for v in vias["+1V1"]
            if v.GetDrillValue() >= pcb.FromMM(.2)
            and (v.GetPosition() - source).EuclideanNorm() <= pcb.FromMM(3.2)]
    balls = [p.GetPosition() for p in vias["+1V1"]
             if (p.GetPosition() - board.FindFootprintByReference("U1").GetPosition()
                 ).EuclideanNorm() < pcb.FromMM(5)]
    local = {(p.x, p.y) for p in feed}
    remote = {(p.x, p.y) for p in balls}
    require(any(len(front & plane & local) >= 6 and plane & remote
                for front in common_fill("+1V1", pcb.F_Cu, [source] + feed)
                if (source.x, source.y) in front
                for plane in common_fill("+1V1", pcb.In3_Cu, feed + balls)),
            "+1V1: need six local ≥0.2 mm drills joining L1 copper to U1 plane")

    left, right = [inside("VBUS", pad("J1", pin)) for pin in ("A9", "A4")]
    require(any(tuple(a.GetPosition()) in island and tuple(b.GetPosition()) in island
                for island in common_fill("VBUS", pcb.B_Cu,
                                          [v.GetPosition() for v in left + right])
                for a in left for b in right), "J1: missing back-side VBUS bridge")

    for ref, pin, net, connector in (
            ("U31", 1, "USB_UP_D_P", "A6"), ("U31", 2, "USB_UP_D_N", "B7"),
            ("U31", 3, "GND", None), ("R154", 2, "CCLK", None),
            ("R155", 2, "flash_mosi", None), ("R156", 2, "flash_miso", None),
            ("R100", 1, "sdram_clk", None)):
        lands = [pad(ref, pin)]
        if connector:
            lands.append(pad("J1", connector))
        require(board.FindFootprintByReference(ref).IsFlipped() and inside(net, *lands),
                f"{ref}.{pin}: restore back-side {net} via-in-pad")

    def budget(net, maximum, count, radius):
        require(0 < lengths[net] <= maximum and len(vias[net]) <= count,
                f"{net}: {lengths[net]:.3f} mm, {len(vias[net])} vias; "
                f"limits {maximum} mm, {count} vias")
        for v in vias[net]:
            require(any((v.GetPosition() - g.GetPosition()).EuclideanNorm()
                        <= pcb.FromMM(radius) for g in vias["GND"]),
                    f"{net}: missing GND via within {radius} mm of {v.GetPosition()}")

    for prefix, limit in (("USB_UP_D_", 67), ("UART_USB_D_", 28), ("FIFO_USB_D_", 44)):
        for suffix in "PN":
            budget(prefix + suffix, limit, 2, 2)
        require(abs(lengths[prefix + "P"] - lengths[prefix + "N"]) <= .5,
                f"{prefix}P/N: total track length difference exceeds 0.5 mm")
    budget("sdram_clk", .6, 1, 1.2)
    budget("/Boot and main memory/SDRAM_CLK_MEM", 20, 1, 2.1)
    for net, limit in (("CCLK", 31), ("flash_mosi", 30), ("flash_miso", 38)):
        budget(net, limit, 2, 2.6)
    root = "/USB debug and programming/"
    for ref, name in (("C302", "HUB_CRFILT"), ("C303", "HUB_PLLFILT")):
        require(board.FindFootprintByReference(ref).IsFlipped() and
                pad(ref, 1).GetNetname() == root + name and
                pad(ref, 2).GetNetname() == "GND", f"{ref}: check hub filter placement")
    for name, limit, count in (("HUB_CRFILT", 1, 1), ("HUB_PLLFILT", 6.5, 1),
                               ("HUB_XI", 12.1, 3),
                               ("FT232H FIFO/FIFO_REF", 44, 2)):
        net = root + name
        require(0 < lengths[net] <= limit and len(vias[net]) <= count,
                f"{name}: exceeds {limit} mm / {count} vias or missing")
        if name.endswith("FIFO_REF") and lengths[net] > 10:
            print(f"Review {name}: {lengths[net]:.2f} mm to local passive")
    return errors


if __name__ == "__main__":
    path = Path(__file__).resolve().parents[1] / "roco_pcb.kicad_pcb"
    problems = check(pcb.LoadBoard(str(path)))
    if problems:
        sys.exit("\n".join(problems))
    print("Routing checks passed. Verify +1V1 at U1 under load; geometry alone cannot establish margin.")

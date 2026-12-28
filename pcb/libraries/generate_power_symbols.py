"""Generate dedicated power symbols for the project's custom rails.

These are added to `power.kicad_sym` (registered as `roco_power`) so sheet
power symbols carry their real net name instead of overriding a stock +5V
value. Pin geometry matches KiCad's stock power flag at (0, 0).
"""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent
LIB = ROOT / "power.kicad_sym"

RAILS = [
    "+1V1", "+2V5", "+2V5_REG", "+3V3", "+5V_HOST",
    "AON_3V0", "AON_RAW", "EXT_5V_RAW", "EXT_5V_PROT",
    "EXT_SELECTED_OK", "EXP_3V3", "FIFO_VCCD", "FIFO_VCCA",
    "HOST_VBUS", "HOST_VBUS_EN", "SYS_5V", "USB_5V_PROT",
    "USB_CC1", "USB_CC2", "USB_UP_DP", "USB_UP_DM",
]


def rail_symbol(name):
    q = json.dumps
    return f"""(symbol {q(name)} (power global) (pin_numbers (hide yes)) (pin_names (offset 0) (hide yes))
  (exclude_from_sim no) (in_bom yes) (on_board yes)
  (property "Reference" "#PWR" (at 0 -3.81 0) (effects (font (size 1.27 1.27)) (hide yes)))
  (property "Value" {q(name)} (at 0 3.556 0) (effects (font (size 1.27 1.27))))
  (property "Footprint" "" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
  (property "Datasheet" "" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
  (property "Description" {q('Power symbol for the ' + name + ' rail')} (at 0 0 0)
    (effects (font (size 1.27 1.27)) (hide yes)))
  (symbol "{name}_0_1"
    (polyline (pts (xy 0 0) (xy 0 2.54) (xy 0.762 1.27))
      (stroke (width 0) (type default)) (fill (type none)))
    (polyline (pts (xy 0 2.54) (xy 0 0))
      (stroke (width 0) (type default)) (fill (type none)))
  )
  (symbol "{name}_1_1"
    (pin power_in line (at 0 0 90) (length 0)
      (name "" (effects (font (size 1.27 1.27))))
      (number "1" (effects (font (size 1.27 1.27)))))
  )
)"""


def main():
    text = LIB.read_text()
    assert text.rstrip().endswith(")"), "Unexpected library ending"
    start = text.rfind(")")
    existing = {
        line.split('"')[1] for line in text.splitlines()
        if line.strip().startswith('(symbol "')
    }
    added = [rail_symbol(name) for name in RAILS if name not in existing]
    LIB.write_text(text[:start] + "\n" + "\n".join(added) + "\n" + text[start:])
    print(f"Added {len(added)} project rail symbols to {LIB.name}")


if __name__ == "__main__":
    main()

"""Build the project library from parts.csv and KiCad 10 symbols."""

import csv
from functools import lru_cache
import os
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parent
STOCK = Path(os.getenv("KICAD10_SYMBOL_DIR",
                       "/Applications/KiCad/KiCad.app/Contents/SharedSupport/symbols"))

# Each side is listed top to bottom. A dash leaves a grid line between groups.
# Pin numbers follow the package-specific tables in docs/datasheets.
TYPES = dict(i="input", o="output", b="bidirectional", p="passive",
             v="power_in", w="power_out", d="open_collector", n="no_connect")
DEVICES = {
    "TPS62130RGTR": (
        "3 A synchronous buck, RGT", 5,
        "12vPVIN 11vPVIN 10vAVIN - 13iEN 9iSS/TR 7iFSW 8iDEF - 6vAGND",
        "1wSW 2pSW 3pSW - 14iVOS 5iFB 4dPG - 15vPGND 16vPGND 17vEP"),
    "TPS2121RUXR": (
        "Dual input power mux, RUX", 5,
        "7vIN1 6iPR1 5iOV1 - 2vIN2 3iCP2 4iOV2",
        "8wOUT 1pOUT 9dST - 10pILIM 11pSS 12vGND"),
    "TPS63070RNMR": (
        "Adjustable buck-boost converter, RNM", 5,
        "11pL1 - 12vVIN 13vVIN - 14iEN 1iPS/SYNC 15iVSEL - 4vGND",
        "9pL2 - 8wVOUT 7pVOUT 2dPG 5iFB 6dFB2 - 3wVAUX 10vPGND"),
    "TPS2553DBVR": (
        "Active-high current-limited power switch, DBV", 4,
        "1vIN 3iEN - 2vGND", "6wOUT 4d~{FAULT} - 5pILIM"),
    "DMP2022LSS-13": (
        "P-channel reverse-polarity protection MOSFET, SO-8", 5,
        "4iG - 1pS 2pS 3pS", "5pD 6pD 7pD 8pD"),
    "93LC56BT-I_SN": (
        "128 x 16 Microwire EEPROM, standard SOIC", 4,
        "1iCS 2iCLK 3iDI 4oDO", "8vVCC 7nNC 6nNC 5vVSS"),
    "SN74CB3Q3245PWR": (
        "Eight-channel bus switch, PW", 4,
        "20vVCC 19i~{OE} - " + " ".join(f"{i+1}bA{i}" for i in range(1, 9)),
        "1nNC 10vGND - " + " ".join(f"{19-i}bB{i}" for i in range(1, 9))),
    "TUSB1106IPWRQ1": (
        "USB full-speed transceiver, PW", 6,
        "9vVCC(IO) - 13iVPO 14iVMO 3i~{OE} - 4oRCV 5oVP 6oVM - 7iSUSPND 10iSPEED",
        "16vVCC(5V) 15pVREG(3V3) 1oVPU(3V3) 2iSOFTCON - 12bD+ 11bD- - 8vGND"
    ),
    "W9825G6KH-6I": (
        "256 Mbit x16 SDR SDRAM, TSOP-II", 5,
        "38iCLK 37iCKE - 19i~{CS} 18i~{RAS} 17i~{CAS} 16i~{WE} - "
        "20iBA0 21iBA1 - " + " ".join(f"{n}iA{i}" for i, n in enumerate(
            [23, 24, 25, 26, 29, 30, 31, 32, 33, 34, 22, 35, 36])) +
        " - 1vVDD 14vVDD 27vVDD - 3vVDDQ 9vVDDQ 43vVDDQ 49vVDDQ",
        "15iDQML 39iDQMH - " + " ".join(f"{n}bDQ{i}" for i, n in enumerate(
            [2, 4, 5, 7, 8, 10, 11, 13, 42, 44, 45, 47, 48, 50, 51, 53])) +
        " - 40nNC - - - - 28vVSS 41vVSS 54vVSS - 6vVSSQ 12vVSSQ 46vVSSQ 52vVSSQ"),
    "USB2512B-AEZG-TR": (
        "Two-port USB 2.0 hub, 36-QFN with exposed ground pad", 11,
        "31bUSBDP_UP 30bUSBDM_UP 27iVBUS_DET - 33iXTALIN/CLKIN 32oXTALOUT "
        "35pRBIAS 34pPLLFILT 14pCRFILT - 26i~{RESET} 11iTEST "
        "22bSDA/NON_REM1 24bSCL/CFG_SEL0 25bHS_IND/CFG_SEL1 "
        "28bSUSP_IND/LOCAL_PWR/NON_REM0 - 15vVDD33 23vVDD33 37vVSS_EP",
        "2bUSBDP_DN1/DIS_P1 1bUSBDM_DN1/DIS_M1 12bPRTPWR1/BC_EN1 13i~{OCS1} - "
        "4bUSBDP_DN2/DIS_P2 3bUSBDM_DN2/DIS_M2 16bPRTPWR2/BC_EN2 17i~{OCS2} - "
        "5vVDDA33 10vVDDA33 29vVDDA33 36vVDDA33 - "
        "6nNC 7nNC 8nNC 9nNC 18nNC 19nNC 20nNC 21nNC"),
}

VALUES = {
    "GRM188R71C104KA01D": "100n", "GRM188R61A105KA61D": "1u",
    "GRM21BR61A106KE19L": "10u", "CL32A226KOJNNNE": "22u",
    "CC0603JRNPO9BN160": "16p", "RV151M350E080R1Z00ZZ": "150u 35V",
    "CRCW06031K00FKEA": "1k", "CRCW060315K0FKEA": "15k",
    "BLM18PG121SN1D": "120R@100MHz", "SRP4020TA-1R5M": "1.5uH",
    "5TJ412000JYGBC": "12MHz", "0153M4-24.000F10DTLLL": "24MHz",
    "SX7M24.000M20F30TNN": "24MHz", "TNPW0603": "R", "CRCW0603": "R", "C_0603": "C", "C_0402": "C",
}


def field(key, value, y=0, hidden=True):
    hide = "(hide yes)" if hidden else ""
    return (f'(property "{key}" "{value}" (at 0 {y:g} 0) '
            f'(effects (font (size 1.27 1.27)) {hide}))')


def custom(name):
    description, width, left, right = DEVICES[name]
    sides = [left.split(), right.split()]
    height = max(map(len, sides)) // 2 + 1
    x, y = width * 2.54, height * 2.54
    prefix = "Q" if name == "DMP2022LSS-13" else "U"
    lines = [f'(symbol "{name}" (pin_names (offset 1.016)) (in_bom yes) (on_board yes)',
             field("Reference", prefix, y+4.445, False), field("Value", name, y+1.905, False),
             field("Description", description), f'(symbol "{name}_1_1"',
             f'(rectangle (start {-x:g} {y:g}) (end {x:g} {-y:g}) '
             '(stroke (width 0.254) (type default)) (fill (type background)))']
    for side, sign, angle in zip(sides, [-1, 1], [0, 180]):
        for index, pin in enumerate(side, 1):
            if pin == "-":
                continue
            number, kind, label = re.fullmatch(r"(\d+)(\w)(.+)", pin).groups()
            lines.append(f'(pin {TYPES[kind]} line (at {sign*(x+2.54):g} '
                         f'{y-index*2.54:g} {angle}) (length 2.54) '
                         f'(name "{label}" (effects (font (size 1.016 1.016)))) '
                         f'(number "{number}" (effects (font (size 1.016 1.016)))))')
    return "\n".join(lines) + "\n))"


@lru_cache(None)
def symbols(library):
    text = (STOCK / f"{library}.kicad_sym").read_text()
    blocks = text.rsplit("\n)", 1)[0].split('\n\t(symbol "')[1:]
    return {b.split('"', 1)[0]: '(symbol "' + b for b in blocks}


def hide_pin_names(block, names):
    """Hide repeated supply/ground pin names on dense IC symbols."""
    for label in names:
        pattern = re.compile(
            r'(\(name "' + re.escape(label) + r'"\s*\(effects)(\s*\([^)]*\)\s*\))',
            re.S,
        )
        block = pattern.sub(r'\1(hide yes)\2', block)
    return block


def functional_groups(block, name, groups):
    """Label the pin groups in otherwise empty space inside a symbol body."""
    graphics = []
    for label, x, y in groups:
        graphics.append(f'(text "{label}" (at {x:g} {y:g} 0) '
                        '(effects (font (size 1.016 1.016) (bold yes))))')
    for unit in ("0", "1"):
        marker = f'(symbol "{name}_{unit}_1"'
        if marker in block:
            return block.replace(marker, marker + "\n" + "\n".join(graphics), 1)
    return block


def compact_tpd2e():
    """Keep the large stock TVS graphic from crowding the schematic sheets."""
    return '''(symbol "TPD2EUSB30DRTR" (pin_names hide) (in_bom yes) (on_board yes)
(property "Reference" "U" (at 0 5.715 0) (effects (font (size 1.27 1.27)) ))
(property "Value" "TPD2EUSB30DRTR" (at 0 -6.35 0) (effects (font (size 1.27 1.27)) ))
(symbol "TPD2EUSB30DRTR_1_1"
(text "ESD" (at 0 0 0) (effects (font (size 1.016 1.016))))
(rectangle (start -2.54 3.81) (end 2.54 -3.81) (stroke (width 0.254) (type default)) (fill (type background)))
(pin passive line (at -5.08 0 0) (length 2.54) (name "D+" (effects (font (size 1.016 1.016)))) (number "1" (effects (font (size 1.016 1.016)))))
(pin passive line (at 5.08 0 180) (length 2.54) (name "D-" (effects (font (size 1.016 1.016)))) (number "2" (effects (font (size 1.016 1.016)))))
(pin passive line (at 0 -5.08 90) (length 1.27) (name "GND" (effects (font (size 1.016 1.016)))) (number "3" (effects (font (size 1.016 1.016)))))
))'''


def stock(source, name):
    if name == "TPD2EUSB30DRTR":
        return compact_tpd2e()
    lib, base = source.split(":")
    block = symbols(lib)[base]
    parent = re.search(r'\(extends "([^"]+)"', block)
    if parent:
        base = parent[1]
        block = symbols(lib)[base]
    block = block.replace(f'(symbol "{base}', f'(symbol "{name}')
    block = re.sub(r'(\(property "Value" )"[^"]*"', rf'\1"{VALUES.get(name, name)}"', block)
    # Leave space for longer order codes and the vertical power pins.
    if name == "SN74LVC125APWR":
        block = block.replace("(at 0 1.27 0)", "(at 0 6.35 0)", 1)
        block = block.replace("(at 0 -1.27 0)", "(at 0 -7.62 0)", 1)
    if name.startswith(("SN74LVC1G", "TPD2EUSB30")):
        block = block.replace("(at 7.62 -7.62 0)", "(at 11.43 -7.62 0)", 1)
    if name == "TPD2E2U06DRLR":
        block = block.replace("(at 0.508 -6.35 0)", "(at 2.54 -6.35 0)", 1)
    if name == "TPS3808G01DBVT":
        block = block.replace("(at 0 8.89 0)", "(at 2.54 8.89 0)", 1)
        block = block.replace("(at 0 6.35 0)", "(at 2.54 6.35 0)", 1)
    if name == "FT232HL":
        # FT_000288, table 3.3: both pins drive the external Microwire
        # EEPROM after reset. KiCad's stock symbol marks them as inputs.
        block = re.sub(r'\(pin input line(?=[^(]*\(at [^)]*\)\s*'
                       r'\(length [^)]*\)\s*\(name "(?:EECLK|EECS)")',
                       "(pin output line", block)
        # With the selected 5 V VREGIN circuit, pin 39 sources local 3.3 V.
        block = re.sub(r'\(pin power_in line(?=[^(]*\(at [^)]*\)\s*'
                       r'\(length [^)]*\)\s*\(name "VCCD")',
                       "(pin power_out line", block)
        block = functional_groups(block, name, [
            ("USB PHY", -5.08, 19.05), ("Microwire", -5.08, -3.81),
            ("Data bus", 3.81, 24.13), ("Control bus", 3.81, -3.81),
        ])
        block = hide_pin_names(block, ("GND", "AGND", "VCCIO"))
    if name == "FT2232HL":
        block = functional_groups(block, name, [
            ("USB PHY", -10.16, 24.13), ("Microwire", -10.16, -25.4),
            ("Channel A", 6.35, 38.1), ("Channel B", 6.35, -15.24),
        ])
        block = hide_pin_names(block, ("GND", "AGND", "VCCIO", "VCORE"))
    if name == "W25Q128JVSIM":
        # Short package pin names keep the vertical supply names clear.
        for long_name, short_name in [
            ("DI/IO_{0}", "IO0"), ("DO/IO_{1}", "IO1"), ("~{WP}/IO_{2}", "IO2 / ~{WP}"),
            ("~{HOLD}/~{RESET}/IO_{3}", "IO3"),
        ]:
            block = block.replace(f'(name "{long_name}"', f'(name "{short_name}"')
        block = functional_groups(block, name, [("SPI NOR", 4.445, 3.81)])
    if name == "W9825G6KH-6I":
        block = hide_pin_names(block, ("VDD", "VDDQ", "VSS", "VSSQ"))
        block = functional_groups(block, name, [("Control", 0, -12.7), ("Data", 0, 12.7)])
    if name == "USB2512B-AEZG-TR":
        block = hide_pin_names(block, ("VDD33", "VDDA33", "VSS_EP"))
    if name == "TPS62130RGTR":
        block = hide_pin_names(block, ("SW", "PVIN", "PGND"))
    if name == "TPS63070RNMR":
        block = hide_pin_names(block, ("VIN", "VOUT", "PGND"))
    if name == "TPS2121RUXR":
        block = hide_pin_names(block, ("OUT",))
    if name == "SX7M24.000M20F30TNN":
        block = block.replace('(name "Vdd"', '(name "VDD"')
        block = re.sub(r'\(pin_names\s+\(offset [^)]*\)\s*\)', '(pin_names hide)', block, count=1)
        block = functional_groups(block, name, [
            ("EN", -3.56, 0), ("OUT", 3.3, 0), ("VDD", 0, 3.3), ("GND", 0, -3.3),
        ])
    # A stock filter can exclude a local equivalent; the exact footprint is preassigned.
    return re.sub(r'\n\t\t\(property "(Footprint|Datasheet|ki_fp_filters|Description)" .*?\n\t\t\)',
                  "", block, flags=re.S)


def generate():
    lines = ['(kicad_symbol_lib (version 20251024) (generator "roco_parts")']
    with (ROOT / "parts.csv").open() as source:
        for name, symbol, footprint, pdf in list(csv.reader(source))[1:]:
            if symbol.startswith("roco"):
                continue
            if symbol == "custom":
                block = custom(name)
                if name == "W9825G6KH-6I":
                    block = hide_pin_names(block, ("VDD", "VDDQ", "VSS", "VSSQ"))
                    block = functional_groups(block, name, [("Control", 0, -12.7), ("Data", 0, 12.7)])
                elif name == "USB2512B-AEZG-TR":
                    block = hide_pin_names(block, ("VDD33", "VDDA33", "VSS_EP"))
                elif name == "TPS62130RGTR":
                    block = hide_pin_names(block, ("SW", "PVIN", "PGND"))
                elif name == "TPS63070RNMR":
                    block = hide_pin_names(block, ("VIN", "VOUT", "PGND"))
                elif name == "TPS2121RUXR":
                    block = hide_pin_names(block, ("OUT",))
            else:
                block = stock(symbol, name)
            mpn = name.replace("-I_SN", "-I/SN")
            fields = [field("Footprint", footprint)]
            if name not in ("C_0402", "C_0603", "TNPW0603", "CRCW0603"):
                fields.append(field("MPN", mpn))
            if pdf:
                fields.append(field("Datasheet", "${KIPRJMOD}/docs/datasheets/" + pdf + ".pdf"))
            if symbol != "custom":
                fields.append(field("Description", f"{mpn} ({symbol})"))
            pos = block.index('(symbol "', 1)
            lines.extend([block[:pos].rstrip(), *fields, block[pos:]])
    (ROOT / "parts.kicad_sym").write_text("\n".join(lines + [")", ""]))


if __name__ == "__main__":
    generate()

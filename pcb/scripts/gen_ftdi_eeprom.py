#!/usr/bin/env python3
"""Generate the roco FT2232H and FT232H 93LC56B EEPROM images.

The FTDI EEPROM images are 256 bytes (128 x 16-bit Microwire words,
little-endian byte order) with the FTDI checksum in the last word.
"""

from pathlib import Path
import argparse

EEPROM_SIZE = 256
CHIP_93LC56 = 0x56
TYPE_2232H = "2232h"
TYPE_232H = "232h"
CHANNEL_TYPE = {"UART": 0x00, "FIFO": 0x01, "OPTO": 0x02, "CPU": 0x04, "FT1284": 0x08}
DRIVER_VCP = 0x08
DRIVER_VCPH = 0x10
POWER_SAVE_DISABLE_H = 0x80  # FT232H: Suspend on ACBUS7 low
SUSPEND_DBUS7 = 0x80         # FT2232H: suspend on ACBUS7 low


def build_eeprom(*, chip_type, product_id, release, manufacturer, product, serial,
                 self_powered=True, remote_wakeup=False, max_power_ma=0,
                 channel_a="UART", channel_b=None, channel_a_vcp=False,
                 channel_b_vcp=False, suspend_acbus7_low=False,
                 suspend_pull_downs=False, use_serial=True):
    out = bytearray(EEPROM_SIZE)
    assert len(out) == 0x100
    out[0x02:0x04] = (0x0403).to_bytes(2, "little")
    out[0x04:0x06] = product_id.to_bytes(2, "little")
    out[0x06:0x08] = release.to_bytes(2, "little")
    config = 0x80 | (0x40 if self_powered else 0) | (0x20 if remote_wakeup else 0)
    out[0x08] = config
    out[0x09] = max_power_ma // 2
    out[0x0A] = 0x08 if use_serial else 0
    if suspend_pull_downs:
        out[0x0A] |= 0x04

    # Strings begin at 0x9A on FT2232H and 0xA0 on FT232H.
    i = 0x9A if chip_type == TYPE_2232H else 0xA0
    out[0x0E] = i
    for idx, text in ((0x0F, manufacturer), (0x11, product),
                      (0x13, serial)):
        data = text.encode("ascii")
        length = len(data) * 2 + 2
        pos = i
        out[pos] = length
        out[pos + 1] = 0x03  # USB string descriptor
        pos += 2
        for byte in data:
            out[pos] = byte
            out[pos + 1] = 0
            pos += 2
        if idx == 0x0F:
            out[0x0E] = i
        elif idx == 0x11:
            out[0x10] = i | 0x80
        else:
            out[0x12] = i | 0x80
        out[idx] = length
        i = pos
    # Legacy Port Name / PnP fields written by FTD2XX.
    out[i] = 0x02
    out[i + 1] = 0x03
    out[i + 2] = 0x00  # PnP enabled
    i += 3
    assert i <= EEPROM_SIZE - 2

    if chip_type == TYPE_2232H:
        out[0x00] = CHANNEL_TYPE[channel_a]
        if channel_a_vcp:
            out[0x00] |= DRIVER_VCP
        out[0x01] = CHANNEL_TYPE[channel_b or "UART"]
        if channel_b_vcp:
            out[0x01] |= DRIVER_VCP
        if suspend_acbus7_low:
            out[0x01] |= SUSPEND_DBUS7
        out[0x18] = CHIP_93LC56
    elif chip_type == TYPE_232H:
        out[0x00] = CHANNEL_TYPE[channel_a]
        if channel_a_vcp:
            out[0x00] |= DRIVER_VCPH
        if suspend_acbus7_low:
            out[0x01] |= POWER_SAVE_DISABLE_H
        # ACBUS0..9 function nibbles: 0 = TriSt-PU/PD defaults; the 245 FIFO
        # mode maps ACBUS0..6 to RXF#, TXE#, RD#, WR#, SIWU#, CLKOUT, OE#.
        for off in range(0x18, 0x1D):
            out[off] = 0x00
        out[0x1E] = CHIP_93LC56
    else:
        raise ValueError(chip_type)

    checksum = 0xAAAA
    for word_idx in range(EEPROM_SIZE // 2 - 1):
        value = out[2 * word_idx] | (out[2 * word_idx + 1] << 8)
        checksum ^= value
        checksum = ((checksum << 1) | (checksum >> 15)) & 0xFFFF
    out[0xFE] = checksum & 0xFF
    out[0xFF] = checksum >> 8
    return bytes(out)


def images():
    return {
        "roco_ft2232h.bin": build_eeprom(
            chip_type=TYPE_2232H, product_id=0x6010, release=0x0700,
            manufacturer="roco", product="roco JTAG/UART", serial="ROCO01JTAG",
            channel_a="UART", channel_b="UART",
            channel_a_vcp=False, channel_b_vcp=True,
            self_powered=True, max_power_ma=0),
        "roco_ft232h.bin": build_eeprom(
            chip_type=TYPE_232H, product_id=0x6014, release=0x0900,
            manufacturer="roco", product="roco FIFO", serial="ROCO01FIFO",
            channel_a="FIFO", self_powered=True, max_power_ma=0,
            suspend_acbus7_low=True),
    }


def check_image(data, chip_type):
    assert len(data) == EEPROM_SIZE
    checksum = 0xAAAA
    for word_idx in range(EEPROM_SIZE // 2 - 1):
        checksum ^= data[2 * word_idx] | (data[2 * word_idx + 1] << 8)
        checksum = ((checksum << 1) | (checksum >> 15)) & 0xFFFF
    assert data[0xFE] == (checksum & 0xFF) and data[0xFF] == (checksum >> 8)
    assert data[0x08] & 0x40, "self-powered bit not set"
    assert data[0x09] == 0, "self-powered max power must be 0"
    if chip_type == TYPE_232H:
        assert data[0x00] == 0x01, "FT232H not in 245 FIFO mode"
        assert data[0x01] & 0x80, "FT232H suspend-on-ACBUS7-low not set"
        assert data[0x1E] == CHIP_93LC56
    else:
        assert data[0x18] == CHIP_93LC56


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out-dir", type=Path, default=Path(__file__).resolve().parent.parent / "eeprom")
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for name, data in images().items():
        chip = TYPE_2232H if "2232" in name else TYPE_232H
        check_image(data, chip)
        (args.out_dir / name).write_bytes(data)
        print(f"wrote {name}: {len(data)} bytes, checksum 0x{(data[0xFF] << 8) | data[0xFE]:04x}")


if __name__ == "__main__":
    main()

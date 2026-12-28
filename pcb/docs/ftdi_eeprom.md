# FTDI EEPROM images and provisioning

Both USB bridges use a 93LC56B (256-byte, 128 x 16-bit) Microwire EEPROM.
The versioned images are generated from the checked-in script:

```sh
python3 pcb/scripts/gen_ftdi_eeprom.py   # or: make -C pcb eeprom
```

Outputs (little-endian bytes, FTDI checksum in the last word):

| File | Device | Main settings |
| --- | --- | --- |
| `eeprom/roco_ft2232h.bin` | U34 FT2232HL | VID/PID `0403:6010`, self-powered, max power 0, channel A UART (MPSSE via software), channel B UART with VCP, serial `ROCO01JTAG` |
| `eeprom/roco_ft232h.bin` | U35 FT232HL | VID/PID `0403:6014`, self-powered, max power 0, channel A **245 FIFO** mode, Suspend on ACBUS7 low, serial `ROCO01FIFO` |

U35's 245 FIFO mode is required for the synchronous FIFO pin functions
(RXF#, TXE#, RD#, WR#, SIWU#, CLKOUT, OE#) and is selected with
`FT_SetBitMode(0x40)` by the host application after enumeration.  The
self-powered setting and the ACBUS7-low suspend option match the board:
FT232H VREGIN is fed from `+5V_HOST`, not USB VBUS, and ACBUS7/RESET# are
driven by the hub port-power signal `FIFO_BRIDGE_RESET_N`.

## Programming procedure

1. **Pre-assembly (recommended):** program U34 and U35 in-circuit or in a
   socket before reflow using these images.  FT_PROG can be used to inspect
   or recreate the same fields; the repository binaries are the canonical
   images for production.
2. **Post-assembly over USB:** connect USB-C (board powered, FTDI bridges
   visible through the USB2512B hub).  In FT_PROG select the device and
   program the fields above, or write the raw image with the pre-assembly
   image file.  Power-cycle after writing so both bridges re-read their
   EEPROMs.
3. **Verify:** enumerate both devices with `lsusb -v` (or FT_PROG):
   - `0403:6010` with strings `roco` / `roco JTAG/UART` / `ROCO01JTAG`
   - `0403:6014` with strings `roco` / `roco FIFO` / `ROCO01FIFO`
   - both self-powered, max power 0, FT232H in 245 FIFO mode and
     Suspend-on-ACBUS7-low set, FT2232H channel A MPSSE usable and channel B
     VCP UART usable.
4. Confirm the FPGA FIFO sees `FIFO_CLK_60`/RXF#/TXE# without the hub
   holding the bridge in reset; check that removing host VBUS while external
   5 V is present does not back-power the USB host.

The generator script validates the FTDI checksum, self-powered bit, chip type
code (`0x56`) and mode-specific bits before writing each image.

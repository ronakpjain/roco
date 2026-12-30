KICAD_CLI ?= kicad-cli
PYTHON ?= python3
KICAD_PYTHON ?= $(shell test -x /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 && echo /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 || echo python3)

.PHONY: check previews renders reports erc drc eeprom release routing route-inventory

eeprom:
	$(PYTHON) scripts/gen_ftdi_eeprom.py

# Fabrication/assembly review package; electrical sign-off remains separate.
release: check drc | build
	$(KICAD_PYTHON) scripts/gen_jlcpcb_release.py

check: erc routing | build
	$(PYTHON) check.py

routing:
	$(KICAD_PYTHON) scripts/check_routing.py

route-inventory: | build
	$(KICAD_PYTHON) scripts/route_inventory.py

# Optional, with a local copy of Lattice FPGA-MD-02094 v3.0 (see docs/si.md).
SDRAM_PROFILE ?= bringup
.PHONY: si
si: | build
	@test -f build/ecp.zip || { echo "Missing build/ecp.zip; see docs/si.md"; exit 1; }
	$(KICAD_PYTHON) scripts/si_extract.py
	uv run --with numpy --with shapely scripts/si.py "$(SDRAM_PROFILE)"

.PHONY: electrical turnaround dc
electrical: si turnaround dc
	uv run --with scipy scripts/usb_cross_section.py

dc: | build
	$(KICAD_PYTHON) scripts/dc_extract.py
	uv run --with scipy --with shapely scripts/dc.py
	$(PYTHON) scripts/power_corners.py

turnaround: | build
	mkdir -p build/si
	@set -e; for hz in 48000000 96000000; do \
		echo "SDRAM $$hz Hz"; \
		iverilog -g2012 -I../soc/rtl/common -I../soc/sim \
			-s tb_sdram_ctrl -s turnaround -Ptb_sdram_ctrl.IO_REG=1 \
			-Ptb_sdram_ctrl.CLK_HZ=$$hz -o build/si/turn-$$hz.vvp \
			../soc/rtl/mem/sdram_ctrl.sv ../soc/rtl/mem/sdram_cmd_decode.sv \
			../soc/sim/sdram_model.sv ../soc/sim/tb_sdram_ctrl.sv scripts/turnaround.sv; \
		vvp build/si/turn-$$hz.vvp; \
	done

build:
	mkdir -p $@

.PHONY: schematic
schematic: | build
	$(KICAD_CLI) sch export pdf -o build/roco-schematic.pdf roco_pcb.kicad_sch

previews: | build
	mkdir -p build/symbols build/footprints
	$(KICAD_CLI) sym export svg -o build/symbols libraries/parts.kicad_sym
	$(KICAD_CLI) sym export svg -o build/symbols libraries/power.kicad_sym
	$(KICAD_CLI) sym export svg -o build/symbols libraries/roco.kicad_sym
	$(KICAD_CLI) fp export svg -o build/footprints -l F.Cu,F.Fab,F.Silkscreen,F.Courtyard libraries/roco.pretty

renders: | build
	$(KICAD_CLI) pcb render --width 1800 --height 1800 --zoom 0.92 --side top -o build/roco-top.png roco_pcb.kicad_pcb
	$(KICAD_CLI) pcb render --width 1900 --height 1350 --zoom 0.95 --side top --rotate 28,0,0 -o build/roco-angle.png roco_pcb.kicad_pcb
	$(KICAD_CLI) pcb render --width 1800 --height 1800 --zoom 0.92 --side bottom -o build/roco-bottom.png roco_pcb.kicad_pcb

# Reports are useful during capture; only the explicit ERC/DRC targets
# require a clean design.
reports: | build
	$(KICAD_CLI) sch erc -o build/erc.rpt roco_pcb.kicad_sch
	$(KICAD_CLI) pcb drc --schematic-parity -o build/drc.rpt roco_pcb.kicad_pcb

erc: | build
	$(KICAD_CLI) sch erc --exit-code-violations -o build/erc.rpt roco_pcb.kicad_sch

drc: | build
	$(KICAD_CLI) pcb drc --refill-zones --schematic-parity \
		--severity-all --all-track-errors --exit-code-violations \
		-o build/drc.rpt roco_pcb.kicad_pcb

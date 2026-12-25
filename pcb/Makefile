KICAD_CLI ?= kicad-cli
PYTHON ?= python3

.PHONY: check previews renders reports erc drc eeprom

eeprom:
	$(PYTHON) scripts/gen_ftdi_eeprom.py

check:
	$(PYTHON) check.py

build:
	mkdir -p $@

previews: | build
	mkdir -p build/symbols build/footprints
	$(KICAD_CLI) sym export svg -o build/symbols libraries/parts.kicad_sym
	$(KICAD_CLI) sym export svg -o build/symbols libraries/power.kicad_sym
	$(KICAD_CLI) sym export svg -o build/symbols libraries/roco.kicad_sym
	$(KICAD_CLI) fp export svg -o build/footprints -l F.Cu,F.Fab,F.Silkscreen,F.Courtyard libraries/roco.pretty

renders: | build
	$(KICAD_CLI) pcb render --width 1900 --height 1150 --zoom 1.3 --side top -o build/roco-top.png roco_pcb.kicad_pcb
	$(KICAD_CLI) pcb render --width 1900 --height 1150 --zoom 1.25 --side top --rotate 28,0,0 -o build/roco-angle.png roco_pcb.kicad_pcb
	$(KICAD_CLI) pcb render --width 1900 --height 1150 --zoom 1.3 --side bottom -o build/roco-bottom.png roco_pcb.kicad_pcb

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

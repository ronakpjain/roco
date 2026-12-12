KICAD_CLI ?= kicad-cli
PYTHON ?= python3

.PHONY: check previews reports erc drc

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

# Reports are useful during capture; only the explicit ERC/DRC targets
# require a clean design.
reports: | build
	$(KICAD_CLI) sch erc -o build/erc.rpt roco_pcb.kicad_sch
	$(KICAD_CLI) pcb drc -o build/drc.rpt roco_pcb.kicad_pcb

erc: | build
	$(KICAD_CLI) sch erc --exit-code-violations -o build/erc.rpt roco_pcb.kicad_sch

drc: | build
	$(KICAD_CLI) pcb drc --exit-code-violations -o build/drc.rpt roco_pcb.kicad_pcb

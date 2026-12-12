DOXYGEN ?= doxygen

.PHONY: help docs docs-soc docs-cc docs-os docs-all

help:
	@printf 'Targets:\n'
	@printf '  docs       Build top-level overview HTML (docs/html/index.html)\n'
	@printf '  docs-soc   Build roco_soc HTML (soc/build/docs/html/index.html)\n'
	@printf '  docs-cc    Build roco_cc HTML (cc/docs/html/index.html)\n'
	@printf '  docs-os    Build roco_os HTML (os/build/docs/html/index.html)\n'
	@printf '  docs-all   Build all four Doxygen HTML sites\n'

docs:
	$(DOXYGEN) Doxyfile

docs-soc:
	$(MAKE) -C soc docs

docs-cc:
	cd cc && $(DOXYGEN) Doxyfile

docs-os:
	$(MAKE) -C os docs

docs-all: docs docs-soc docs-cc docs-os

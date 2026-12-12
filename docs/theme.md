# Documentation Theme

All Doxygen sites in this repository (the top-level overview plus `soc/`, `cc/`,
and `os/`) share the **sidebar-only layout** from
[Doxygen Awesome CSS](https://github.com/jothepro/doxygen-awesome-css), version
**2.4.2**. It is distributed under the MIT license; the vendored license is at
`docs/theme/LICENSE.doxygen-awesome-css`.

`docs/theme/roco-theme.css` is a small override layer derived from
[ronakpjain.com](https://ronakpjain.com):

- background: `#1e1e2e`;
- primary/accent text: `#fab387`;
- monospace family: Hack;
- low-radius terminal-like panels and borders.

The Hack Regular and Bold webfonts are copied into each generated static site,
so opening any `index.html` works without a network connection. Upstream Doxygen
Awesome CSS stays unmodified; `roco-theme.css` only sets variables and small
visual details.

To regenerate documentation after editing prose, code comments, or styles:

```bash
make docs          # top-level overview -> docs/html/index.html
make docs-all      # top-level + soc + cc + os
open docs/html/index.html
```

Or build an individual subsystem site directly:

```bash
make -C soc docs   # soc/build/docs/html/index.html
make -C os docs    # os/build/docs/html/index.html
cmake --build cc/build --target docs   # cc/docs/html/index.html
```

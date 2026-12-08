# Broky GUI (vendored)

An unchanged copy of the parts of [Broky's Toolkit GUI](https://github.com/Broky-s-Toolkit/gui)
the editor uses, in the same layout as upstream:

- `src/` (the library: `global.h`, `gui.h`, `_*.h`, `rayext/`) and `3rd/stb_truetype.h`: source,
  MIT (see `LICENSE`, `NOTICE.md`). `VERSION` records the upstream commit.
- `art/broky/`: the subset of the `art/broky` submodule
  ([Broky-s-Toolkit/art](https://github.com/Broky-s-Toolkit/art)) the GUI loads: `ico/*.png` and
  `fnt/ShareTech-Regular.ttf`. Artwork CC BY 4.0 (see `art/broky/LICENSE`), font SIL OFL (see
  `art/broky/fnt/OFL.txt`). `art/VERSION` records the submodule commit.

Broky is a header-only unity build: `src/gui.c` is the only file that includes it, as
`"src/global.h"` and `"src/gui.h"` with `-Ilib/broky` (the editor has its own `src/gui.h`).

To update: copy `src/`, `3rd/stb_truetype.h`, `LICENSE` and `NOTICE.md` from upstream, the same
art files from its `art/broky` submodule, and update both `VERSION` files.

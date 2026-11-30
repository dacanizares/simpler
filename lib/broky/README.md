# Broky (vendored)

A copy of the parts of [Broky's Toolkit](https://github.com/Broky-s-Toolkit/broky) the editor uses,
unchanged:

- `global.h`, `gui/`, `rayext/`, `3rd/stb_truetype.h`: source, MIT (see `LICENSE`, `NOTICE.md`).
- `art/broky/ico/*.png` and `art/broky/fnt/ShareTech-Regular.ttf`: artwork CC BY 4.0
  (see `art/broky/LICENSE`), font SIL OFL (see `art/broky/fnt/OFL.txt`).

`VERSION` records the upstream commit the copy was taken from; `gui/_controls.h` also includes a
small local change from that checkout (a renamed static variable in `GUI_Input`). Broky is a
header-only unity build: `src/gui.c` is the
only file that includes it. To update, copy the same files from upstream.

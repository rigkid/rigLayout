# folio

rigLayout pack example. A short trade-paperback story (title, heading, italic/bold runs, table, overflow) is composed onto `CPage` + placed `CText`. The window shows the sheet. `data/export/folio.pdf` is the same bake through **rigPdf**.

Face is bundled `data/fonts/Roboto-Regular.ttf` (SIL OFL - see `data/fonts/OFL.txt`).

```bash
cmake -S . -B build -DRIGKIT_DIR=../../../..
cmake --build build --target example-layout
./build/bin/example-layout
./build/bin/example-layout --smoke-layout
```

Left / Right or `[` `]` turn pages. Wheel zoom, middle / Alt / Space-drag pan, Ctrl+0 fit. Tools: Select (V), Move (W), Rotate (E), Scale (R). F2 rulers track the page unit. `--smoke-layout` writes the PDF and exits (CI).

This is the pack demo. [Relay](https://github.com/GitBruno/relayout) is a host that uses the same compose.

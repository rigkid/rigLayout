# rigLayout

Compose engine: maps semantic `rig.story.*` through visual `rig.layout.*` styles onto
`CPage` + placed `CText`. Bake runs in Setup / on demand - not every frame.
Book binding (`rig.book.binding`, `CBookBinding`) and publication extent
(`pageCount`, `productForm` on `CBookPublication`) are filed here.
`computedSpine` turns binding plus page count into a cover spine.

PDF emit stays in **rigPdf** (leaf). [Relay](https://github.com/GitBruno/relayout) is a host; this pack is the bake.

## Example

`examples/layout` (`folio`) composes a short trade story (styles, table, overflow), previews the sheet, and writes `folio.pdf`.

```bash
cmake -S packs/rigLayout/examples/layout -B packs/rigLayout/examples/layout/build
cmake --build packs/rigLayout/examples/layout/build --target example-layout
./packs/rigLayout/examples/layout/build/bin/example-layout
./packs/rigLayout/examples/layout/build/bin/example-layout --smoke-layout
```

## Style

Format first-party `src/` and `examples/` with clang-format before commit (never `third_party/`).

```bash
./tools/format.sh
./tools/install-hooks.sh    # once per clone - pre-commit formats staged C/C++
```

Hooks only look for `clang-format` on PATH and warn, without formatting, when it is missing. Put it on PATH:

- **Windows:** install [LLVM](https://github.com/llvm/llvm-project/releases) (enable "Add LLVM to the system PATH"), or `winget install LLVM.LLVM`, then open a new shell. Confirm: `clang-format --version`.
- **macOS:** `brew install clang-format`
- **Linux:** `sudo apt install clang-format`

From a RigKit host checkout, `./tools/install-hooks.sh` wires every pack repo. Full policy: [RigKit packs Style](https://github.com/rigkid/RigKit/blob/main/packs/README.md#style).

[API/docs](https://rigkid.github.io/rigLayout/)

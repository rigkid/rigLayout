# rigLayout

Compose engine: maps semantic `rig.story.*` through visual `rig.layout.*` styles onto
`CPage` + placed `CText`. Bake runs in Setup / on demand - not every frame.

PDF emit stays in **rigPdf** (leaf). [Relay](https://github.com/GitBruno/relayout) is a host; this pack is the bake.

## Example

`examples/layout` (`folio`) composes a short trade story (styles, table, overflow), previews the sheet, and writes `folio.pdf`.

```bash
cmake -S packs/rigLayout/examples/layout -B packs/rigLayout/examples/layout/build
cmake --build packs/rigLayout/examples/layout/build --target layout
./packs/rigLayout/examples/layout/build/bin/layout
./packs/rigLayout/examples/layout/build/bin/layout --smoke-layout
```

[API/docs](https://rigkid.github.io/rigLayout/)

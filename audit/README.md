# Paint source review

Internal source review dated 2026-12-10 at `24e5d5c`.

The typed client translates page operations, resource references and drawing
coordinates into the Paint service protocol. Linux and WebAssembly share the C
provider for parsing bounded page documents, indexing app-supplied art, tracking
undo history and rendering PNG and PDF with Cairo. The browser adapter prepares
downloads during the user's action.

Local checks matched 3,209,644 encoded image bytes, documents, PNG and text exports
and rendered PDF pages with Jungle art. Lua exercised story, fill, undo and
documents. Chromium rendered with Cairo in WebAssembly and downloaded PNG, PDF
and text. A native test with address, undefined behavior and floating-point cast
sanitizers covered normal and extreme finite preview scales. Android fixture APKs
linked the typed client on both ARM ABIs.

## Open findings

### PAINT-1 Export location depends on the host data directory

Low severity. `native.c`.

The service validates the app folder component and constructs output paths under the
data root from the environment. Directory creation and output APIs operate by
pathname and follow filesystem links.

Keep the app export tree inside a data directory owned and controlled by the
application process.

## Fixed findings

### PAINT-2 Integer fields and preview samples require bounds before conversion

Low severity. `native.c` and `ink.c`.

The provider validates integer representability at the service boundary and
checks computed dimensions and sample coordinates before conversion. A failed
Cairo render discards the surface and returns an error before exporting its pixels.

## Scope limits

The review covers the client, shared provider, page engine, art readers and
browser download adapter. Cairo, system fonts, the host image cache and the
browser download policy are separate scopes. Android coverage is client-only.

[Shared provider source](https://git.waozi.xyz/ziran/paint/src/commit/24e5d5c5347e31e75345975501c37342640f2f45/native.c)
[Raster and vector renderer source](https://git.waozi.xyz/ziran/paint/src/commit/24e5d5c5347e31e75345975501c37342640f2f45/ink.c)
[Browser adapter source](https://git.waozi.xyz/ziran/paint/src/commit/24e5d5c5347e31e75345975501c37342640f2f45/web.js)

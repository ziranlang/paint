# Paint source review

Internal source review dated 2026-12-10 at `e2e4f7e`.

The typed client translates page operations, resource references and drawing
coordinates into the Paint service protocol. The Linux provider parses bounded page
documents, indexes app-supplied art, owns the page and undo history, and renders
images and exports with Cairo.

Local checks matched 3,209,644 encoded image bytes, documents, PNG and text exports
and rendered PDF pages with Jungle art. Lua exercised story, fill, undo and
documents. Linux and Chromium matched 38 fixture requests and replies, and Android
fixture APKs linked both ARM ABIs.

## Open findings

### PAINT-1 Export location depends on the host data directory

Low severity. `native.c`.

The service validates the app folder component and constructs output paths under the
data root from the environment. Directory creation and output APIs operate by
pathname and follow filesystem links.

Keep the app export tree inside a data directory owned and controlled by the
application process.

### PAINT-2 Integer fields are narrowed before range validation

Low severity. `native.c`.

The provider rejects non-finite values but converts finite coordinates, preview
sizes and other numeric fields to int before checking field limits. Out-of-range
floating-point conversion has undefined behavior in C.

Check representability and field bounds before converting to int while preserving
truncation for values in range.

## Scope limits

The review covers the module client, Linux provider, page engine and art parsers.
Cairo, system fonts and the host image cache are outside this source review.
Chromium and Android fixtures exercise client integration without rendering.

[Native service source](https://git.waozi.xyz/ziran/paint/src/commit/e2e4f7e2f07703c22bea2e566a3ed9e3b5730f79/native.c)
[Typed client source](https://git.waozi.xyz/ziran/paint/src/commit/e2e4f7e2f07703c22bea2e566a3ed9e3b5730f79/client.c)

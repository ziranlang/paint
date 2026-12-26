# Paint

Coloring pages: crayon colors over black outlines,
bucket fills that stop at the lines, stencils placed as layers, a pencil,
turning and erasing stencils, eight undo steps and a saved picture document.

```ts
import { colorsImage, fill, inkImage, openScene, setArt } from "../../modules/paint/paint";

setArt(masks, scenes, tallScenes, stencils); // once: line art and vector art
openScene(3, false);                         // a wide page with scene 4's lines
fill(480, 120, 47);                          // paint the area around a point
const fills = colorsImage();                 // the page's fills
const lines = inkImage(912, 684, 0, 0, 0.95, 0.95); // its outlines, as shown
```

A page is 960 by 720 pixels (720 by 960 when tall) of 64 palette colors:
index 0 is the outline ink, 15 paper and 16 to 63 the crayons. A fill only
changes the connected area of one color within one layer, so it never crosses
an outline. Show the page as two images: `colorsImage` (the fills, with every
outline pixel near vector ink given its nearest fill) and over it `inkImage`
(the outlines drawn from vector art at the size and part shown, so they stay
sharp at any zoom). Pencil points are in eighths of a page pixel.

Art comes from the app. The masks file (`#jungle-paint-masks-1`, then one
mask per line) holds run-length line art: the wide scenes, each stencil's ink
and body in four sizes, then the tall scenes. Runs alternate paper and ink;
each length is digits of five bits, lowest first, in the 64 letters
`0-9 a-z A-Z - _`, where a digit of 32 or more says another follows. Vector
art is KVP1 files: "KVP1", varints width x 16, height x 16 and the path
count, then per path its fill rule (`E` or `N`), a varint byte length and its
`M`, `L`, `C` and `Z` commands with zigzag varint coordinate deltas in 1/16
units. A scene's path 0 is its outlines; a stencil's path 0 is its body and
path 1 its outlines.

`saveDocument` and `loadDocument` read and write the picture document format
(`JUNGLE PICTURE 2` and `3`, with optional vector placements and pencil
strokes); `previewImage` draws a document's thumbnail without opening it.
Stories hold eight rows of 38 UTF-16 units each. Latin-1 pictures keep the
original fixed-width records. A `U` after the orientation marks rows of
space-terminated decimal UTF-16 units, including surrogate pairs.
`exportPicture(app, download, font)` accepts an optional app font resource for
FreeType-enabled Cairo builds (Linux and web). It saves the open picture as a PNG, its story as text and
both on a printable Letter PDF page in the app's exports folder
(`$XDG_DATA_HOME/ziran/APP/exports`, otherwise `~/.local/share/...`) and
returns the PDF's path, which the print module can send to a printer.
Images come back as `{__ziranImage}` handles through the runtime's image
providers (`image/x-ziran-rgba`), drawn by `<img>` and 3D materials.

The C client compiles into ZX. It translates resources and coordinates, sends
requests to the `paint` service and decodes page state and image handles.
Linux, Android and the browser share the C page engine and Cairo renderer.
The browser build embeds the story font and its license with the WebAssembly
service. Android links static Cairo and Pixman, pinned to the browser build's
versions, against the NDK's zlib. Prepare them once from the Ziran checkout:

```sh
sh modules/paint/prepare-android.sh
```

The script verifies the official archives, reuses the pinned libpng from
`android/png.sh` and installs libraries and pkg-config metadata under
`build/android-deps/<abi>/`. `ZIRAN_ANDROID_ABIS` selects ABIs and
`ZIRAN_ANDROID_DEPS` changes the dependency root. Android exports go to the
same `$XDG_DATA_HOME` or `$HOME` folder that the app's host provides.

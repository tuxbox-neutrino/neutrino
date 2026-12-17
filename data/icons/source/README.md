# OSD icon sources

The PNGs listed in `icons.json` are drawn from the files in this folder.
Nothing here is installed. Change the sources, render, and commit the PNGs
together with the source change that produced them.

| File | Content |
|---|---|
| `icons.json` | One entry per drawn PNG, see [Manifest](#manifest). `keep` names installed files of the drawn folders that stay as they are, `duplicates` the copy that wins when two folders install the same name, `retired` the files of the base revision that are no longer installed: those drawn PNGs replace under new names, and `filetypes/mp3.png`, a second copy of `mp3.png` that `headers/mp3.png` shadowed. |
| `style.json` | Palette and proportions shared by all shapes. |
| `glyphs/phosphor/` | The glyphs in use, from Phosphor Icons 2.1.1: fill weight, and bold weight where the manifest asks for it. MIT licence, see `LICENSE-phosphor`. |
| `glyphs/custom/` | Drawings of our own in the same 256x256 format. `neutrino-logo.svg` is the Neutrino "n", traced from the avatar of the tuxbox-neutrino organisation on GitHub. |
| `render-icons.py` | Renderer and checker. |

Labels (INFO, MENU, REC, digits, ...) are outlines of
`data/fonts/LiberationSans-Regular.ttf`, so the result does not depend on
the fonts of the host.

## Render

Drawing needs Python 3 with Pillow, cairosvg and fontTools:

    python3 -m venv ~/.venv-icons
    ~/.venv-icons/bin/pip install pillow==13.0.0 cairosvg==2.9.1 fonttools==4.69.1
    ~/.venv-icons/bin/python -B data/icons/source/render-icons.py

cairosvg draws with the cairo library of the system. The PNGs in the
repository were drawn with cairo 1.18.4; another cairo version may change
the anti-aliasing of single pixels, which shows up as changed files.

`--group buttons` or `--only ok info` limits the run. `--sheet out.png`
writes a contact sheet instead: every icon at 1:1, shrunk to 75 % the way
Neutrino scales icons, and enlarged, on the menu colours of a dark and a
light theme, on the light grey header of Olive and on black.

Every icon keeps the pixel size of the file it replaces. Neutrino draws
icons unscaled and many widgets measure them, so a different size changes
the layout. An entry changes the size only where the code measures the
icon and makes room for it; `base_size` then states the old size. So far
that is `various/volume.png`: the volume bar takes its icon area from the
icon, and 22 px still fit the default bar height of 26.

A PNG without a counterpart in the base revision is marked `new`. So far
these are the frames of the scan radar, which replace the 8-bit raw
frames and palettes listed under `retired`, and the buttons of remote
control keys that had no icon of their own (`btn_page_up`, `btn_tv`,
`btn_volume_up`, ...), which the key setup shows next to bound keys.

Transparent pixels are written as `(0, 0, 0, 0)`. The graphic LCD driver
draws every pixel that is not exactly zero and takes the bounding box of
an image from those pixels, so colour must not bleed into transparent
pixels, even though Neutrino's own scaling then darkens the rims a little.

## Manifest

Each entry of `icons` has `file` (below `data/icons`), `size` and `shape`.
The other fields depend on the shape:

| Field | Meaning |
|---|---|
| `glyph` | Phosphor glyph name, fill weight; `bold:name` takes the bold weight, `custom:name` a file of `glyphs/custom`. |
| `label` | Text drawn as outline instead of, or together with, a glyph. |
| `mark` | On a `circle` without `glyph` or `label`: `tick`, `cross` or `bar`, drawn as strokes of at least 2 px, which stay crisper than a glyph of that size. |
| `color` | Background or glyph colour: a key of `style.json` or `#RRGGBB`. |
| `fg` | Colour of glyph or label on a background, default `glyph` (white). |
| `scale` | Size of glyph or label relative to the shape's default. |
| `dx`, `dy` | Offset of the glyph, in units of its box, to centre it optically. |
| `sub` | Small round badge in the lower right corner, with its own `glyph`. |
| `state`, `muted` | Switches: `on` or `off`; `muted` draws the disabled variant. |
| `ring`, `edge` | Colour of the ring of a slider knob, and of the edge of a knob or keycap. |
| `frame`, `frames` | Animation frames: number of this frame and of all frames, e.g. of the loading ring. |
| `base_size` | Size of the file in the base revision, for the rare icon that changes its size (see above). |
| `new` | `true` for a PNG the base revision does not have (see above). |

Shapes: `tile` (rounded square with a faint vertical shade), `keycap`,
`chip` (colour key), `pill`, `badge`, `circle`, `toggle`, `glyph` (glyph
without background), `knob`, `track`, `warning`, `clock`, `spinner` (one
frame of the loading ring; the arc turns by 1/`frames` per frame),
`radar` (one frame of the scan radar; the sweep turns the same way).

## New glyphs

Name the glyph in `icons.json`, then copy it from the Phosphor release,
unpacked in an empty folder outside the repository:

    npm pack @phosphor-icons/core@2.1.1
    tar xf phosphor-icons-core-2.1.1.tgz
    python3 -I <repo>/data/icons/source/render-icons.py --vendor package/assets

`--vendor` copies every glyph the manifest uses, from the `fill` or `bold`
folder of the release, and removes the others. It leaves `glyphs/custom`
alone.

## Check

    python3 -B data/icons/source/render-icons.py --check

This needs only the standard library. It compares the tree with the
base revision, the last commit before the drawn icons (`f669936811`),
which `new`, `retired` and `base_size` refer to, or with the commit
given by `--base`; a shallow clone lacks it. It fails when

- an install list in `data/icons` changed beyond the `new` and `retired`
  files, or its folder or install prefix changed (an `installdir` outside
  `$(ICONSDIR)` stops the check); a retired file is still installed or
  still in the tree; a name is installed twice without a `duplicates`
  entry; or an SVG other than `tux.svg` is installed;
- a file of the drawn folders that an install list names, including one
  hidden by a duplicate, is neither in `icons.json` nor in `keep`; an entry
  of `icons.json` is not installed; or a `keep` entry is not installed or
  is drawn as well;
- a drawn PNG differs in size from its entry, or from the base revision
  unless `base_size` states the size there; is marked `new` but exists
  there; or is not 8-bit RGBA without interlace;
- an installed file that is not drawn here differs from the base revision.

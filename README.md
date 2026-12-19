# Test fixtures

Sample files for the decoders adds (RAW, TIFF, WebP). Every file here is listed in
[manifest.json](manifest.json) with its license, source and SHA-256, and **nothing may be in these folders
without an entry**. `python tools/fixtures.py verify` checks all of it (CTest runs it as
`literoom_fixtures`). The license rule is the project policy in [docs/licenses.md](../../docs/licenses.md):
files made for Literoom are MIT like the rest of the repo, and downloaded files must be CC0 or public domain.

```
tests/fixtures/
├── manifest.json    every file, its license, source and hash (edit it with tools/fixtures.py)
├── generated/       made by `python tools/fixtures.py generate`; small, committed
└── downloaded/      real camera files; large, NOT committed (listed in the manifest, fetched on demand)
```

## Generated files (committed, MIT)

One 256 x 192 master picture, built with integer arithmetic only: a smooth gradient, eight hard-edged color
bars, a checkerboard, a block of full-range noise, a sharp-edged disk, and a radial alpha. The same picture is
written in the formats decoders trip over, so a decoder is correct when it gets the master's pixels back.

| File | What it exercises |
|---|---|
| `tiff_rgb8_none.tif` | 8-bit RGB, uncompressed. **The 8-bit reference.** |
| `tiff_rgb8_strips_lzw.tif` | LZW with the horizontal predictor, 16-row strips |
| `tiff_rgb8_tiled_deflate.tif` | Deflate, 96 x 64 tiles with partial tiles at the right edge |
| `tiff_rgb8_planar.tif` | PlanarConfiguration = 2 (three separate planes) |
| `tiff_rgb8_multipage.tif` | Two pages: decode page 0, not the reduced copy |
| `tiff_rgba8_straight_deflate.tif` | Straight alpha (ExtraSamples = 2) |
| `tiff_rgba8_premult_none.tif` | Premultiplied alpha (ExtraSamples = 1) |
| `tiff_rgb16_none.tif` | 16-bit RGB. **The 16-bit reference:** the low byte differs from the high byte, so 8-bit truncation or a byte swap shows |
| `tiff_rgb16_deflate_predictor.tif` | 16-bit with Deflate and the horizontal predictor |
| `tiff_rgb16_bigendian.tif` | A big-endian ("MM") file |
| `tiff_gray8_none.tif`, `tiff_gray16_none.tif` | Grayscale, BlackIsZero |
| `webp_lossless.webp` | Lossless, no alpha: exact |
| `webp_lossless_alpha.webp` | Lossless with alpha, transparent pixels keep their colors: exact |
| `webp_lossy_q85.webp` | Lossy: compared outside the noise block, at least 28 dB (a correct decode scores about 30.6 dB; a swapped red and blue, 8.6 dB) |
| `webp_lossy_alpha_q85.webp` | Lossy colors, lossless alpha: alpha must be exact |

`python tools/fixtures.py generate --check` decodes every generated file and compares it with the masters.
(It needs `pip install numpy tifffile imagecodecs pillow`; `verify`, `add` and `fetch` need only Python.)
Regenerating with a different Pillow or libwebp may change a file's bytes without changing its pixels; if the
hash changes, run `generate` and commit the new files and manifest together.

## Downloaded files (real cameras, not committed)

Real RAW files are 10 to 60 MB each, and a file committed once stays in git history forever, so they are
listed in the manifest and kept out of git (`.gitignore` here). To add one:

1. Find a sample whose own page says **CC0 / public domain** on [raw.pixls.us](https://raw.pixls.us). Most of its
   files are CC0 but **not all**: check each one. Prefer a small file (an older or lower-resolution camera).
2. Download it into `tests/fixtures/downloaded/`.
3. List it:

   ```
   python tools/fixtures.py add tests/fixtures/downloaded/IMG_0001.CR2 --license CC0-1.0 ^
       --url <direct download URL> --page <the sample's page> --camera "Canon EOS 40D"
   ```

   `add` refuses any license other than CC0-1.0 or Public Domain, records the SHA-256 and size, and runs
   `verify`. Commit `manifest.json`.
4. On another machine, `python tools/fixtures.py fetch` downloads whatever is missing and checks the hashes.

### Samples wanted

One small file per family, so LibRaw step has a real file for each major maker:

| Maker | Format |
|---|---|
| Canon | `.CR2` (and a `.CR3`, the newer container, if a small one exists) |
| Nikon | `.NEF` |
| Sony | `.ARW` |
| Fujifilm | `.RAF` |
| Olympus / OM System | `.ORF` |
| Panasonic | `.RW2` |
| Pentax | `.PEF` |
| Any maker | a `.DNG` |

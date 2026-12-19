"""Test fixtures for Literoom: what is in tests/fixtures, where it came from, and under what license.

Every fixture file is listed in tests/fixtures/manifest.json with its license, source and SHA-256.
Nothing may sit in the fixtures folders without an entry, and no entry may carry a license other than
the allowed ones (docs/licenses.md, "Project policy"). Commands:

  python tools/fixtures.py verify     check the manifest, every file's hash, and that nothing is unlisted
  python tools/fixtures.py fetch      download the listed downloaded files that are missing, check hashes
  python tools/fixtures.py add FILE --license CC0-1.0 --url URL [--page URL] [--camera NAME] [--description TEXT]
                                      list a file you put in tests/fixtures/downloaded/
  python tools/fixtures.py generate   (re)write the generated TIFF and WebP files and their entries
  python tools/fixtures.py generate --check
                                      decode every generated file and compare the pixels with the masters

`verify`, `fetch` and `add` use only the Python standard library. `generate` needs numpy, tifffile,
imagecodecs and Pillow (pip install numpy tifffile imagecodecs pillow).

Exit code: 0 = ok, 1 = a problem was found, 2 = bad usage.
"""
import argparse
import hashlib
import json
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FIXTURES = ROOT / "tests" / "fixtures"
MANIFEST = FIXTURES / "manifest.json"
FOLDERS = ("generated", "downloaded")
IGNORED_NAMES = {".gitkeep", ".gitignore", ".gitattributes", "README.md", "manifest.json"}

# The only licenses a fixture may carry. "MIT (generated)": made by `generate` for Literoom, so it
# is MIT like the rest of the repo. CC0-1.0 / Public Domain: downloaded samples (raw.pixls.us files
# are CC0 only when their page says so: check each one).
ALLOWED_LICENSES = {"MIT (generated)", "CC0-1.0", "Public Domain"}
WARN_BYTES = 40 * 1024 * 1024  # "small samples": warn above this

REQUIRED = ("path", "kind", "format", "license", "sha256", "bytes")


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def load_manifest():
    if not MANIFEST.exists():
        return {"comment": "", "files": []}
    with open(MANIFEST, encoding="utf-8") as f:
        return json.load(f)


def save_manifest(m):
    m["files"].sort(key=lambda e: e["path"])
    with open(MANIFEST, "w", encoding="utf-8", newline="\n") as f:
        json.dump(m, f, indent=2, ensure_ascii=False)
        f.write("\n")


# ------------------------------------------------------------------------------------------ verify
def cmd_verify(_args):
    m = load_manifest()
    problems, notes = [], []
    seen = set()
    present = 0
    missing_downloads = []
    for e in m["files"]:
        where = e.get("path", "<no path>")
        for k in REQUIRED:
            if k not in e:
                problems.append(f"{where}: entry has no '{k}'")
        if "path" not in e:
            continue
        if where in seen:
            problems.append(f"{where}: listed twice")
        seen.add(where)
        if e.get("license") not in ALLOWED_LICENSES:
            problems.append(f"{where}: license {e.get('license')!r} is not allowed "
                            f"(allowed: {', '.join(sorted(ALLOWED_LICENSES))})")
        if e.get("kind") not in ("generated", "downloaded"):
            problems.append(f"{where}: kind must be 'generated' or 'downloaded'")
        if e.get("kind") == "downloaded":
            for k in ("url", "source"):
                if k == "source" and "page" in e:
                    continue
                if k == "url" and "url" not in e:
                    problems.append(f"{where}: a downloaded file needs 'url' (where `fetch` gets it)")
            if e.get("license") == "MIT (generated)":
                problems.append(f"{where}: a downloaded file cannot be 'MIT (generated)'")
        if e.get("kind") == "generated" and e.get("license") != "MIT (generated)":
            problems.append(f"{where}: a generated file must be 'MIT (generated)'")
        folder = where.split("/")[0]
        if folder not in FOLDERS:
            problems.append(f"{where}: must be under {' or '.join(FOLDERS)}/")
        p = FIXTURES / where
        if not p.exists():
            if e.get("kind") == "generated":
                problems.append(f"{where}: generated file is missing (run `generate`)")
            else:
                missing_downloads.append(where)
            continue
        present += 1
        size = p.stat().st_size
        if size != e.get("bytes"):
            problems.append(f"{where}: size is {size}, the manifest says {e.get('bytes')}")
        elif sha256_of(p) != e.get("sha256"):
            problems.append(f"{where}: SHA-256 does not match the manifest (changed or corrupted)")
        if size > WARN_BYTES:
            notes.append(f"{where}: {size / 1048576:.0f} MB is large for a fixture")

    for folder in FOLDERS:
        base = FIXTURES / folder
        if not base.exists():
            continue
        for p in sorted(base.rglob("*")):
            if p.is_file() and p.name not in IGNORED_NAMES:
                rel = p.relative_to(FIXTURES).as_posix()
                if rel not in seen:
                    problems.append(f"{rel}: not in the manifest (list it with `add`, or delete it)")

    gen = sum(1 for e in m["files"] if e.get("kind") == "generated")
    dl = sum(1 for e in m["files"] if e.get("kind") == "downloaded")
    print(f"fixtures: {len(m['files'])} listed ({gen} generated, {dl} downloaded), {present} present")
    if missing_downloads:
        print(f"  {len(missing_downloads)} downloaded file(s) not on this machine "
              f"(run `python tools/fixtures.py fetch`): " + ", ".join(missing_downloads))
    for n in notes:
        print("  note:", n)
    for p in problems:
        print("  PROBLEM:", p)
    print("fixtures ok" if not problems else f"FAILED: {len(problems)} problem(s)")
    return 1 if problems else 0


# -------------------------------------------------------------------------------------------- fetch
def cmd_fetch(_args):
    m = load_manifest()
    bad = 0
    for e in m["files"]:
        if e.get("kind") != "downloaded":
            continue
        p = FIXTURES / e["path"]
        if p.exists() and sha256_of(p) == e["sha256"]:
            continue
        p.parent.mkdir(parents=True, exist_ok=True)
        print(f"fetching {e['path']} from {e['url']}")
        try:
            req = urllib.request.Request(e["url"], headers={"User-Agent": "literoom-fixtures"})
            with urllib.request.urlopen(req, timeout=120) as r, open(p, "wb") as f:
                while True:
                    chunk = r.read(1 << 20)
                    if not chunk:
                        break
                    f.write(chunk)
        except Exception as ex:  # noqa: BLE001 - report any network problem plainly
            print(f"  FAILED to download: {ex}")
            p.unlink(missing_ok=True)
            bad += 1
            continue
        if sha256_of(p) != e["sha256"]:
            print("  FAILED: the downloaded file's SHA-256 does not match the manifest; deleted it")
            p.unlink(missing_ok=True)
            bad += 1
    print("fetch ok" if not bad else f"fetch: {bad} file(s) failed")
    return 1 if bad else 0


# --------------------------------------------------------------------------------------------- add
def cmd_add(args):
    p = Path(args.file).resolve()
    try:
        rel = p.relative_to(FIXTURES).as_posix()
    except ValueError:
        print(f"{p} is not inside {FIXTURES}")
        return 2
    if not rel.startswith("downloaded/"):
        print("`add` is for files under tests/fixtures/downloaded/ (generated files come from `generate`)")
        return 2
    if not p.is_file():
        print(f"{p} does not exist")
        return 2
    if args.license not in ALLOWED_LICENSES - {"MIT (generated)"}:
        print(f"license {args.license!r} is not allowed for a downloaded file. Allowed: "
              f"{', '.join(sorted(ALLOWED_LICENSES - {'MIT (generated)'}))}.\n"
              "Check the sample's own page: only files released CC0 / public domain may be added.")
        return 2
    entry = {
        "path": rel,
        "kind": "downloaded",
        "format": args.format or p.suffix.lstrip(".").upper(),
        "license": args.license,
        "url": args.url,
        "sha256": sha256_of(p),
        "bytes": p.stat().st_size,
    }
    if args.page:
        entry["page"] = args.page
    if args.camera:
        entry["camera"] = args.camera
    if args.description:
        entry["description"] = args.description
    m = load_manifest()
    m["files"] = [e for e in m["files"] if e["path"] != rel] + [entry]
    save_manifest(m)
    print(f"listed {rel} ({entry['bytes']} bytes, {args.license})")
    return cmd_verify(args)


# ---------------------------------------------------------------------------------------- generate
W, H = 256, 192  # the master picture's size


def _hash32(x, y, c, np):
    """The integer hash the masters use for noise (uint64 arrays, kept to 32 bits)."""
    m = np.uint64(0xFFFFFFFF)
    n = (x * np.uint64(374761393) + y * np.uint64(668265263) + np.uint64(c) * np.uint64(2246822519)) & m
    n = ((n ^ (n >> np.uint64(13))) * np.uint64(1274126177)) & m
    return (n ^ (n >> np.uint64(16))) & m


def masters():
    """The reference pictures every generated file must decode to. Integer arithmetic only."""
    import numpy as np

    yy, xx = np.mgrid[0:H, 0:W].astype(np.int64)
    rgb = np.zeros((H, W, 3), np.int64)
    rgb[..., 0] = xx * 255 // (W - 1)
    rgb[..., 1] = yy * 255 // (H - 1)
    rgb[..., 2] = (xx + yy) * 255 // (W + H - 2)
    # top quarter: eight hard-edged color bars (primaries, secondaries, white, black)
    bars = np.array([[255, 255, 255], [255, 255, 0], [0, 255, 255], [0, 255, 0],
                     [255, 0, 255], [255, 0, 0], [0, 0, 255], [0, 0, 0]], np.int64)
    top = yy < H // 4
    idx = np.clip(xx * 8 // W, 0, 7)
    rgb[top] = bars[idx][top]
    # a 8-pixel checkerboard (hard gray edges), lower left
    chk = (xx < W // 3) & (yy >= H * 5 // 8)
    g = (((xx // 8) + (yy // 8)) % 2) * 255
    for c in range(3):
        rgb[..., c] = np.where(chk, g, rgb[..., c])
    # a noise block (every low bit used), lower middle
    noise = (xx >= W // 3) & (xx < W * 2 // 3) & (yy >= H * 5 // 8)
    for c in range(3):
        rgb[..., c] = np.where(noise, _hash32(xx.astype(np.uint64), yy.astype(np.uint64), c, np).astype(np.int64) & 255,
                               rgb[..., c])
    # a disk with a sharp edge, right
    dx, dy = xx - W * 3 // 4, yy - H * 5 // 8
    disk = dx * dx + dy * dy < 40 * 40
    rgb[disk] = [250, 200, 40]
    rgb8 = rgb.astype(np.uint8)

    # alpha: a radial falloff, fully opaque in the middle and fully transparent in the corners
    r2 = (W // 2) ** 2 + (H // 2) ** 2
    d2 = (xx - W // 2) ** 2 + (yy - H // 2) ** 2
    alpha = np.clip(255 - d2 * 255 // r2, 0, 255).astype(np.uint8)

    # 16-bit: the 8-bit value in the high byte and a different pattern in the low byte, so an
    # 8-bit truncation or a byte swap is visible
    low = np.stack([(xx * 7 + yy * 13 + c * 29) & 255 for c in range(3)], axis=-1)
    rgb16 = ((rgb8.astype(np.uint16) << 8) | low.astype(np.uint16)).astype(np.uint16)

    rgba8 = np.dstack([rgb8, alpha])
    premult = ((rgb8.astype(np.uint16) * alpha[..., None].astype(np.uint16) + 127) // 255).astype(np.uint8)
    rgba8_premult = np.dstack([premult, alpha])
    return {
        "rgb8": rgb8,
        "rgb16": rgb16,
        "rgba8": rgba8,
        "rgba8_premult": rgba8_premult,
        "gray8": rgb8[..., 1],
        "gray16": rgb16[..., 1],
    }


def specs():
    """(file name, reference key, exact?, description, writer)."""
    import numpy as np
    import tifffile
    from PIL import Image

    m = masters()
    common = dict(software=False, metadata=None)

    def tif(**kw):
        def write(path, key):
            tifffile.imwrite(path, m[key] if "data" not in kw else kw.pop("data"), **common, **kw)
        return write

    def tif_planar(path, key):
        tifffile.imwrite(path, np.moveaxis(m[key], -1, 0), photometric="rgb", planarconfig="separate",
                         compression=None, **common)

    def tif_multipage(path, key):
        small = m[key][::2, ::2]
        with tifffile.TiffWriter(path) as tw:
            tw.write(m[key], photometric="rgb", compression=None, **common)
            tw.write(small, photometric="rgb", compression=None, subfiletype=1, **common)

    def webp(**kw):
        def write(path, key):
            mode = "RGBA" if m[key].shape[-1] == 4 else "RGB"
            Image.fromarray(m[key], mode).save(path, format="WEBP", **kw)
        return write

    return [
        ("tiff_rgb8_none.tif", "rgb8", True,
         "8-bit RGB, uncompressed, one strip. The 8-bit reference: every other 8-bit RGB file decodes to this.",
         tif(photometric="rgb", compression=None, rowsperstrip=H)),
        ("tiff_rgb8_strips_lzw.tif", "rgb8", True,
         "8-bit RGB, LZW with the horizontal predictor, 16-row strips.",
         tif(photometric="rgb", compression="lzw", predictor=True, rowsperstrip=16)),
        ("tiff_rgb8_tiled_deflate.tif", "rgb8", True,
         "8-bit RGB, Deflate, 96 x 64 tiles: the right-hand tiles are partial (256 is not a multiple of 96).",
         tif(photometric="rgb", compression="zlib", tile=(64, 96))),
        ("tiff_rgb8_planar.tif", "rgb8", True,
         "8-bit RGB stored planar (PlanarConfiguration = 2): three separate planes, not interleaved.",
         tif_planar),
        ("tiff_rgb8_multipage.tif", "rgb8", True,
         "Two pages: page 0 is the picture, page 1 a half-size reduced-resolution copy. Decode page 0.",
         tif_multipage),
        ("tiff_rgba8_straight_deflate.tif", "rgba8", True,
         "8-bit RGBA with straight (unassociated) alpha, ExtraSamples = 2, Deflate.",
         tif(photometric="rgb", extrasamples=("unassalpha",), compression="zlib")),
        ("tiff_rgba8_premult_none.tif", "rgba8_premult", True,
         "8-bit RGBA with premultiplied (associated) alpha, ExtraSamples = 1: the stored colors are "
         "already multiplied by alpha. Decoding must un-premultiply to compare with the straight picture.",
         tif(photometric="rgb", extrasamples=("assocalpha",), compression=None)),
        ("tiff_rgb16_none.tif", "rgb16", True,
         "16-bit RGB, uncompressed. The 16-bit reference: the high byte is the 8-bit picture and the "
         "low byte is a different pattern, so truncation to 8 bits or a byte swap is visible.",
         tif(photometric="rgb", compression=None, rowsperstrip=H)),
        ("tiff_rgb16_deflate_predictor.tif", "rgb16", True,
         "16-bit RGB, Deflate with the horizontal predictor.",
         tif(photometric="rgb", compression="zlib", predictor=True, rowsperstrip=32)),
        ("tiff_rgb16_bigendian.tif", "rgb16", True,
         "16-bit RGB in a big-endian file (the 'MM' byte order).",
         tif(photometric="rgb", compression=None, byteorder=">")),
        ("tiff_gray8_none.tif", "gray8", True,
         "8-bit grayscale (the green channel of the 8-bit reference), BlackIsZero.",
         tif(photometric="minisblack", compression=None)),
        ("tiff_gray16_none.tif", "gray16", True,
         "16-bit grayscale (the green channel of the 16-bit reference).",
         tif(photometric="minisblack", compression=None)),
        ("webp_lossless.webp", "rgb8", True,
         "Lossless WebP, no alpha: decodes to the 8-bit reference exactly.",
         webp(lossless=True, quality=100, method=6)),
        ("webp_lossless_alpha.webp", "rgba8", True,
         "Lossless WebP with alpha (the transparent pixels keep their colors): decodes to the straight RGBA picture exactly.",
         webp(lossless=True, quality=100, method=6, exact=True)),
        ("webp_lossy_q85.webp", "rgb8", False,
         "Lossy WebP, quality 85. Not exact: a decoder must reach the PSNR in the manifest outside the noise block.",
         webp(lossless=False, quality=85, method=6)),
        ("webp_lossy_alpha_q85.webp", "rgba8", False,
         "Lossy WebP with a lossless alpha plane. Colors are not exact; alpha must be.",
         webp(lossless=False, quality=85, method=6, alpha_quality=100)),
    ], m


# Lossy files are compared outside the noise block (full-range random noise is the one thing a lossy
# codec cannot keep, and it alone drags the picture to about 21 dB). Outside it a correct decode scores
# about 30.6 dB; the mistakes a wrong decoder makes score far lower (swapped red and blue 8.6 dB, shifted
# by a row 14.9 dB, limited-range levels about 20 dB, grayscale only 11.7 dB, all over the whole picture).
LOSSY_MIN_PSNR = 28.0


def _lossy_mask():
    """True where the lossy comparison applies: everywhere except the noise block."""
    import numpy as np
    yy, xx = np.mgrid[0:H, 0:W]
    return ~((xx >= W // 3) & (xx < W * 2 // 3) & (yy >= H * 5 // 8))


def _decode(path):
    """Decode a generated file to a numpy array (page 0 for TIFF)."""
    import numpy as np
    from PIL import Image
    import tifffile

    if str(path).endswith(".tif"):
        a = tifffile.imread(path, key=0)
        if a.ndim == 3 and a.shape[0] in (3, 4) and a.shape[-1] not in (3, 4):
            a = np.moveaxis(a, 0, -1)
        return a
    im = Image.open(path)
    im.load()
    return np.asarray(im.convert("RGBA" if im.mode == "RGBA" else "RGB"))


def _psnr(a, b):
    import numpy as np
    mse = np.mean((a.astype(np.float64) - b.astype(np.float64)) ** 2)
    return 99.0 if mse == 0 else 10 * np.log10(255.0 ** 2 / mse)


def cmd_generate(args):
    try:
        import numpy as np  # noqa: F401
        import tifffile  # noqa: F401
        import imagecodecs  # noqa: F401
        from PIL import Image  # noqa: F401
    except ImportError as ex:
        print(f"`generate` needs numpy, tifffile, imagecodecs and Pillow: {ex}")
        return 2
    import numpy as np

    table, m = specs()
    out = FIXTURES / "generated"
    manifest = load_manifest()

    if args.check:
        bad = 0
        for name, key, exact, _desc, _w in table:
            p = out / name
            if not p.exists():
                print(f"MISSING {name}")
                bad += 1
                continue
            got, want = _decode(p), m[key]
            if got.shape != want.shape:
                print(f"MISMATCH {name}: shape {got.shape}, expected {want.shape}")
                bad += 1
            elif exact:
                if not np.array_equal(got, want):
                    print(f"MISMATCH {name}: pixels differ from the '{key}' master")
                    bad += 1
            else:
                mask = _lossy_mask()
                ps = _psnr(got[..., :3][mask], want[..., :3][mask])
                alpha_ok = got.shape[-1] == 3 or np.array_equal(got[..., 3], want[..., 3])
                if ps < LOSSY_MIN_PSNR or not alpha_ok:
                    print(f"MISMATCH {name}: PSNR {ps:.1f} dB outside the noise block (need {LOSSY_MIN_PSNR}), "
                          f"alpha exact: {alpha_ok}")
                    bad += 1
        print("generated files decode to their masters" if not bad else f"FAILED: {bad} file(s)")
        return 1 if bad else 0

    out.mkdir(parents=True, exist_ok=True)
    keep = [e for e in manifest["files"] if e.get("kind") != "generated"]
    entries = []
    for name, key, exact, desc, write in table:
        p = out / name
        write(p, key)
        e = {
            "path": f"generated/{name}",
            "kind": "generated",
            "format": "TIFF" if name.endswith(".tif") else "WebP",
            "description": desc,
            "license": "MIT (generated)",
            "generator": "tools/fixtures.py generate",
            "reference": key,
            "exact": exact,
            "sha256": sha256_of(p),
            "bytes": p.stat().st_size,
        }
        if not exact:
            e["min_psnr_db"] = LOSSY_MIN_PSNR
            e["psnr_region"] = "everywhere except the noise block (lower middle third, below 5/8 of the height)"
        entries.append(e)
        print(f"wrote {name} ({e['bytes']} bytes)")
    manifest["comment"] = ("Every file under tests/fixtures is listed here with its license and SHA-256. "
                           "See tests/fixtures/README.md. Edit with tools/fixtures.py, not by hand.")
    manifest["picture"] = f"{W}x{H}"
    manifest["files"] = keep + entries
    save_manifest(manifest)
    return cmd_verify(args)


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("verify")
    sub.add_parser("fetch")
    a = sub.add_parser("add")
    a.add_argument("file")
    a.add_argument("--license", required=True)
    a.add_argument("--url", required=True)
    a.add_argument("--page")
    a.add_argument("--camera")
    a.add_argument("--format")
    a.add_argument("--description")
    g = sub.add_parser("generate")
    g.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)
    return {"verify": cmd_verify, "fetch": cmd_fetch, "add": cmd_add, "generate": cmd_generate}[args.cmd](args)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

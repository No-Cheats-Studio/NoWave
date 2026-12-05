#!/usr/bin/env python3
"""Export height and normal maps of the CC0 textures for the Q10 report (phase-4 plan P4-08).

For every manifest entry the script uses the pinned archive of fetch_textures.py (same cache layout
`<cache>/<asset>/archive.zip`, same checks: host allow-list, hash pin, in-memory entry reading, size
and ratio limits). It reads two further members of the archive,
`<Asset>_1K-JPG_Displacement.jpg` and `<Asset>_1K-JPG_NormalGL.jpg`, and writes

  <out>/<Asset>_height.pgm   16-bit grey (P5, big endian), the 8-bit displacement times 257
  <out>/<Asset>_normal.ppm   8-bit RGB (P6), OpenGL convention (green up)

at the native size of the archive images. The files are input of the hidden test
`[material][.q10]` (tests/core/material/Q10ReportTest.cpp); they are never committed. A missing
displacement map is reported and skipped (the plan then uses the normal map).

Run it with an isolated interpreter:  python -I tools/textures/export_height.py ...
"""

import argparse
import importlib.util
import io
import sys
import tempfile
from pathlib import Path


def _load_fetch():
    """fetch_textures.py next to this file (python -I does not put the script folder on sys.path)."""
    path = Path(__file__).resolve().with_name("fetch_textures.py")
    spec = importlib.util.spec_from_file_location("fetch_textures", path)
    module = importlib.util.module_from_spec(spec)
    sys.modules["fetch_textures"] = module
    spec.loader.exec_module(module)
    return module


ft = _load_fetch()


def _decode(data, mode, limits):
    """Decode a JPEG safely; returns the Pillow image converted to `mode`."""
    from PIL import Image, UnidentifiedImageError
    Image.MAX_IMAGE_PIXELS = limits.pixels
    try:
        with Image.open(io.BytesIO(data)) as probe:
            if probe.format != "JPEG":
                raise ft.FetchError("the map is not a JPEG file")
            probe.verify()
        with Image.open(io.BytesIO(data)) as image:
            image.load()
            converted = image.convert(mode)
    except ft.FetchError:
        raise
    except (UnidentifiedImageError, Image.DecompressionBombError, Image.DecompressionBombWarning,
            OSError, SyntaxError, ValueError):
        raise ft.FetchError("the map cannot be decoded safely")
    if converted.width * converted.height > limits.pixels:
        raise ft.FetchError("the map has too many pixels")
    return converted


def pgm16(image):
    """P5 with maxval 65535, big endian, from an 8-bit grey image (value * 257)."""
    data = image.tobytes()
    body = bytearray(2 * len(data))
    body[0::2] = data  # 257 * v = v * 256 + v: high byte = low byte = v
    body[1::2] = data
    return b"P5\n%d %d\n65535\n" % image.size + bytes(body)


def ppm8(image):
    return b"P6\n%d %d\n255\n" % image.size + image.tobytes()


def member_names(entry):
    stem = entry["entry"][:-len("_Color.jpg")]
    return stem + "_Displacement.jpg", stem + "_NormalGL.jpg"


def export_entry(entry, cache_dir, out_dir, fetch=ft.download, limits=ft.LIMITS):
    """Verify the pinned archive and write height and normal files; returns what was written."""
    ft.validate_entry(entry)
    pinned = entry["downloadSha256"]
    if not pinned:
        raise ft.FetchError("%s: no hash pin in the manifest" % entry["asset"])
    folder = cache_dir / entry["asset"]
    folder.mkdir(parents=True, exist_ok=True)
    archive = folder / "archive.zip"
    if archive.exists() and ft.sha256_file(archive) != pinned:
        archive.unlink()  # stale or tampered cache, fetch again
    if not archive.exists():
        fetch(entry["download"], archive, limits)
    ft.verify_pin(ft.sha256_file(archive), pinned)
    height_name, normal_name = member_names(entry)
    out_dir.mkdir(parents=True, exist_ok=True)
    written = []
    for name, mode, suffix, encode in ((height_name, "L", "_height.pgm", pgm16),
                                       (normal_name, "RGB", "_normal.ppm", ppm8)):
        try:
            data = ft.read_entry(archive, name, limits)
        except ft.FetchError as err:
            print("skip   %s: %s (%s)" % (entry["asset"], name.rsplit("_", 1)[-1], err))
            continue
        image = _decode(data, mode, limits)
        (out_dir / (entry["asset"] + suffix)).write_bytes(encode(image))
        written.append("%s %dx%d" % (suffix[1:].split(".")[0], image.width, image.height))
    return written


def _no_network(*_):
    raise ft.FetchError("selftest must not download")


def selftest(cache):
    """No network: synthetic archive, checks the file formats and the refusals."""
    from PIL import Image
    cache.mkdir(parents=True, exist_ok=True)
    base = Path(tempfile.mkdtemp(prefix="export_selftest_", dir=cache))
    failures = []

    def check(label, ok):
        if not ok:
            failures.append(label)

    def jpeg(mode, size, fill):
        buffer = io.BytesIO()
        Image.new(mode, size, fill).save(buffer, "JPEG", quality=100)
        return buffer.getvalue()

    stem = "Probe001_1K-JPG"
    archive = base / "cache" / "Probe001" / "archive.zip"
    archive.parent.mkdir(parents=True)
    ft._make_zip(archive, [(stem + "_Color.jpg", jpeg("RGB", (8, 4), (10, 20, 30))),
                           (stem + "_Displacement.jpg", jpeg("L", (8, 4), 100)),
                           (stem + "_NormalGL.jpg", jpeg("RGB", (8, 4), (128, 128, 255)))])
    entry = {"asset": "Probe001", "source": "ambientCG", "license": "CC0-1.0",
             "licenseUrl": "", "url": "https://ambientcg.com/view?id=Probe001",
             "download": "https://ambientcg.com/get?file=Probe001_1K-JPG.zip",
             "downloadSha256": ft.sha256_file(archive), "entry": stem + "_Color.jpg",
             "file": "Probe001_color.jpg", "sha256": "", "bytes": 0, "width": 0, "height": 0}
    out = base / "out"
    written = export_entry(entry, base / "cache", out, fetch=_no_network)
    check("two files written", len(written) == 2)
    pgm = (out / "Probe001_height.pgm").read_bytes()
    header = b"P5\n8 4\n65535\n"
    check("pgm header", pgm.startswith(header))
    body = pgm[len(header):]
    check("pgm size 8*4*2", len(body) == 64)
    value = (body[0] << 8) | body[1]
    check("pgm value is 257 * 8-bit value", value % 257 == 0 and 90 * 257 <= value <= 110 * 257)
    ppm = (out / "Probe001_normal.ppm").read_bytes()
    check("ppm header and size", ppm.startswith(b"P6\n8 4\n255\n") and len(ppm) == len(b"P6\n8 4\n255\n") + 96)

    wrong = dict(entry, downloadSha256="0" * 64)
    try:
        export_entry(wrong, base / "cache", base / "out2", fetch=_no_network)
        check("wrong pin is refused", False)
    except ft.FetchError:
        pass
    try:
        export_entry(dict(entry, downloadSha256=""), base / "cache", base / "out3")
        check("missing pin is refused", False)
    except ft.FetchError:
        pass
    ft._make_zip(archive, [(stem + "_Color.jpg", jpeg("RGB", (8, 4), 0))])
    entry["downloadSha256"] = ft.sha256_file(archive)
    check("missing displacement is skipped, not fatal",
          export_entry(entry, base / "cache", base / "out4") == [])
    check("no file for the missing maps", not list((base / "out4").glob("*")))
    if failures:
        print("SELFTEST FAILED: " + "; ".join(failures))
        return 1
    print("SELFTEST ok")
    return 0


def main(argv):
    parser = argparse.ArgumentParser(description="Export height and normal maps of the pinned texture archives.")
    parser.add_argument("--manifest", type=Path, help="resources/textures/manifest.json (read only)")
    parser.add_argument("--cache", type=Path, help="folder with the archives of fetch_textures.py")
    parser.add_argument("--out", type=Path, help="folder for the PGM/PPM files (not in the repository)")
    parser.add_argument("--only", action="append", default=[], metavar="ASSET", help="only this asset (repeatable)")
    parser.add_argument("--selftest", action="store_true", help="run the checks with a synthetic archive, no network")
    args = parser.parse_args(argv)
    try:
        if args.selftest:
            return selftest(args.cache or Path(tempfile.mkdtemp(prefix="export_selftest_")))
        if not (args.manifest and args.cache and args.out):
            parser.error("--manifest, --cache and --out are required")
        manifest = ft.load_manifest(args.manifest)
        wanted = [e for e in manifest["textures"] if not args.only or e.get("asset") in args.only]
        missing = set(args.only) - {e.get("asset") for e in wanted}
        if missing:
            raise ft.FetchError("not in the manifest: " + ", ".join(sorted(missing)))
        failed = 0
        for entry in sorted(wanted, key=lambda e: e.get("asset", "")):
            try:
                written = export_entry(entry, args.cache, args.out)
                print("ok     %s  %s" % (entry["asset"], ", ".join(written) or "nothing"))
            except ft.FetchError as err:
                failed += 1
                print("FAILED %s: %s" % (entry.get("asset", "?"), err))
        return 1 if failed else 0
    except ft.FetchError as err:
        print("error: %s" % err)
        return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

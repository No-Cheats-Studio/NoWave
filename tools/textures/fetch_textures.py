#!/usr/bin/env python3
"""Fetch the CC0 colour maps listed in resources/textures/manifest.json (phase-4 plan P4-03a).

For every manifest entry the script downloads the 1K archive (HTTPS, host allow-list, size limit),
checks its SHA-256 against the pin (`downloadSha256`), reads exactly one entry (`*_Color.jpg`) from the
archive in memory (nothing is extracted to disk), re-encodes it as a 1024x1024 JPEG without metadata and
records source, licence, hashes and sizes in the manifest.

Run it with an isolated interpreter:  python -I tools/textures/fetch_textures.py ...
Downloaded data is untrusted: archives live in their own folder below --cache, never inside the repository.
See tools/textures/README.md.
"""

import argparse
import hashlib
import io
import json
import re
import shutil
import stat
import sys
import tempfile
import urllib.error
import urllib.parse
import urllib.request
import warnings
import zipfile
from collections import namedtuple
from pathlib import Path

# ---------------------------------------------------------------------------------------------
# Rules (phase-4 plan 8.6 / P4-03a)
# ---------------------------------------------------------------------------------------------

ALLOWED_HOSTS = ("ambientcg.com", "dl.polyhaven.org", "api.polyhaven.com")
# ambientCG's own download links (https://ambientcg.com/get?file=...) answer with a redirect to its
# storage host. That host is accepted as a redirect target only, and only below this path.
REDIRECT_HOSTS = {"acg-download.struffelproductions.com": "/file/ambientCG-Web/download/"}
ALLOWED_SOURCES = ("ambientCG", "Poly Haven")
LICENSE = "CC0-1.0"
LICENSE_URLS = {
    "ambientCG": "https://docs.ambientcg.com/license/",
    "Poly Haven": "https://polyhaven.com/license",
}
USER_AGENT = "texture-fetch/1"
MANIFEST_FORMAT = "nowave-textures"
MANIFEST_VERSION = 1
ASSET_RE = re.compile(r"^[A-Za-z0-9_.-]{1,64}$")
ENTRY_RE = re.compile(r"^[A-Za-z0-9_.-]{1,128}_Color\.jpg$")
FIELDS = ("asset", "source", "license", "licenseUrl", "url", "download", "downloadSha256",
          "entry", "file", "sha256", "bytes", "width", "height")

Limits = namedtuple("Limits", "download_bytes entry_bytes archive_entries total_bytes ratio pixels "
                              "file_bytes timeout")
LIMITS = Limits(download_bytes=50 * 1024 * 1024,   # archive on the wire
                entry_bytes=32 * 1024 * 1024,      # the one entry, uncompressed
                archive_entries=64,
                total_bytes=256 * 1024 * 1024,     # all declared sizes of the archive together
                ratio=100,                         # uncompressed / compressed of the one entry
                pixels=4096 * 4096,
                file_bytes=512 * 1024,             # output JPEG
                timeout=60)
OUT_SIZE = 1024
QUALITIES = (85, 80, 75)


class FetchError(Exception):
    """A user-facing failure; the message never contains a path outside the cache/out folders."""


# ---------------------------------------------------------------------------------------------
# Network
# ---------------------------------------------------------------------------------------------

def check_url(url, hop):
    """Only HTTPS to the allow-listed hosts; redirect hops (hop > 0) may also use REDIRECT_HOSTS.
    An address urllib cannot read (bad port, broken IPv6 brackets) is refused like a foreign one."""
    try:
        parts = urllib.parse.urlsplit(url)
        port = parts.port
    except ValueError:
        raise FetchError("the download address is not allowed") from None
    if parts.scheme != "https":
        raise FetchError("only https downloads are allowed")
    if parts.username or parts.password or port not in (None, 443):
        raise FetchError("the download address is not allowed")
    host = (parts.hostname or "").lower()
    if host in ALLOWED_HOSTS:
        return
    prefix = REDIRECT_HOSTS.get(host)
    if hop > 0 and prefix and parts.path.startswith(prefix) and ".." not in parts.path.split("/"):
        return
    raise FetchError("download host is not allowed: " + (host or "?"))


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def redirect_target(current, location):
    """The address a redirect's Location header points to (relative to current); one urllib cannot
    read is refused (FetchError), the result is checked by check_url on the next hop."""
    try:
        return urllib.parse.urljoin(current, location)
    except ValueError:
        raise FetchError("the download address is not allowed") from None


def download(url, dest, limits=LIMITS):
    """Download url to dest (a new file) following at most 3 redirects, each checked by check_url."""
    opener = urllib.request.build_opener(_NoRedirect)
    current = url
    for hop in range(4):
        check_url(current, hop)
        request = urllib.request.Request(current, headers={"User-Agent": USER_AGENT})
        try:
            response = opener.open(request, timeout=limits.timeout)
        except urllib.error.HTTPError as err:
            if err.code in (301, 302, 303, 307, 308) and err.headers.get("Location"):
                current = redirect_target(current, err.headers["Location"])
                continue
            raise FetchError("download failed (HTTP %d)" % err.code)
        except (urllib.error.URLError, OSError) as err:
            raise FetchError("download failed (%s)" % type(err).__name__)
        with response:
            length = response.headers.get("Content-Length")
            if length and length.isdigit() and int(length) > limits.download_bytes:
                raise FetchError("download is larger than %d MB" % (limits.download_bytes >> 20))
            total = 0
            with open(dest, "xb") as out:
                while True:
                    chunk = response.read(64 * 1024)
                    if not chunk:
                        return
                    total += len(chunk)
                    if total > limits.download_bytes:
                        raise FetchError("download is larger than %d MB" % (limits.download_bytes >> 20))
                    out.write(chunk)
    raise FetchError("too many redirects")


# ---------------------------------------------------------------------------------------------
# Hash pin, archive, image
# ---------------------------------------------------------------------------------------------

def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def verify_pin(actual, pinned):
    """The archive must have exactly the pinned SHA-256."""
    if actual != pinned:
        raise FetchError("archive hash differs from the pin (expected %s, got %s)" % (pinned, actual))


def _unsafe_name(name):
    return (not name or name.startswith("/") or "\\" in name or ":" in name or "\0" in name
            or any(part in ("..", ".") for part in name.rstrip("/").split("/")))


def read_entry(archive, entry, limits=LIMITS):
    """Return the bytes of the single archive member `entry`, checked, without extracting to disk."""
    try:
        zf = zipfile.ZipFile(archive)
    except (zipfile.BadZipFile, OSError):
        raise FetchError("the archive is not a valid zip file")
    with zf:
        infos = zf.infolist()
        if len(infos) > limits.archive_entries:
            raise FetchError("the archive has too many entries")
        total = 0
        for info in infos:
            if _unsafe_name(info.filename):
                raise FetchError("the archive contains an unsafe entry name")
            mode = info.external_attr >> 16
            if stat.S_IFMT(mode) not in (0, stat.S_IFREG, stat.S_IFDIR):
                raise FetchError("the archive contains a link or special file")
            if info.flag_bits & 0x1:
                raise FetchError("the archive is encrypted")
            total += info.file_size
        if total > limits.total_bytes:
            raise FetchError("the archive expands to more than %d MB" % (limits.total_bytes >> 20))
        matches = [info for info in infos if info.filename == entry]
        if len(matches) != 1:
            raise FetchError("the archive has no unique entry %s" % entry)
        info = matches[0]
        if info.is_dir() or info.file_size > limits.entry_bytes:
            raise FetchError("the entry is a folder or larger than %d MB" % (limits.entry_bytes >> 20))
        if info.file_size > limits.ratio * max(info.compress_size, 1):
            raise FetchError("the entry has a suspicious compression ratio")
        try:
            with zf.open(info) as source:
                data = source.read(limits.entry_bytes + 1)  # the real size counts, not the header
        except (zipfile.BadZipFile, RuntimeError, OSError, EOFError, zipfile.LargeZipFile):
            raise FetchError("the entry cannot be read")
        if len(data) > limits.entry_bytes or len(data) != info.file_size:
            raise FetchError("the entry size does not match its header")
        return data


def reencode(data, limits=LIMITS):
    """Decode a JPEG safely and write it again as 1024x1024 RGB JPEG without EXIF/ICC."""
    from PIL import Image, UnidentifiedImageError
    Image.MAX_IMAGE_PIXELS = limits.pixels
    try:
        with Image.open(io.BytesIO(data)) as probe:
            if probe.format != "JPEG":
                raise FetchError("the colour map is not a JPEG file")
            probe.verify()
        with Image.open(io.BytesIO(data)) as image:
            image.load()
            rgb = image.convert("RGB")
    except FetchError:
        raise
    except (UnidentifiedImageError, Image.DecompressionBombError, Image.DecompressionBombWarning,
            OSError, SyntaxError, ValueError):
        raise FetchError("the colour map cannot be decoded safely")
    if rgb.width * rgb.height > limits.pixels:
        raise FetchError("the colour map has too many pixels")
    if rgb.size != (OUT_SIZE, OUT_SIZE):
        rgb = rgb.resize((OUT_SIZE, OUT_SIZE), Image.LANCZOS)
    for quality in QUALITIES:
        buffer = io.BytesIO()
        rgb.save(buffer, "JPEG", quality=quality, optimize=True, progressive=False)
        if buffer.tell() <= limits.file_bytes:
            return buffer.getvalue(), OUT_SIZE, OUT_SIZE
    raise FetchError("the JPEG stays above %d KiB at quality %d" % (limits.file_bytes >> 10, QUALITIES[-1]))


# ---------------------------------------------------------------------------------------------
# Manifest
# ---------------------------------------------------------------------------------------------

def load_manifest(path):
    if not path.exists():
        return {"format": MANIFEST_FORMAT, "version": MANIFEST_VERSION, "textures": []}
    try:
        manifest = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        raise FetchError("the manifest cannot be read")
    if (not isinstance(manifest, dict) or manifest.get("format") != MANIFEST_FORMAT
            or manifest.get("version") != MANIFEST_VERSION or not isinstance(manifest.get("textures"), list)):
        raise FetchError("the manifest has an unknown format")
    return manifest


def validate_entry(entry):
    """Check the fixed parts of a manifest entry before anything is downloaded."""
    if not all(key in entry for key in FIELDS):
        raise FetchError("manifest entry %s is incomplete" % entry.get("asset", "?"))
    if not ASSET_RE.match(entry["asset"]):
        raise FetchError("manifest entry has an invalid asset name")
    if entry["source"] not in ALLOWED_SOURCES:
        raise FetchError("%s: source is not allowed" % entry["asset"])
    if entry["license"] != LICENSE:
        raise FetchError("%s: licence is not %s" % (entry["asset"], LICENSE))
    if not ENTRY_RE.match(entry["entry"]):
        raise FetchError("%s: invalid archive entry name" % entry["asset"])
    if entry["file"] != entry["asset"] + "_color.jpg":
        raise FetchError("%s: file name must be <asset>_color.jpg" % entry["asset"])
    check_url(entry["download"], 0)


def write_manifest(path, manifest):
    manifest["textures"].sort(key=lambda e: e["asset"])
    ordered = {"format": manifest["format"], "version": manifest["version"],
               "textures": [{key: e[key] for key in FIELDS} for e in manifest["textures"]]}
    text = json.dumps(ordered, indent=2, ensure_ascii=True) + "\n"
    if path.exists() and path.read_bytes() == text.encode("utf-8"):
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(text.encode("utf-8"))  # bytes: always LF


def entries_from_materials(materials_dir):
    """New manifest entries (empty hashes) for the textures the material files reference."""
    found = {}
    for path in sorted(materials_dir.glob("*.json")):
        try:
            ref = json.loads(path.read_text(encoding="utf-8")).get("texture")
        except (OSError, ValueError):
            raise FetchError("a material file cannot be read: " + path.name)
        if not ref:
            continue
        asset, source = ref.get("asset", ""), ref.get("source", "")
        if not ASSET_RE.match(asset) or source != "ambientCG" or ref.get("license") != LICENSE:
            raise FetchError("%s: only CC0 ambientCG textures can be derived from materials" % path.name)
        found[asset] = {
            "asset": asset, "source": source, "license": LICENSE,
            "licenseUrl": LICENSE_URLS[source],
            "url": "https://ambientcg.com/view?id=" + asset,
            "download": "https://ambientcg.com/get?file=%s_1K-JPG.zip" % asset,
            "downloadSha256": "", "entry": "%s_1K-JPG_Color.jpg" % asset,
            "file": asset + "_color.jpg", "sha256": "", "bytes": 0, "width": 0, "height": 0}
    return found


# ---------------------------------------------------------------------------------------------
# One asset
# ---------------------------------------------------------------------------------------------

def process_entry(entry, cache_dir, out_dir, pin, fetch=download, limits=LIMITS):
    """Fetch, verify and re-encode one asset; updates `entry` only when everything succeeded."""
    validate_entry(entry)
    folder = cache_dir / entry["asset"]          # own folder per archive
    folder.mkdir(parents=True, exist_ok=True)
    archive = folder / "archive.zip"
    pinned = entry["downloadSha256"]
    if not pinned and not pin:
        raise FetchError("%s: no hash pin yet; run once with --pin" % entry["asset"])
    if archive.exists() and pinned and sha256_file(archive) != pinned:
        archive.unlink()                          # stale or tampered cache, fetch again
    if archive.exists() and not pinned:
        archive.unlink()
    if not archive.exists():
        fetch(entry["download"], archive, limits)
    actual = sha256_file(archive)
    if pinned:
        verify_pin(actual, pinned)
    data = read_entry(archive, entry["entry"], limits)
    jpeg, width, height = reencode(data, limits)
    out_dir.mkdir(parents=True, exist_ok=True)
    target = out_dir / entry["file"]
    if not target.exists() or target.read_bytes() != jpeg:
        target.write_bytes(jpeg)
    entry.update({"downloadSha256": actual, "sha256": hashlib.sha256(jpeg).hexdigest(),
                  "bytes": len(jpeg), "width": width, "height": height})


# ---------------------------------------------------------------------------------------------
# Selftest (no network)
# ---------------------------------------------------------------------------------------------

def _make_jpeg(size=(64, 48), exif=False):
    from PIL import Image
    image = Image.new("RGB", size)
    image.putdata([((x * 5) % 256, (y * 7) % 256, (x + y) % 256) for y in range(size[1]) for x in range(size[0])])
    buffer = io.BytesIO()
    if exif:
        exif_data = Image.Exif()
        exif_data[0x010E] = "secret description"
        image.save(buffer, "JPEG", exif=exif_data)
    else:
        image.save(buffer, "JPEG")
    return buffer.getvalue()


def _make_zip(path, members, symlink=None):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as zf:
        for name, data in members:
            zf.writestr(name, data)
        if symlink:
            info = zipfile.ZipInfo(symlink)
            info.external_attr = (stat.S_IFLNK | 0o777) << 16
            zf.writestr(info, "target.jpg")


def selftest(cache):
    cache.mkdir(parents=True, exist_ok=True)
    base = Path(tempfile.mkdtemp(prefix="selftest_", dir=cache))
    failures = []
    entry_name = "Probe001_1K-JPG_Color.jpg"
    good = _make_jpeg(exif=True)

    def expect_error(label, call):
        try:
            call()
        except FetchError:
            return
        except Exception as err:  # a crash is not a clean rejection
            failures.append("%s: unexpected %s" % (label, type(err).__name__))
            return
        failures.append("%s: not rejected" % label)

    def zip_with(name, members, symlink=None):
        path = base / (name + ".zip")
        _make_zip(path, members, symlink)
        return path

    def entry_for(archive, **changes):
        entry = {"asset": "Probe001", "source": "ambientCG", "license": LICENSE,
                 "licenseUrl": LICENSE_URLS["ambientCG"], "url": "https://ambientcg.com/view?id=Probe001",
                 "download": "https://ambientcg.com/get?file=Probe001_1K-JPG.zip",
                 "downloadSha256": sha256_file(archive), "entry": entry_name,
                 "file": "Probe001_color.jpg", "sha256": "", "bytes": 0, "width": 0, "height": 0}
        entry.update(changes)
        return entry

    def local_fetch(source):
        def fetch(url, dest, limits):
            shutil.copyfile(source, dest)
        return fetch

    # 1. a clean archive works: 1024x1024, no EXIF, hashes recorded, second run is byte-identical
    archive = zip_with("good", [(entry_name, good), ("Probe001_1K-JPG_Normal.jpg", b"x")])
    entry = entry_for(archive)
    out = base / "out"
    process_entry(entry, base / "c1", out, False, local_fetch(archive))
    first = (out / "Probe001_color.jpg").read_bytes()
    from PIL import Image
    with Image.open(out / "Probe001_color.jpg") as image:
        if image.size != (1024, 1024) or image.mode != "RGB" or image.getexif() or "icc_profile" in image.info:
            failures.append("good archive: wrong output (size/mode/metadata)")
    if entry["sha256"] != hashlib.sha256(first).hexdigest() or entry["bytes"] != len(first):
        failures.append("good archive: manifest values wrong")
    process_entry(entry, base / "c1", out, False, local_fetch(archive))
    if (out / "Probe001_color.jpg").read_bytes() != first:
        failures.append("good archive: second run differs")

    # 2. --pin fills an empty pin; without --pin an empty pin is an error
    fresh = entry_for(archive, downloadSha256="")
    expect_error("no pin", lambda: process_entry(dict(fresh), base / "c2", out, False, local_fetch(archive)))
    pinned = dict(fresh)
    process_entry(pinned, base / "c3", out, True, local_fetch(archive))
    if pinned["downloadSha256"] != sha256_file(archive):
        failures.append("--pin: hash not recorded")

    # 3. wrong hash
    expect_error("wrong hash", lambda: process_entry(
        entry_for(archive, downloadSha256="0" * 64), base / "c4", out, False, local_fetch(archive)))

    # 4. unsafe archive members (zip slip, absolute, backslash, drive, link)
    for label, name in (("zip slip", "../evil.jpg"), ("nested zip slip", "a/../../evil.jpg"),
                        ("absolute", "/evil.jpg"), ("backslash", "..\\evil.jpg"), ("drive", "C:evil.jpg")):
        bad = zip_with("bad_" + label.replace(" ", "_"), [(entry_name, good), (name, b"x")])
        expect_error(label, lambda bad=bad: read_entry(bad, entry_name))
    link = zip_with("link", [(entry_name, good)], symlink="Probe001_1K-JPG_Link.jpg")
    expect_error("symlink", lambda: read_entry(link, entry_name))

    # 5. entry missing, duplicated, too big, bomb, too many entries, not a zip
    expect_error("missing entry", lambda: read_entry(archive, "Other_1K-JPG_Color.jpg"))
    with warnings.catch_warnings():
        warnings.simplefilter("ignore", UserWarning)  # zipfile warns about the duplicate on purpose
        dup = zip_with("dup", [(entry_name, good), (entry_name, good)])
    expect_error("duplicate entry", lambda: read_entry(dup, entry_name))
    expect_error("oversize entry", lambda: read_entry(archive, entry_name, LIMITS._replace(entry_bytes=100)))
    bomb = zip_with("bomb", [(entry_name, b"\0" * (4 * 1024 * 1024))])
    expect_error("compression bomb", lambda: read_entry(bomb, entry_name))
    expect_error("total size", lambda: read_entry(archive, entry_name, LIMITS._replace(total_bytes=100)))
    many = zip_with("many", [(entry_name, good)] + [("f%d.txt" % i, b"x") for i in range(5)])
    expect_error("too many entries", lambda: read_entry(many, entry_name, LIMITS._replace(archive_entries=3)))
    notzip = base / "notzip.zip"
    notzip.write_bytes(b"this is not a zip file")
    expect_error("not a zip", lambda: read_entry(notzip, entry_name))

    # 6. image checks: not a JPEG, too many pixels, truncated
    from PIL import Image as _Image
    png = io.BytesIO()
    _Image.new("RGB", (8, 8)).save(png, "PNG")
    expect_error("PNG instead of JPEG", lambda: reencode(png.getvalue()))
    expect_error("too many pixels", lambda: reencode(good, LIMITS._replace(pixels=100)))
    expect_error("broken JPEG", lambda: reencode(good[: len(good) // 2]))
    expect_error("file budget", lambda: reencode(good, LIMITS._replace(file_bytes=100)))

    # 7. hosts and schemes
    for label, url, hop in (("http", "http://ambientcg.com/get?file=a.zip", 0),
                            ("foreign host", "https://example.com/a.zip", 0),
                            ("look-alike host", "https://ambientcg.com.evil.example/a.zip", 0),
                            ("user info", "https://ambientcg.com@evil.example/a.zip", 0),
                            ("port", "https://ambientcg.com:8443/a.zip", 0),
                            ("redirect host as start", "https://acg-download.struffelproductions.com/file/ambientCG-Web/download/a.zip", 0),
                            ("redirect host wrong path", "https://acg-download.struffelproductions.com/other/a.zip", 1),
                            ("redirect host dot-dot", "https://acg-download.struffelproductions.com/file/ambientCG-Web/download/../x.zip", 1),
                            ("redirect to http", "http://acg-download.struffelproductions.com/file/ambientCG-Web/download/a.zip", 1),
                            ("port not a number", "https://ambientcg.com:abc/x", 0),
                            ("redirect port not a number", "https://acg-download.struffelproductions.com:abc/file/ambientCG-Web/download/a.zip", 1),
                            ("port out of range", "https://ambientcg.com:99999/x", 1),
                            ("broken IPv6 address", "https://[::1/x", 1)):
        expect_error(label, lambda url=url, hop=hop: check_url(url, hop))
    expect_error("redirect to a broken IPv6 address",
                 lambda: redirect_target("https://ambientcg.com/get?file=a.zip", "https://[::1/x"))
    if redirect_target("https://ambientcg.com/get?file=a.zip", "/view?id=a") != "https://ambientcg.com/view?id=a":
        failures.append("relative redirect not resolved")

    # 8. a hostile redirect through download() itself (no network: the opener answers 302) is a clean
    #    refusal, not a ValueError traceback that would stop the run before the manifest is written
    class _RedirectingOpener:
        def __init__(self, location):
            self.location = location

        def open(self, request, timeout=None):
            raise urllib.error.HTTPError(request.full_url, 302, "Found", {"Location": self.location}, None)

    build_opener = urllib.request.build_opener
    try:
        for label, location in (("download redirect with a bad port", "https://ambientcg.com:abc/x"),
                                ("download redirect with a broken IPv6 address", "https://[::1/x")):
            urllib.request.build_opener = lambda *handlers, location=location: _RedirectingOpener(location)
            dest = base / "redirect.zip"
            expect_error(label, lambda dest=dest: download("https://ambientcg.com/get?file=a.zip", dest))
            if dest.exists():
                failures.append("%s: a file was written" % label)
    finally:
        urllib.request.build_opener = build_opener
    try:
        check_url("https://acg-download.struffelproductions.com/file/ambientCG-Web/download/a.zip", 1)
        check_url("https://dl.polyhaven.org/file/ph-assets/a.zip", 0)
    except FetchError as err:
        failures.append("allowed host rejected: %s" % err)
    expect_error("entry with foreign download host", lambda: validate_entry(
        entry_for(archive, download="https://example.com/Probe001_1K-JPG.zip")))
    expect_error("entry with other licence", lambda: validate_entry(entry_for(archive, license="CC-BY-4.0")))
    expect_error("entry with other source", lambda: validate_entry(entry_for(archive, source="Elsewhere")))
    expect_error("entry with odd file name", lambda: validate_entry(entry_for(archive, file="../x.jpg")))
    expect_error("entry with odd entry name", lambda: validate_entry(entry_for(archive, entry="../x_Color.jpg")))

    shutil.rmtree(base, ignore_errors=True)
    if failures:
        print("SELFTEST failed:")
        for failure in failures:
            print("  - " + failure)
        return 1
    print("SELFTEST ok")
    return 0


# ---------------------------------------------------------------------------------------------
# Command line
# ---------------------------------------------------------------------------------------------

def main(argv):
    parser = argparse.ArgumentParser(description="Fetch and re-encode the CC0 1K colour maps of the manifest.")
    parser.add_argument("--manifest", type=Path, help="resources/textures/manifest.json (read and updated)")
    parser.add_argument("--cache", type=Path, help="folder for the downloaded archives (outside the repository)")
    parser.add_argument("--out", type=Path, help="folder for the JPEG files (resources/textures)")
    parser.add_argument("--pin", action="store_true", help="record downloadSha256 where it is still empty")
    parser.add_argument("--only", action="append", default=[], metavar="ASSET", help="only this asset (repeatable)")
    parser.add_argument("--from-materials", type=Path, metavar="DIR",
                        help="add manifest entries for the textures referenced by DIR/*.json")
    parser.add_argument("--selftest", action="store_true", help="run the checks with synthetic archives, no network")
    args = parser.parse_args(argv)
    try:
        if args.selftest:
            return selftest(args.cache or Path(tempfile.mkdtemp(prefix="texture_selftest_")))
        if not (args.manifest and args.cache and args.out):
            parser.error("--manifest, --cache and --out are required")
        manifest = load_manifest(args.manifest)
        if args.from_materials:
            have = {e.get("asset") for e in manifest["textures"]}
            added = {a: e for a, e in entries_from_materials(args.from_materials).items() if a not in have}
            manifest["textures"].extend(added.values())
            print("added %d manifest entries" % len(added))
        wanted = [e for e in manifest["textures"] if not args.only or e.get("asset") in args.only]
        missing = set(args.only) - {e.get("asset") for e in wanted}
        if missing:
            raise FetchError("not in the manifest: " + ", ".join(sorted(missing)))
        failed = 0
        for entry in sorted(wanted, key=lambda e: e.get("asset", "")):
            try:
                process_entry(entry, args.cache, args.out, args.pin)
                print("ok     %s  %d bytes" % (entry["asset"], entry["bytes"]))
            except FetchError as err:
                failed += 1
                print("FAILED %s: %s" % (entry.get("asset", "?"), err))
        write_manifest(args.manifest, manifest)
        return 1 if failed else 0
    except FetchError as err:
        print("error: %s" % err)
        return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

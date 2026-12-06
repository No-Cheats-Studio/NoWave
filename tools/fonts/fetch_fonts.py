#!/usr/bin/env python3
"""Fetch the OFL fonts listed in resources/fonts/manifest.json (phase-5 plan P5-03).

For every manifest entry the script downloads the release archive of the font family (HTTPS, host
allow-list, size limit), checks its SHA-256 against the pin (`downloadSha256`), reads exactly one TTF
and the licence text from the archive in memory (nothing is extracted to disk) and writes the TTF
unchanged to --out and the OFL text unchanged to --license-out. Hashes and sizes go back into the
manifest. No subsetting, no conversion: the files are the upstream bytes.

The download, hash and zip code is the one of tools/textures/fetch_textures.py (loaded from there),
only the host lists, the limits and the checks of the payload differ.

Run it with an isolated interpreter:  python -I tools/fonts/fetch_fonts.py ...
Downloaded data is untrusted: every archive lives in its own folder below --cache, never inside the
repository. See tools/fonts/README.md.
"""

import argparse
import hashlib
import importlib.util
import json
import re
import shutil
import sys
import tempfile
import urllib.error
import urllib.request
import warnings
import zipfile
from collections import namedtuple
from pathlib import Path


def _load_fetch_textures():
    """fetch_textures.py of tools/textures (python -I does not put the script folder on sys.path)."""
    path = Path(__file__).resolve().parent.parent / "textures" / "fetch_textures.py"
    spec = importlib.util.spec_from_file_location("fetch_textures", path)
    module = importlib.util.module_from_spec(spec)
    sys.modules["fetch_textures"] = module
    spec.loader.exec_module(module)
    return module


ft = _load_fetch_textures()
FetchError = ft.FetchError

# ---------------------------------------------------------------------------------------------
# Rules (phase-5 plan 8.6 / P5-03)
# ---------------------------------------------------------------------------------------------

# Only the GitHub release pages. A release asset answers with a redirect to GitHub's asset host
# (observed: release-assets.githubusercontent.com, plan assumption 5); that host is accepted as a
# redirect target only, and only below the release-asset path.
ft.ALLOWED_HOSTS = ("github.com",)
ft.REDIRECT_HOSTS = {"release-assets.githubusercontent.com": "/github-production-release-asset/"}
ft.USER_AGENT = "font-fetch/1"

LICENSE = "OFL-1.1"
LICENSE_MARKER = "SIL OPEN FONT LICENSE Version 1.1"
MANIFEST_FORMAT = "nowave-fonts"
MANIFEST_VERSION = 1
ASSET_RE = re.compile(r"^[A-Za-z0-9_.-]{1,64}$")
ENTRY_RE = re.compile(r"^[A-Za-z0-9_./-]{1,160}\.ttf$")
LICENSE_ENTRY_RE = re.compile(r"^[A-Za-z0-9_./-]{0,150}OFL\.txt$")
LICENSE_FILE_RE = re.compile(r"^[A-Za-z0-9_.]{1,64}-OFL\.txt$")
DOWNLOAD_RE = re.compile(r"^https://github\.com/[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+/releases/download/"
                         r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+\.zip$")
FIELDS = ("asset", "family", "weight", "license", "copyright", "url", "download", "downloadSha256",
          "entry", "file", "sha256", "bytes", "licenseEntry", "licenseFile", "licenseSha256")
TTF_MAGIC = (b"\x00\x01\x00\x00", b"true")

Limits = namedtuple("Limits", "download_bytes entry_bytes archive_entries total_bytes ratio "
                              "file_bytes license_bytes timeout")
LIMITS = Limits(download_bytes=16 * 1024 * 1024,   # archive on the wire
                entry_bytes=2 * 1024 * 1024,       # the one entry, uncompressed
                archive_entries=256,
                total_bytes=128 * 1024 * 1024,     # all declared sizes of the archive together
                ratio=100,                         # uncompressed / compressed of the one entry
                file_bytes=512 * 1024,             # one TTF in the repository (check_fonts.cmake)
                license_bytes=64 * 1024,
                timeout=60)


def _fetch_limits(limits):
    """The limits as fetch_textures wants them (its field names for the shared download/zip code)."""
    return ft.LIMITS._replace(download_bytes=limits.download_bytes, entry_bytes=limits.entry_bytes,
                              archive_entries=limits.archive_entries, total_bytes=limits.total_bytes,
                              ratio=limits.ratio, timeout=limits.timeout)


def download(url, dest, limits=LIMITS):
    ft.download(url, dest, _fetch_limits(limits))


def read_entry(archive, entry, limits=LIMITS):
    return ft.read_entry(archive, entry, _fetch_limits(limits))


# ---------------------------------------------------------------------------------------------
# Payload checks
# ---------------------------------------------------------------------------------------------

def check_ttf(data, limits=LIMITS):
    if len(data) > limits.file_bytes:
        raise FetchError("the font is larger than %d KiB" % (limits.file_bytes >> 10))
    if data[:4] not in TTF_MAGIC:
        raise FetchError("the entry is not a TrueType font")


def check_license_text(data, limits=LIMITS):
    """The OFL 1.1 text of the family, without a Reserved Font Name in the copyright notice."""
    if len(data) > limits.license_bytes:
        raise FetchError("the licence text is larger than %d KiB" % (limits.license_bytes >> 10))
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        raise FetchError("the licence text is not UTF-8")
    if LICENSE_MARKER not in text:
        raise FetchError("the licence text is not the SIL Open Font License 1.1")
    notice = text.split(LICENSE_MARKER, 1)[0]   # copyright lines above the licence itself
    if "reserved font name" in notice.lower():
        raise FetchError("the copyright notice reserves a font name")


# ---------------------------------------------------------------------------------------------
# Manifest
# ---------------------------------------------------------------------------------------------

def load_manifest(path):
    if not path.exists():
        return {"format": MANIFEST_FORMAT, "version": MANIFEST_VERSION, "fonts": []}
    try:
        manifest = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        raise FetchError("the manifest cannot be read")
    if (not isinstance(manifest, dict) or manifest.get("format") != MANIFEST_FORMAT
            or manifest.get("version") != MANIFEST_VERSION or not isinstance(manifest.get("fonts"), list)):
        raise FetchError("the manifest has an unknown format")
    return manifest


def validate_entry(entry):
    """Check the fixed parts of a manifest entry before anything is downloaded."""
    if not isinstance(entry, dict) or not all(key in entry for key in FIELDS):
        raise FetchError("manifest entry %s is incomplete" % (entry.get("asset", "?") if isinstance(entry, dict) else "?"))
    name = entry["asset"]
    if not isinstance(name, str) or not ASSET_RE.match(name):
        raise FetchError("manifest entry has an invalid asset name")
    if entry["license"] != LICENSE:
        raise FetchError("%s: licence is not %s" % (name, LICENSE))
    if not DOWNLOAD_RE.match(str(entry["download"])):
        raise FetchError("%s: download is not a GitHub release archive" % name)
    if not ENTRY_RE.match(str(entry["entry"])) or ft._unsafe_name(entry["entry"]):
        raise FetchError("%s: invalid archive entry name" % name)
    if not LICENSE_ENTRY_RE.match(str(entry["licenseEntry"])) or ft._unsafe_name(entry["licenseEntry"]):
        raise FetchError("%s: invalid licence entry name" % name)
    if not LICENSE_FILE_RE.match(str(entry["licenseFile"])):
        raise FetchError("%s: licence file must be <Family>-OFL.txt" % name)
    if entry["file"] != name + ".ttf":
        raise FetchError("%s: file name must be <asset>.ttf" % name)
    ft.check_url(entry["download"], 0)


def write_manifest(path, manifest):
    manifest["fonts"].sort(key=lambda e: e["asset"])
    ordered = {"format": manifest["format"], "version": manifest["version"],
               "fonts": [{key: e[key] for key in FIELDS} for e in manifest["fonts"]]}
    text = json.dumps(ordered, indent=2, ensure_ascii=True) + "\n"
    if path.exists() and path.read_bytes() == text.encode("utf-8"):
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(text.encode("utf-8"))  # bytes: always LF


def archive_folder(entry):
    """Own cache folder per archive (named after the archive file)."""
    return Path(entry["download"].rsplit("/", 1)[1][:-len(".zip")])


# ---------------------------------------------------------------------------------------------
# One archive (all manifest entries that share a download)
# ---------------------------------------------------------------------------------------------

def get_archive(entries, cache_dir, pin, fetch=download, limits=LIMITS):
    """Fetch (or reuse) the archive of `entries`, verify the pin; returns (path, sha256)."""
    first = entries[0]
    if any(e["download"] != first["download"] for e in entries):
        raise FetchError("%s: entries of one group must share the download" % first["asset"])
    pins = {e["downloadSha256"] for e in entries}
    if len(pins) != 1:
        raise FetchError("%s: entries of one archive have different pins" % first["asset"])
    pinned = pins.pop()
    if not pinned and not pin:
        raise FetchError("%s: no hash pin yet; run once with --pin" % first["asset"])
    folder = cache_dir / archive_folder(first)
    folder.mkdir(parents=True, exist_ok=True)
    archive = folder / "archive.zip"
    if archive.exists() and (not pinned or ft.sha256_file(archive) != pinned):
        archive.unlink()                          # stale or tampered cache, fetch again
    if not archive.exists():
        fetch(first["download"], archive, limits)
    actual = ft.sha256_file(archive)
    if pinned:
        ft.verify_pin(actual, pinned)
    return archive, actual


def process_entry(entry, archive, archive_sha, out_dir, license_dir, limits=LIMITS):
    """Verify and write one font and its licence text; updates `entry` only when all checks passed."""
    validate_entry(entry)
    font = read_entry(archive, entry["entry"], limits)
    check_ttf(font, limits)
    text = read_entry(archive, entry["licenseEntry"], limits)
    check_license_text(text, limits)
    font_sha = hashlib.sha256(font).hexdigest()
    if entry["sha256"] and entry["sha256"] != font_sha:
        raise FetchError("%s: font hash differs from the manifest (expected %s, got %s)"
                         % (entry["asset"], entry["sha256"], font_sha))
    out_dir.mkdir(parents=True, exist_ok=True)
    license_dir.mkdir(parents=True, exist_ok=True)
    for folder, name, data in ((out_dir, entry["file"], font), (license_dir, entry["licenseFile"], text)):
        target = folder / name
        if not target.exists() or target.read_bytes() != data:
            target.write_bytes(data)
    entry.update({"downloadSha256": archive_sha, "sha256": font_sha, "bytes": len(font),
                  "licenseSha256": hashlib.sha256(text).hexdigest()})


def process_group(entries, cache_dir, out_dir, license_dir, pin, fetch=download, limits=LIMITS):
    for entry in entries:
        validate_entry(entry)
    archive, archive_sha = get_archive(entries, cache_dir, pin, fetch, limits)
    for entry in entries:
        process_entry(entry, archive, archive_sha, out_dir, license_dir, limits)


def list_archive(entry, cache_dir, limits=LIMITS):
    """The TTF and text entries of the archive (for choosing the manifest entries before the pin)."""
    validate_entry(entry)
    folder = cache_dir / archive_folder(entry)
    folder.mkdir(parents=True, exist_ok=True)
    archive = folder / "archive.zip"
    if archive.exists():
        archive.unlink()
    download(entry["download"], archive, limits)
    try:
        zf = zipfile.ZipFile(archive)
    except (zipfile.BadZipFile, OSError):
        raise FetchError("the archive is not a valid zip file")
    with zf:
        names = sorted((i.filename, i.file_size) for i in zf.infolist()
                       if i.filename.lower().endswith((".ttf", ".txt")) and not i.filename.startswith("__MACOSX/"))
    print("%s  sha256 %s" % (entry["download"].rsplit("/", 1)[1], ft.sha256_file(archive)))
    for name, size in names:
        print("  %8d  %s" % (size, name))


# ---------------------------------------------------------------------------------------------
# Selftest (no network)
# ---------------------------------------------------------------------------------------------

def _fake_ttf(seed, size=2000):
    return b"\x00\x01\x00\x00" + hashlib.sha256(seed.encode()).digest() * (size // 32)


def _ofl(extra=""):
    return ("Copyright 2020 The Probe Project Authors (https://example.org)%s\n\n"
            "-----------------------------------------------------------\n"
            "SIL OPEN FONT LICENSE Version 1.1 - 26 February 2007\n"
            "-----------------------------------------------------------\n" % extra).encode("utf-8")


def selftest(cache):
    cache.mkdir(parents=True, exist_ok=True)
    base = Path(tempfile.mkdtemp(prefix="selftest_", dir=cache))
    failures = []
    ttf_name, ofl_name = "Probe-1.0/ttf/Probe-Medium.ttf", "Probe-1.0/OFL.txt"
    good_ttf, good_ofl = _fake_ttf("probe"), _ofl()

    def expect_error(label, call):
        try:
            call()
        except FetchError:
            return
        except Exception as err:  # a crash is not a clean rejection
            failures.append("%s: unexpected %s" % (label, type(err).__name__))
            return
        failures.append("%s: not rejected" % label)

    def make_zip(name, members, symlink=None):
        path = base / (name + ".zip")
        ft._make_zip(path, members, symlink)
        return path

    def entry_for(archive, **changes):
        entry = {"asset": "Probe-Medium", "family": "Probe", "weight": 500, "license": LICENSE,
                 "copyright": "Copyright 2020 The Probe Project Authors",
                 "url": "https://github.com/probe/probe/releases/tag/1.0",
                 "download": "https://github.com/probe/probe/releases/download/1.0/Probe-1.0.zip",
                 "downloadSha256": ft.sha256_file(archive), "entry": ttf_name, "file": "Probe-Medium.ttf",
                 "sha256": "", "bytes": 0, "licenseEntry": ofl_name, "licenseFile": "Probe-OFL.txt",
                 "licenseSha256": ""}
        entry.update(changes)
        return entry

    def local_fetch(source):
        def fetch(url, dest, limits):
            shutil.copyfile(source, dest)
        return fetch

    def run(archive, entry, name, pin=False, limits=LIMITS):
        process_group([entry], base / ("c_" + name), base / ("out_" + name), base / ("lic_" + name),
                      pin, local_fetch(archive), limits)

    # 1. a clean archive: both files byte-identical to the archive members, hashes recorded, rerun stable
    archive = make_zip("good", [(ttf_name, good_ttf), (ofl_name, good_ofl), ("Probe-1.0/ttf/Probe-Bold.ttf", b"x")])
    entry = entry_for(archive)
    out, lic = base / "out_good", base / "lic_good"
    run(archive, entry, "good")
    if (out / "Probe-Medium.ttf").read_bytes() != good_ttf or (lic / "Probe-OFL.txt").read_bytes() != good_ofl:
        failures.append("good archive: output differs from the archive members")
    if (entry["sha256"] != hashlib.sha256(good_ttf).hexdigest() or entry["bytes"] != len(good_ttf)
            or entry["licenseSha256"] != hashlib.sha256(good_ofl).hexdigest()):
        failures.append("good archive: manifest values wrong")
    run(archive, entry, "good")
    if (out / "Probe-Medium.ttf").read_bytes() != good_ttf:
        failures.append("good archive: second run differs")

    # 2. an empty pin is an error without --pin and filled with it
    expect_error("no pin", lambda: run(archive, entry_for(archive, downloadSha256=""), "nopin"))
    pinned = entry_for(archive, downloadSha256="")
    run(archive, pinned, "pin", pin=True)
    if pinned["downloadSha256"] != ft.sha256_file(archive):
        failures.append("--pin: hash not recorded")

    # 3. wrong archive hash, wrong font hash (font pin of the manifest)
    expect_error("wrong archive hash", lambda: run(archive, entry_for(archive, downloadSha256="0" * 64), "badhash"))
    expect_error("wrong font hash", lambda: run(archive, entry_for(archive, sha256="0" * 64), "badfont"))
    badpin = base / "out_badhash" / "Probe-Medium.ttf"
    if badpin.exists():
        failures.append("wrong archive hash: a file was written")

    # 4. unsafe archive members (zip slip, absolute, backslash, drive, link)
    for label, name in (("zip slip", "../evil.ttf"), ("nested zip slip", "a/../../evil.ttf"),
                        ("absolute", "/evil.ttf"), ("backslash", "..\\evil.ttf"), ("drive", "C:evil.ttf")):
        bad = make_zip("bad_" + label.replace(" ", "_"), [(ttf_name, good_ttf), (ofl_name, good_ofl), (name, b"x")])
        expect_error(label, lambda bad=bad: read_entry(bad, ttf_name))
    link = make_zip("link", [(ttf_name, good_ttf)], symlink="Probe-1.0/ttf/Link.ttf")
    expect_error("symlink", lambda: read_entry(link, ttf_name))

    # 5. entry missing, duplicated, too big, bomb, too many entries, not a zip
    expect_error("missing entry", lambda: read_entry(archive, "Other/Other.ttf"))
    with warnings.catch_warnings():
        warnings.simplefilter("ignore", UserWarning)  # zipfile warns about the duplicate on purpose
        dup = make_zip("dup", [(ttf_name, good_ttf), (ttf_name, good_ttf)])
    expect_error("duplicate entry", lambda: read_entry(dup, ttf_name))
    expect_error("oversize entry", lambda: read_entry(archive, ttf_name, LIMITS._replace(entry_bytes=100)))
    bomb = make_zip("bomb", [(ttf_name, b"\x00\x01\x00\x00" + b"\0" * (1024 * 1024))])
    expect_error("compression bomb", lambda: read_entry(bomb, ttf_name))
    expect_error("total size", lambda: read_entry(archive, ttf_name, LIMITS._replace(total_bytes=100)))
    many = make_zip("many", [(ttf_name, good_ttf)] + [("f%d.txt" % i, b"x") for i in range(5)])
    expect_error("too many entries", lambda: read_entry(many, ttf_name, LIMITS._replace(archive_entries=3)))
    notzip = base / "notzip.zip"
    notzip.write_bytes(b"this is not a zip file")
    expect_error("not a zip", lambda: read_entry(notzip, ttf_name))

    # 6. payload checks: not a font, too large for the repository, licence is not OFL 1.1 or reserves a name
    expect_error("not a TrueType file", lambda: check_ttf(b"<html>not a font</html>"))
    expect_error("font above the budget", lambda: check_ttf(good_ttf, LIMITS._replace(file_bytes=100)))
    expect_error("licence is another text", lambda: check_license_text(b"MIT License\n\nPermission is hereby granted"))
    expect_error("licence with a reserved font name",
                 lambda: check_license_text(_ofl(' with Reserved Font Name "Probe"')))
    expect_error("licence above the budget", lambda: check_license_text(good_ofl, LIMITS._replace(license_bytes=100)))
    for tag, label, ttf, ofl in (("png", "archive with a PNG as font", b"PNG-not-a-font" + b"x" * 64, good_ofl),
                                 ("lic", "archive with a foreign licence", good_ttf, b"All rights reserved.")):
        bad = make_zip("payload_" + tag, [(ttf_name, ttf), (ofl_name, ofl)])
        expect_error(label, lambda bad=bad, tag=tag: run(bad, entry_for(bad), "payload_" + tag))
        if list((base / ("out_payload_" + tag)).glob("*")) or list((base / ("lic_payload_" + tag)).glob("*")):
            failures.append("%s: a file was written" % label)

    # 7. hosts and schemes
    asset_host = "https://release-assets.githubusercontent.com/github-production-release-asset/1/a?x=1"
    for label, url, hop in (("http", "http://github.com/a/b/releases/download/1/a.zip", 0),
                            ("foreign host", "https://example.com/a.zip", 0),
                            ("look-alike host", "https://github.com.evil.example/a.zip", 0),
                            ("user info", "https://github.com@evil.example/a.zip", 0),
                            ("port", "https://github.com:8443/a.zip", 0),
                            ("texture host no longer allowed", "https://ambientcg.com/get?file=a.zip", 0),
                            ("asset host as start", asset_host, 0),
                            ("asset host wrong path", "https://release-assets.githubusercontent.com/other/a.zip", 1),
                            ("asset host dot-dot", "https://release-assets.githubusercontent.com/github-production-release-asset/../x", 1),
                            ("redirect to http", "http://release-assets.githubusercontent.com/github-production-release-asset/a", 1),
                            ("port not a number", "https://github.com:abc/x", 0),
                            ("broken IPv6 address", "https://[::1/x", 1)):
        expect_error(label, lambda url=url, hop=hop: ft.check_url(url, hop))
    try:
        ft.check_url("https://github.com/a/b/releases/download/1/a.zip", 0)
        ft.check_url(asset_host, 1)
    except FetchError as err:
        failures.append("allowed host rejected: %s" % err)

    # 8. a hostile redirect through download() itself is a clean refusal and writes nothing
    class _RedirectingOpener:
        def __init__(self, location):
            self.location = location

        def open(self, request, timeout=None):
            raise urllib.error.HTTPError(request.full_url, 302, "Found", {"Location": self.location}, None)

    build_opener = urllib.request.build_opener
    try:
        for label, location in (("redirect to a foreign host", "https://example.com/a.zip"),
                                ("redirect with a bad port", "https://github.com:abc/x"),
                                ("redirect with a broken IPv6 address", "https://[::1/x")):
            urllib.request.build_opener = lambda *handlers, location=location: _RedirectingOpener(location)
            dest = base / "redirect.zip"
            expect_error(label, lambda dest=dest: download("https://github.com/a/b/releases/download/1/a.zip", dest))
            if dest.exists():
                failures.append("%s: a file was written" % label)
    finally:
        urllib.request.build_opener = build_opener

    # 9. manifest entries: foreign host, other licence, odd names, no pin shared between archives
    expect_error("entry with foreign download host", lambda: validate_entry(
        entry_for(archive, download="https://example.com/Probe-1.0.zip")))
    expect_error("entry with a texture host", lambda: validate_entry(
        entry_for(archive, download="https://ambientcg.com/get?file=Probe_1K-JPG.zip")))
    expect_error("entry with other licence", lambda: validate_entry(entry_for(archive, license="CC0-1.0")))
    expect_error("entry with odd file name", lambda: validate_entry(entry_for(archive, file="../x.ttf")))
    expect_error("entry with odd entry name", lambda: validate_entry(entry_for(archive, entry="../x.ttf")))
    expect_error("entry with odd licence file", lambda: validate_entry(entry_for(archive, licenseFile="../OFL.txt")))
    expect_error("entry with odd licence entry", lambda: validate_entry(entry_for(archive, licenseEntry="a/../x.txt")))
    expect_error("entry that is incomplete", lambda: validate_entry({"asset": "Probe-Medium"}))
    expect_error("one archive, two pins", lambda: get_archive(
        [entry_for(archive), entry_for(archive, asset="Probe-Bold", downloadSha256="1" * 64)],
        base / "c_pins", False, local_fetch(archive)))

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
    parser = argparse.ArgumentParser(description="Fetch the OFL fonts and licence texts of the manifest.")
    parser.add_argument("--manifest", type=Path, help="resources/fonts/manifest.json (read and updated)")
    parser.add_argument("--cache", type=Path, help="folder for the downloaded archives (outside the repository)")
    parser.add_argument("--out", type=Path, help="folder for the TTF files (resources/fonts)")
    parser.add_argument("--license-out", type=Path, help="folder for the OFL texts (packaging/licenses)")
    parser.add_argument("--pin", action="store_true", help="record downloadSha256 where it is still empty")
    parser.add_argument("--list", action="store_true", help="download and list the TTF and text entries of each archive")
    parser.add_argument("--only", action="append", default=[], metavar="ASSET", help="only this asset (repeatable)")
    parser.add_argument("--selftest", action="store_true", help="run the checks with synthetic archives, no network")
    args = parser.parse_args(argv)
    try:
        if args.selftest:
            return selftest(args.cache or Path(tempfile.mkdtemp(prefix="font_selftest_")))
        if not (args.manifest and args.cache and (args.list or (args.out and args.license_out))):
            parser.error("--manifest, --cache, --out and --license-out are required (--list needs the first two)")
        manifest = load_manifest(args.manifest)
        wanted = [e for e in manifest["fonts"] if not args.only or e.get("asset") in args.only]
        missing = set(args.only) - {e.get("asset") for e in wanted}
        if missing:
            raise FetchError("not in the manifest: " + ", ".join(sorted(missing)))
        groups = {}
        for entry in sorted(wanted, key=lambda e: e.get("asset", "")):
            groups.setdefault(entry.get("download", ""), []).append(entry)
        failed = 0
        for download_url, entries in groups.items():
            try:
                if args.list:
                    list_archive(entries[0], args.cache)
                    continue
                process_group(entries, args.cache, args.out, args.license_out, args.pin)
                for entry in entries:
                    print("ok     %s  %d bytes" % (entry["asset"], entry["bytes"]))
            except FetchError as err:
                failed += 1
                print("FAILED %s: %s" % (", ".join(e.get("asset", "?") for e in entries), err))
        if not args.list:
            write_manifest(args.manifest, manifest)
        return 1 if failed else 0
    except FetchError as err:
        print("error: %s" % err)
        return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

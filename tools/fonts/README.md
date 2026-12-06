# Fonts (SIL OFL 1.1)

`resources/fonts/*.ttf` are the four fonts the editor embeds into the Standalone app, VST3 and AU (not into the
CLI): Space Grotesk Medium (500) and Bold (700) for the brand and headings, JetBrains Mono Regular (400) and
Medium (500) for values. They are the upstream files, unchanged (no subsetting, no conversion). Both families are
licensed under the SIL Open Font License 1.1 without a Reserved Font Name; the texts are
`packaging/licenses/SpaceGrotesk-OFL.txt` and `packaging/licenses/JetBrainsMono-OFL.txt` (byte-equal to the `OFL.txt`
of the release archives, shipped in every package, listed in `packaging/THIRD_PARTY.txt`). This is not legal advice.

Space Grotesk 2.0.0 ships static files for Light, Regular, Medium and Bold only, so the heavier weight is Bold (700).

## Files

- `fetch_fonts.py`: downloads, verifies and unpacks the fonts, updates `resources/fonts/manifest.json`.
  It loads the download, hash and zip code of `tools/textures/fetch_textures.py`.
- `packaging/check_fonts.cmake` (ctest `packaging/fonts`): every TTF is in the manifest and vice versa, hashes and sizes
  (each at most 512 KiB, together at most 1 MiB), TrueType signature, licence text present and OFL 1.1, `binary`
  attribute set. `packaging/check_packaging.cmake` runs it too.

## What the fetch script does

1. Accepts only HTTPS addresses on `github.com` (the release pages). A release asset answers with a redirect to
   `release-assets.githubusercontent.com`; that host is accepted as a redirect target only, below
   `/github-production-release-asset/`. Every hop is checked, at most 3 hops, 60 s timeout, at most 16 MB per archive.
2. Compares the SHA-256 of the archive with `downloadSha256` (trust on first use: `--pin` fills an empty pin, later
   runs fail on any difference). Entries of one archive share one pin and one download.
3. Opens the archive in its own cache folder (`<cache>/<archive name>/`), rejects `..`, absolute paths, `\`, drive
   letters, links and encrypted members, reads exactly the TTF and the `OFL.txt` entry into memory (at most 2 MB
   each, ratio at most 100, at most 256 entries). Nothing is extracted to disk.
4. Checks the TTF signature and size, the licence text (contains "SIL OPEN FONT LICENSE Version 1.1", no Reserved
   Font Name in the copyright notice) and the font hash of the manifest; writes the bytes unchanged.

## Commands (isolated interpreter, cache outside the repository)

```
python -I tools/fonts/fetch_fonts.py --manifest resources/fonts/manifest.json --cache <cache>/dl --list
python -I tools/fonts/fetch_fonts.py --manifest resources/fonts/manifest.json --cache <cache>/dl \
       --out resources/fonts --license-out packaging/licenses [--pin] [--only <asset>]
python -I tools/fonts/fetch_fonts.py --selftest --cache <cache>/selftest      # prints "SELFTEST ok"
```

`--list` shows the TTF and text entries of each archive (to choose the manifest entries before the first pin).
The self-test uses synthetic archives and needs no network: good archive, missing or wrong pin, wrong font hash,
zip slip (relative, nested, absolute, backslash, drive), link, missing or duplicate entry, oversize, compression
bomb, too many entries, not a zip, not a font, foreign licence, reserved font name, foreign hosts, redirects.

## Update a font

Change `download`, `entry` and the version in the manifest, empty `downloadSha256`, `sha256`, `licenseSha256`, run
with `--pin`, compare the hash with the one published by the project, update `packaging/THIRD_PARTY.txt`.

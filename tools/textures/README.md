# Textures (CC0 colour maps)

`resources/textures/*.jpg` are the 1K colour maps the viewport shows on walls, floors and ceilings.
They are embedded into the Standalone app, VST3 and AU (not into the CLI). Every file is listed in
`resources/textures/manifest.json` with its source, licence and hashes.

All textures come from [ambientCG](https://ambientcg.com) (CC0 1.0, <https://docs.ambientcg.com/license/>).
Poly Haven (CC0) is accepted by the script as well, but no asset uses it yet. This is not legal advice.

## Files

- `fetch_textures.py`: downloads, verifies and re-encodes the maps, updates the manifest.
- `export_height.py`: writes the displacement and OpenGL normal map of each pinned archive as 16-bit PGM / 8-bit PPM
  for the Q10 report (see below); the files are never committed.
- `make_contact_sheet.py`: review image of all maps with the material IDs that use them (never committed).
- `packaging/check_textures.cmake` (ctest `packaging/textures`): manifest, licence, hashes, sizes, material coverage.

## What the fetch script does

1. Accepts only HTTPS addresses on `ambientcg.com`, `dl.polyhaven.org` and `api.polyhaven.com`. ambientCG
   answers its download links with a redirect to `acg-download.struffelproductions.com`; that host is accepted
   as a redirect target only, and only below `/file/ambientCG-Web/download/`. Every redirect hop is checked,
   at most 3 hops, 60 s timeout, at most 50 MB per archive, no project data in the request.
2. Compares the SHA-256 of the archive with `downloadSha256`. ambientCG publishes no checksums, so the pin
   means "trust on first use": `--pin` fills an empty pin on the first run, later runs fail on any difference.
3. Opens the archive in its own cache folder (`<cache>/<asset>/`), rejects `..`, absolute paths, `\`, drive
   letters, links and encrypted members, reads exactly one entry (`*_Color.jpg`) into memory (at most 32 MB
   uncompressed, compression ratio at most 100, at most 64 entries). Nothing is extracted to disk.
4. Decodes with Pillow (`MAX_IMAGE_PIXELS` 4096 x 4096, `verify()`, reopen), converts to RGB, scales to
   1024 x 1024 (LANCZOS) and writes a JPEG without EXIF/ICC at quality 85 (down to 75 if above 512 KiB).
5. Writes `file`, `sha256`, `bytes`, `width`, `height` into the manifest. A failing asset is not taken over;
   the others continue and the exit code is 1.

Limits for the whole set: each file at most 512 KiB, all together at most 8 MiB (checked by `check_textures`).

## Run

Use the isolated interpreter, a cache folder outside the repository and the build gate (plan 8.6):

```
python -I tools/textures/fetch_textures.py --manifest resources/textures/manifest.json \
    --cache <cache-dir>/dl --out resources/textures [--pin] [--only <asset>] [--from-materials core/resources/materials]
python -I tools/textures/fetch_textures.py --selftest --cache <cache-dir>/selftest     # no network, "SELFTEST ok"
python -I tools/textures/make_contact_sheet.py --manifest resources/textures/manifest.json \
    --textures resources/textures --materials core/resources/materials --out <dir>/texturen.png
cmake -P packaging/check_textures.cmake
```

- `--from-materials DIR` adds manifest entries (empty hashes) for textures that `DIR/*.json` reference and the
  manifest does not know yet. ambientCG only; the entry name is `<Asset>_1K-JPG_Color.jpg`.
- Second run without `--pin` and with an empty cache re-downloads and must give byte-identical JPEG files
  (Pillow version is part of that: re-encoding with another major version can change the bytes and hashes).

## Adding or replacing a texture

1. Set `texture` in the material JSON (source, asset, licence `CC0-1.0`, url, `tileSizeM`).
2. Run the fetch script with `--from-materials ... --pin --only <asset>`.
3. Run `check_textures.cmake` and the contact sheet, look at the image, commit JPG and manifest together.
4. To drop a texture: remove its entry from `manifest.json` and delete its JPG (the script never deletes),
   after no material references it any more.
5. If an asset is gone or its archive hash changed: do not take it over; check the new file by eye and pin again on purpose.

## Q10 report: scattering from the height and normal maps (P4-08)

```
python -I tools/textures/export_height.py --manifest resources/textures/manifest.json     --cache <cache-dir>/dl --out <dir>/q10 [--only <asset>]
python -I tools/textures/export_height.py --selftest --cache <cache-dir>/selftest     # no network, "SELFTEST ok"
NOWAVE_Q10_DIR=<dir>/q10 NOWAVE_Q10_OUT=<dir>/table.txt nowave_tests_material "[.q10]"
```

The script uses the same cache folders, pins and checks as `fetch_textures.py` (it imports it) and reads the members
`<Asset>_1K-JPG_Displacement.jpg` and `<Asset>_1K-JPG_NormalGL.jpg` of the pinned archive in memory. A hash that
differs from the pin stops the asset. The hidden test (`tests/core/material/Q10ReportTest.cpp`) feeds the maps to
`estimateFromPbr` with the tile size of each material JSON and prints the table. Results: `docs/release-1-0/phase-4-q10.md`.

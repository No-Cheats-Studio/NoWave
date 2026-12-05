#!/usr/bin/env python3
"""Contact sheet of all colour maps with the asset name and the material IDs that use each one.

  python -I tools/textures/make_contact_sheet.py --manifest resources/textures/manifest.json \
      --textures resources/textures --materials core/resources/materials --out texturen.png

The sheet is a review aid (phase-4 plan P4-03a/P4-03b) and is never committed.
"""

import argparse
import json
import sys
from pathlib import Path

TILE = 256
LABEL_H = 44
PAD = 8
COLUMNS = 5


def materials_by_asset(materials_dir):
    result = {}
    for path in sorted(materials_dir.glob("*.json")):
        data = json.loads(path.read_text(encoding="utf-8"))
        ref = data.get("texture")
        if ref:
            result.setdefault(ref["asset"], []).append(data.get("id", path.stem))
    return result


def main(argv):
    from PIL import Image, ImageDraw, ImageFont
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--textures", type=Path, required=True)
    parser.add_argument("--materials", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args(argv)

    entries = json.loads(args.manifest.read_text(encoding="utf-8"))["textures"]
    users = materials_by_asset(args.materials)
    rows = (len(entries) + COLUMNS - 1) // COLUMNS
    cell_w, cell_h = TILE + PAD, TILE + LABEL_H + PAD
    sheet = Image.new("RGB", (COLUMNS * cell_w + PAD, rows * cell_h + PAD), (17, 20, 26))
    draw = ImageDraw.Draw(sheet)
    font = ImageFont.load_default(size=13)
    for index, entry in enumerate(sorted(entries, key=lambda e: e["asset"])):
        x = PAD + (index % COLUMNS) * cell_w
        y = PAD + (index // COLUMNS) * cell_h
        with Image.open(args.textures / entry["file"]) as image:
            sheet.paste(image.convert("RGB").resize((TILE, TILE), Image.LANCZOS), (x, y))
        ids = ", ".join(users.get(entry["asset"], ["(unused)"]))
        draw.text((x, y + TILE + 4), entry["asset"], fill=(230, 230, 230), font=font)
        draw.text((x, y + TILE + 22), ids[:44], fill=(124, 154, 214), font=font)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(args.out)
    print("wrote %s (%d textures)" % (args.out.name, len(entries)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

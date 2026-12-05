"""Contact sheet of all viewport models without GL (phase-4 P4-06b).

Software rasteriser (numpy + Pillow): orthographic view from the front left above, z-buffer,
Lambert shading from the vertex normals, flat part tints. Input is the text dump of the hidden
test "[.modelsheet]" (tests/viewport/ModelSheetDump.cpp):

  NOWAVE_MODEL_DUMP=<dump.txt> nowave_tests_viewport "[.modelsheet]"
  python -I model_sheet.py <dump.txt> <catalog.json> <out.png> [title] [yaw_deg] [pitch_deg]

<catalog.json> is core/resources/furniture/catalog.json; it gives the size of every item (the hull
of a placement: half size = max(|offset| + size / 2), height = max(offset.y + size.y)), so a
furniture model is drawn at the size of its stand-in. A white tint (1, 1, 1, 1) is the group
colour of the renderer; the sheet shows it in the colour of source group 0 and receivers.
"""

import json
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

CELL = 330
SS = 2  # supersampling
COLUMNS = 6
BACKGROUND = (23, 28, 36)
CELL_FILL = (30, 37, 48)
FLOOR_FILL = (44, 53, 69)
GROUP_COLOUR = (0.22, 0.74, 0.97)  # accent sky (src/ui/Palette.h): stand-in for the group colour
RECEIVER_COLOUR = (0.65, 0.55, 0.98)  # accent violet


def read_dump(path):
    models = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            parts = line.split()
            if parts[0] == "M":
                models.append({"key": parts[1], "kind": parts[2], "tri": int(parts[3]), "v": []})
            else:
                models[-1]["v"].append([float(x) for x in parts])
    for m in models:
        m["v"] = np.array(m["v"], dtype=np.float64).reshape(-1, 10)
        assert len(m["v"]) == 3 * m["tri"], m["key"]
    return models


def item_sizes(path):
    with open(path, encoding="utf-8") as f:
        items = json.load(f)["items"]
    sizes = {}
    for item in items:
        hx = max(abs(p["offset"][0]) + 0.5 * p["size"][0] for p in item["parts"])
        hz = max(abs(p["offset"][2]) + 0.5 * p["size"][2] for p in item["parts"])
        h = max(p["offset"][1] + p["size"][1] for p in item["parts"])
        sizes[item["key"]] = (2 * hx, h, 2 * hz)
    return sizes


def look(yaw_deg, pitch_deg):
    a, b = np.radians(yaw_deg), np.radians(pitch_deg)
    eye = np.array([-np.sin(a) * np.cos(b), np.sin(b), -np.cos(a) * np.cos(b)])
    fwd = -eye
    right = np.cross(fwd, [0.0, 1.0, 0.0])
    right /= np.linalg.norm(right)
    up = np.cross(right, fwd)
    return eye, fwd, right, up


def render(verts, size_px, floor_rect, yaw=35.0, pitch=24.0):
    """Returns an RGB float image (size_px x size_px x 3) and a coverage mask."""
    eye, fwd, right, up = look(yaw, pitch)
    pos = verts[:, 0:3]
    nrm = verts[:, 3:6]
    col = verts[:, 6:9]
    lo, hi = pos.min(axis=0), pos.max(axis=0)
    centre = 0.5 * (lo + hi)
    p = pos - centre
    sx, sy, depth = p @ right, p @ up, p @ fwd
    corners = np.array([[x, 0.0, z] for x in (floor_rect[0], floor_rect[1]) for z in (floor_rect[2], floor_rect[3])])
    c = corners - centre
    extent = max(np.abs(sx).max(), np.abs(sy).max(), np.abs(c @ right).max(), np.abs(c @ up).max())
    scale = 0.5 * size_px * 0.86 / extent
    X = size_px / 2 + sx * scale
    Y = size_px / 2 - sy * scale
    light = eye + right * -0.55 + up * 0.7
    light /= np.linalg.norm(light)

    img = np.zeros((size_px, size_px, 3))
    zbuf = np.full((size_px, size_px), np.inf)
    cover = np.zeros((size_px, size_px), dtype=bool)
    for t in range(0, len(verts), 3):
        i0, i1, i2 = t, t + 1, t + 2
        geo = np.cross(pos[i1] - pos[i0], pos[i2] - pos[i0])
        if np.dot(geo, fwd) >= 0:  # faces away from the camera
            continue
        x0, y0, x1, y1, x2, y2 = X[i0], Y[i0], X[i1], Y[i1], X[i2], Y[i2]
        den = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2)
        if abs(den) < 1e-9:
            continue
        minx = max(int(np.floor(min(x0, x1, x2))), 0)
        maxx = min(int(np.ceil(max(x0, x1, x2))), size_px - 1)
        miny = max(int(np.floor(min(y0, y1, y2))), 0)
        maxy = min(int(np.ceil(max(y0, y1, y2))), size_px - 1)
        if minx > maxx or miny > maxy:
            continue
        gx, gy = np.meshgrid(np.arange(minx, maxx + 1) + 0.5, np.arange(miny, maxy + 1) + 0.5)
        w0 = ((y1 - y2) * (gx - x2) + (x2 - x1) * (gy - y2)) / den
        w1 = ((y2 - y0) * (gx - x2) + (x0 - x2) * (gy - y2)) / den
        w2 = 1.0 - w0 - w1
        inside = (w0 >= -1e-6) & (w1 >= -1e-6) & (w2 >= -1e-6)
        if not inside.any():
            continue
        z = w0 * depth[i0] + w1 * depth[i1] + w2 * depth[i2]
        sub = zbuf[miny : maxy + 1, minx : maxx + 1]
        visible = inside & (z < sub)
        if not visible.any():
            continue
        n = w0[..., None] * nrm[i0] + w1[..., None] * nrm[i1] + w2[..., None] * nrm[i2]
        n /= np.linalg.norm(n, axis=-1, keepdims=True) + 1e-12
        lam = np.clip(n @ light, 0.0, 1.0)
        shade = 0.34 + 0.66 * lam
        base = col[i0]
        shaded = base[None, None, :] * shade[..., None]
        region = img[miny : maxy + 1, minx : maxx + 1]
        region[visible] = shaded[visible]
        sub[visible] = z[visible]
        cover[miny : maxy + 1, minx : maxx + 1] |= visible
    # Floor footprint under the model (drawn first in the final image through the caller).
    floor_poly = [(size_px / 2 + (cc @ right) * scale, size_px / 2 - (cc @ up) * scale) for cc in c[[0, 1, 3, 2]]]
    return img, cover, floor_poly


def main():
    if len(sys.argv) < 4:
        sys.exit("usage: model_sheet.py <dump.txt> <catalog.json> <out.png> [title] [yaw_deg] [pitch_deg]")
    dump, catalog, out = sys.argv[1:4]
    title = sys.argv[4] if len(sys.argv) > 4 else ""
    yaw = float(sys.argv[5]) if len(sys.argv) > 5 else 35.0  # 0 = from the front (-z), positive = from the left
    pitch = float(sys.argv[6]) if len(sys.argv) > 6 else 24.0
    models = read_dump(dump)
    sizes = item_sizes(catalog)
    try:
        font = ImageFont.truetype("segoeui.ttf", 15)
        small = ImageFont.truetype("segoeui.ttf", 12)
        big = ImageFont.truetype("segoeuib.ttf", 20)
    except OSError:
        font = small = big = ImageFont.load_default()

    furniture = [m for m in models if m["kind"] == "hull"]
    emitters = [m for m in models if m["kind"] == "world"]
    rows = -(-len(furniture) // COLUMNS) + -(-len(emitters) // COLUMNS)
    header = 52
    sheet = Image.new("RGB", (COLUMNS * CELL, header + rows * CELL), BACKGROUND)
    draw = ImageDraw.Draw(sheet)
    draw.text((16, 12), title or "NoWave models", font=big, fill=(226, 232, 240))

    cells = [(m, True) for m in furniture]
    while len(cells) % COLUMNS:
        cells.append((None, True))
    cells += [(m, False) for m in emitters]
    total_tris = 0
    for index, (m, is_furniture) in enumerate(cells):
        cx, cy = (index % COLUMNS) * CELL, header + (index // COLUMNS) * CELL
        if m is None:
            continue
        v = m["v"].copy()
        if is_furniture:
            w, h, d = sizes[m["key"]]
            v[:, 0] *= w
            v[:, 1] *= h
            v[:, 2] *= d
            # Normals of a non-uniformly scaled shape: inverse transpose.
            v[:, 3] /= w
            v[:, 4] /= h
            v[:, 5] /= d
            n = np.linalg.norm(v[:, 3:6], axis=1, keepdims=True)
            v[:, 3:6] /= n
            floor_rect = (-w / 2, w / 2, -d / 2, d / 2)
            dims = f"{w:.2f} x {h:.2f} x {d:.2f} m (w x h x d)"
        else:
            lo, hi = v[:, 0:3].min(axis=0), v[:, 0:3].max(axis=0)
            floor_rect = (lo[0], hi[0], lo[2], hi[2])
            dims = f"{hi[0] - lo[0]:.2f} x {hi[1] - lo[1]:.2f} x {hi[2] - lo[2]:.2f} m"
        pad = 0.12 * max(floor_rect[1] - floor_rect[0], floor_rect[3] - floor_rect[2])  # ground slab around the foot
        floor_rect = (floor_rect[0] - pad, floor_rect[1] + pad, floor_rect[2] - pad, floor_rect[3] + pad)
        white = (v[:, 6] > 0.999) & (v[:, 7] > 0.999) & (v[:, 8] > 0.999)
        v[white, 6:9] = RECEIVER_COLOUR if m["key"] in ("emitter:mic-on-stand", "emitter:dummy-head", "emitter:mic-pair") else GROUP_COLOUR
        img, cover, floor_poly = render(v, CELL * SS, floor_rect, yaw, pitch)
        cell_img = Image.new("RGB", (CELL * SS, CELL * SS), CELL_FILL)
        ImageDraw.Draw(cell_img).polygon(floor_poly, fill=FLOOR_FILL)
        model_img = Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8))
        cell_img.paste(model_img, mask=Image.fromarray((cover * 255).astype(np.uint8)))
        cell_img = cell_img.resize((CELL, CELL), Image.LANCZOS)
        sheet.paste(cell_img, (cx, cy))
        draw.rectangle([cx, cy, cx + CELL - 1, cy + CELL - 1], outline=BACKGROUND)
        draw.text((cx + 10, cy + 8), m["key"].replace("emitter:", ""), font=font, fill=(226, 232, 240))
        draw.text((cx + 10, cy + CELL - 22), f"{dims}   {m['tri']} tri", font=small, fill=(148, 163, 184))
        total_tris += m["tri"]
    sheet.save(out)
    print(f"{len(models)} models, {total_tris} triangles, {out}")


if __name__ == "__main__":
    main()

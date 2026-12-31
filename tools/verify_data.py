"""Validate the generated Ironroad map data (offline, stdlib only)."""
import math
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "data"
WORLD_W = 8192.0
WORLD_H = 3616.0


def fail(msg):
    print("FAIL:", msg)
    return 1


def main():
    pos = DATA / "positions.txt"
    heights = DATA / "heights.bin"
    if not pos.is_file():
        return fail("data/positions.txt missing (run tools/gen_positions.py)")
    if not heights.is_file():
        return fail("data/heights.bin missing (run tools/gen_positions.py)")

    lines = pos.read_text(encoding="utf-8").splitlines()
    if not lines or not lines[0].startswith("IRONROAD-POSITIONS"):
        return fail("positions.txt header")
    rows = []
    for line in lines:
        if not line or line[0] == "#":
            continue
        parts = line.split("\t")
        if len(parts) < 6:
            continue
        rows.append((int(parts[0]), parts[1], parts[2], float(parts[3]), float(parts[4]),
                     float(parts[5]), parts[6] if len(parts) > 6 else ""))
    if len(rows) < 600:
        return fail(f"only {len(rows)} states")
    ids = [r[0] for r in rows]
    keys = [r[1] for r in rows]
    if len(set(ids)) != len(ids):
        return fail("duplicate state ids")
    if len(set(keys)) != len(keys):
        return fail("duplicate state keys")
    for rid, key, name, x, y, z, city in rows:
        if not key.startswith("STATE_"):
            return fail(f"unexpected key {key}")
        if not (0.0 <= x <= WORLD_W and 0.0 <= z <= WORLD_H):
            return fail(f"{key} outside world bounds ({x},{z})")
        if not (0.0 <= y <= 65535.0):
            return fail(f"{key} bad height {y}")
        if not name:
            return fail(f"{key} has no name")

    raw = heights.read_bytes()
    magic, version, w, h = struct.unpack_from("<IIII", raw, 0)
    x0, z0, x1, z1 = struct.unpack_from("<ffff", raw, 16)
    if magic != 0x4D485249 or version != 1:
        return fail("heights.bin header")
    if (x0, z0, x1, z1) != (0.0, 0.0, WORLD_W, WORLD_H):
        return fail("heights.bin world bounds")
    if len(raw) != 40 + w * h * 2:
        return fail("heights.bin payload size")
    if w < 256 or h < 128:
        return fail("height field too small")

    prov = DATA / "provinces.bin"
    if not prov.is_file():
        return fail("data/provinces.bin missing (run tools/gen_provinces.py)")
    p = prov.read_bytes()
    pmagic, pver, pn, pe = struct.unpack_from("<IIII", p, 0)
    if pmagic != 0x47505249 or pver != 1:
        return fail("provinces.bin header")
    if len(p) != 16 + pn * 32 + pe * 4:
        return fail("provinces.bin size")
    if pn < 1000 or pe < pn:
        return fail("provinces.bin implausible counts")
    first_edges_ok = True
    land = 0
    for i in range(0, pn, max(1, pn // 1000)):
        off = 16 + i * 32
        color, x, z, hh, first, cnt, tid, flags = struct.unpack_from("<IfffIIII", p, off)
        if not (0 <= x <= WORLD_W and 0 <= z <= WORLD_H):
            return fail(f"province node {i} outside world")
        if flags & 1:
            land += 1
        if first + cnt > pe:
            first_edges_ok = False
    if not first_edges_ok:
        return fail("province edge table out of range")
    if land == 0:
        return fail("province graph has no land nodes")
    if not (DATA / "terrain_names.txt").is_file():
        return fail("terrain_names.txt missing")

    splines_path = DATA / "splines.bin"
    if not splines_path.is_file():
        return fail("data/splines.bin missing (run tools/gen_splines.py)")
    sp = splines_path.read_bytes()
    if len(sp) < 28:
        return fail("splines.bin truncated header")
    smagic, sver, sw, sh, sn, se, sp_pts = struct.unpack_from("<IIffIII", sp, 0)
    if smagic != 0x47535249 or sver != 3:
        return fail("splines.bin header")
    if (sw, sh) != (WORLD_W, WORLD_H):
        return fail("splines.bin world bounds")
    if sn == 0 or se == 0 or sp_pts < se * 2:
        return fail("splines.bin implausible counts")
    link_table_off = 28 + sn * 12 + se * 28 + sp_pts * 8
    if len(sp) < link_table_off + 4:
        return fail("splines.bin truncated payload")
    node_ids = set()
    for i in range(sn):
        rid, nx, nz = struct.unpack_from("<Iff", sp, 28 + i * 12)
        if rid in node_ids:
            return fail(f"splines.bin duplicate node id {rid}")
        node_ids.add(rid)
        if not (math.isfinite(nx) and math.isfinite(nz)
                and -512.0 <= nx <= WORLD_W + 512.0 and -512.0 <= nz <= WORLD_H + 512.0):
            return fail(f"splines.bin node {rid} out of bounds ({nx},{nz})")
    strip_ids = set()
    edges_off = 28 + sn * 12
    for i in range(se):
        sid, u, v_idx, typ, first, cnt, length = struct.unpack_from("<IIIIIIf", sp, edges_off + i * 28)
        if u >= sn or v_idx >= sn or typ > 4 or cnt < 2 or first + cnt > sp_pts:
            return fail(f"splines.bin invalid edge {i}")
        if not math.isfinite(length) or length < 0.0:
            return fail(f"splines.bin non-finite/negative edge length {i}")
        if typ <= 3:
            if sid in strip_ids:
                return fail(f"splines.bin duplicate strip id {sid}")
            strip_ids.add(sid)
    pts_off = edges_off + se * 28
    for i in range(sp_pts):
        px, pz = struct.unpack_from("<ff", sp, pts_off + i * 8)
        if not (math.isfinite(px) and math.isfinite(pz)):
            return fail(f"splines.bin non-finite point {i}")
    nlinks, = struct.unpack_from("<I", sp, link_table_off)
    cursor = link_table_off + 4
    for i in range(nlinks):
        if cursor + 12 > len(sp):
            return fail(f"splines.bin truncated link header {i}")
        _key, ref_count = struct.unpack_from("<QI", sp, cursor)
        cursor += 12
        if ref_count == 0 or cursor + ref_count * 4 > len(sp):
            return fail(f"splines.bin invalid link refs {i}")
        for ref in struct.unpack_from("<" + "I" * ref_count, sp, cursor):
            if ref not in strip_ids:
                return fail(f"splines.bin unknown strip ref {ref} in link {i}")
        cursor += ref_count * 4
    if cursor != len(sp):
        return fail("splines.bin trailing unexpected bytes")

    states_with_city = sum(1 for r in rows if len(r) > 6 and r[6])
    print(f"OK: {len(rows)} states, {len(keys)} unique keys, {states_with_city} with a city colour")
    print(f"OK: x[{min(r[3] for r in rows):.0f}..{max(r[3] for r in rows):.0f}] "
          f"z[{min(r[5] for r in rows):.0f}..{max(r[5] for r in rows):.0f}]")
    print(f"OK: height field {w}x{h}, {len(raw)} bytes")
    print(f"OK: province graph {pn} nodes, {pe} edges, {len(p)} bytes")
    print(f"OK: splines graph {sn} nodes, {se} edges, {sp_pts} points, {nlinks} links, {len(sp)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())

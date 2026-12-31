#!/usr/bin/env python3
"""Package the one-step extract-and-copy Win64 release ZIP and SHA256SUMS.txt."""
from __future__ import annotations

import argparse
import hashlib
import io
import os
from pathlib import Path
import re
import struct
import zipfile

try:
    from make_arrow_colors import STYLES, WIDTHS, asset_text
    from native_gui import TAB_OVERRIDE, localization_files
    from package_runtime import DATA_FILES
except ImportError:
    from tools.make_arrow_colors import STYLES, WIDTHS, asset_text
    from tools.native_gui import TAB_OVERRIDE, localization_files
    from tools.package_runtime import DATA_FILES

ROOT = Path(__file__).resolve().parents[1]
PROXY_MARKER = b"Ironroad freight loader: %s (error=%lu)"
CORE_MARKER = b"=== Ironroad Victoria 3 overlay %04d-%02d-%02d %02d:%02d:%02d pid=%lu ==="
PROFILE_DEFAULT = "1.15.3"
FIXED_ZIP_TIME = (2026, 1, 1, 0, 0, 0)
EXPECTED_RCDATA_IDS = {151, 201, 202, 203, 204, 205, 301, 302, 303, 304}


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _parse_pe64(data: bytes, label: str) -> tuple[int, int, list[tuple[int, int, int, int]]]:
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise ValueError(f"Not a valid PE binary ({label}): missing MZ header")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_off + 24 > len(data) or data[pe_off : pe_off + 4] != b"PE\x00\x00":
        raise ValueError(f"Not a valid PE binary ({label}): missing PE signature")
    machine, num_sections, _, _, _, opt_size, _ = struct.unpack_from("<HHIIIHH", data, pe_off + 4)
    if machine != 0x8664:
        raise ValueError(f"Expected x64 PE machine (0x8664) for {label}, got {machine:#x}")
    opt_off = pe_off + 24
    if opt_off + opt_size > len(data) or opt_size < 112 + 3 * 8:
        raise ValueError(f"Invalid PE32+ optional header ({label})")
    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic != 0x20B:
        raise ValueError(f"Expected PE32+ image (0x20b) for {label}, got {magic:#x}")
    num_dirs = struct.unpack_from("<I", data, opt_off + 108)[0]
    if num_dirs < 3:
        raise ValueError(f"PE32+ image missing resource directory slot ({label})")
    rsrc_rva, rsrc_size = struct.unpack_from("<II", data, opt_off + 112 + 2 * 8)
    sec_off = opt_off + opt_size
    if sec_off + num_sections * 40 > len(data):
        raise ValueError(f"Truncated PE section table ({label})")
    sections = []
    for i in range(num_sections):
        vsize, vaddr, raw_size, raw_ptr = struct.unpack_from("<IIII", data, sec_off + i * 40 + 8)
        sections.append((vsize, vaddr, raw_size, raw_ptr))
    return rsrc_rva, rsrc_size, sections


def _rva_to_off(sections: list[tuple[int, int, int, int]], rva: int, size: int, total: int) -> int:
    for vsize, vaddr, raw_size, raw_ptr in sections:
        span = max(vsize, raw_size)
        if vaddr <= rva and rva - vaddr + size <= raw_size and rva - vaddr + size <= span:
            off = raw_ptr + (rva - vaddr)
            if off + size <= total:
                return off
    raise ValueError(f"RVA {rva:#x} (size {size}) is outside PE raw section bounds")


def extract_rcdata_resources(data: bytes, label: str) -> dict[int, bytes]:
    rsrc_rva, rsrc_size, sections = _parse_pe64(data, label)
    if not rsrc_rva or not rsrc_size:
        raise ValueError(f"Missing PE resource section ({label})")
    base = _rva_to_off(sections, rsrc_rva, rsrc_size, len(data))

    def children(rel: int):
        if rel < 0 or rel + 16 > rsrc_size:
            raise ValueError(f"Corrupt resource directory ({label})")
        named, count = struct.unpack_from("<HH", data, base + rel + 12)
        if rel + 16 + (named + count) * 8 > rsrc_size:
            raise ValueError(f"Truncated resource directory entries ({label})")
        for i in range(named + count):
            identity, ptr = struct.unpack_from("<II", data, base + rel + 16 + i * 8)
            yield identity, ptr

    found: dict[int, bytes] = {}
    for kind, type_ptr in children(0):
        if kind != 10 or not (type_ptr & 0x80000000):
            continue
        for identity, name_ptr in children(type_ptr & 0x7FFFFFFF):
            if identity & 0x80000000 or not (name_ptr & 0x80000000):
                continue
            for _lang, leaf in children(name_ptr & 0x7FFFFFFF):
                if leaf & 0x80000000 or leaf + 16 > rsrc_size:
                    raise ValueError(f"Invalid resource leaf ({label})")
                if identity in found:
                    raise ValueError(f"Ambiguous resource language for RCDATA {identity} ({label})")
                data_rva, size = struct.unpack_from("<II", data, base + leaf)
                off = _rva_to_off(sections, data_rva, size, len(data))
                found[identity] = data[off : off + size]
    return found


def verify_embedded_core(core_bytes: bytes, repo_root: Path, label: str) -> None:
    data = extract_rcdata_resources(core_bytes, label)
    if set(data) != EXPECTED_RCDATA_IDS:
        raise ValueError(f"Unexpected embedded RCDATA IDs ({label}): {sorted(data)}")
    if data[301] != (repo_root / "native/assets/ironroad_logistics.gui").read_bytes():
        raise ValueError("Embedded GUI resource (301) differs from native/assets/ironroad_logistics.gui")
    for identity, expected in enumerate(localization_files().values(), start=302):
        if data[identity] != expected:
            raise ValueError(f"Embedded localization resource ({identity}) differs from native_gui.py")
    if data[304] != TAB_OVERRIDE.encode("utf-8"):
        raise ValueError("Embedded tab override resource (304) differs from native_gui.py")
    with zipfile.ZipFile(io.BytesIO(data[151])) as archive:
        expected_entries = {"gfx/models/military/ironroad_arrows.asset", "gfx/FX/ironroad_building_flow.shader"}
        if set(archive.namelist()) != expected_entries:
            raise ValueError(f"Unexpected embedded asset archive entries: {sorted(archive.namelist())}")
        if archive.read("gfx/models/military/ironroad_arrows.asset") != asset_text().encode():
            raise ValueError("Embedded arrow asset differs from make_arrow_colors.py")
        shader = (repo_root / "native/assets/building_flow.shader").read_bytes()
        if archive.read("gfx/FX/ironroad_building_flow.shader") != shader:
            raise ValueError("Embedded shader differs from native/assets/building_flow.shader")
        if any(".metadata" in n or n.endswith(".mod") or n.endswith(".dds") for n in archive.namelist()):
            raise ValueError("Forbidden metadata/mod/dds entry in embedded archive")
        header = (repo_root / "native/src/flow_width.h").read_text(encoding="utf-8")
        widths = re.search(r"kFlowWidths\{\{(.*?)\}\}", header).group(1)
        if tuple(float(x.strip().removesuffix("f")) for x in widths.split(",")) != WIDTHS:
            raise ValueError("C++/resource width mismatch")
        shader_text = shader.decode("utf-8")
        for effect in set(STYLES.values()) - {"Tan"}:
            if f"Effect IronroadBuilding{effect}" not in shader_text:
                raise ValueError(f"Missing shader effect IronroadBuilding{effect}")
    for i, name in enumerate(DATA_FILES):
        if data[201 + i] != (repo_root / "data" / name).read_bytes():
            raise ValueError(f"Embedded map data resource ({201 + i}) differs from data/{name}")


def extract_profile_hashes(repo_root: Path) -> dict[str, bytes]:
    offsets = (repo_root / "native/src/offsets.h").read_text(encoding="utf-8")
    match = re.search(r"#ifndef\s+FREIGHT_PROFILE_1153\b(.*?)#else\b(.*?)#endif", offsets, re.DOTALL)
    if not match:
        raise ValueError("native/src/offsets.h: could not locate 1.15.1 / 1.15.3 profile blocks")
    hashes: dict[str, bytes] = {}
    for block in match.groups():
        ver = re.search(r'kGameVersion\s*=\s*"([0-9]+(?:\.[0-9]+)*)"', block)
        sha = re.search(r'kExpectedExeSha256\s*=\s*"([0-9a-fA-F]{64})"', block)
        if not ver or not sha:
            raise ValueError("native/src/offsets.h: missing kGameVersion or kExpectedExeSha256")
        hashes[ver.group(1)] = sha.group(1).lower().encode("ascii")
    return hashes


def verify_core_profile(core_bytes: bytes, profile: str, repo_root: Path, label: str) -> None:
    hashes = extract_profile_hashes(repo_root)
    if profile not in hashes:
        raise ValueError(f"Unsupported profile {profile!r}; known profiles: {sorted(hashes)}")
    expected = hashes[profile]
    if expected not in core_bytes:
        raise ValueError(
            f"Core DLL ({label}) does not match requested profile {profile} "
            f"(missing target EXE SHA-256 {expected.decode('ascii')})"
        )
    for other_profile, other_hash in hashes.items():
        if other_profile != profile and other_hash in core_bytes:
            raise ValueError(
                f"Core DLL ({label}) also contains conflicting profile {other_profile} hash"
            )


def _atomic_write_text(path: Path, text: str) -> None:
    tmp = path.with_name(f".{path.name}.{os.getpid()}.tmp")
    try:
        with tmp.open("w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)
        os.replace(tmp, path)
    finally:
        if tmp.exists():
            tmp.unlink()


def archive_name(tag: str, profile: str = PROFILE_DEFAULT) -> str:
    if not re.fullmatch(r"[A-Za-z0-9._-]+", tag):
        raise ValueError(f"Invalid archive tag: {tag!r}")
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+)*", profile):
        raise ValueError(f"Invalid profile: {profile!r}")
    return f"Victoria3-Logistics-System-{tag}-win64-v3-{profile}.zip"


def package_release(
    tag: str,
    dist_dir: Path | None = None,
    output_dir: Path | None = None,
    license_path: Path | None = None,
    notices_path: Path | None = None,
    profile: str = PROFILE_DEFAULT,
    repo_root: Path | None = None,
) -> tuple[Path, Path]:
    base_root = (repo_root or ROOT).resolve()
    dist = (dist_dir or (base_root / "dist")).resolve()
    out = (output_dir or (base_root / "release_out")).resolve()
    lic = (license_path or (base_root / "LICENSE")).resolve()
    notices = (notices_path or (base_root / "THIRD_PARTY_NOTICES.txt")).resolve()

    proxy = dist / "version.dll"
    core = dist / "freight" / "freight.dll"

    entries = [
        ("version.dll", proxy),
        ("freight/freight.dll", core),
        ("freight/LICENSE", lic),
        ("freight/THIRD_PARTY_NOTICES.txt", notices),
    ]
    payloads: list[tuple[str, bytes]] = []
    for arcname, src in entries:
        if not src.is_file() or src.stat().st_size == 0:
            raise FileNotFoundError(f"Missing or empty release input ({arcname}): {src}")
        payloads.append((arcname, src.read_bytes()))

    proxy_bytes = payloads[0][1]
    core_bytes = payloads[1][1]
    _parse_pe64(proxy_bytes, str(proxy))
    if PROXY_MARKER not in proxy_bytes:
        raise ValueError(f"Unrecognized Freight bootstrap DLL: {proxy}")
    if CORE_MARKER not in core_bytes:
        raise ValueError(f"Unrecognized Freight core DLL: {core}")
    verify_embedded_core(core_bytes, base_root, str(core))
    verify_core_profile(core_bytes, profile, base_root, str(core))

    out.mkdir(parents=True, exist_ok=True)
    zip_path = out / archive_name(tag, profile)
    tmp_zip = zip_path.with_name(f".{zip_path.name}.{os.getpid()}.tmp")
    try:
        with zipfile.ZipFile(tmp_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
            for arcname, data in payloads:
                info = zipfile.ZipInfo(arcname, date_time=FIXED_ZIP_TIME)
                info.compress_type = zipfile.ZIP_DEFLATED
                info.external_attr = 0o100644 << 16
                zf.writestr(info, data, compresslevel=9)
        zip_bytes = tmp_zip.read_bytes()
        os.replace(tmp_zip, zip_path)
    finally:
        if tmp_zip.exists():
            tmp_zip.unlink()

    lines = [f"{sha256_bytes(zip_bytes)}  {zip_path.name}"]
    for arcname, data in payloads:
        lines.append(f"{sha256_bytes(data)}  {arcname}")
    sums_path = out / "SHA256SUMS.txt"
    _atomic_write_text(sums_path, "\n".join(lines) + "\n")
    return zip_path, sums_path


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", required=True, help="Release tag or dev identifier (e.g. v0.1.1)")
    parser.add_argument("--profile", default=PROFILE_DEFAULT, help=f"Game profile (default {PROFILE_DEFAULT})")
    parser.add_argument("--dist-dir", type=Path, default=ROOT / "dist", help="Directory containing version.dll and freight/freight.dll")
    parser.add_argument("--output-dir", type=Path, default=ROOT / "release_out", help="Output directory for ZIP and SHA256SUMS.txt")
    args = parser.parse_args()

    zip_path, sums_path = package_release(
        tag=args.tag,
        dist_dir=args.dist_dir,
        output_dir=args.output_dir,
        profile=args.profile,
    )
    print(sums_path.read_text(encoding="utf-8"), end="")
    print(f"Packaged: {zip_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

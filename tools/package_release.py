#!/usr/bin/env python3
"""Package the one-step extract-and-copy Win64 release ZIP and SHA256SUMS.txt."""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
from typing import Any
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
PLUGIN_ID = "v3_freight"
PLUGIN_DLL_NAME = "v3_freight.dll"
DEFAULT_FRAMEWORK_DIR = "V3Performance"
FRAMEWORK_DIR_RE = re.compile(r"^[A-Za-z0-9._-]+$")
PLUGIN_ARC_DIR = f"{DEFAULT_FRAMEWORK_DIR}/plugins/{PLUGIN_ID}"
STANDALONE_SUMS_NAME = "SHA256SUMS.txt"
PLUGIN_SUMS_NAME = "SHA256SUMS-plugin.txt"
PLUGIN_REQUIRED_EXPORTS = {"v3mf_plugin_manifest", "v3mf_plugin_load"}
PLUGIN_HOST_API_VERSION = 2
V3MF_FLAG_REQUIRE_BUILD = 1
V3MF_FLAG_EARLY_INIT = 1 << 2
PLUGIN_MAX_DEPENDENCIES = 16
# Aligned with V3ModFramework tools/v3mf_build.py and tools/v3mf_manager.py.
PLUGIN_KNOWN_CAPABILITIES: tuple[str, ...] = (
    "hook",
    "patch",
    "exec",
    "script",
    "content",
    "gui",
    "data",
    "config",
    "gfx",
)
PLUGIN_CAPABILITY_SYSTEM_DLLS: dict[str, frozenset[str]] = {
    "gfx": frozenset({"d3d11.dll", "dxgi.dll", "d3dcompiler_47.dll", "dwmapi.dll"}),
}
PLUGIN_EXPECTED_CAPABILITIES: frozenset[str] = frozenset({"hook", "gfx", "config", "content", "gui"})
MAX_PE_IMAGE_BYTES = 128 * 1024 * 1024
MIN_PE_SECTIONS = 1
MAX_PE_SECTIONS = 96
IMAGE_FILE_DLL = 0x2000
V3MF_SDK_HEADER_SUFFIXES = frozenset({".h", ".hpp"})
PLUGIN_FORBIDDEN_RUNTIME_DLLS = frozenset({
    "libgcc_s_seh-1.dll",
    "libgcc_s_dw2-1.dll",
    "libgcc_s_sjlj-1.dll",
    "libstdc++-6.dll",
    "libwinpthread-1.dll",
    "libc++.dll",
    "libunwind.dll",
    "vcruntime140.dll",
    "vcruntime140_1.dll",
    "msvcp140.dll",
})
PLUGIN_ALLOWED_SYSTEM_DLLS = frozenset({
    "kernel32.dll",
    "kernelbase.dll",
    "user32.dll",
    "gdi32.dll",
    "advapi32.dll",
    "shell32.dll",
    "shlwapi.dll",
    "ntdll.dll",
    "msvcrt.dll",
    "ucrtbase.dll",
    "ole32.dll",
    "oleaut32.dll",
    "psapi.dll",
    "version.dll",
    "ws2_32.dll",
    "winmm.dll",
    "bcrypt.dll",
    "crypt32.dll",
    "comdlg32.dll",
    "comctl32.dll",
    "imm32.dll",
    "dbghelp.dll",
    "setupapi.dll",
    "userenv.dll",
    "rpcrt4.dll",
    "secur32.dll",
})
MIN_PLUGIN_MANIFEST_SIZE = 72


def validate_framework_dir(framework_dir: str) -> str:
    if (
        not isinstance(framework_dir, str)
        or not FRAMEWORK_DIR_RE.fullmatch(framework_dir)
        or framework_dir in (".", "..")
    ):
        raise ValueError(f"Invalid framework directory name: {framework_dir!r}")
    return framework_dir


def plugin_arc_dir(framework_dir: str = DEFAULT_FRAMEWORK_DIR) -> str:
    return f"{validate_framework_dir(framework_dir)}/plugins/{PLUGIN_ID}"


def _is_allowed_plugin_import(name: str) -> bool:
    low = name.strip().lower()
    if low in PLUGIN_FORBIDDEN_RUNTIME_DLLS:
        return False
    if low in PLUGIN_ALLOWED_SYSTEM_DLLS:
        return True
    if low.startswith(("api-ms-win-crt-", "api-ms-win-core-", "ext-ms-win-")) and low.endswith(".dll"):
        return True
    return False


def _plugin_cap_mask(raw: Any, *, declaration: bool = True) -> int:
    if isinstance(raw, list):
        if not all(isinstance(item, str) and item.strip() for item in raw):
            raise ValueError(f"Invalid capabilities list: {raw!r}")
        raw = ",".join(item.strip() for item in raw) or "none"
    if not isinstance(raw, str) or len(raw.encode("utf-8")) >= 256:
        raise ValueError(f"Invalid capabilities declaration: {raw!r}")
    stripped = raw.strip()
    if (declaration and not stripped) or stripped.lower() == "none":
        return 0
    tokens = set(re.split(r"[ \t,;]+", stripped.lower())) - {""}
    known = set(PLUGIN_KNOWN_CAPABILITIES) | ({"all", "*"} if declaration else set())
    unknown = sorted(tokens - known)
    if not tokens or unknown:
        raise ValueError(f"Unknown capabilities in declaration: {unknown or raw!r}")
    if tokens & {"all", "*"}:
        tokens.update(set(PLUGIN_KNOWN_CAPABILITIES) - {"gfx"})
    return sum(1 << i for i, name in enumerate(PLUGIN_KNOWN_CAPABILITIES) if name in tokens)


def _plugin_cap_names(mask: int) -> list[str]:
    return [name for i, name in enumerate(PLUGIN_KNOWN_CAPABILITIES) if mask & (1 << i)]


def _split_dep_tokens(raw: Any, field_name: str) -> list[str]:
    if isinstance(raw, list):
        tokens: list[str] = []
        for item in raw:
            if not isinstance(item, str) or not item.strip():
                raise ValueError(f"{field_name} must contain only non-empty strings, got {raw!r}")
            tokens.append(item.strip())
        return tokens
    if isinstance(raw, str):
        return [tok for tok in re.split(r"[;,\t ]+", raw.strip()) if tok]
    raise ValueError(f"{field_name} must be a string or list of non-empty strings, got {raw!r}")


def _parse_game_builds(raw: Any, source: str) -> set[str]:
    if isinstance(raw, list):
        if not raw or any(
            not isinstance(item, str) or not item.strip() or re.search(r"[;,\t ]", item)
            for item in raw
        ):
            raise ValueError(
                f"{source} game_builds list must contain non-empty individual build tokens, got {raw!r}"
            )
        return {item.strip() for item in raw}
    if isinstance(raw, str):
        tokens = [tok for tok in re.split(r"[;,\t ]+", raw.strip()) if tok]
        if not tokens:
            raise ValueError(f"{source} game_builds must not be empty")
        return set(tokens)
    raise ValueError(f"{source} game_builds must be a non-empty string or list of strings, got {raw!r}")


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _read_cstr_bytes(data: bytes, offset: int, max_len: int = 512) -> str:
    if offset < 0 or offset >= len(data):
        return ""
    end = data.find(b"\x00", offset, min(len(data), offset + max_len))
    if end == -1:
        end = min(len(data), offset + max_len)
    return data[offset:end].decode("utf-8", errors="replace")


def _parse_pe64_dirs(
    data: bytes,
    label: str,
    *,
    require_dll: bool = True,
) -> tuple[int, list[tuple[int, int]], list[tuple[int, int, int, int]]]:
    if len(data) > MAX_PE_IMAGE_BYTES:
        raise ValueError(f"PE binary exceeds {MAX_PE_IMAGE_BYTES} byte host limit ({label}): {len(data)} bytes")
    if len(data) < 0x100 or data[:2] != b"MZ":
        raise ValueError(f"Not a valid PE binary ({label}): missing MZ header or image too small")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_off < 0x40 or pe_off + 24 > len(data) or data[pe_off : pe_off + 4] != b"PE\x00\x00":
        raise ValueError(f"Not a valid PE binary ({label}): invalid e_lfanew or missing PE signature")
    machine, num_sections, _, _, _, opt_size, characteristics = struct.unpack_from("<HHIIIHH", data, pe_off + 4)
    if machine != 0x8664:
        raise ValueError(f"Expected x64 PE machine (0x8664) for {label}, got {machine:#x}")
    if require_dll and not (characteristics & IMAGE_FILE_DLL):
        raise ValueError(
            f"Expected PE DLL (IMAGE_FILE_DLL={IMAGE_FILE_DLL:#x}) for {label}, got characteristics={characteristics:#x}"
        )
    if not (MIN_PE_SECTIONS <= num_sections <= MAX_PE_SECTIONS):
        raise ValueError(
            f"Invalid PE section count for {label}: {num_sections} (expected {MIN_PE_SECTIONS}..{MAX_PE_SECTIONS})"
        )
    opt_off = pe_off + 24
    if opt_off + opt_size > len(data) or opt_size < 112 + 3 * 8:
        raise ValueError(f"Invalid PE32+ optional header ({label})")
    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic != 0x20B:
        raise ValueError(f"Expected PE32+ image (0x20b) for {label}, got {magic:#x}")
    image_base = struct.unpack_from("<Q", data, opt_off + 24)[0]
    num_dirs = struct.unpack_from("<I", data, opt_off + 108)[0]
    if num_dirs < 3:
        raise ValueError(f"PE32+ image missing resource directory slot ({label})")
    dirs: list[tuple[int, int]] = []
    for i in range(min(num_dirs, 16)):
        dirs.append(struct.unpack_from("<II", data, opt_off + 112 + i * 8))
    sec_off = opt_off + opt_size
    if sec_off + num_sections * 40 > len(data):
        raise ValueError(f"Truncated PE section table ({label})")
    sections = []
    for i in range(num_sections):
        vsize, vaddr, raw_size, raw_ptr = struct.unpack_from("<IIII", data, sec_off + i * 40 + 8)
        sections.append((vsize, vaddr, raw_size, raw_ptr))
    return image_base, dirs, sections


def _parse_pe64(data: bytes, label: str) -> tuple[int, int, list[tuple[int, int, int, int]]]:
    _image_base, dirs, sections = _parse_pe64_dirs(data, label)
    rsrc_rva, rsrc_size = dirs[2]
    return rsrc_rva, rsrc_size, sections


def _va_to_off(va_abs: int, image_base: int, sections: list[tuple[int, int, int, int]], total: int) -> int | None:
    if va_abs == 0 or va_abs < image_base:
        return None
    rva = va_abs - image_base
    if rva >= 0x40000000:
        return None
    try:
        return _rva_to_off(sections, rva, 1, total)
    except ValueError:
        return None


def _parse_pe64_plugin_info(data: bytes, label: str) -> dict:
    image_base, dirs, sections = _parse_pe64_dirs(data, label)
    export_rvas: dict[str, int] = {}
    exp_rva, exp_size = dirs[0]
    if exp_rva and exp_size >= 40:
        exp_off = _rva_to_off(sections, exp_rva, 40, len(data))
        num_funcs = struct.unpack_from("<I", data, exp_off + 20)[0]
        num_names = struct.unpack_from("<I", data, exp_off + 24)[0]
        funcs_rva = struct.unpack_from("<I", data, exp_off + 28)[0]
        names_rva = struct.unpack_from("<I", data, exp_off + 32)[0]
        ords_rva = struct.unpack_from("<I", data, exp_off + 36)[0]
        if num_names:
            if not (funcs_rva and names_rva and ords_rva):
                raise ValueError(f"Plugin DLL ({label}) has incomplete PE export table")
            funcs_off = _rva_to_off(sections, funcs_rva, num_funcs * 4, len(data))
            names_off = _rva_to_off(sections, names_rva, num_names * 4, len(data))
            ords_off = _rva_to_off(sections, ords_rva, num_names * 2, len(data))
            for i in range(min(num_names, 65536)):
                nrva = struct.unpack_from("<I", data, names_off + i * 4)[0]
                ord_idx = struct.unpack_from("<H", data, ords_off + i * 2)[0]
                if not nrva or ord_idx >= num_funcs:
                    continue
                noff = _rva_to_off(sections, nrva, 1, len(data))
                name = _read_cstr_bytes(data, noff, 256)
                sym_rva = struct.unpack_from("<I", data, funcs_off + ord_idx * 4)[0]
                if exp_rva <= sym_rva < exp_rva + exp_size:
                    raise ValueError(f"Plugin DLL ({label}) contains forwarded export {name!r}")
                export_rvas[name] = sym_rva

    imports: list[str] = []
    imp_rva, imp_size = dirs[1]
    if imp_rva and imp_size >= 20:
        imp_off = _rva_to_off(sections, imp_rva, 20, len(data))
        idx = 0
        while imp_off + (idx + 1) * 20 <= len(data) and idx < 4096:
            orig_ft, _, _, name_rva, ft = struct.unpack_from("<IIIII", data, imp_off + idx * 20)
            if orig_ft == 0 and name_rva == 0 and ft == 0:
                break
            if name_rva:
                noff = _rva_to_off(sections, name_rva, 1, len(data))
                dll_name = _read_cstr_bytes(data, noff, 256)
                if dll_name:
                    imports.append(dll_name)
            idx += 1

    pe_manifest: dict | None = None
    if "v3mf_plugin_manifest" in export_rvas:
        m_off = _rva_to_off(sections, export_rvas["v3mf_plugin_manifest"], MIN_PLUGIN_MANIFEST_SIZE, len(data))
        struct_size, flags, min_api, _res, id_va, ver_va, author_va, desc_va, builds_va, deps_va, caps_va = (
            struct.unpack_from("<IIIIQQQQQQQ", data, m_off)
        )
        if struct_size < MIN_PLUGIN_MANIFEST_SIZE:
            raise ValueError(
                f"Plugin DLL ({label}) v3mf_plugin_manifest struct_size={struct_size} (< {MIN_PLUGIN_MANIFEST_SIZE})"
            )

        def read_va_str(va: int, max_len: int = 256) -> str | None:
            if va == 0:
                return None
            off = _va_to_off(va, image_base, sections, len(data))
            if off is None:
                raise ValueError(f"Plugin DLL ({label}) v3mf_plugin_manifest pointer {va:#x} is outside PE raw sections")
            return _read_cstr_bytes(data, off, max_len)

        pe_manifest = {
            "struct_size": struct_size,
            "flags": flags,
            "min_api_version": min_api,
            "id": read_va_str(id_va, 128),
            "version": read_va_str(ver_va, 64),
            "author": read_va_str(author_va, 128),
            "description": read_va_str(desc_va, 512),
            "game_builds": read_va_str(builds_va, 512),
            "dependencies": read_va_str(deps_va, 512),
            "capabilities": read_va_str(caps_va, 256),
        }
        if not pe_manifest["id"] or not pe_manifest["version"]:
            raise ValueError(f"Plugin DLL ({label}) v3mf_plugin_manifest id/version must be non-empty literals")

    return {"exports": set(export_rvas), "imports": imports, "manifest": pe_manifest}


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


def archive_name(tag: str, profile: str = PROFILE_DEFAULT, *, plugin: bool = False) -> str:
    if not re.fullmatch(r"[A-Za-z0-9._-]+", tag):
        raise ValueError(f"Invalid archive tag: {tag!r}")
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+)*", profile):
        raise ValueError(f"Invalid profile: {profile!r}")
    if plugin:
        return f"Victoria3-Logistics-System-{tag}-v3mf-plugin-win64-v3-{profile}.zip"
    return f"Victoria3-Logistics-System-{tag}-win64-v3-{profile}.zip"


def verify_plugin_bundle(
    dll_bytes: bytes,
    manifest_bytes: bytes,
    label: str,
    *,
    require_v2_contract: bool = False,
) -> dict:
    pe_info = _parse_pe64_plugin_info(dll_bytes, label)
    exports = pe_info["exports"]
    imports = pe_info["imports"]
    pe_manifest = pe_info["manifest"]
    missing = sorted(PLUGIN_REQUIRED_EXPORTS - exports)
    if missing:
        raise ValueError(f"Plugin DLL ({label}) missing required V3MF exports: {missing}")
    if pe_manifest is None:
        raise ValueError(f"Plugin DLL ({label}) missing static v3mf_plugin_manifest")
    try:
        manifest = json.loads(manifest_bytes.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise ValueError(f"Invalid plugin.json for {label}: {exc}") from exc
    if not isinstance(manifest, dict):
        raise ValueError(f"plugin.json for {label} must be a JSON object")
    if manifest.get("id") != PLUGIN_ID:
        raise ValueError(f"plugin.json id must be {PLUGIN_ID!r}, got {manifest.get('id')!r}")
    if manifest.get("dll") != PLUGIN_DLL_NAME:
        raise ValueError(f"plugin.json dll must be {PLUGIN_DLL_NAME!r}, got {manifest.get('dll')!r}")
    if pe_manifest["id"] != manifest.get("id"):
        raise ValueError(f"PE v3mf_plugin_manifest id {pe_manifest['id']!r} != plugin.json id {manifest.get('id')!r}")
    if pe_manifest["version"] != manifest.get("version"):
        raise ValueError(
            f"PE v3mf_plugin_manifest version {pe_manifest['version']!r} != plugin.json version {manifest.get('version')!r}"
        )
    if "author" in manifest:
        if not isinstance(manifest["author"], str) or pe_manifest.get("author") != manifest["author"]:
            raise ValueError(
                f"PE v3mf_plugin_manifest author {pe_manifest.get('author')!r} != plugin.json author {manifest.get('author')!r}"
            )

    pe_min_api = int(pe_manifest["min_api_version"])
    if not (1 <= pe_min_api <= PLUGIN_HOST_API_VERSION):
        raise ValueError(
            f"PE v3mf_plugin_manifest min_api_version must be in [1, {PLUGIN_HOST_API_VERSION}], got {pe_min_api!r}"
        )
    json_min_api = manifest.get("min_api_version")
    if type(json_min_api) is not int or json_min_api != pe_min_api:
        raise ValueError(
            f"plugin.json min_api_version ({json_min_api!r}) must match PE v3mf_plugin_manifest ({pe_min_api!r})"
        )

    pe_flags = int(pe_manifest["flags"])
    for flag_key, flag_bit in (
        ("early_init", V3MF_FLAG_EARLY_INIT),
        ("require_build", V3MF_FLAG_REQUIRE_BUILD),
    ):
        pe_flag_val = bool(pe_flags & flag_bit)
        if flag_key in manifest:
            if type(manifest[flag_key]) is not bool:
                raise ValueError(f"plugin.json {flag_key} must be a boolean, got {manifest[flag_key]!r}")
            if manifest[flag_key] is not pe_flag_val:
                raise ValueError(
                    f"plugin.json {flag_key}={manifest[flag_key]!r} != PE v3mf_plugin_manifest flag {pe_flag_val!r}"
                )
        elif pe_flag_val:
            raise ValueError(
                f"plugin.json missing {flag_key}=true required by PE v3mf_plugin_manifest flags ({pe_flags:#x})"
            )

    if "game_builds" not in manifest:
        raise ValueError(f"plugin.json missing game_builds for {label}")
    pe_builds = _parse_game_builds(pe_manifest.get("game_builds") or "*", f"PE manifest ({label})")
    json_builds = _parse_game_builds(manifest.get("game_builds"), f"plugin.json ({label})")
    if pe_builds != json_builds:
        raise ValueError(
            f"PE v3mf_plugin_manifest game_builds {sorted(pe_builds)} != plugin.json game_builds {sorted(json_builds)}"
        )

    if "capabilities" not in manifest:
        raise ValueError(f"plugin.json missing capabilities for {label}")
    pe_cap_mask = _plugin_cap_mask(pe_manifest.get("capabilities") or "", declaration=True)
    json_cap_mask = _plugin_cap_mask(manifest.get("capabilities"), declaration=True)
    pe_caps = set(_plugin_cap_names(pe_cap_mask))
    json_caps = set(_plugin_cap_names(json_cap_mask))
    extra_allowed_dlls: set[str] = set()
    for cap, libs in PLUGIN_CAPABILITY_SYSTEM_DLLS.items():
        if (cap in pe_caps) != (cap in json_caps):
            raise ValueError(
                f"Capability {cap!r} must be declared in both PE v3mf_plugin_manifest and plugin.json for {label}"
            )
        if cap in pe_caps:
            extra_allowed_dlls.update(libs)
    if pe_cap_mask != json_cap_mask:
        raise ValueError(
            f"PE v3mf_plugin_manifest capabilities {sorted(pe_caps)} != plugin.json capabilities {sorted(json_caps)}"
        )
    if "hook" not in pe_caps:
        raise ValueError(f"Plugin capabilities must include 'hook' for {label}, got {sorted(pe_caps)}")

    if require_v2_contract:
        if pe_min_api != PLUGIN_HOST_API_VERSION:
            raise ValueError(
                f"v3_freight v2 contract requires min_api_version={PLUGIN_HOST_API_VERSION}, got {pe_min_api!r}"
            )
        if not (pe_flags & V3MF_FLAG_EARLY_INIT) or manifest.get("early_init") is not True:
            raise ValueError(f"v3_freight v2 contract requires early_init=true (V3MF_FLAG_EARLY_INIT) for {label}")
        if not (pe_flags & V3MF_FLAG_REQUIRE_BUILD) or manifest.get("require_build") is not True:
            raise ValueError(
                f"v3_freight v2 contract requires require_build=true (V3MF_FLAG_REQUIRE_BUILD) for {label}"
            )
        if pe_caps != PLUGIN_EXPECTED_CAPABILITIES:
            raise ValueError(
                f"v3_freight v2 contract requires capabilities {sorted(PLUGIN_EXPECTED_CAPABILITIES)}, "
                f"got {sorted(pe_caps)}"
            )
        static_gfx_dlls = sorted(
            {d for d in imports if d.lower() in PLUGIN_CAPABILITY_SYSTEM_DLLS.get("gfx", frozenset())}
        )
        if static_gfx_dlls:
            raise ValueError(
                f"v3_freight v2 contract forbids static graphics DLL imports (use dynamic loading): {static_gfx_dlls}"
            )

    bad_forbidden = sorted({d for d in imports if d.lower() in PLUGIN_FORBIDDEN_RUNTIME_DLLS})
    if bad_forbidden:
        raise ValueError(f"Plugin DLL ({label}) imports forbidden runtime DLLs: {bad_forbidden}")
    all_cap_dlls = {lib for libs in PLUGIN_CAPABILITY_SYSTEM_DLLS.values() for lib in libs}
    ungranted_cap_dlls = sorted(
        {d for d in imports if d.lower() in all_cap_dlls and d.lower() not in extra_allowed_dlls}
    )
    if ungranted_cap_dlls:
        raise ValueError(
            f"Plugin DLL ({label}) imports capability-gated DLLs without dual-manifest grant: {ungranted_cap_dlls}"
        )
    non_sys = sorted(
        {d for d in imports if d.lower() not in extra_allowed_dlls and not _is_allowed_plugin_import(d)}
    )
    if non_sys:
        raise ValueError(f"Plugin DLL ({label}) imports non-allowlisted DLLs: {non_sys}")

    pe_deps = _split_dep_tokens(pe_manifest.get("dependencies") or "", "PE dependencies")
    json_deps = _split_dep_tokens(manifest.get("dependencies", []), "plugin.json dependencies")
    merged_deps = {d.lower() for d in pe_deps + json_deps}
    if len(merged_deps) > PLUGIN_MAX_DEPENDENCIES:
        raise ValueError(
            f"Plugin dependencies exceed limit ({len(merged_deps)} > {PLUGIN_MAX_DEPENDENCIES}) for {label}"
        )
    if PLUGIN_ID.lower() in merged_deps:
        raise ValueError(f"Plugin dependencies must not contain self-dependency {PLUGIN_ID!r} for {label}")

    json_opt_deps = _split_dep_tokens(
        manifest.get("optional_dependencies", []), "plugin.json optional_dependencies"
    )
    opt_deps = {d.lower() for d in json_opt_deps}
    if len(opt_deps) > PLUGIN_MAX_DEPENDENCIES:
        raise ValueError(
            f"Plugin optional_dependencies exceed limit ({len(opt_deps)} > {PLUGIN_MAX_DEPENDENCIES}) for {label}"
        )
    if PLUGIN_ID.lower() in opt_deps:
        raise ValueError(
            f"Plugin optional_dependencies must not contain self-dependency {PLUGIN_ID!r} for {label}"
        )

    expected_sha = manifest.get("dll_sha256")
    if not isinstance(expected_sha, str) or expected_sha.strip().lower() != sha256_bytes(dll_bytes).lower():
        raise ValueError(
            f"plugin.json dll_sha256 mismatch for {label}: expected {expected_sha!r}, got {sha256_bytes(dll_bytes)}"
        )
    return manifest


def verify_v3mf_sdk_headers(v3mf_sdk: Path, repo_root: Path | None = None) -> list[str]:
    """Verify flat native/third_party/v3mf/ headers match <v3mf_sdk>/{include,sdk}/ by filename and SHA-256."""
    sdk_root = v3mf_sdk.resolve()
    local_dir = ((repo_root or ROOT).resolve() / "native" / "third_party" / "v3mf")
    if not local_dir.is_dir():
        raise FileNotFoundError(f"Local V3MF header mirror directory not found: {local_dir}")

    sdk_headers: dict[str, Path] = {}
    for sub in ("include", "sdk"):
        sub_dir = sdk_root / sub
        if not sub_dir.is_dir():
            raise FileNotFoundError(f"V3MF SDK header directory not found: {sub_dir}")
        for entry in sorted(sub_dir.iterdir(), key=lambda p: p.name.lower()):
            if not entry.is_file() or entry.suffix.lower() not in V3MF_SDK_HEADER_SUFFIXES:
                continue
            if entry.name in sdk_headers:
                raise ValueError(f"Duplicate V3MF SDK header filename across include/ and sdk/: {entry.name}")
            sdk_headers[entry.name] = entry
    if not sdk_headers:
        raise ValueError(f"No V3MF SDK headers found under {sdk_root}/{{include,sdk}}")

    local_headers: dict[str, Path] = {
        entry.name: entry
        for entry in sorted(local_dir.iterdir(), key=lambda p: p.name.lower())
        if entry.is_file() and entry.suffix.lower() in V3MF_SDK_HEADER_SUFFIXES
    }
    missing = sorted(set(sdk_headers) - set(local_headers))
    extra = sorted(set(local_headers) - set(sdk_headers))
    mismatched = sorted(
        name
        for name in (set(sdk_headers) & set(local_headers))
        if sha256_bytes(sdk_headers[name].read_bytes()) != sha256_bytes(local_headers[name].read_bytes())
    )
    problems: list[str] = []
    if missing:
        problems.append(f"missing={missing}")
    if extra:
        problems.append(f"extra={extra}")
    if mismatched:
        problems.append(f"sha256_mismatch={mismatched}")
    if problems:
        raise ValueError(
            f"Local V3MF SDK header mirror ({local_dir}) does not match {sdk_root}: {'; '.join(problems)}"
        )
    return sorted(sdk_headers)


def _run_v3mf_sdk_check(v3mf_sdk: Path, plugin_dir: Path) -> dict:
    checker = v3mf_sdk.resolve() / "tools" / "v3mf_build.py"
    if not checker.is_file():
        raise FileNotFoundError(f"V3MF SDK checker not found: {checker}")
    proc = subprocess.run(
        [sys.executable, "-B", "-X", "utf8", str(checker), "--check-plugin", str(plugin_dir)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    report: dict = {}
    if proc.stdout.strip():
        try:
            parsed = json.loads(proc.stdout)
            if isinstance(parsed, dict):
                report = parsed
        except json.JSONDecodeError:
            pass
    if proc.returncode != 0 or report.get("ok") is not True:
        detail = report.get("errors") or proc.stderr.strip() or proc.stdout.strip() or f"exit code {proc.returncode}"
        raise ValueError(f"v3mf_build.py --check-plugin failed for {plugin_dir}: {detail}")
    return report


def _write_reproducible_zip(
    out: Path,
    name: str,
    payloads: list[tuple[str, bytes]],
    *,
    sums_name: str = STANDALONE_SUMS_NAME,
) -> tuple[Path, Path]:
    out.mkdir(parents=True, exist_ok=True)
    zip_path = out / name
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
    sums_path = out / sums_name
    _atomic_write_text(sums_path, "\n".join(lines) + "\n")
    return zip_path, sums_path


def package_plugin_release(
    tag: str,
    dist_dir: Path | None = None,
    output_dir: Path | None = None,
    license_path: Path | None = None,
    notices_path: Path | None = None,
    profile: str = PROFILE_DEFAULT,
    repo_root: Path | None = None,
    framework_dir: str = DEFAULT_FRAMEWORK_DIR,
    v3mf_sdk: Path | None = None,
    sums_name: str = PLUGIN_SUMS_NAME,
) -> tuple[Path, Path]:
    fw_dir = validate_framework_dir(framework_dir)
    arc_dir = plugin_arc_dir(fw_dir)
    base_root = (repo_root or ROOT).resolve()
    dist = (dist_dir or (base_root / "dist-plugin")).resolve()
    out = (output_dir or (base_root / "release_out")).resolve()
    plugin_dir = dist / fw_dir / "plugins" / PLUGIN_ID
    dll_path = plugin_dir / PLUGIN_DLL_NAME
    manifest_path = plugin_dir / "plugin.json"
    lic = (license_path or (base_root / "LICENSE")).resolve()
    notices = (notices_path or (base_root / "THIRD_PARTY_NOTICES.txt")).resolve()

    entries = [
        (f"{arc_dir}/{PLUGIN_DLL_NAME}", dll_path),
        (f"{arc_dir}/plugin.json", manifest_path),
        (f"{arc_dir}/LICENSE", lic),
        (f"{arc_dir}/THIRD_PARTY_NOTICES.txt", notices),
    ]
    payloads: list[tuple[str, bytes]] = []
    for arcname, src in entries:
        if not src.is_file() or src.stat().st_size == 0:
            raise FileNotFoundError(f"Missing or empty plugin release input ({arcname}): {src}")
        payloads.append((arcname, src.read_bytes()))

    dll_bytes = payloads[0][1]
    manifest_bytes = payloads[1][1]
    if CORE_MARKER not in dll_bytes:
        raise ValueError(f"Unrecognized Freight plugin DLL: {dll_path}")
    verify_plugin_bundle(dll_bytes, manifest_bytes, str(dll_path), require_v2_contract=True)
    verify_embedded_core(dll_bytes, base_root, str(dll_path))
    verify_core_profile(dll_bytes, profile, base_root, str(dll_path))
    if v3mf_sdk is not None:
        verify_v3mf_sdk_headers(v3mf_sdk, base_root)
        _run_v3mf_sdk_check(v3mf_sdk, plugin_dir)
    return _write_reproducible_zip(
        out,
        archive_name(tag, profile, plugin=True),
        payloads,
        sums_name=sums_name,
    )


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
    return _write_reproducible_zip(out, archive_name(tag, profile), payloads)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", default=None, help="Release tag or dev identifier (e.g. v0.1.1)")
    parser.add_argument("--profile", default=PROFILE_DEFAULT, help=f"Game profile (default {PROFILE_DEFAULT})")
    parser.add_argument("--plugin", action="store_true", help="Package the V3ModFramework plugin bundle (no version.dll)")
    parser.add_argument(
        "--framework-dir",
        default=DEFAULT_FRAMEWORK_DIR,
        help=f"Framework folder name under binaries/ for --plugin (default {DEFAULT_FRAMEWORK_DIR})",
    )
    parser.add_argument(
        "--v3mf-sdk",
        type=Path,
        default=None,
        help="Optional V3ModFramework SDK root; verifies mirrored headers SHA-256 and runs v3mf_build.py --check-plugin",
    )
    parser.add_argument(
        "--check-sdk-headers",
        action="store_true",
        help="Verify native/third_party/v3mf/ headers match --v3mf-sdk/{include,sdk}/ by filename and SHA-256, then exit",
    )
    parser.add_argument("--dist-dir", type=Path, default=None, help="Dist directory (default dist/ or dist-plugin/ with --plugin)")
    parser.add_argument(
        "--output-dir",
        type=Path,
        default=ROOT / "release_out",
        help="Output directory for ZIP and SHA256SUMS.txt / SHA256SUMS-plugin.txt",
    )
    args = parser.parse_args()

    if args.check_sdk_headers:
        if args.v3mf_sdk is None:
            parser.error("--check-sdk-headers requires --v3mf-sdk")
        if args.plugin or args.tag is not None:
            parser.error("--check-sdk-headers is standalone and cannot be combined with --plugin or --tag")
        headers = verify_v3mf_sdk_headers(args.v3mf_sdk, ROOT)
        print(f"OK: verified {len(headers)} V3MF SDK headers against {args.v3mf_sdk.resolve()}")
        return 0

    if not args.tag:
        parser.error("--tag is required unless --check-sdk-headers is specified")

    if not args.plugin:
        if args.v3mf_sdk is not None:
            parser.error("--v3mf-sdk requires --plugin")
        if args.framework_dir != DEFAULT_FRAMEWORK_DIR:
            parser.error("--framework-dir requires --plugin")

    if args.plugin:
        zip_path, sums_path = package_plugin_release(
            tag=args.tag,
            dist_dir=args.dist_dir,
            output_dir=args.output_dir,
            profile=args.profile,
            framework_dir=args.framework_dir,
            v3mf_sdk=args.v3mf_sdk,
        )
    else:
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

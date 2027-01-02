#!/usr/bin/env python3
"""Unit tests for one-step release packaging and release note generation."""
from __future__ import annotations

import hashlib
import io
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zipfile

from make_arrow_colors import asset_text
from native_gui import TAB_OVERRIDE, localization_files
from package_release import (
    CORE_MARKER,
    IMAGE_FILE_DLL,
    MAX_PE_IMAGE_BYTES,
    PLUGIN_ARC_DIR,
    PLUGIN_CAPABILITY_SYSTEM_DLLS,
    PLUGIN_DLL_NAME,
    PLUGIN_EXPECTED_CAPABILITIES,
    PLUGIN_SUMS_NAME,
    PROXY_MARKER,
    STANDALONE_SUMS_NAME,
    V3MF_FLAG_EARLY_INIT,
    V3MF_FLAG_REQUIRE_BUILD,
    _parse_pe64_dirs,
    archive_name,
    extract_profile_hashes,
    package_plugin_release,
    package_release,
    plugin_arc_dir,
    verify_plugin_bundle,
    verify_v3mf_sdk_headers,
)
from package_runtime import DATA_FILES
from release_notes import render

ROOT = Path(__file__).resolve().parents[1]


def _build_pe64(
    payload: bytes,
    rcdata: dict[int, bytes] | None = None,
    machine: int = 0x8664,
    exports: list[str] | None = None,
    imports: list[str] | None = None,
    forwarded_exports: set[str] | None = None,
    manifest: dict | None = None,
    characteristics: int = 0x2022,
    e_lfanew: int = 0x40,
    num_sections_override: int | None = None,
) -> bytes:
    """Build a minimal PE32+ image with optional RT_RCDATA, exports, manifest, and imports."""
    image_base = 0x180000000
    dos = bytearray(max(0x40, e_lfanew))
    dos[:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, e_lfanew)
    opt_size = 112 + 16 * 8
    has_meta = exports is not None or imports is not None or manifest is not None
    num_sections = 1 + (1 if rcdata is not None else 0) + (1 if has_meta else 0)
    hdr_num_sections = num_sections if num_sections_override is None else num_sections_override
    pe_hdr = b"PE\x00\x00" + struct.pack("<HHIIIHH", machine, hdr_num_sections, 0, 0, 0, opt_size, characteristics)
    opt = bytearray(opt_size)
    struct.pack_into("<H", opt, 0, 0x20B)  # PE32+
    struct.pack_into("<Q", opt, 24, image_base)
    struct.pack_into("<I", opt, 108, 16)   # NumberOfRvaAndSizes

    def align(val: int, boundary: int = 0x200) -> int:
        return (val + boundary - 1) & ~(boundary - 1)

    header_size = align(len(dos) + len(pe_hdr) + opt_size + num_sections * 40)
    text_rva = 0x1000
    text_raw = payload.ljust(align(max(len(payload), 1)), b"\x00")
    text_sec = bytearray(40)
    text_sec[:8] = b".text\x00\x00\x00"
    struct.pack_into("<IIII", text_sec, 8, len(payload), text_rva, len(text_raw), header_size)

    next_rva = text_rva + align(len(text_raw), 0x1000)
    next_raw = header_size + len(text_raw)
    extra_secs = bytearray()
    extra_raw = bytearray()

    if rcdata is not None:
        ids = sorted(rcdata)
        n = len(ids)
        # Directory layout: root(16+8), type10(16+8*n), n*lang(16+8), n*data_entry(16), blob data.
        dir_root = 0
        dir_type = dir_root + 24
        dir_langs = dir_type + 16 + 8 * n
        data_entries = dir_langs + 24 * n
        blobs_start = data_entries + 16 * n
        rsrc_rva = next_rva

        buf = bytearray(blobs_start)
        struct.pack_into("<HH", buf, dir_root + 12, 0, 1)
        struct.pack_into("<II", buf, dir_root + 16, 10, 0x80000000 | dir_type)
        struct.pack_into("<HH", buf, dir_type + 12, 0, n)
        for i, rid in enumerate(ids):
            lang_off = dir_langs + i * 24
            entry_off = data_entries + i * 16
            struct.pack_into("<II", buf, dir_type + 16 + i * 8, rid, 0x80000000 | lang_off)
            struct.pack_into("<HH", buf, lang_off + 12, 0, 1)
            struct.pack_into("<II", buf, lang_off + 16, 0x0409, entry_off)
            blob = rcdata[rid]
            blob_rva = rsrc_rva + len(buf)
            struct.pack_into("<II", buf, entry_off, blob_rva, len(blob))
            buf.extend(blob)

        rsrc_size = len(buf)
        rsrc_raw = bytes(buf).ljust(align(rsrc_size), b"\x00")
        struct.pack_into("<II", opt, 112 + 2 * 8, rsrc_rva, rsrc_size)
        rsrc_sec = bytearray(40)
        rsrc_sec[:8] = b".rsrc\x00\x00\x00"
        struct.pack_into("<IIII", rsrc_sec, 8, rsrc_size, rsrc_rva, len(rsrc_raw), next_raw)
        extra_secs.extend(rsrc_sec)
        extra_raw.extend(rsrc_raw)
        next_rva += align(len(rsrc_raw), 0x1000)
        next_raw += len(rsrc_raw)

    if has_meta:
        meta_rva = next_rva
        meta_buf = bytearray()
        sym_rvas: dict[str, int] = {}

        def alloc_cstr_va(text: str | None) -> int:
            if text is None:
                return 0
            va = image_base + meta_rva + len(meta_buf)
            meta_buf.extend(text.encode("utf-8") + b"\x00")
            while len(meta_buf) % 4:
                meta_buf.append(0)
            return va

        if manifest is not None:
            id_va = alloc_cstr_va(manifest.get("id"))
            ver_va = alloc_cstr_va(manifest.get("version"))
            author_va = alloc_cstr_va(manifest.get("author", "NoFires"))
            desc_va = alloc_cstr_va(manifest.get("description", "Fixture"))
            builds_va = alloc_cstr_va(manifest.get("game_builds"))
            deps_va = alloc_cstr_va(manifest.get("dependencies"))
            caps_va = alloc_cstr_va(manifest.get("capabilities"))
            while len(meta_buf) % 8:
                meta_buf.append(0)
            m_off = len(meta_buf)
            meta_buf.extend(b"\x00" * 72)
            struct.pack_into(
                "<IIIIQQQQQQQ",
                meta_buf,
                m_off,
                manifest.get("struct_size", 72),
                manifest.get("flags", 0),
                manifest.get("min_api_version", 1),
                0,
                id_va,
                ver_va,
                author_va,
                desc_va,
                builds_va,
                deps_va,
                caps_va,
            )
            sym_rvas["v3mf_plugin_manifest"] = meta_rva + m_off

        if exports:
            while len(meta_buf) % 4:
                meta_buf.append(0)
            exp_names = sorted(exports)
            n = len(exp_names)
            exp_off = len(meta_buf)
            funcs_off = exp_off + 40
            names_off = funcs_off + 4 * n
            ords_off = names_off + 4 * n
            meta_buf.extend(b"\x00" * (40 + 10 * n))
            for i, name in enumerate(exp_names):
                nrva = meta_rva + len(meta_buf)
                meta_buf.extend(name.encode("ascii") + b"\x00")
                if forwarded_exports and name in forwarded_exports:
                    func_rva = meta_rva + exp_off + 4
                else:
                    func_rva = sym_rvas.get(name, text_rva)
                struct.pack_into("<I", meta_buf, funcs_off + i * 4, func_rva)
                struct.pack_into("<I", meta_buf, names_off + i * 4, nrva)
                struct.pack_into("<H", meta_buf, ords_off + i * 2, i)
            struct.pack_into(
                "<IIIII",
                meta_buf,
                exp_off + 20,
                n,
                n,
                meta_rva + funcs_off,
                meta_rva + names_off,
                meta_rva + ords_off,
            )
            struct.pack_into("<II", opt, 112, meta_rva + exp_off, len(meta_buf) - exp_off)

        if imports:
            while len(meta_buf) % 4:
                meta_buf.append(0)
            imp_off = len(meta_buf)
            meta_buf.extend(b"\x00" * (20 * (len(imports) + 1)))
            for i, dll_name in enumerate(imports):
                nrva = meta_rva + len(meta_buf)
                meta_buf.extend(dll_name.encode("ascii") + b"\x00")
                struct.pack_into("<IIIII", meta_buf, imp_off + i * 20, 0, 0, 0, nrva, 0)
            struct.pack_into("<II", opt, 112 + 8, meta_rva + imp_off, len(meta_buf) - imp_off)

        meta_size = max(len(meta_buf), 1)
        meta_raw = bytes(meta_buf).ljust(align(meta_size), b"\x00")
        meta_sec = bytearray(40)
        meta_sec[:8] = b".rdata\x00\x00"
        struct.pack_into("<IIII", meta_sec, 8, meta_size, meta_rva, len(meta_raw), next_raw)
        extra_secs.extend(meta_sec)
        extra_raw.extend(meta_raw)
        next_rva += align(len(meta_raw), 0x1000)

    struct.pack_into("<I", opt, 56, next_rva)  # SizeOfImage
    image = bytearray(dos + pe_hdr + opt + text_sec + extra_secs)
    image = image.ljust(header_size, b"\x00")
    image.extend(text_raw)
    image.extend(extra_raw)
    return bytes(image)


def _repo_rcdata() -> dict[int, bytes]:
    archive_buf = io.BytesIO()
    with zipfile.ZipFile(archive_buf, "w", compression=zipfile.ZIP_STORED) as zf:
        for name, data in (
            ("gfx/models/military/ironroad_arrows.asset", asset_text().encode()),
            ("gfx/FX/ironroad_building_flow.shader", (ROOT / "native/assets/building_flow.shader").read_bytes()),
        ):
            zf.writestr(zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0)), data)
    res: dict[int, bytes] = {151: archive_buf.getvalue()}
    for i, name in enumerate(DATA_FILES):
        res[201 + i] = (ROOT / "data" / name).read_bytes()
    res[301] = (ROOT / "native/assets/ironroad_logistics.gui").read_bytes()
    for rid, content in enumerate(localization_files().values(), start=302):
        res[rid] = content
    res[304] = TAB_OVERRIDE.encode("utf-8")
    return res


def test_package_release() -> None:
    with tempfile.TemporaryDirectory(prefix="freight-release-test-") as tmp:
        base = Path(tmp)
        dist = base / "dist"
        (dist / "freight").mkdir(parents=True)
        proxy_bytes = _build_pe64(PROXY_MARKER + b"\r\n\x00")
        rcdata = _repo_rcdata()
        profile_hashes = extract_profile_hashes(ROOT)
        core_payload = CORE_MARKER + b"\n" + profile_hashes["1.15.3"] + b"\x00"
        core_bytes = _build_pe64(core_payload, rcdata=rcdata)
        lic_bytes = b"MIT + No Capture License fixture\n"
        notices_bytes = b"Third-party notices fixture\n"
        (dist / "version.dll").write_bytes(proxy_bytes)
        (dist / "freight" / "freight.dll").write_bytes(core_bytes)
        lic = base / "LICENSE"
        lic.write_bytes(lic_bytes)
        notices = base / "THIRD_PARTY_NOTICES.txt"
        notices.write_bytes(notices_bytes)

        out = base / "release_out"
        zip_path, sums_path = package_release(
            tag="v0.1.1",
            dist_dir=dist,
            output_dir=out,
            license_path=lic,
            notices_path=notices,
            repo_root=ROOT,
        )
        assert zip_path.name == archive_name("v0.1.1")
        assert sums_path.name == STANDALONE_SUMS_NAME
        assert zip_path.is_file() and sums_path.is_file()
        first_zip = zip_path.read_bytes()
        raw_sums = sums_path.read_bytes()
        assert b"\r" not in raw_sums, "SHA256SUMS.txt must use LF line endings"

        # Packaging twice must produce byte-identical reproducible ZIP output.
        zip_path2, _ = package_release(
            tag="v0.1.1",
            dist_dir=dist,
            output_dir=base / "release_out2",
            license_path=lic,
            notices_path=notices,
            repo_root=ROOT,
        )
        assert zip_path2.read_bytes() == first_zip, "ZIP output must be reproducible"

        with zipfile.ZipFile(zip_path) as zf:
            assert zf.namelist() == [
                "version.dll",
                "freight/freight.dll",
                "freight/LICENSE",
                "freight/THIRD_PARTY_NOTICES.txt",
            ]
            assert zf.read("version.dll") == proxy_bytes
            assert zf.read("freight/freight.dll") == core_bytes
            assert zf.read("freight/LICENSE") == lic_bytes
            assert zf.read("freight/THIRD_PARTY_NOTICES.txt") == notices_bytes
            for info in zf.infolist():
                assert info.date_time == (2026, 1, 1, 0, 0, 0)

        lines = raw_sums.decode("utf-8").splitlines()
        assert len(lines) == 5
        expected = {
            zip_path.name: hashlib.sha256(first_zip).hexdigest(),
            "version.dll": hashlib.sha256(proxy_bytes).hexdigest(),
            "freight/freight.dll": hashlib.sha256(core_bytes).hexdigest(),
            "freight/LICENSE": hashlib.sha256(lic_bytes).hexdigest(),
            "freight/THIRD_PARTY_NOTICES.txt": hashlib.sha256(notices_bytes).hexdigest(),
        }
        parsed = {}
        for line in lines:
            digest, name = line.split("  ", 1)
            parsed[name] = digest
        assert parsed == expected

        # Reject non-PE, x86, or non-DLL bootstrap binaries.
        for bad_proxy in (
            b"not a freight proxy",
            _build_pe64(PROXY_MARKER, machine=0x014C),
            _build_pe64(PROXY_MARKER, characteristics=0x0022),
        ):
            (dist / "version.dll").write_bytes(bad_proxy)
            try:
                package_release(tag="v0.1.1", dist_dir=dist, output_dir=out, license_path=lic, notices_path=notices)
            except ValueError:
                pass
            else:
                raise AssertionError("Expected ValueError for invalid proxy DLL")
        (dist / "version.dll").write_bytes(proxy_bytes)

        # Reject missing or tampered embedded resources in core DLL.
        tampered = dict(rcdata)
        tampered[304] = b"tampered-tab-override"
        (dist / "freight" / "freight.dll").write_bytes(_build_pe64(core_payload, rcdata=tampered))
        try:
            package_release(tag="v0.1.1", dist_dir=dist, output_dir=out, license_path=lic, notices_path=notices)
        except ValueError:
            pass
        else:
            raise AssertionError("Expected ValueError for tampered embedded resource")

        # Reject mismatched or missing target game profile hash in core DLL.
        (dist / "freight" / "freight.dll").write_bytes(core_bytes)
        try:
            package_release(
                tag="v0.1.1", profile="1.15.1", dist_dir=dist, output_dir=out,
                license_path=lic, notices_path=notices, repo_root=ROOT,
            )
        except ValueError:
            pass
        else:
            raise AssertionError("Expected ValueError for 1.15.3 core packaged as 1.15.1")
        (dist / "freight" / "freight.dll").write_bytes(_build_pe64(CORE_MARKER + b"\n\x00", rcdata=rcdata))
        try:
            package_release(
                tag="v0.1.1", profile="1.15.3", dist_dir=dist, output_dir=out,
                license_path=lic, notices_path=notices, repo_root=ROOT,
            )
        except ValueError:
            pass
        else:
            raise AssertionError("Expected ValueError for core missing profile hash")


def test_release_notes() -> None:
    rendered = render("v0.1", archive_name("v0.1"), "NoFires/victoria3-logistics-system", ROOT)
    assert "## v0.1" in rendered
    assert "### 简体中文" in rendered and "### English" in rendered
    assert "version_orig.dll" in rendered
    assert "economy_beta=1" not in rendered and "默认关闭经济写入" in rendered
    assert "economy writes default to OFF" in rendered
    assert "。）。" not in rendered and ".)." not in rendered
    assert "https://github.com/NoFires/victoria3-logistics-system/blob/v0.1/README.md" in rendered
    assert "https://github.com/NoFires/victoria3-logistics-system/blob/v0.1/docs/RESULTS.md" in rendered
    assert "https://github.com/NoFires/victoria3-logistics-system/blob/v0.1/docs/en/RESULTS.md" in rendered
    assert "](../README.md)" not in rendered

    latest = render("v0.1.1", archive_name("v0.1.1"), "NoFires/victoria3-logistics-system", ROOT)
    assert "economy_beta=1" in latest and "economy_settle=1" in latest
    assert "Default-on single-player logistics economy" in latest or "single-player logistics economy is enabled by default" in latest
    assert "SHA256SUMS-plugin.txt" not in latest
    assert "。）。" not in latest and ".)." not in latest

    # Dual-package release notes (optional 5th arg plugin_archive + CLI --plugin-archive).
    plugin_zip = archive_name("v0.1.1", plugin=True)
    dual = render("v0.1.1", archive_name("v0.1.1"), "NoFires/victoria3-logistics-system", ROOT, plugin_archive=plugin_zip)
    assert plugin_zip in dual
    assert "SHA256SUMS.txt" in dual and "SHA256SUMS-plugin.txt" in dual
    assert "binaries/V3Performance/plugins/v3_freight/" in dual
    assert "`hook,gfx,config,content,gui`" in dual
    assert "`hook,gfx,config,content`" not in dual
    assert "README.md#v3modframework-v3mf-v2-插件安装" in dual
    assert "README.en.md#v3modframework-v3mf-v2-plugin-installation" in dual
    assert "。）。" not in dual and ".)." not in dual

    # Fallback note when English changelog lacks the matching tag entry, plus CLI LF/mkdir check.
    with tempfile.TemporaryDirectory(prefix="freight-notes-test-") as tmp:
        fake_root = Path(tmp)
        (fake_root / "docs/en").mkdir(parents=True)
        (fake_root / "docs/CHANGELOG.md").write_text(
            "## v0.9-rc1\n\n- 调试面板默认关闭，中文条目 [结果](RESULTS.md) <a href=\"STATUS.md\">s</a>\n",
            encoding="utf-8",
        )
        (fake_root / "docs/en/CHANGELOG.md").write_text("## v0.1\n\n- older\n", encoding="utf-8")
        fb = render("v0.9-rc1", "pkg.zip", "owner/repo", fake_root)
        assert "economy_beta=1" in fb and "此版本默认关闭经济写入" not in fb
        assert "。）。" not in fb and ".)." not in fb
        assert "No matching `v0.9-rc1` entry" in fb
        assert "https://github.com/owner/repo/blob/v0.9-rc1/docs/RESULTS.md" in fb
        assert 'href="https://github.com/owner/repo/blob/v0.9-rc1/docs/STATUS.md"' in fb
        (fake_root / "docs/CHANGELOG.md").write_text(
            "## v0.9-rc2\n\n- 默认开启单机物流经济，兼容旧版经济写入默认关闭说明\n",
            encoding="utf-8",
        )
        explicit_on = render("v0.9-rc2", "pkg.zip", "owner/repo", fake_root)
        assert "economy_beta=1" in explicit_on and "此版本默认关闭经济写入" not in explicit_on
        cli_out = fake_root / "nested/dir/NOTES.md"
        subprocess.run(
            [sys.executable, "-B", str(ROOT / "tools/release_notes.py"),
             "v0.1.1", archive_name("v0.1.1"), "NoFires/victoria3-logistics-system", str(cli_out)],
            check=True,
        )
        assert cli_out.is_file() and b"\r" not in cli_out.read_bytes()
        assert "SHA256SUMS-plugin.txt" not in cli_out.read_text(encoding="utf-8")

        cli_dual = fake_root / "nested/dir/NOTES-dual.md"
        subprocess.run(
            [
                sys.executable,
                "-B",
                str(ROOT / "tools/release_notes.py"),
                "v0.1.1",
                archive_name("v0.1.1"),
                "NoFires/victoria3-logistics-system",
                str(cli_dual),
                "--plugin-archive",
                plugin_zip,
            ],
            check=True,
        )
        dual_text = cli_dual.read_text(encoding="utf-8")
        assert cli_dual.is_file() and b"\r" not in cli_dual.read_bytes()
        assert plugin_zip in dual_text and "SHA256SUMS-plugin.txt" in dual_text

    for bad_tag, bad_archive, bad_repo, bad_plugin in (
        ("bad-tag", "test.zip", "owner/repo", None),
        ("v99.99.99", "test.zip", "owner/repo", None),
        ("v0.1", "bad`name.zip", "owner/repo", None),
        ("v0.1", "test.zip", "invalid-repo", None),
        ("v0.1", "test.zip", "owner/repo", "../bad.zip"),
        ("v0.1", "test.zip", "owner/repo", "bad`plugin.zip"),
    ):
        try:
            render(bad_tag, bad_archive, bad_repo, ROOT, plugin_archive=bad_plugin)
        except ValueError:
            pass
        else:
            raise AssertionError(
                f"Expected ValueError for {(bad_tag, bad_archive, bad_repo, bad_plugin)!r}"
            )


def _populate_mock_sdk_headers(sdk_root: Path, repo_root: Path = ROOT) -> int:
    """Copy mirrored V3MF headers from native/third_party/v3mf/ into a mock <sdk>/{include,sdk}/ tree."""
    local_dir = repo_root / "native" / "third_party" / "v3mf"
    inc_dir = sdk_root / "include"
    sdk_dir = sdk_root / "sdk"
    inc_dir.mkdir(parents=True, exist_ok=True)
    sdk_dir.mkdir(parents=True, exist_ok=True)
    count = 0
    for entry in sorted(local_dir.iterdir(), key=lambda p: p.name.lower()):
        if not entry.is_file() or entry.suffix.lower() not in (".h", ".hpp"):
            continue
        dst_dir = inc_dir if entry.name in ("v3mf.h", "v3mf.hpp") else sdk_dir
        (dst_dir / entry.name).write_bytes(entry.read_bytes())
        count += 1
    return count


def test_package_plugin_release() -> None:
    assert PLUGIN_CAPABILITY_SYSTEM_DLLS == {
        "gfx": frozenset({"d3d11.dll", "dxgi.dll", "d3dcompiler_47.dll", "dwmapi.dll"})
    }
    assert PLUGIN_EXPECTED_CAPABILITIES == frozenset({"hook", "gfx", "config", "content", "gui"})
    with tempfile.TemporaryDirectory(prefix="freight-plugin-release-test-") as tmp:
        base = Path(tmp)
        plugin_dir = base / "dist-plugin" / "V3Performance" / "plugins" / "v3_freight"
        plugin_dir.mkdir(parents=True)
        rcdata = _repo_rcdata()
        profile_hashes = extract_profile_hashes(ROOT)
        core_payload = CORE_MARKER + b"\n" + profile_hashes["1.15.3"] + b"\x00"
        good_exports = ["v3mf_plugin_manifest", "v3mf_plugin_load"]
        good_imports = ["KERNEL32.dll", "USER32.dll", "ole32.dll"]
        v2_flags = V3MF_FLAG_REQUIRE_BUILD | V3MF_FLAG_EARLY_INIT
        good_pe_manifest = {
            "id": "v3_freight",
            "version": "0.1.1",
            "flags": v2_flags,
            "min_api_version": 2,
            "game_builds": "release/1.15.3;6b0d428d-612f000",
            "capabilities": "hook,gfx,config,content,gui",
        }
        dll_bytes = _build_pe64(
            core_payload, rcdata=rcdata, exports=good_exports, imports=good_imports, manifest=good_pe_manifest
        )
        lic_bytes = (ROOT / "LICENSE").read_bytes()
        notices_bytes = (ROOT / "THIRD_PARTY_NOTICES.txt").read_bytes()

        def build_manifest(target_dll_bytes: bytes = dll_bytes, *, omit: tuple[str, ...] = (), **overrides) -> bytes:
            m = {
                "schema_version": 1,
                "id": "v3_freight",
                "name": "V3 Freight Logistics",
                "version": "0.1.1",
                "author": "NoFires",
                "dll": PLUGIN_DLL_NAME,
                "dll_sha256": hashlib.sha256(target_dll_bytes).hexdigest(),
                "min_api_version": 2,
                "early_init": True,
                "require_build": True,
                "capabilities": ["hook", "gfx", "config", "content", "gui"],
                "dependencies": [],
                "optional_dependencies": ["v3_memory", "v3_simulation", "v3_rendering", "v3mf-overlay"],
                "game_builds": "release/1.15.3;6b0d428d-612f000",
                "load_order": 200,
            }
            for key in omit:
                m.pop(key, None)
            m.update(overrides)
            return (json.dumps(m, indent=2) + "\n").encode("utf-8")

        def write_manifest(target_dir: Path = plugin_dir, target_dll_bytes: bytes = dll_bytes, *, omit: tuple[str, ...] = (), **overrides) -> bytes:
            raw = build_manifest(target_dll_bytes, omit=omit, **overrides)
            (target_dir / "plugin.json").write_bytes(raw)
            return raw

        (plugin_dir / PLUGIN_DLL_NAME).write_bytes(dll_bytes)
        # Put stale notice copies inside plugin_dir to confirm packager reads base_root instead.
        (plugin_dir / "LICENSE").write_bytes(b"STALE LICENSE\n")
        (plugin_dir / "THIRD_PARTY_NOTICES.txt").write_bytes(b"STALE NOTICES\n")
        manifest_bytes = write_manifest()

        zip_path, sums_path = package_plugin_release(
            tag="v0.1.1",
            dist_dir=base / "dist-plugin",
            output_dir=base / "out1",
            repo_root=ROOT,
        )
        assert zip_path.name == archive_name("v0.1.1", plugin=True)
        assert sums_path.name == PLUGIN_SUMS_NAME
        assert "v3mf-plugin" in zip_path.name
        first_zip = zip_path.read_bytes()
        zip_path2, sums_path2 = package_plugin_release(
            tag="v0.1.1",
            dist_dir=base / "dist-plugin",
            output_dir=base / "out2",
            repo_root=ROOT,
        )
        assert zip_path2.read_bytes() == first_zip, "Plugin ZIP output must be reproducible"
        assert sums_path2.name == PLUGIN_SUMS_NAME

        expected_names = [
            f"{PLUGIN_ARC_DIR}/{PLUGIN_DLL_NAME}",
            f"{PLUGIN_ARC_DIR}/plugin.json",
            f"{PLUGIN_ARC_DIR}/LICENSE",
            f"{PLUGIN_ARC_DIR}/THIRD_PARTY_NOTICES.txt",
        ]
        with zipfile.ZipFile(zip_path) as zf:
            assert zf.namelist() == expected_names
            assert "version.dll" not in zf.namelist()
            assert zf.read(expected_names[0]) == dll_bytes
            assert zf.read(expected_names[1]) == manifest_bytes
            assert zf.read(expected_names[2]) == lic_bytes
            assert zf.read(expected_names[3]) == notices_bytes
            for info in zf.infolist():
                assert info.date_time == (2026, 1, 1, 0, 0, 0)

        raw_sums = sums_path.read_bytes()
        assert b"\r" not in raw_sums
        parsed = dict(line.split("  ", 1)[::-1] for line in raw_sums.decode("utf-8").splitlines())
        assert parsed == {
            zip_path.name: hashlib.sha256(first_zip).hexdigest(),
            expected_names[0]: hashlib.sha256(dll_bytes).hexdigest(),
            expected_names[1]: hashlib.sha256(manifest_bytes).hexdigest(),
            expected_names[2]: hashlib.sha256(lic_bytes).hexdigest(),
            expected_names[3]: hashlib.sha256(notices_bytes).hexdigest(),
        }

        # Standalone and plugin packages share one output dir without clobbering checksum manifests.
        standalone_dist = base / "dist-standalone"
        (standalone_dist / "freight").mkdir(parents=True)
        (standalone_dist / "version.dll").write_bytes(_build_pe64(PROXY_MARKER + b"\r\n\x00"))
        (standalone_dist / "freight" / "freight.dll").write_bytes(_build_pe64(core_payload, rcdata=rcdata))
        shared_out = base / "shared_out"
        s_zip, s_sums = package_release(tag="v0.1.1", dist_dir=standalone_dist, output_dir=shared_out, repo_root=ROOT)
        p_zip, p_sums = package_plugin_release(tag="v0.1.1", dist_dir=base / "dist-plugin", output_dir=shared_out, repo_root=ROOT)
        assert s_sums.name == STANDALONE_SUMS_NAME and p_sums.name == PLUGIN_SUMS_NAME
        assert s_sums.is_file() and p_sums.is_file() and s_zip != p_zip

        # Comma-separated string capabilities, reordered game_builds, and list game_builds are accepted.
        for ok_overrides in (
            {"capabilities": "hook,gfx,config,content,gui"},
            {"game_builds": "6b0d428d-612f000;release/1.15.3"},
            {"game_builds": ["release/1.15.3", "6b0d428d-612f000"]},
        ):
            verify_plugin_bundle(dll_bytes, build_manifest(**ok_overrides), "ok-variant")

        # Dual-manifest gfx allows all four capability-gated graphics DLLs in generic mode,
        # while v3_freight's locked v2 contract forbids static graphics imports (must load dynamically).
        gfx_dll = _build_pe64(
            core_payload,
            rcdata=rcdata,
            exports=good_exports,
            imports=good_imports + ["d3d11.dll", "dxgi.dll", "D3DCOMPILER_47.dll", "dwmapi.dll"],
            manifest=good_pe_manifest,
        )
        gfx_manifest = build_manifest(gfx_dll)
        verify_plugin_bundle(gfx_dll, gfx_manifest, "dual-gfx-allowed")
        for gfx_lib in ("d3d11.dll", "dxgi.dll", "D3DCOMPILER_47.dll", "dwmapi.dll"):
            static_gfx_dll = _build_pe64(
                core_payload,
                rcdata=rcdata,
                exports=good_exports,
                imports=good_imports + [gfx_lib],
                manifest=good_pe_manifest,
            )
            try:
                verify_plugin_bundle(
                    static_gfx_dll,
                    build_manifest(static_gfx_dll),
                    f"v2-static-gfx-{gfx_lib}",
                    require_v2_contract=True,
                )
            except ValueError:
                pass
            else:
                raise AssertionError(f"Expected ValueError for static graphics import {gfx_lib} under v2 contract")

        # Dual-manifest without gfx passes with base system DLLs only.
        no_gfx_pm = {**good_pe_manifest, "capabilities": "hook,config,content"}
        no_gfx_dll = _build_pe64(
            core_payload, rcdata=rcdata, exports=good_exports, imports=good_imports, manifest=no_gfx_pm
        )
        verify_plugin_bundle(
            no_gfx_dll,
            build_manifest(no_gfx_dll, capabilities=["hook", "config", "content"]),
            "no-gfx-base-imports",
        )

        # Dual-manifest without gfx must reject every gfx-gated DLL.
        for gfx_lib in ("d3d11.dll", "dxgi.dll", "D3DCOMPILER_47.dll", "dwmapi.dll"):
            bad_gfx_dll = _build_pe64(
                core_payload,
                rcdata=rcdata,
                exports=good_exports,
                imports=good_imports + [gfx_lib],
                manifest=no_gfx_pm,
            )
            try:
                verify_plugin_bundle(
                    bad_gfx_dll,
                    build_manifest(bad_gfx_dll, capabilities=["hook", "config", "content"]),
                    f"no-gfx-{gfx_lib}",
                )
            except ValueError:
                pass
            else:
                raise AssertionError(f"Expected ValueError for ungranted graphics import {gfx_lib}")

        # Single-manifest gfx (PE only or JSON only) must be rejected with or without graphics imports.
        for pe_caps, json_caps, imp_list in (
            ("hook,gfx,config,content", ["hook", "config", "content"], good_imports + ["d3d11.dll"]),
            ("hook,gfx,config,content", ["hook", "config", "content"], good_imports),
            ("hook,config,content", ["hook", "gfx", "config", "content"], good_imports + ["d3d11.dll"]),
            ("hook,config,content", ["hook", "gfx", "config", "content"], good_imports),
        ):
            mismatch_dll = _build_pe64(
                core_payload,
                rcdata=rcdata,
                exports=good_exports,
                imports=imp_list,
                manifest={**good_pe_manifest, "capabilities": pe_caps},
            )
            try:
                verify_plugin_bundle(
                    mismatch_dll,
                    build_manifest(mismatch_dll, capabilities=json_caps),
                    "single-manifest-gfx",
                )
            except ValueError:
                pass
            else:
                raise AssertionError(f"Expected ValueError for mismatched gfx ({pe_caps!r} vs {json_caps!r})")

        # package_plugin_release() enforces the locked 5-capability v3_freight v2 contract
        # (rejecting legacy 4-capability bundles without 'gui' as well as escalated 'patch').
        for degraded_pm, degraded_json in (
            ({**good_pe_manifest, "min_api_version": 1}, {"min_api_version": 1}),
            ({**good_pe_manifest, "flags": V3MF_FLAG_REQUIRE_BUILD}, {"early_init": False}),
            ({**good_pe_manifest, "flags": V3MF_FLAG_EARLY_INIT}, {"require_build": False}),
            ({**good_pe_manifest, "flags": 0}, {"early_init": False, "require_build": False}),
            ({**good_pe_manifest, "capabilities": "hook"}, {"capabilities": ["hook"]}),
            ({**good_pe_manifest, "capabilities": "hook,gfx,config"}, {"capabilities": ["hook", "gfx", "config"]}),
            (
                {**good_pe_manifest, "capabilities": "hook,gfx,config,content"},
                {"capabilities": ["hook", "gfx", "config", "content"]},
            ),
            (
                {**good_pe_manifest, "capabilities": "hook,gfx,config,content,gui,patch"},
                {"capabilities": ["hook", "gfx", "config", "content", "gui", "patch"]},
            ),
        ):
            degraded_dll = _build_pe64(
                core_payload,
                rcdata=rcdata,
                exports=good_exports,
                imports=good_imports,
                manifest=degraded_pm,
            )
            degraded_manifest = build_manifest(degraded_dll, **degraded_json)
            # Generic verifier still accepts coherent non-v2/subset manifests.
            verify_plugin_bundle(degraded_dll, degraded_manifest, "generic-coherent")
            # Release packager enforces the locked v3_freight v2 contract and must reject them.
            (plugin_dir / PLUGIN_DLL_NAME).write_bytes(degraded_dll)
            (plugin_dir / "plugin.json").write_bytes(degraded_manifest)
            try:
                package_plugin_release(
                    tag="v0.1.1",
                    dist_dir=base / "dist-plugin",
                    output_dir=base / "bad_v2_contract",
                    repo_root=ROOT,
                )
            except ValueError:
                pass
            else:
                raise AssertionError(
                    f"Expected ValueError from locked v2 contract for pm={degraded_pm} json={degraded_json}"
                )

        # PE COFF header hardening aligned with v3mf_manager.py:parse_pe_summary(plugin=True).
        for bad_pe_label, bad_pe_bytes in (
            ("non-dll", _build_pe64(core_payload, rcdata=rcdata, exports=good_exports, imports=good_imports, manifest=good_pe_manifest, characteristics=0x0022)),
            ("zero-sections", _build_pe64(core_payload, rcdata=rcdata, exports=good_exports, imports=good_imports, manifest=good_pe_manifest, num_sections_override=0)),
            ("too-many-sections", _build_pe64(core_payload, rcdata=rcdata, exports=good_exports, imports=good_imports, manifest=good_pe_manifest, num_sections_override=97)),
            ("small-lfanew", _build_pe64(core_payload, rcdata=rcdata, exports=good_exports, imports=good_imports, manifest=good_pe_manifest, e_lfanew=0x20)),
            ("truncated-pe", b"MZ" + b"\x00" * 0x80),
        ):
            assert not (0x0022 & IMAGE_FILE_DLL)
            try:
                _parse_pe64_dirs(bad_pe_bytes, bad_pe_label)
            except ValueError:
                pass
            else:
                raise AssertionError(f"Expected ValueError from PE COFF hardening for {bad_pe_label}")
            if bad_pe_label == "non-dll":
                try:
                    verify_plugin_bundle(bad_pe_bytes, build_manifest(bad_pe_bytes), bad_pe_label, require_v2_contract=True)
                except ValueError:
                    pass
                else:
                    raise AssertionError("Expected verify_plugin_bundle to reject non-DLL PE image")

        oversized_pe = b"MZ" + b"\x00" * MAX_PE_IMAGE_BYTES
        try:
            _parse_pe64_dirs(oversized_pe, "oversized-pe")
        except ValueError:
            pass
        else:
            raise AssertionError("Expected ValueError for PE image exceeding 128 MiB limit")
        del oversized_pe

        # Restore baseline DLL + manifest before running remaining negative checks.
        (plugin_dir / PLUGIN_DLL_NAME).write_bytes(dll_bytes)
        write_manifest()

        # Reject missing export, forwarded export, forbidden runtime DLL (even with gfx),
        # non-allowlisted DLL, and invalid PE manifest fields.
        for bad_exports, bad_imports, bad_fwd, bad_pm in (
            (["v3mf_plugin_load"], good_imports, None, good_pe_manifest),
            (["v3mf_plugin_manifest"], good_imports, None, good_pe_manifest),
            (good_exports, good_imports, {"v3mf_plugin_load"}, good_pe_manifest),
            (good_exports, ["KERNEL32.dll", "libstdc++-6.dll"], None, good_pe_manifest),
            (good_exports, ["KERNEL32.dll", "vcruntime140.dll"], None, good_pe_manifest),
            (good_exports, ["KERNEL32.dll", "libwinpthread-1.dll"], None, good_pe_manifest),
            (good_exports, ["KERNEL32.dll", "winhttp.dll"], None, good_pe_manifest),
            (good_exports, good_imports, None, {**good_pe_manifest, "id": "other_id"}),
            (good_exports, good_imports, None, {**good_pe_manifest, "version": "9.9.9"}),
            (good_exports, good_imports, None, {**good_pe_manifest, "struct_size": 48}),
            (good_exports, good_imports, None, {**good_pe_manifest, "min_api_version": 0}),
            (good_exports, good_imports, None, {**good_pe_manifest, "min_api_version": 3}),
            (good_exports, good_imports, None, {**good_pe_manifest, "flags": V3MF_FLAG_REQUIRE_BUILD}),
            (good_exports, good_imports, None, {**good_pe_manifest, "flags": V3MF_FLAG_EARLY_INIT}),
            (good_exports, good_imports, None, {**good_pe_manifest, "dependencies": "v3_freight"}),
            (good_exports, good_imports, None, {**good_pe_manifest, "dependencies": ";".join(f"dep_{i}" for i in range(17))}),
        ):
            bad_dll = _build_pe64(
                core_payload,
                rcdata=rcdata,
                exports=bad_exports,
                imports=bad_imports,
                forwarded_exports=bad_fwd,
                manifest=bad_pm,
            )
            (plugin_dir / PLUGIN_DLL_NAME).write_bytes(bad_dll)
            write_manifest(target_dll_bytes=bad_dll)
            try:
                package_plugin_release(tag="v0.1.1", dist_dir=base / "dist-plugin", output_dir=base / "bad", repo_root=ROOT)
            except ValueError:
                pass
            else:
                raise AssertionError(
                    f"Expected ValueError for exports={bad_exports} imports={bad_imports} fwd={bad_fwd} pm={bad_pm}"
                )

        (plugin_dir / PLUGIN_DLL_NAME).write_bytes(dll_bytes)
        for bad_omit, bad_field in (
            ((), {"dll_sha256": "0" * 64}),
            ((), {"author": "WrongAuthor"}),
            ((), {"author": 123}),
            ((), {"min_api_version": 1}),
            ((), {"min_api_version": True}),
            ((), {"early_init": False}),
            ((), {"early_init": "true"}),
            (("early_init",), {}),
            ((), {"require_build": False}),
            ((), {"require_build": 1}),
            (("require_build",), {}),
            ((), {"capabilities": ["gfx", "config", "content"]}),
            ((), {"capabilities": ["hook", "gfx", "config", "content", "unknown_cap"]}),
            ((), {"capabilities": ["hook", ""]}),
            ((), {"game_builds": ["release/1.15.3;6b0d428d-612f000"]}),
            ((), {"game_builds": "release/1.15.1"}),
            ((), {"game_builds": ""}),
            ((), {"dependencies": ["V3_FREIGHT"]}),
            ((), {"dependencies": [f"dep_{i}" for i in range(17)]}),
            ((), {"optional_dependencies": ["v3_freight"]}),
            ((), {"optional_dependencies": [f"opt_{i}" for i in range(17)]}),
            ((), {"optional_dependencies": [""]}),
            ((), {"id": "wrong_id"}),
            ((), {"dll": "freight.dll"}),
        ):
            write_manifest(omit=bad_omit, **bad_field)
            try:
                package_plugin_release(tag="v0.1.1", dist_dir=base / "dist-plugin", output_dir=base / "bad", repo_root=ROOT)
            except ValueError:
                pass
            else:
                raise AssertionError(f"Expected ValueError for bad manifest omit={bad_omit} field={bad_field}")

        # Zero-source framework directory switch: --framework-dir V3ModFramework + --v3mf-sdk hook
        # (including full 22-header SHA-256 verification against <sdk>/{include,sdk}/).
        v3mf_dir = base / "dist-v3mf" / "V3ModFramework" / "plugins" / "v3_freight"
        v3mf_dir.mkdir(parents=True)
        (v3mf_dir / PLUGIN_DLL_NAME).write_bytes(dll_bytes)
        v3mf_manifest = write_manifest(target_dir=v3mf_dir)
        mock_sdk = base / "mock_v3mf_sdk"
        (mock_sdk / "tools").mkdir(parents=True)
        copied_headers = _populate_mock_sdk_headers(mock_sdk, ROOT)
        assert copied_headers == 22, f"Expected 22 mirrored V3MF SDK headers, found {copied_headers}"
        marker_file = base / "sdk_checked.txt"
        (mock_sdk / "tools" / "v3mf_build.py").write_text(
            "import json, sys\n"
            "from pathlib import Path\n"
            "idx = sys.argv.index('--check-plugin')\n"
            "target = sys.argv[idx + 1]\n"
            f"Path({str(marker_file)!r}).write_text(target, encoding='utf-8')\n"
            "print(json.dumps({'ok': True, 'plugin_dir': target}))\n",
            encoding="utf-8",
        )
        assert len(verify_v3mf_sdk_headers(mock_sdk, ROOT)) == 22
        v3mf_zip, v3mf_sums = package_plugin_release(
            tag="v0.1.1",
            dist_dir=base / "dist-v3mf",
            output_dir=base / "out_v3mf",
            repo_root=ROOT,
            framework_dir="V3ModFramework",
            v3mf_sdk=mock_sdk,
        )
        assert marker_file.read_text(encoding="utf-8") == str(v3mf_dir.resolve())
        assert v3mf_sums.name == PLUGIN_SUMS_NAME
        v3mf_arc = plugin_arc_dir("V3ModFramework")
        assert v3mf_arc == "V3ModFramework/plugins/v3_freight"
        with zipfile.ZipFile(v3mf_zip) as zf:
            assert zf.namelist() == [
                f"{v3mf_arc}/{PLUGIN_DLL_NAME}",
                f"{v3mf_arc}/plugin.json",
                f"{v3mf_arc}/LICENSE",
                f"{v3mf_arc}/THIRD_PARTY_NOTICES.txt",
            ]
            assert zf.read(f"{v3mf_arc}/plugin.json") == v3mf_manifest

        # Standalone CLI --check-sdk-headers --v3mf-sdk verification.
        hdr_cli = subprocess.run(
            [
                sys.executable,
                "-B",
                str(ROOT / "tools/package_release.py"),
                "--check-sdk-headers",
                "--v3mf-sdk",
                str(mock_sdk),
            ],
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
        )
        assert "verified 22 V3MF SDK headers" in hdr_cli.stdout

        # Header drift detection: SHA-256 mismatch, extra local header, missing local header, missing dir.
        panel_hdr = mock_sdk / "sdk" / "v3mf_panel.h"
        orig_panel_bytes = panel_hdr.read_bytes()
        panel_hdr.write_bytes(orig_panel_bytes + b"\n// drift\n")
        try:
            package_plugin_release(
                tag="v0.1.1",
                dist_dir=base / "dist-v3mf",
                output_dir=base / "bad_hdr_sha",
                repo_root=ROOT,
                framework_dir="V3ModFramework",
                v3mf_sdk=mock_sdk,
            )
        except ValueError as exc:
            assert "sha256_mismatch" in str(exc) and "v3mf_panel.h" in str(exc)
        else:
            raise AssertionError("Expected ValueError for V3MF SDK header SHA-256 mismatch")

        panel_hdr.unlink()
        try:
            verify_v3mf_sdk_headers(mock_sdk, ROOT)
        except ValueError as exc:
            assert "extra=" in str(exc) and "v3mf_panel.h" in str(exc)
        else:
            raise AssertionError("Expected ValueError when local mirror has an extra header")
        panel_hdr.write_bytes(orig_panel_bytes)

        future_hdr = mock_sdk / "sdk" / "v3mf_future.h"
        future_hdr.write_text("#pragma once\n", encoding="utf-8")
        try:
            verify_v3mf_sdk_headers(mock_sdk, ROOT)
        except ValueError as exc:
            assert "missing=" in str(exc) and "v3mf_future.h" in str(exc)
        else:
            raise AssertionError("Expected ValueError when local mirror is missing an upstream SDK header")
        future_hdr.unlink()

        no_headers_sdk = base / "no_headers_sdk"
        (no_headers_sdk / "tools").mkdir(parents=True)
        (no_headers_sdk / "tools" / "v3mf_build.py").write_text(
            "import json\nprint(json.dumps({'ok': True}))\n", encoding="utf-8"
        )
        try:
            package_plugin_release(
                tag="v0.1.1",
                dist_dir=base / "dist-v3mf",
                output_dir=base / "bad_no_headers",
                repo_root=ROOT,
                framework_dir="V3ModFramework",
                v3mf_sdk=no_headers_sdk,
            )
        except FileNotFoundError:
            pass
        else:
            raise AssertionError("Expected FileNotFoundError when --v3mf-sdk lacks include/ or sdk/")

        # CLI --plugin --framework-dir V3ModFramework --v3mf-sdk end-to-end test.
        cli_out = base / "out_v3mf_cli"
        subprocess.run(
            [
                sys.executable,
                "-B",
                str(ROOT / "tools/package_release.py"),
                "--plugin",
                "--tag",
                "v0.1.1",
                "--framework-dir",
                "V3ModFramework",
                "--v3mf-sdk",
                str(mock_sdk),
                "--dist-dir",
                str(base / "dist-v3mf"),
                "--output-dir",
                str(cli_out),
            ],
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        assert (cli_out / PLUGIN_SUMS_NAME).is_file()

        # Reject invalid framework_dir names and failing/missing --v3mf-sdk checks.
        for bad_fw in ("", ".", "..", "../escape", "a/b", "V3 Mod"):
            try:
                package_plugin_release(
                    tag="v0.1.1",
                    dist_dir=base / "dist-v3mf",
                    output_dir=base / "bad_fw",
                    repo_root=ROOT,
                    framework_dir=bad_fw,
                )
            except ValueError:
                pass
            else:
                raise AssertionError(f"Expected ValueError for invalid framework_dir {bad_fw!r}")

        fail_sdk = base / "fail_v3mf_sdk"
        (fail_sdk / "tools").mkdir(parents=True)
        _populate_mock_sdk_headers(fail_sdk, ROOT)
        (fail_sdk / "tools" / "v3mf_build.py").write_text(
            "import json, sys\n"
            "print(json.dumps({'ok': False, 'errors': ['synthetic failure']}))\n"
            "sys.exit(1)\n",
            encoding="utf-8",
        )
        try:
            package_plugin_release(
                tag="v0.1.1",
                dist_dir=base / "dist-v3mf",
                output_dir=base / "bad_sdk",
                repo_root=ROOT,
                framework_dir="V3ModFramework",
                v3mf_sdk=fail_sdk,
            )
        except ValueError:
            pass
        else:
            raise AssertionError("Expected ValueError when v3mf_build.py --check-plugin fails")

        # Exit code 0 with non-JSON output (or missing ok: true) must fail closed.
        for bad_sdk_name, bad_script in (
            ("nonjson_v3mf_sdk", "print('not json output')\n"),
            ("missing_ok_v3mf_sdk", "import json\nprint(json.dumps({'mode': 'static'}))\n"),
        ):
            bad_sdk = base / bad_sdk_name
            (bad_sdk / "tools").mkdir(parents=True)
            _populate_mock_sdk_headers(bad_sdk, ROOT)
            (bad_sdk / "tools" / "v3mf_build.py").write_text(bad_script, encoding="utf-8")
            try:
                package_plugin_release(
                    tag="v0.1.1",
                    dist_dir=base / "dist-v3mf",
                    output_dir=base / "bad_sdk",
                    repo_root=ROOT,
                    framework_dir="V3ModFramework",
                    v3mf_sdk=bad_sdk,
                )
            except ValueError:
                pass
            else:
                raise AssertionError(f"Expected fail-closed ValueError for {bad_sdk_name}")

        missing_checker_sdk = base / "missing_checker_sdk"
        _populate_mock_sdk_headers(missing_checker_sdk, ROOT)
        for missing_sdk_path in (base / "missing_sdk", missing_checker_sdk):
            try:
                package_plugin_release(
                    tag="v0.1.1",
                    dist_dir=base / "dist-v3mf",
                    output_dir=base / "bad_sdk",
                    repo_root=ROOT,
                    framework_dir="V3ModFramework",
                    v3mf_sdk=missing_sdk_path,
                )
            except FileNotFoundError:
                pass
            else:
                raise AssertionError(f"Expected FileNotFoundError when --v3mf-sdk is incomplete: {missing_sdk_path}")

        for bad_args in (
            ["--tag", "v0.1.1", "--framework-dir", "V3ModFramework"],
            ["--check-sdk-headers"],
            ["--check-sdk-headers", "--v3mf-sdk", str(mock_sdk), "--plugin", "--tag", "v0.1.1"],
        ):
            bad_cli = subprocess.run(
                [sys.executable, "-B", str(ROOT / "tools/package_release.py"), *bad_args],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                check=False,
            )
            assert bad_cli.returncode != 0, f"Invalid CLI args must be rejected: {bad_args}"


def main() -> int:
    test_package_release()
    test_package_plugin_release()
    test_release_notes()
    print("PASS release packaging and release notes checks")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

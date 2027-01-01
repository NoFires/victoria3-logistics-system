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
    PLUGIN_ARC_DIR,
    PLUGIN_DLL_NAME,
    PROXY_MARKER,
    archive_name,
    extract_profile_hashes,
    package_plugin_release,
    package_release,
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
) -> bytes:
    """Build a minimal PE32+ image with optional RT_RCDATA, exports, manifest, and imports."""
    image_base = 0x180000000
    dos = bytearray(0x40)
    dos[:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, 0x40)
    opt_size = 112 + 16 * 8
    has_meta = exports is not None or imports is not None or manifest is not None
    num_sections = 1 + (1 if rcdata is not None else 0) + (1 if has_meta else 0)
    pe_hdr = b"PE\x00\x00" + struct.pack("<HHIIIHH", machine, num_sections, 0, 0, 0, opt_size, 0x2022)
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

        # Reject non-PE or x86 bootstrap DLLs.
        for bad_proxy in (b"not a freight proxy", _build_pe64(PROXY_MARKER, machine=0x014C)):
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
    assert "Default-on single-player logistics economy" in latest
    assert "。）。" not in latest and ".)." not in latest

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

    for bad_tag, bad_archive, bad_repo in (
        ("bad-tag", "test.zip", "owner/repo"),
        ("v99.99.99", "test.zip", "owner/repo"),
        ("v0.1", "bad`name.zip", "owner/repo"),
        ("v0.1", "test.zip", "invalid-repo"),
    ):
        try:
            render(bad_tag, bad_archive, bad_repo, ROOT)
        except ValueError:
            pass
        else:
            raise AssertionError(f"Expected ValueError for {(bad_tag, bad_archive, bad_repo)!r}")


def test_package_plugin_release() -> None:
    with tempfile.TemporaryDirectory(prefix="freight-plugin-release-test-") as tmp:
        base = Path(tmp)
        plugin_dir = base / "dist-plugin" / "V3Performance" / "plugins" / "v3_freight"
        plugin_dir.mkdir(parents=True)
        rcdata = _repo_rcdata()
        profile_hashes = extract_profile_hashes(ROOT)
        core_payload = CORE_MARKER + b"\n" + profile_hashes["1.15.3"] + b"\x00"
        good_exports = ["v3mf_plugin_manifest", "v3mf_plugin_load"]
        good_imports = ["KERNEL32.dll", "USER32.dll", "ole32.dll"]
        good_pe_manifest = {
            "id": "v3_freight",
            "version": "0.1.1",
            "game_builds": "release/1.15.3;6b0d428d-612f000",
            "capabilities": "hook,gfx",
        }
        dll_bytes = _build_pe64(
            core_payload, rcdata=rcdata, exports=good_exports, imports=good_imports, manifest=good_pe_manifest
        )
        lic_bytes = (ROOT / "LICENSE").read_bytes()
        notices_bytes = (ROOT / "THIRD_PARTY_NOTICES.txt").read_bytes()

        def write_manifest(**overrides):
            m = {
                "schema_version": 1,
                "id": "v3_freight",
                "name": "V3 Freight Logistics",
                "version": "0.1.1",
                "dll": PLUGIN_DLL_NAME,
                "dll_sha256": hashlib.sha256(dll_bytes).hexdigest(),
                "min_api_version": 1,
                "capabilities": "hook,gfx",
                "game_builds": "release/1.15.3;6b0d428d-612f000",
                "load_order": 200,
            }
            m.update(overrides)
            raw = (json.dumps(m, indent=2) + "\n").encode("utf-8")
            (plugin_dir / "plugin.json").write_bytes(raw)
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
        assert "v3mf-plugin" in zip_path.name
        first_zip = zip_path.read_bytes()
        zip_path2, _ = package_plugin_release(
            tag="v0.1.1",
            dist_dir=base / "dist-plugin",
            output_dir=base / "out2",
            repo_root=ROOT,
        )
        assert zip_path2.read_bytes() == first_zip, "Plugin ZIP output must be reproducible"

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

        # Reject missing export, forwarded export, disallowed import, and bad PE manifest.
        for bad_exports, bad_imports, bad_fwd, bad_pm in (
            (["v3mf_plugin_load"], good_imports, None, good_pe_manifest),
            (["v3mf_plugin_manifest"], good_imports, None, good_pe_manifest),
            (good_exports, good_imports, {"v3mf_plugin_load"}, good_pe_manifest),
            (good_exports, ["KERNEL32.dll", "libstdc++-6.dll"], None, good_pe_manifest),
            (good_exports, ["KERNEL32.dll", "d3d11.dll"], None, good_pe_manifest),
            (good_exports, ["KERNEL32.dll", "D3DCOMPILER_47.dll"], None, good_pe_manifest),
            (good_exports, ["KERNEL32.dll", "dwmapi.dll"], None, good_pe_manifest),
            (good_exports, ["KERNEL32.dll", "winhttp.dll"], None, good_pe_manifest),
            (good_exports, good_imports, None, {**good_pe_manifest, "id": "other_id"}),
            (good_exports, good_imports, None, {**good_pe_manifest, "version": "9.9.9"}),
            (good_exports, good_imports, None, {**good_pe_manifest, "struct_size": 48}),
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
            write_manifest(dll_sha256=hashlib.sha256(bad_dll).hexdigest())
            try:
                package_plugin_release(tag="v0.1.1", dist_dir=base / "dist-plugin", output_dir=base / "bad", repo_root=ROOT)
            except ValueError:
                pass
            else:
                raise AssertionError(
                    f"Expected ValueError for exports={bad_exports} imports={bad_imports} fwd={bad_fwd} pm={bad_pm}"
                )

        (plugin_dir / PLUGIN_DLL_NAME).write_bytes(dll_bytes)
        for bad_field in (
            {"dll_sha256": "0" * 64},
            {"capabilities": ["hook", "gfx"]},
            {"game_builds": ["release/1.15.3;6b0d428d-612f000"]},
            {"game_builds": ""},
            {"id": "wrong_id"},
            {"dll": "freight.dll"},
        ):
            write_manifest(**bad_field)
            try:
                package_plugin_release(tag="v0.1.1", dist_dir=base / "dist-plugin", output_dir=base / "bad", repo_root=ROOT)
            except ValueError:
                pass
            else:
                raise AssertionError(f"Expected ValueError for bad manifest field {bad_field}")


def main() -> int:
    test_package_release()
    test_package_plugin_release()
    test_release_notes()
    print("PASS release packaging and release notes checks")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

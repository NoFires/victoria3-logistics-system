"""Test standalone and V3MF v2 plugin deployment, rollback, and conflict handling with sandbox files only."""
import ctypes
from ctypes import wintypes as w
import hashlib
import json
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def _sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().lower()


def _lock_file(path: Path, share_mode: int):
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateFileW.argtypes = [w.LPCWSTR, w.DWORD, w.DWORD, ctypes.c_void_p, w.DWORD, w.DWORD, w.HANDLE]
    kernel.CreateFileW.restype = w.HANDLE
    kernel.CloseHandle.argtypes = [w.HANDLE]
    kernel.CloseHandle.restype = w.BOOL
    handle = kernel.CreateFileW(str(path), 0x80000000, share_mode, None, 3, 0x80, None)
    assert handle not in (0, w.HANDLE(-1).value), f"CreateFileW failed: {ctypes.get_last_error()}"
    return kernel, handle


def _make_plugin_manifest(dll_bytes: bytes, version: str = "0.1.1") -> bytes:
    obj = {
        "schema_version": 1,
        "id": "v3_freight",
        "name": "V3 Freight Logistics",
        "version": version,
        "author": "NoFires",
        "description": "Victoria 3 freight logistics plugin for V3ModFramework",
        "dll": "v3_freight.dll",
        "dll_sha256": _sha256(dll_bytes),
        "min_api_version": 2,
        "early_init": True,
        "require_build": True,
        "capabilities": ["hook", "gfx", "config", "content"],
        "dependencies": [],
        "optional_dependencies": ["v3_memory", "v3_simulation", "v3_rendering"],
        "game_builds": "release/1.15.3;6b0d428d-612f000",
        "load_order": 200,
    }
    return (json.dumps(obj, indent=2) + "\n").encode("utf-8")


def _test_plugin_deployment(repo: Path, script: Path, game: Path, binary: Path, env: dict, proxy: bytes, core: bytes):
    def deploy(*args, succeeds=True):
        result = subprocess.run(
            ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass",
             "-File", str(script), "-GameRoot", str(game), *args],
            capture_output=True, timeout=20, env=env,
        )
        assert (result.returncode == 0) == succeeds, result.stdout + result.stderr
        return result

    # Invalid -FrameworkDirName rejected (including '.' and '..' path traversal).
    deploy("-Plugin", "-FrameworkDirName", ".", succeeds=False)
    deploy("-Plugin", "-FrameworkDirName", "..", succeeds=False)
    deploy("-Plugin", "-FrameworkDirName", "../evil", succeeds=False)
    deploy("-Plugin", "-FrameworkDirName", "V3 Perf", succeeds=False)
    assert not (game / "plugins").exists()

    # Host version.dll and sibling plugins must NEVER be touched by -Plugin.
    host_version = binary / "version.dll"
    host_version_bytes = b"V3Performance bundled host version.dll"
    host_version.write_bytes(host_version_bytes)
    sibling_dir = binary / "V3Performance/plugins/other_mod"
    sibling_dir.mkdir(parents=True, exist_ok=True)
    sibling_dll = sibling_dir / "other_mod.dll"
    sibling_dll.write_bytes(b"other plugin payload")

    # Missing dist-plugin fails cleanly.
    deploy("-Plugin", succeeds=False)

    # Prepare dist-plugin/V3Performance/plugins/v3_freight.
    dist_plugin = repo / "dist-plugin/V3Performance/plugins/v3_freight"
    dist_plugin.mkdir(parents=True, exist_ok=True)
    plugin_dll_v1 = b"MZ\0" + core + b"plugin-v1"
    manifest_v1 = _make_plugin_manifest(plugin_dll_v1, "0.1.1")
    lic_v1 = b"MIT License v1\n"
    notices_v1 = b"Third Party Notices v1\n"
    (dist_plugin / "v3_freight.dll").write_bytes(plugin_dll_v1)
    (dist_plugin / "plugin.json").write_bytes(manifest_v1)
    (dist_plugin / "LICENSE").write_bytes(lic_v1)
    (dist_plugin / "THIRD_PARTY_NOTICES.txt").write_bytes(notices_v1)

    # Tampered dll_sha256 in plugin.json must be refused with zero files written.
    bad_manifest = _make_plugin_manifest(plugin_dll_v1 + b"tampered", "0.1.1")
    (dist_plugin / "plugin.json").write_bytes(bad_manifest)
    target_dir = binary / "V3Performance/plugins/v3_freight"
    deploy("-Plugin", succeeds=False)
    assert not target_dir.exists()
    (dist_plugin / "plugin.json").write_bytes(manifest_v1)

    # Foreign v3_freight.dll at target blocks both install and uninstall.
    target_dir.mkdir(parents=True, exist_ok=True)
    (target_dir / "v3_freight.dll").write_bytes(b"MZ\0foreign non-freight dll")
    deploy("-Plugin", succeeds=False)
    deploy("-Plugin", "-Uninstall", succeeds=False)
    assert (target_dir / "v3_freight.dll").read_bytes() == b"MZ\0foreign non-freight dll"
    (target_dir / "v3_freight.dll").unlink()

    # Legacy standalone Ironroad version.dll must block -Plugin install to prevent double-loading.
    host_version.write_bytes(b"MZ\0" + proxy + b"legacy-standalone")
    blocked = deploy("-Plugin", succeeds=False)
    blocked_out = (blocked.stdout + blocked.stderr).decode("utf-8", errors="replace")
    assert "Uninstall" in blocked_out and "double-loading" in blocked_out, blocked_out
    assert not (target_dir / "v3_freight.dll").exists() and not list(target_dir.iterdir())
    host_version.write_bytes(host_version_bytes)

    # Legacy version_orig.dll and freight/freight.dll emit explicit double-loading warnings without deleting them.
    legacy_orig = binary / "version_orig.dll"
    legacy_core = binary / "freight/freight.dll"
    legacy_orig.write_bytes(b"MZ\0" + proxy + b"legacy-orig")
    legacy_core.write_bytes(b"MZ\0" + core + b"legacy-core")
    warned = deploy("-Plugin")
    warned_out = (warned.stdout + warned.stderr).decode("utf-8", errors="replace")
    assert "version_orig.dll" in warned_out and "freight.dll" in warned_out and "double-loading" in warned_out, warned_out
    assert legacy_orig.exists() and legacy_core.exists()
    legacy_orig.unlink()
    legacy_core.unlink()

    # Clean install (and idempotent re-verify) of 4 managed files.
    deploy("-Plugin")
    assert (target_dir / "v3_freight.dll").read_bytes() == plugin_dll_v1
    assert (target_dir / "plugin.json").read_bytes() == manifest_v1
    assert (target_dir / "LICENSE").read_bytes() == lic_v1
    assert (target_dir / "THIRD_PARTY_NOTICES.txt").read_bytes() == notices_v1
    assert host_version.read_bytes() == host_version_bytes
    assert sibling_dll.read_bytes() == b"other plugin payload"

    # Populate user configuration, editable resources, state checkpoints, markers, and logs.
    user_files = {
        target_dir / "freight.ini": b"economy_beta=0\neconomy_settle=0\n",
        target_dir / "assets/gfx/custom.shader": b"// player shader tweak\n",
        target_dir / "native-gui/gui/custom.gui": b"# player gui tweak\n",
        target_dir / "data/positions.txt": b"state_pos=1\n",
        target_dir / "state/world_abc/latest.ptr": b"week=42\n",
        target_dir / ".legacy_migrated": b"migrated\n",
        target_dir / ".v3mf_config_seeded": b"seeded\n",
        target_dir / "freight.log": b"log line\n",
    }
    for path, content in user_files.items():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)

    # Upgrade to v2 and verify user files, host version.dll, and sibling plugins stay intact.
    plugin_dll_v2 = b"MZ\0" + core + b"plugin-v2"
    manifest_v2 = _make_plugin_manifest(plugin_dll_v2, "0.2.0")
    lic_v2 = b"MIT License v2\n"
    notices_v2 = b"Third Party Notices v2\n"
    (dist_plugin / "v3_freight.dll").write_bytes(plugin_dll_v2)
    (dist_plugin / "plugin.json").write_bytes(manifest_v2)
    (dist_plugin / "LICENSE").write_bytes(lic_v2)
    (dist_plugin / "THIRD_PARTY_NOTICES.txt").write_bytes(notices_v2)
    deploy("-Plugin")
    assert (target_dir / "v3_freight.dll").read_bytes() == plugin_dll_v2
    assert (target_dir / "plugin.json").read_bytes() == manifest_v2
    assert (target_dir / "LICENSE").read_bytes() == lic_v2
    assert (target_dir / "THIRD_PARTY_NOTICES.txt").read_bytes() == notices_v2
    for path, content in user_files.items():
        assert path.read_bytes() == content, f"user file altered during upgrade: {path}"
    assert host_version.read_bytes() == host_version_bytes
    assert sibling_dll.read_bytes() == b"other plugin payload"

    # Transactional rollback on locked plugin.json during v3 upgrade restores all 4 v2 files.
    plugin_dll_v3 = b"MZ\0" + core + b"plugin-v3"
    manifest_v3 = _make_plugin_manifest(plugin_dll_v3, "0.3.0")
    (dist_plugin / "v3_freight.dll").write_bytes(plugin_dll_v3)
    (dist_plugin / "plugin.json").write_bytes(manifest_v3)
    (dist_plugin / "LICENSE").write_bytes(b"MIT License v3\n")
    (dist_plugin / "THIRD_PARTY_NOTICES.txt").write_bytes(b"Third Party Notices v3\n")
    kernel, handle = _lock_file(target_dir / "plugin.json", 1)  # FILE_SHARE_READ: readable, replace blocked
    try:
        deploy("-Plugin", succeeds=False)
        assert (target_dir / "v3_freight.dll").read_bytes() == plugin_dll_v2
        assert (target_dir / "plugin.json").read_bytes() == manifest_v2
        assert (target_dir / "LICENSE").read_bytes() == lic_v2
        assert (target_dir / "THIRD_PARTY_NOTICES.txt").read_bytes() == notices_v2
        for path, content in user_files.items():
            assert path.read_bytes() == content
    finally:
        kernel.CloseHandle(handle)
    assert not list(target_dir.glob("*.ironroad-rollback-*"))

    # Uninstall removes ONLY the 4 managed files and preserves all user files, host, and siblings.
    deploy("-Plugin", "-Uninstall")
    for name in ("v3_freight.dll", "plugin.json", "LICENSE", "THIRD_PARTY_NOTICES.txt"):
        assert not (target_dir / name).exists(), f"managed file not removed: {name}"
    for path, content in user_files.items():
        assert path.read_bytes() == content, f"user file deleted on uninstall: {path}"
    assert host_version.read_bytes() == host_version_bytes
    assert sibling_dll.read_bytes() == b"other plugin payload"

    # Next-phase directory switch: -FrameworkDirName V3ModFramework install + uninstall.
    v3mf_dir = binary / "V3ModFramework/plugins/v3_freight"
    deploy("-Plugin", "-FrameworkDirName", "V3ModFramework")
    assert (v3mf_dir / "v3_freight.dll").read_bytes() == plugin_dll_v3
    assert (v3mf_dir / "plugin.json").read_bytes() == manifest_v3
    (v3mf_dir / "freight.ini").write_bytes(b"economy_beta=0\n")
    deploy("-Plugin", "-FrameworkDirName", "V3ModFramework", "-Uninstall")
    for name in ("v3_freight.dll", "plugin.json", "LICENSE", "THIRD_PARTY_NOTICES.txt"):
        assert not (v3mf_dir / name).exists()
    assert (v3mf_dir / "freight.ini").read_bytes() == b"economy_beta=0\n"
    assert host_version.read_bytes() == host_version_bytes


def run():
    build = ROOT / "native/build/tests"
    build.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="freight-deploy-", dir=build) as temp:
        repo = Path(temp)
        source = (ROOT / "deploy.ps1").read_text(encoding="utf-8")
        assert "MyDocuments" not in source and "content_load.json" not in source
        script = repo / "deploy.ps1"
        script.write_text(source, encoding="utf-8")
        (repo / "dist/freight").mkdir(parents=True)
        proxy = b"MZ\0Ironroad freight loader: %s (error=%lu)\r\n\0"
        core = b"MZ\0=== Ironroad Victoria 3 overlay %04d-%02d-%02d %02d:%02d:%02d pid=%lu ===\n\0"
        (repo / "dist/version.dll").write_bytes(proxy)
        (repo / "dist/freight/freight.dll").write_bytes(core)
        game = repo / "game space"
        binary = game / "binaries"
        (binary / "freight").mkdir(parents=True)
        dll = binary / "version.dll"
        backup = binary / "version.dll.ironroad-backup"
        payload = binary / "freight/freight.dll"
        foreign = b"V3Performance version library"
        ini = binary / "freight/freight.ini"
        ini.write_bytes(b"keep=1")
        env = {key: value for key, value in os.environ.items() if key.upper() != "PSMODULEPATH"}
        env["PSModulePath"] = str(Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/Modules")
        def deploy(*args, succeeds=True):
            result = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass",
                                     "-File", str(script), "-GameRoot", str(game), *args],
                                    capture_output=True, timeout=20, env=env)
            assert (result.returncode == 0) == succeeds, result.stdout + result.stderr
        for other in (foreign, b"Another Ironroad loader", core):
            dll.write_bytes(other)
            deploy(succeeds=False)
            deploy("-Uninstall")
            assert dll.read_bytes() == other and not backup.exists() and not payload.exists()
        backup.write_bytes(foreign)
        dll.write_bytes(b"Other Ironroad version library")
        deploy(succeeds=False)
        deploy("-Uninstall")
        assert dll.read_bytes() == b"Other Ironroad version library" and backup.read_bytes() == foreign
        dll.unlink()
        deploy()
        assert dll.read_bytes() == proxy and payload.read_bytes() == core
        assert backup.read_bytes() == foreign
        dll.write_bytes(proxy + b"old")
        payload.write_bytes(core + b"old")
        deploy()
        assert dll.read_bytes() == proxy and payload.read_bytes() == core
        assert ini.read_bytes() == b"keep=1"
        deploy("-Uninstall")
        assert dll.read_bytes() == foreign and not backup.exists() and not payload.exists()
        assert ini.read_bytes() == b"keep=1"
        dll.unlink()
        for other in (b"unrelated payload", b"Other Ironroad payload", proxy):
            payload.write_bytes(other)
            deploy(succeeds=False)
            deploy("-Uninstall")
            assert not dll.exists() and payload.read_bytes() == other
        payload.unlink()
        (repo / "dist/version.dll").write_bytes(core)
        deploy(succeeds=False)
        assert not dll.exists() and not payload.exists()

        # Binary markers beyond findstr's 8,191-byte line limit and across the 1 MiB chunk boundary.
        large_proxy = b"MZ" + b"\x00" * (1024 * 1024 - 10) + proxy
        large_core = b"MZ" + b"\x00" * 24000 + core
        (repo / "dist/version.dll").write_bytes(large_proxy)
        (repo / "dist/freight/freight.dll").write_bytes(large_core)
        deploy()
        assert dll.read_bytes() == large_proxy and payload.read_bytes() == large_core

        # Locked unreadable target must report read failure rather than misidentifying as foreign.
        kernel, handle = _lock_file(dll, 0)
        try:
            res = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass",
                                  "-File", str(script), "-GameRoot", str(game)],
                                 capture_output=True, text=True, timeout=20, env=env)
            assert res.returncode != 0
            combined = res.stdout + res.stderr
            assert "Cannot read" in combined and "Another version.dll" not in combined, combined
        finally:
            kernel.CloseHandle(handle)

        # Transactional rollback when version.dll replacement fails during upgrade.
        updated_core = b"MZ" + b"\x00" * 16 + core + b"v2"
        (repo / "dist/freight/freight.dll").write_bytes(updated_core)
        kernel, handle = _lock_file(dll, 1)  # FILE_SHARE_READ: readable, cannot be replaced
        try:
            deploy(succeeds=False)
            assert payload.read_bytes() == large_core, "upgrade failure must restore previous freight.dll"
        finally:
            kernel.CloseHandle(handle)

        # Transactional rollback during fresh install leaves no orphan freight.dll.
        payload.unlink()
        kernel, handle = _lock_file(dll, 1)
        try:
            deploy(succeeds=False)
            assert not payload.exists(), "fresh-install failure must remove newly copied freight.dll"
        finally:
            kernel.CloseHandle(handle)

        # Fallback SHA-256 works when Get-FileHash is unavailable.
        wrapper = repo / "deploy_no_get_filehash.ps1"
        wrapper.write_text(
            "function Get-FileHash { throw 'Get-FileHash unavailable' }\n"
            f"& '{script}' -GameRoot '{game}' @args\n",
            encoding="utf-8",
        )
        res = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass",
                              "-File", str(wrapper)],
                             capture_output=True, text=True, timeout=20, env=env)
        assert res.returncode == 0, res.stdout + res.stderr
        assert payload.read_bytes() == updated_core and dll.read_bytes() == large_proxy

        # Fail after the file was replaced, including when rollback is blocked by a reader.
        tampered_script = repo / "deploy_post_hash_fail.ps1"
        needle = "    $installedHash = Get-DllSha256 $target\n"
        assert source.count(needle) == 1, "post-install hash line missing"

        def fail_verification(target, lock=None):
            inject = f"    if ($target -eq {target}) {{ $installedHash = '0' * 64\n"
            if lock:
                inject += f"      $script:held = [IO.File]::Open({lock}, 'Open', 'Read', 'Read')\n"
            tampered_script.write_text(source.replace(needle, needle + inject + "    }\n"), encoding="utf-8")
            result = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass",
                                     "-File", str(tampered_script), "-GameRoot", str(game)],
                                    capture_output=True, timeout=20, env=env)
            output = result.stdout + result.stderr
            assert result.returncode != 0 and b"SHA-256 mismatch" in output, output
            return output

        rebuilt_core = b"MZ" + b"\x00" * 32 + core + b"v3"
        (repo / "dist/freight/freight.dll").write_bytes(rebuilt_core)
        (repo / "dist/version.dll").write_bytes(proxy + b"v3")
        for target in ("$core", "$dll"):
            fail_verification(target)
            assert payload.read_bytes() == updated_core and dll.read_bytes() == large_proxy, target
            payload.unlink()
            dll.unlink()
            fail_verification(target)
            assert not payload.exists() and not dll.exists(), target
            payload.write_bytes(updated_core)
            dll.write_bytes(large_proxy)
        assert not list(binary.rglob("*.ironroad-rollback-*"))
        for lock, blocked, previous in (("$core", payload, updated_core), ("$dll", dll, large_proxy)):
            output = fail_verification("$dll", lock)
            saved, = binary.rglob("*.ironroad-rollback-*")
            assert saved.read_bytes() == previous and saved.name.encode() in b"".join(output.split())
            saved.replace(blocked)
            assert payload.read_bytes() == updated_core and dll.read_bytes() == large_proxy
        assert ini.read_bytes() == b"keep=1"

        # V3MF v2 plugin deployment sandbox suite (V3Performance + V3ModFramework).
        _test_plugin_deployment(repo, script, game, binary, env, proxy, core)
        print("PASS sandbox deployment: standalone + V3MF v2 plugin install, upgrade, uninstall, rollback, user-file preservation, V3ModFramework switch")


if __name__ == "__main__":
    run()

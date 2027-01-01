"""Test deployment and proxy conflicts with sandbox files only."""
import ctypes
from ctypes import wintypes as w
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def _lock_file(path: Path, share_mode: int):
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateFileW.argtypes = [w.LPCWSTR, w.DWORD, w.DWORD, ctypes.c_void_p, w.DWORD, w.DWORD, w.HANDLE]
    kernel.CreateFileW.restype = w.HANDLE
    kernel.CloseHandle.argtypes = [w.HANDLE]
    kernel.CloseHandle.restype = w.BOOL
    handle = kernel.CreateFileW(str(path), 0x80000000, share_mode, None, 3, 0x80, None)
    assert handle not in (0, w.HANDLE(-1).value), f"CreateFileW failed: {ctypes.get_last_error()}"
    return kernel, handle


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
        print("PASS sandbox deployment: install, upgrade, uninstall, backup restoration, config retention, foreign DLL refusal, >1MiB marker, rollback, post-install hash rollback, SHA-256 fallback")


if __name__ == "__main__":
    run()

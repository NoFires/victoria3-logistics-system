"""Test deployment and proxy conflicts with sandbox files only."""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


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
        print("PASS sandbox deployment: install, upgrade, uninstall, backup restoration, config retention, foreign DLL refusal")


if __name__ == "__main__":
    run()

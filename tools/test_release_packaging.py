#!/usr/bin/env python3
"""Unit tests for one-step release packaging and release note generation."""
from __future__ import annotations

import hashlib
from pathlib import Path
import tempfile
import zipfile

from package_release import CORE_MARKER, PROXY_MARKER, archive_name, package_release
from release_notes import render

ROOT = Path(__file__).resolve().parents[1]


def test_package_release() -> None:
    with tempfile.TemporaryDirectory(prefix="freight-release-test-") as tmp:
        base = Path(tmp)
        dist = base / "dist"
        (dist / "freight").mkdir(parents=True)
        proxy_bytes = b"MZ\x00" + PROXY_MARKER + b"\r\n\x00"
        core_bytes = b"MZ\x00" + CORE_MARKER + b"\n\x00"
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
        )
        assert zip_path.name == archive_name("v0.1.1")
        assert zip_path.is_file() and sums_path.is_file()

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

        lines = sums_path.read_text(encoding="utf-8").splitlines()
        assert len(lines) == 5
        expected = {
            zip_path.name: hashlib.sha256(zip_path.read_bytes()).hexdigest(),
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

        # Reject an unrecognized DLL marker.
        (dist / "version.dll").write_bytes(b"not a freight proxy")
        try:
            package_release(tag="v0.1.1", dist_dir=dist, output_dir=out, license_path=lic, notices_path=notices)
        except ValueError:
            pass
        else:
            raise AssertionError("Expected ValueError for foreign proxy DLL")


def test_release_notes() -> None:
    rendered = render("v0.1", archive_name("v0.1"), "NoFires/victoria3-logistics-system", ROOT)
    assert "## v0.1" in rendered
    assert "version_orig.dll" in rendered
    assert "https://github.com/NoFires/victoria3-logistics-system/blob/v0.1/README.md" in rendered
    assert "https://github.com/NoFires/victoria3-logistics-system/blob/v0.1/docs/RESULTS.md" in rendered
    assert "](../README.md)" not in rendered

    for bad_tag in ("bad-tag", "v99.99.99"):
        try:
            render(bad_tag, "test.zip", "owner/repo", ROOT)
        except ValueError:
            pass
        else:
            raise AssertionError(f"Expected ValueError for tag {bad_tag!r}")


def main() -> int:
    test_package_release()
    test_release_notes()
    print("PASS release packaging and release notes checks")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

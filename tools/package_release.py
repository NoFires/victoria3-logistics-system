#!/usr/bin/env python3
"""Package the one-step extract-and-copy Win64 release ZIP and SHA256SUMS.txt."""
from __future__ import annotations

import argparse
import hashlib
import re
from pathlib import Path
import zipfile

ROOT = Path(__file__).resolve().parents[1]
PROXY_MARKER = b"Ironroad freight loader: %s (error=%lu)"
CORE_MARKER = b"=== Ironroad Victoria 3 overlay %04d-%02d-%02d %02d:%02d:%02d pid=%lu ==="
PROFILE_DEFAULT = "1.15.3"


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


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
) -> tuple[Path, Path]:
    dist = (dist_dir or (ROOT / "dist")).resolve()
    out = (output_dir or (ROOT / "release_out")).resolve()
    lic = (license_path or (ROOT / "LICENSE")).resolve()
    notices = (notices_path or (ROOT / "THIRD_PARTY_NOTICES.txt")).resolve()

    proxy = dist / "version.dll"
    core = dist / "freight" / "freight.dll"

    entries = [
        ("version.dll", proxy),
        ("freight/freight.dll", core),
        ("freight/LICENSE", lic),
        ("freight/THIRD_PARTY_NOTICES.txt", notices),
    ]
    for arcname, src in entries:
        if not src.is_file() or src.stat().st_size == 0:
            raise FileNotFoundError(f"Missing or empty release input ({arcname}): {src}")

    proxy_bytes = proxy.read_bytes()
    core_bytes = core.read_bytes()
    if PROXY_MARKER not in proxy_bytes:
        raise ValueError(f"Unrecognized Freight bootstrap DLL: {proxy}")
    if CORE_MARKER not in core_bytes:
        raise ValueError(f"Unrecognized Freight core DLL: {core}")

    out.mkdir(parents=True, exist_ok=True)
    zip_path = out / archive_name(tag, profile)
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for arcname, src in entries:
            zf.write(src, arcname=arcname)

    lines = [f"{sha256_bytes(zip_path.read_bytes())}  {zip_path.name}"]
    for arcname, src in entries:
        lines.append(f"{sha256_bytes(src.read_bytes())}  {arcname}")
    sums_path = out / "SHA256SUMS.txt"
    sums_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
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

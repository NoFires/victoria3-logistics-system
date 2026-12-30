#!/usr/bin/env python3
"""Build GitHub release notes from the matching docs/CHANGELOG.md entry."""
from __future__ import annotations

import argparse
import re
from pathlib import Path
from urllib.parse import urljoin

ROOT = Path(__file__).resolve().parents[1]
TAG_RE = re.compile(r"^v\d+\.\d+(?:\.\d+)?(?:-[\w.-]+)?$")


def _extract_entry(changelog: str, tag: str) -> str:
    sections = re.split(r"(?m)^## ", changelog)[1:]
    tag_re = re.compile(
        rf"^(?:\[{re.escape(tag)}\](?:\([^)]*\))?|{re.escape(tag)})(?:\s|·|$)"
    )
    matches = [section for section in sections if tag_re.match(section)]
    if len(matches) != 1:
        raise ValueError(f"Expected exactly one CHANGELOG.md entry for {tag}, found {len(matches)}")
    body = matches[0].partition("\n")[2].strip()
    if not body:
        raise ValueError(f"Empty CHANGELOG.md entry for {tag}")
    return body


def render(tag: str, archive: str, repo: str, root: Path | None = None) -> str:
    if not TAG_RE.fullmatch(tag):
        raise ValueError(f"Unexpected release tag: {tag}")
    repo_root = (root or ROOT).resolve()
    changelog = (repo_root / "docs/CHANGELOG.md").read_text(encoding="utf-8")
    body = _extract_entry(changelog, tag)
    base = f"https://github.com/{repo}/blob/{tag}"
    body = re.sub(
        r"\]\((?!https?://|mailto:|#)([^)\s]+)\)",
        lambda m: f"]({urljoin(base + '/docs/', m[1])})",
        body,
    )
    return f"""[中文安装指南]({base}/README.md#安装与卸载) · [English installation guide]({base}/README.en.md#installation-and-uninstallation)

先关闭游戏和启动器。用同一版本的 `SHA256SUMS.txt` 核对 `{archive}`，解压到游戏目录外，再将 `version.dll` 和整个 `freight/` 文件夹直接复制到 `<Victoria 3>/binaries/`，像平时一样启动游戏即可（默认开启单机物流经济 `economy_beta=1`、`economy_settle=1`，联机自动拒写；可在 `freight.ini` 中设为 `0` 切回纯只读）。若 `binaries/` 中已安装 **V3 Performance**，请勿覆盖：将本包的 `version.dll` 改名为 `version_orig.dll`（或写入 `V3Performance/chain_dll.txt`），与 `freight/` 一起复制到 `binaries/` 并通过 `V3Performance/Play.exe` 启动，详见[共存说明]({base}/README.md#与-v3-performance-共存链式转发)。

Close the game and launcher. Verify `{archive}` against `SHA256SUMS.txt`, extract outside the game folder, then copy `version.dll` and the entire `freight/` folder into `<Victoria 3>/binaries/` and launch normally (single-player logistics economy is enabled by default: `economy_beta=1`, `economy_settle=1`, with automatic multiplayer write blocking; set both to `0` in `freight.ini` for read-only mode). If **V3 Performance** is already installed, do not overwrite its `version.dll`: rename this package's `version.dll` to `version_orig.dll` (or list a custom filename in `V3Performance/chain_dll.txt`), copy it alongside `freight/` into `binaries/`, and launch via `V3Performance/Play.exe` ([coexistence guide]({base}/README.en.md#coexisting-with-v3-performance-chain-forwarding)).

## {tag}

{body}

[实测结果]({base}/docs/RESULTS.md) · [Verification and limitations]({base}/docs/en/RESULTS.md) · [Troubleshooting]({base}/docs/en/TROUBLESHOOTING.md)
"""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tag")
    parser.add_argument("archive")
    parser.add_argument("repo")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_text(render(args.tag, args.archive, args.repo), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

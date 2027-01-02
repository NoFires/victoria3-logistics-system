#!/usr/bin/env python3
"""Build GitHub release notes from the matching docs/CHANGELOG.md entry."""
from __future__ import annotations

import argparse
import re
from pathlib import Path
from urllib.parse import urljoin

ROOT = Path(__file__).resolve().parents[1]
TAG_RE = re.compile(r"^v[A-Za-z0-9._-]+$")
ARCHIVE_RE = re.compile(r"^[A-Za-z0-9._-]+$")
REPO_RE = re.compile(r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$")


def _extract_entry(changelog: str, tag: str, label: str) -> str:
    sections = re.split(r"(?m)^## ", changelog)[1:]
    tag_re = re.compile(
        rf"^(?:\[{re.escape(tag)}\](?:\([^)]*\))?|{re.escape(tag)})(?:\s|·|$)"
    )
    matches = [section for section in sections if tag_re.match(section)]
    if len(matches) != 1:
        raise ValueError(f"Expected exactly one {label} entry for {tag}, found {len(matches)}")
    body = matches[0].partition("\n")[2].strip()
    if not body:
        raise ValueError(f"Empty {label} entry for {tag}")
    return body


def _rewrite_links(body: str, base_dir: str) -> str:
    def replace_md(match: re.Match[str]) -> str:
        return f"]({urljoin(base_dir, match[1])})"

    def replace_html(match: re.Match[str]) -> str:
        return f'{match[1]}="{urljoin(base_dir, match[2])}"'

    body = re.sub(r"\]\((?!https?://|mailto:|#)([^)\s]+)\)", replace_md, body)
    body = re.sub(r"""\b(href|src)=["'](?!https?://|mailto:|#)([^"']+)["']""", replace_html, body)
    return body


def _is_default_off(tag: str, zh_body: str, en_body: str | None) -> bool:
    if tag == "v0.1":
        return True
    combined = (zh_body + "\n" + (en_body or "")).lower()
    if (
        "默认开启单机物流经济" in combined
        or "默认正式开启" in combined
        or "economy is now formally enabled by default" in combined
        or "economy is now enabled by default" in combined
    ):
        return False
    return ("经济写入默认关闭" in combined or "economy writes default to off" in combined)


def render(
    tag: str,
    archive: str,
    repo: str,
    root: Path | None = None,
    plugin_archive: str | None = None,
) -> str:
    if not TAG_RE.fullmatch(tag):
        raise ValueError(f"Unexpected release tag: {tag}")
    if not ARCHIVE_RE.fullmatch(archive):
        raise ValueError(f"Unexpected release archive name: {archive}")
    if plugin_archive is not None and not ARCHIVE_RE.fullmatch(plugin_archive):
        raise ValueError(f"Unexpected plugin release archive name: {plugin_archive}")
    if not REPO_RE.fullmatch(repo):
        raise ValueError(f"Unexpected repository name: {repo}")
    repo_root = (root or ROOT).resolve()
    zh_changelog = (repo_root / "docs/CHANGELOG.md").read_text(encoding="utf-8")
    zh_body = _extract_entry(zh_changelog, tag, "docs/CHANGELOG.md")
    en_changelog_path = repo_root / "docs/en/CHANGELOG.md"
    en_body: str | None = None
    if en_changelog_path.is_file():
        en_text = en_changelog_path.read_text(encoding="utf-8")
        try:
            en_body = _extract_entry(en_text, tag, "docs/en/CHANGELOG.md")
        except ValueError:
            en_body = None

    default_off = _is_default_off(tag, zh_body, en_body)
    base = f"https://github.com/{repo}/blob/{tag}"
    zh_body = _rewrite_links(zh_body, base + "/docs/")
    if en_body is not None:
        en_body = _rewrite_links(en_body, base + "/docs/en/")

    if default_off:
        zh_econ = "此版本默认关闭经济写入（纯只读），如需开启请在 `freight.ini` 中手动配置"
        en_econ = "economy writes default to OFF (read-only) in this release; configure `freight.ini` manually to enable them"
    else:
        zh_econ = "默认开启单机物流经济 `economy_beta=1`、`economy_settle=1`，联机自动拒写；可在 `freight.ini` 中设为 `0` 切回纯只读"
        en_econ = "single-player logistics economy is enabled by default: `economy_beta=1`, `economy_settle=1`, with automatic multiplayer write blocking; set both to `0` in `freight.ini` for read-only mode"

    en_section = (
        f"\n\n### English\n\n{en_body}"
        if en_body is not None
        else f"\n\n### English\n\n_No matching `{tag}` entry found in [docs/en/CHANGELOG.md]({base}/docs/en/CHANGELOG.md); see the Chinese notes above._"
    )

    zh_plugin = ""
    en_plugin = ""
    if plugin_archive is not None:
        zh_plugin = (
            f"\n\n**V3ModFramework (V3MF v2) 插件包**：若已安装内置 V3MF v2 宿主的 **V3 Performance**，推荐改用插件包 `{plugin_archive}` 并用 `SHA256SUMS-plugin.txt` 核对；解压到游戏目录外后，将 `V3Performance/plugins/v3_freight/` 复制到 `<Victoria 3>/binaries/V3Performance/plugins/v3_freight/`（无需 `version.dll`，首次加载须在 V3MF 管理器中审核并授予 `hook,gfx,config,content,gui` 权限，旧 `binaries/freight/` 中用户改过的配置与资源会只读无损迁移），详见[插件安装说明]({base}/README.md#v3modframework-v3mf-v2-插件安装)。"
        )
        en_plugin = (
            f"\n\n**V3ModFramework (V3MF v2) Plugin Bundle**: If you run **V3 Performance** with the bundled V3MF v2 host, download `{plugin_archive}` and verify it against `SHA256SUMS-plugin.txt`, extract outside the game folder, and copy `V3Performance/plugins/v3_freight/` into `<Victoria 3>/binaries/V3Performance/plugins/v3_freight/` (no `version.dll` required; approve capabilities `hook,gfx,config,content,gui` in the V3MF manager on first load; user-edited files from legacy `binaries/freight/` migrate read-only on first run). See the [plugin installation guide]({base}/README.en.md#v3modframework-v3mf-v2-plugin-installation)."
        )

    return f"""[中文安装指南]({base}/README.md#安装与卸载) · [English installation guide]({base}/README.en.md#installation-and-uninstallation)

先关闭游戏和启动器。**独立过渡包**：用同一版本的 `SHA256SUMS.txt` 核对 `{archive}`，解压到游戏目录外，再将 `version.dll` 和整个 `freight/` 文件夹直接复制到 `<Victoria 3>/binaries/`，像平时一样启动游戏即可（{zh_econ}）。若 `binaries/` 中已安装旧版 **V3 Performance**，请勿覆盖：将本包的 `version.dll` 改名为 `version_orig.dll`（或写入 `V3Performance/chain_dll.txt`），与 `freight/` 一起复制到 `binaries/` 并通过 `V3Performance/Play.exe` 启动，详见[共存说明]({base}/README.md#与-v3-performance-共存链式转发)。{zh_plugin}

Close the game and launcher. **Standalone Transitional Package**: Verify `{archive}` against `SHA256SUMS.txt`, extract outside the game folder, then copy `version.dll` and the entire `freight/` folder into `<Victoria 3>/binaries/` and launch normally ({en_econ}). If an older **V3 Performance** build is already installed, do not overwrite its `version.dll`: rename this package's `version.dll` to `version_orig.dll` (or list a custom filename in `V3Performance/chain_dll.txt`), copy it alongside `freight/` into `binaries/`, and launch via `V3Performance/Play.exe` ([coexistence guide]({base}/README.en.md#coexisting-with-v3-performance-chain-forwarding)).{en_plugin}

## {tag}

### 简体中文

{zh_body}{en_section}

[实测结果]({base}/docs/RESULTS.md) · [Verification and limitations]({base}/docs/en/RESULTS.md) · [Troubleshooting]({base}/docs/en/TROUBLESHOOTING.md)
"""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tag")
    parser.add_argument("archive")
    parser.add_argument("repo")
    parser.add_argument("output", type=Path)
    parser.add_argument(
        "--plugin-archive",
        default=None,
        help="Optional V3ModFramework plugin release archive filename",
    )
    args = parser.parse_args()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(render(args.tag, args.archive, args.repo, plugin_archive=args.plugin_archive))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

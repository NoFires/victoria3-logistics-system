"""Validate Markdown docs, links/anchors, privacy hygiene, code sync, and starter checksums.

Pure Python 3.12 stdlib-only validator (no third-party pip dependencies required).
"""
from __future__ import annotations

import argparse
import hashlib
import html
import re
import subprocess
import sys
import unicodedata
from pathlib import Path
from urllib.parse import unquote, urlsplit

ROOT = Path(__file__).resolve().parents[1]

FENCE_RE = re.compile(r"^[ ]{0,3}(`{3,}|~{3,})")
HEADING_RE = re.compile(r"^[ ]{0,3}(#{1,6})(?:[ \t]+(.*?))?[ \t]*$")
INLINE_CODE_RE = re.compile(r"(`+)(.+?)\1")
HTML_COMMENT_RE = re.compile(r"<!--.*?-->", re.DOTALL)
HTML_TAG_RE = re.compile(r"</?[A-Za-z][A-Za-z0-9-]*(?:\s[^<>]*?)?/?>")
HTML_ANCHOR_ID_RE = re.compile(
    r"""<a\b[^>]*\b(?:id|name)\s*=\s*(?:"([^"]+)"|'([^']+)')""",
    re.IGNORECASE,
)
HTML_LINK_RE = re.compile(
    r"""\b(?:href|src)\s*=\s*(?:"([^"]+)"|'([^']+)')""",
    re.IGNORECASE,
)
REF_DEF_RE = re.compile(r"^[ ]{0,3}\[[^\]]+\]:[ \t]*<?([^\s>]+)>?")
PATH_LEAK_RE = re.compile(
    r"(?i)(?:[a-z]:[\\/]+users[\\/](?!<)|e:[\\/]+(?:code|program)[\\/]|(?<![a-z0-9_.:/-])/users/|(?<![a-z0-9_.:/-])/home/[a-z0-9_.-]+/)"
)
BLACKLISTED_IDENT_RE = re.compile(r"\b(?:claude|anthropic)\b", re.IGNORECASE)
BLACKLISTED_TRAILER_RE = re.compile(
    r"^[ \t]*co-authored-by:[ \t]*.*\b(?:claude|anthropic)\b",
    re.IGNORECASE,
)
SOURCE_CHECK_SUFFIXES = {
    ".py", ".ps1", ".yml", ".yaml", ".cpp", ".h", ".c", ".txt", ".json", ".gui", ".shader",
}

STARTER_DOCS = (
    "00_START_HERE.md",
    "01_IMPLEMENTATION_PROMPT.md",
    "02_NATIVE_DISCOVERY.md",
    "03_TESTING_AND_TROUBLESHOOTING.md",
)


def strip_frontmatter_lines(lines: list[str]) -> tuple[list[str], int]:
    """Skip leading YAML frontmatter block if present; return (remaining_lines, start_lineno)."""
    if lines and lines[0].strip() == "---":
        for idx in range(1, len(lines)):
            if lines[idx].strip() in ("---", "..."):
                return lines[idx + 1 :], idx + 2
    return lines, 1


def strip_inline_code(text: str) -> str:
    """Replace inline code spans with spaces of equal length to skip link matches inside them."""
    return INLINE_CODE_RE.sub(lambda m: " " * len(m.group(0)), text)


def render_heading_text(raw: str) -> str:
    """Convert raw ATX heading text into plain text matching MarkdownIt text + code_inline."""
    # Remove optional closing ATX hashes preceded by whitespace.
    text = re.sub(r"[ \t]+#+[ \t]*$", "", raw).strip()
    # Unwrap Markdown images/links: ![alt](url) or [label](url) -> label.
    prev = None
    while prev != text:
        prev = text
        text = re.sub(r"!?\[([^\]]*)\]\([^)]*\)", r"\1", text)
    # Strip inline HTML tags.
    text = HTML_TAG_RE.sub("", text)
    # Unwrap inline code spans while keeping their content verbatim.
    text = INLINE_CODE_RE.sub(r"\2", text)
    # Strip emphasis markers (keep underscores inside identifiers like economy_beta).
    text = re.sub(r"(\*\*|__|\*|~~)", "", text)
    text = re.sub(r"(?<!\w)_|_(?!\w)", "", text)
    # Unescape Markdown backslash escapes.
    text = re.sub(r"\\([\\`*_{}\[\]()#+\-.!~|<>])", r"\1", text)
    # Decode HTML entities.
    text = html.unescape(text)
    return text


def github_slug(text: str) -> str:
    """Compute a GitHub-compatible heading anchor slug (matching github-slugger)."""
    out: list[str] = []
    for ch in text.lower():
        if ch == " ":
            out.append("-")
        elif ch in ("-", "_"):
            out.append(ch)
        else:
            cat = unicodedata.category(ch)
            if cat and cat[0] in ("L", "N", "M"):
                out.append(ch)
    return "".join(out)


def extract_markdown_links(line: str) -> list[str]:
    """Extract Markdown inline link/image destinations from a single line outside code spans."""
    cleaned = strip_inline_code(line)
    urls: list[str] = []
    i = 0
    n = len(cleaned)
    while i < n:
        bracket = cleaned.find("](", i)
        if bracket == -1:
            break
        j = bracket + 2
        while j < n and cleaned[j] in (" ", "\t"):
            j += 1
        if j >= n:
            break
        if cleaned[j] == "<":
            end = cleaned.find(">", j + 1)
            if end == -1:
                i = j + 1
                continue
            dest = cleaned[j + 1 : end].strip()
            close = cleaned.find(")", end + 1)
            i = close + 1 if close != -1 else end + 1
        else:
            depth = 1
            start = j
            while j < n and depth > 0:
                ch = cleaned[j]
                if ch == "\\" and j + 1 < n:
                    j += 2
                    continue
                if ch == "(":
                    depth += 1
                elif ch == ")":
                    depth -= 1
                    if depth == 0:
                        break
                j += 1
            if depth != 0:
                i = start + 1
                continue
            raw_dest = cleaned[start:j].strip()
            # Drop optional link title after whitespace: (url "title") or (url 'title').
            dest = raw_dest.split(None, 1)[0] if raw_dest else ""
            i = j + 1
        if dest:
            urls.append(dest)
    return urls


def parse_markdown_page(text: str) -> tuple[set[str], list[tuple[int, str]]]:
    """Return (heading_anchors, [(lineno, relative_url), ...]) for one Markdown document."""
    anchors: set[str] = set()
    occurrences: dict[str, int] = {}
    links: list[tuple[int, str]] = []

    raw_lines = text.split("\n")
    body_lines, start_lineno = strip_frontmatter_lines(raw_lines)

    # Strip HTML comments while preserving line count so line numbers remain accurate.
    stripped_body = HTML_COMMENT_RE.sub(
        lambda m: "\n" * m.group(0).count("\n"),
        "\n".join(body_lines),
    )

    in_fence = False
    fence_char = ""
    fence_len = 0

    for offset, line in enumerate(stripped_body.split("\n")):
        lineno = start_lineno + offset
        fence_match = FENCE_RE.match(line)
        if fence_match:
            marker = fence_match.group(1)
            if not in_fence:
                in_fence = True
                fence_char = marker[0]
                fence_len = len(marker)
            elif marker[0] == fence_char and len(marker) >= fence_len and line[fence_match.end() :].strip() == "":
                in_fence = False
            continue
        if in_fence:
            continue

        # Explicit HTML anchors (<a id="..."> or <a name="...">).
        for am in HTML_ANCHOR_ID_RE.finditer(strip_inline_code(line)):
            anchor = am.group(1) or am.group(2)
            if anchor:
                anchors.add(anchor)

        # ATX headings.
        hm = HEADING_RE.match(line)
        if hm and hm.group(2) is not None:
            plain = render_heading_text(hm.group(2))
            base = github_slug(plain)
            if base in occurrences:
                suffix = occurrences[base]
                while f"{base}-{suffix}" in anchors:
                    suffix += 1
                slug = f"{base}-{suffix}"
                occurrences[base] = suffix + 1
            else:
                slug = base
                occurrences[base] = 1
            anchors.add(slug)

        # Collect Markdown inline links, reference definitions, and HTML href/src links.
        candidates = extract_markdown_links(line)
        rm = REF_DEF_RE.match(line)
        if rm:
            candidates.append(rm.group(1))
        for lm in HTML_LINK_RE.finditer(strip_inline_code(line)):
            candidates.append(lm.group(1) or lm.group(2))

        for raw_url in candidates:
            url = raw_url.strip()
            if not url or url.startswith("//") or urlsplit(url).scheme:
                continue
            links.append((lineno, unquote(url)))

    return anchors, links


def collect_pages(root: Path) -> list[Path]:
    pages: set[Path] = set(root.glob("*.md"))
    for subdir in ("docs", ".github"):
        folder = root / subdir
        if folder.is_dir():
            pages.update(folder.rglob("*.md"))
    return sorted(pages, key=lambda p: p.relative_to(root).as_posix().lower())


def check_encoding_and_privacy(root: Path, pages: list[Path], errors: list[str]) -> dict[Path, str]:
    texts: dict[Path, str] = {}
    for page in pages:
        rel = page.relative_to(root).as_posix()
        raw = page.read_bytes()
        if raw.startswith(b"\xef\xbb\xbf"):
            errors.append(f"{rel}: UTF-8 BOM is not allowed")
            raw = raw[3:]
        if b"\r" in raw:
            errors.append(f"{rel}: CRLF/CR line endings found (expected LF)")
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError as exc:
            errors.append(f"{rel}: invalid UTF-8 ({exc})")
            continue
        texts[page] = text
        for lineno, line in enumerate(text.split("\n"), 1):
            match = PATH_LEAK_RE.search(line)
            if match:
                errors.append(f"{rel}:{lineno}: personal/local path leak ({match.group(0)!r})")
    return texts


def check_links_and_bilingual(root: Path, texts: dict[Path, str], errors: list[str]) -> None:
    anchors: dict[Path, set[str]] = {}
    links: dict[Path, list[tuple[int, str]]] = {}
    for page, text in texts.items():
        resolved_page = page.resolve()
        anchors[resolved_page], links[resolved_page] = parse_markdown_page(text)

    for page, entries in links.items():
        rel = page.relative_to(root.resolve()).as_posix()
        for lineno, url in entries:
            filename, _, fragment = url.partition("#")
            if "\\" in filename:
                errors.append(f"{rel}:{lineno}: backslash in relative link {url!r}")
                continue
            target = (page.parent / filename).resolve() if filename else page.resolve()
            if not target.is_relative_to(root.resolve()):
                errors.append(f"{rel}:{lineno}: link escapes repository root ({url!r})")
                continue
            if not target.exists():
                errors.append(f"{rel}:{lineno}: broken relative link target ({url!r})")
                continue
            if fragment and target.suffix.lower() == ".md":
                target_anchors = anchors.get(target, set())
                if fragment not in target_anchors:
                    errors.append(f"{rel}:{lineno}: broken heading anchor ({url!r})")

    zh_readme = (root / "README.md").resolve()
    en_readme = (root / "README.en.md").resolve()
    if not zh_readme.is_file():
        errors.append("README.md: file missing")
    if not en_readme.is_file():
        errors.append("README.en.md: file missing")
    pairs: list[tuple[Path, Path]] = []
    if zh_readme.is_file() and en_readme.is_file():
        pairs.append((zh_readme, en_readme))
    en_docs_dir = (root / "docs/en").resolve()
    for page in sorted(links):
        if page.parent == en_docs_dir:
            source = (page.parent.parent / page.name).resolve()
            if not source.is_file():
                errors.append(f"{page.relative_to(root.resolve()).as_posix()}: missing Chinese source {source.name}")
            else:
                pairs.append((source, page))
    for zh_page, en_page in pairs:
        for src, dst in ((zh_page, en_page), (en_page, zh_page)):
            src_links = links.get(src, [])
            resolved = {
                (src.parent / url.partition("#")[0]).resolve()
                for _, url in src_links
                if url.partition("#")[0]
            }
            if dst not in resolved:
                errors.append(
                    f"Missing bilingual language switch: "
                    f"{src.relative_to(root.resolve()).as_posix()} -> {dst.relative_to(root.resolve()).as_posix()}"
                )


def extract_1153_sha256(root: Path) -> str:
    offsets = (root / "native/src/offsets.h").read_text(encoding="utf-8")
    block = re.search(
        r"#ifndef\s+FREIGHT_PROFILE_1153\b.*?#else\b(.*?)#endif",
        offsets,
        re.DOTALL,
    )
    if not block:
        raise ValueError("native/src/offsets.h: could not locate 1.15.3 profile block")
    match = re.search(r'kExpectedExeSha256\s*=\s*"([0-9a-fA-F]{64})"', block.group(1))
    if not match:
        raise ValueError("native/src/offsets.h: could not extract 1.15.3 kExpectedExeSha256")
    return match.group(1).lower()


def extract_economy_ini_keys(root: Path) -> list[str]:
    header = (root / "native/src/native_economy_write.h").read_text(encoding="utf-8")
    keys = list(dict.fromkeys(re.findall(r'key\s*==\s*"(economy_[a-z0-9_]+)"', header)))
    if not keys:
        raise ValueError("native/src/native_economy_write.h: no economy_* INI keys found")
    return keys


def check_code_sync(root: Path, texts: dict[Path, str], errors: list[str]) -> None:
    try:
        sha_1153 = extract_1153_sha256(root)
    except (OSError, ValueError) as exc:
        errors.append(str(exc))
        sha_1153 = ""
    if sha_1153:
        for rel in ("docs/ENGINE_RE_NOTES.md", "docs/en/ENGINE_RE_NOTES.md", "README.md", "README.en.md"):
            page = root / rel
            content = texts.get(page)
            if content is None:
                if not page.is_file():
                    errors.append(f"{rel}: missing for 1.15.3 SHA-256 sync check")
                continue
            if sha_1153 not in content.lower():
                errors.append(f"{rel}: missing Victoria 3 1.15.3 SHA-256 ({sha_1153})")

    try:
        economy_keys = extract_economy_ini_keys(root)
    except (OSError, ValueError) as exc:
        errors.append(str(exc))
        economy_keys = []
    if economy_keys:
        for rel in ("docs/ECONOMY_DESIGN.md", "docs/en/ECONOMY_DESIGN.md", "README.md", "README.en.md"):
            page = root / rel
            content = texts.get(page)
            if content is None:
                if not page.is_file():
                    errors.append(f"{rel}: missing for economy INI key sync check")
                continue
            missing = [k for k in economy_keys if k not in content]
            if missing:
                errors.append(f"{rel}: missing economy_* INI keys: {', '.join(missing)}")


def check_starter_archive(root: Path, errors: list[str]) -> None:
    starter_dir = root / "docs/archive/starter"
    manifest_path = starter_dir / "PACKAGE_MANIFEST.txt"
    if not manifest_path.is_file():
        errors.append("docs/archive/starter/PACKAGE_MANIFEST.txt: file missing")
        return
    expected: dict[str, str] = {}
    for line in manifest_path.read_text(encoding="utf-8").splitlines():
        match = re.match(r"^([0-9a-fA-F]{64})  (.+)$", line.strip())
        if match:
            expected[match.group(2)] = match.group(1).lower()
    for name in STARTER_DOCS:
        if name not in expected:
            errors.append(f"docs/archive/starter/PACKAGE_MANIFEST.txt: missing entry for {name}")
            continue
        doc = starter_dir / name
        if not doc.is_file():
            errors.append(f"docs/archive/starter/{name}: file missing")
            continue
        actual = hashlib.sha256(doc.read_bytes()).hexdigest().lower()
        if actual != expected[name]:
            errors.append(
                f"docs/archive/starter/{name}: SHA-256 mismatch "
                f"(expected {expected[name]}, got {actual})"
            )


def check_contributor_blacklist(root: Path, errors: list[str]) -> None:
    if not (root / ".git").exists():
        return
    try:
        out = subprocess.check_output(
            ["git", "-C", str(root), "log", "HEAD", "--format=%H%x00%an <%ae>%x00%cn <%ce>%x00%B%x1e"],
            text=True,
            encoding="utf-8",
            errors="replace",
        )
    except (OSError, subprocess.CalledProcessError) as exc:
        errors.append(f"contributor blacklist check failed to run git log: {exc}")
        return
    for record in out.split("\x1e"):
        if not record.strip():
            continue
        parts = record.split("\x00", 3)
        if len(parts) != 4:
            continue
        sha, author, committer, body = parts
        short = sha.strip()[:7]
        if BLACKLISTED_IDENT_RE.search(author):
            errors.append(f"commit {short}: blacklisted author ({author!r})")
        if BLACKLISTED_IDENT_RE.search(committer):
            errors.append(f"commit {short}: blacklisted committer ({committer!r})")
        for line in body.splitlines():
            if BLACKLISTED_TRAILER_RE.match(line):
                errors.append(f"commit {short}: blacklisted co-author trailer ({line.strip()!r})")


def check_source_path_leaks(root: Path, errors: list[str]) -> None:
    """Scan tracked source/script files for personal/local absolute paths."""
    candidates: list[Path] = []
    if (root / ".git").exists():
        try:
            raw = subprocess.check_output(["git", "-C", str(root), "ls-files", "-z"])
            for entry in raw.split(b"\0"):
                if not entry:
                    continue
                rel = entry.decode("utf-8", errors="surrogateescape")
                if rel.endswith(".md") or rel.startswith("docs/archive/") or rel == "tools/check_docs.py":
                    continue
                path = root / rel
                if path.suffix.lower() in SOURCE_CHECK_SUFFIXES and path.is_file():
                    candidates.append(path)
        except (OSError, subprocess.CalledProcessError) as exc:
            errors.append(f"source path leak check failed to run git ls-files: {exc}")
            return
    else:
        skip_dirs = {".git", ".local", "dist", "release_out", "__pycache__"}
        for path in root.rglob("*"):
            if not path.is_file() or path.suffix.lower() not in SOURCE_CHECK_SUFFIXES:
                continue
            rel = path.relative_to(root).as_posix()
            if rel.startswith("docs/archive/") or rel == "tools/check_docs.py":
                continue
            if any(part in skip_dirs for part in path.parts):
                continue
            if rel.startswith("native/build/"):
                continue
            candidates.append(path)

    for path in sorted(candidates, key=lambda p: p.relative_to(root).as_posix().lower()):
        rel = path.relative_to(root).as_posix()
        try:
            text = path.read_bytes().decode("utf-8", errors="ignore")
        except OSError as exc:
            errors.append(f"{rel}: failed to read for path leak check ({exc})")
            continue
        for lineno, line in enumerate(text.splitlines(), 1):
            match = PATH_LEAK_RE.search(line)
            if match:
                errors.append(f"{rel}:{lineno}: personal/local path leak ({match.group(0)!r})")


def run_checks(root: Path, tag: str | None = None) -> tuple[int, list[str]]:
    errors: list[str] = []
    pages = collect_pages(root)
    texts = check_encoding_and_privacy(root, pages, errors)
    check_source_path_leaks(root, errors)
    check_links_and_bilingual(root, texts, errors)
    check_code_sync(root, texts, errors)
    check_starter_archive(root, errors)
    check_contributor_blacklist(root, errors)
    if tag:
        try:
            try:
                from release_notes import render as render_release_notes
            except ImportError:
                from tools.release_notes import render as render_release_notes

            render_release_notes(tag, f"Victoria3-Logistics-System-{tag}-win64-v3-1.15.3.zip", "owner/repo", root)
        except Exception as exc:
            errors.append(f"release notes check for tag {tag!r}: {exc}")
    return len(pages), errors


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT, help="Repository root to validate")
    parser.add_argument("--tag", help="Verify matching docs/CHANGELOG.md entry for a release tag")
    args = parser.parse_args()
    root = args.root.resolve()
    count, errors = run_checks(root, tag=args.tag)
    if errors:
        for err in errors:
            print(f"FAIL: {err}", file=sys.stderr)
        print(f"Checked {count} Markdown files: {len(errors)} error(s) found.", file=sys.stderr)
        return 1
    print(f"OK: checked {count} Markdown files (encoding, links/anchors, privacy, code sync, starter SHA-256).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

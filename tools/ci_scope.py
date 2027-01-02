"""Select CI checks conservatively (7 tiers, fail-closed to 'all')."""
from __future__ import annotations

import json
import os
from pathlib import Path
import re
import subprocess

PYTHON_TESTED_DOCS = frozenset({
    b"docs/CHANGELOG.md",
    b"docs/en/CHANGELOG.md",
})

BUILD_COUPLED_PYTHON = frozenset({
    b"tools/package_runtime.py",
    b"tools/make_arrow_colors.py",
    b"tools/native_gui.py",
    b"tools/verify_embedded.py",
    b"tools/test_freight_loader.py",
    b"tools/package_release.py",
    b"tools/release_notes.py",
    b"tools/ironpe.py",
    b"tools/native_profile.py",
    b"tools/recovery_core.py",
    b"tools/verify_native_profile.py",
    b"tools/ci_scope.py",
})

# Only v3mf_plugin.cpp is exclusive to -Plugin (+ v3mf_plugin_tests.cpp).
# v3mf_plugin.h, third_party/v3mf/*, v3mf_panel_adapter.{h,cpp} (shared by both standalone
# and -Plugin builds), and standalone/model headers MUST NOT be added here and MUST stay 'all'.
PLUGIN_ONLY_SOURCE = b"native/src/v3mf_plugin.cpp"
# Only proxy.cpp is exclusive to standalone version.dll (unused by -Plugin and build_tests.ps1).
STANDALONE_ONLY_SOURCE = b"native/src/proxy.cpp"

HEX40_RE = re.compile(r"^[0-9a-fA-F]{40}$")
ZERO_SHA = "0" * 40


def _is_doc(path: bytes) -> bool:
    return path.endswith(b".md") and path not in PYTHON_TESTED_DOCS


def _is_python_or_deploy(path: bytes) -> bool:
    return (
        _is_doc(path)
        or path in PYTHON_TESTED_DOCS
        or path == b"deploy.ps1"
        or (path.endswith(b".py") and path not in BUILD_COUPLED_PYTHON)
    )


def _is_core_test(path: bytes) -> bool:
    return path.startswith(b"native/test/") or path == b"native/build_tests.ps1"


def scope_for_paths(paths: list[bytes]) -> str:
    clean = [p for p in paths if p]
    if not clean:
        return "all"
    if all(_is_doc(p) for p in clean):
        return "docs"
    if all(_is_python_or_deploy(p) for p in clean):
        return "python"
    if all(_is_python_or_deploy(p) or _is_core_test(p) for p in clean):
        return "core_tests"
    if all(_is_python_or_deploy(p) or _is_core_test(p) or p == PLUGIN_ONLY_SOURCE for p in clean):
        return "plugin"
    if all(_is_python_or_deploy(p) or p == STANDALONE_ONLY_SOURCE for p in clean):
        return "standalone"
    return "all"


def _diff_scope(base: str, head: str) -> str:
    diff = subprocess.run(
        ["git", "diff", "--no-renames", "--name-only", "-z", base, head],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if diff.returncode != 0:
        return "all"
    raw_paths = diff.stdout.split(b"\0")
    if raw_paths and raw_paths[-1] == b"":
        raw_paths = raw_paths[:-1]
    return scope_for_paths(raw_paths)


def select(event: str, payload: dict) -> str:
    if event == "pull_request":
        pr = payload.get("pull_request")
        if not isinstance(pr, dict):
            return "all"
        base = pr.get("base")
        if pr.get("draft") is True and isinstance(base, dict) and base.get("ref") == "main":
            return "defer"
        # First parent of GitHub's test merge commit.
        return _diff_scope("HEAD^1", "HEAD")

    if event == "push":
        ref = payload.get("ref")
        if not isinstance(ref, str) or not ref.startswith("refs/heads/"):
            return "all"
        if payload.get("created") is True or payload.get("forced") is True:
            return "all"
        before = payload.get("before")
        after = payload.get("after")
        if (
            not isinstance(before, str)
            or not isinstance(after, str)
            or not HEX40_RE.match(before)
            or not HEX40_RE.match(after)
            or before == ZERO_SHA
            or before.lower() == after.lower()
        ):
            return "all"
        return _diff_scope(before, after)

    return "all"


def main() -> int:
    data = json.loads(Path(os.environ["GITHUB_EVENT_PATH"]).read_text(encoding="utf-8"))
    scope = select(os.environ.get("GITHUB_EVENT_NAME", ""), data)
    print("CI checks:", scope)
    output_path = os.environ.get("GITHUB_OUTPUT")
    if output_path:
        with open(output_path, "a", encoding="utf-8", newline="\n") as output:
            output.write(f"scope={scope}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

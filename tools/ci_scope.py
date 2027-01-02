"""Select CI checks conservatively (fail-closed to 'all')."""
from __future__ import annotations

import json
import os
from pathlib import Path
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


def scope_for_paths(paths: list[bytes]) -> str:
    clean = [p for p in paths if p]
    if not clean:
        return "all"
    code = [p for p in clean if not p.endswith(b".md") or p in PYTHON_TESTED_DOCS]
    if not code:
        return "docs"
    if all(
        (
            p in PYTHON_TESTED_DOCS
            or (p.endswith(b".py") and p not in BUILD_COUPLED_PYTHON)
        )
        for p in code
    ):
        return "python"
    return "all"


def select(event: str, payload: dict) -> str:
    if event != "pull_request":
        return "all"
    pr = payload.get("pull_request")
    if not isinstance(pr, dict):
        return "all"
    base = pr.get("base")
    if pr.get("draft") is True and isinstance(base, dict) and base.get("ref") == "main":
        return "defer"
    # First parent of GitHub's test merge commit.
    diff = subprocess.run(
        ["git", "diff", "--no-renames", "--name-only", "-z", "HEAD^1", "HEAD"],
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

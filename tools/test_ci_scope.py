"""Unit tests for 7-tier conservative CI scope selection (tools/ci_scope.py)."""
from __future__ import annotations

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools import ci_scope as ci

BEFORE_SHA = "1" * 40
AFTER_SHA = "2" * 40


class CiScopeTest(unittest.TestCase):
    def test_scope_for_paths(self) -> None:
        cases = [
            ([b"README.md", b"docs/STATUS.md"], "docs"),
            ([b"docs/en/CONTRIBUTING.md"], "docs"),
            ([b"docs/ECONOMY_ROADMAP_V2.md", b"docs/en/ECONOMY_ROADMAP_V2.md"], "docs"),
            ([b"docs/WAREHOUSE_DESIGN.md", b"docs/en/WAREHOUSE_DESIGN.md"], "docs"),
            ([b"docs/CHANGELOG.md"], "python"),
            ([b"docs/en/CHANGELOG.md", b"README.md"], "python"),
            ([b"tools/test_native_gui.py", b"README.md"], "python"),
            ([b"tools/test_ci_scope.py"], "python"),
            ([b"tools/test_freight_deploy.py"], "python"),
            ([b"tools/test_release_packaging.py"], "python"),
            ([b"deploy.ps1"], "python"),
            ([b"deploy.ps1", b"tools/test_freight_deploy.py", b"README.md"], "python"),
            ([b"native/test/foo.cpp"], "core_tests"),
            ([b"native/test/v3mf_panel_adapter_tests.cpp"], "core_tests"),
            ([b"native/test/test_economy_v2_model.cpp"], "core_tests"),
            ([b"native/test/test_warehouse_model.cpp"], "core_tests"),
            ([b"native/build_tests.ps1"], "core_tests"),
            ([b"native/build_tests.ps1", b"native/test/a.cpp", b"deploy.ps1", b"README.md"], "core_tests"),
            ([b"native/src/v3mf_plugin.cpp"], "plugin"),
            ([b"native/src/v3mf_plugin.cpp", b"native/test/v3mf_plugin_tests.cpp"], "plugin"),
            ([b"native/src/v3mf_plugin.cpp", b"native/build_tests.ps1", b"docs/STATUS.md"], "plugin"),
            ([b"native/src/v3mf_plugin.h"], "all"),
            ([b"native/src/v3mf_panel_adapter.h"], "all"),
            ([b"native/src/v3mf_panel_adapter.cpp"], "all"),
            ([b"native/src/v3mf_plugin.cpp", b"native/src/v3mf_panel_adapter.cpp"], "all"),
            ([b"native/src/economy_v2_model.h"], "all"),
            ([b"native/src/warehouse_model.h"], "all"),
            ([b"native/src/warehouse_persistence.h"], "all"),
            ([b"native/third_party/v3mf/v3mf.h"], "all"),
            ([b"native/third_party/v3mf/v3mf_panel.h"], "all"),
            ([b"native/src/v3mf_plugin.cpp", b"native/src/v3mf_plugin.h"], "all"),
            ([b"native/src/proxy.cpp"], "standalone"),
            ([b"native/src/proxy.cpp", b"deploy.ps1", b"README.md"], "standalone"),
            ([b"native/src/proxy.cpp", b"native/test/a.cpp"], "all"),
            ([b"native/src/proxy.cpp", b"native/build_tests.ps1"], "all"),
            ([b"native/src/proxy.cpp", b"native/src/v3mf_plugin.cpp"], "all"),
            ([b"tools/ci_scope.py"], "all"),
            ([b"tools/package_release.py"], "all"),
            ([b"tools/package_runtime.py"], "all"),
            ([b"tools/make_arrow_colors.py"], "all"),
            ([b"tools/native_gui.py"], "all"),
            ([b"tools/verify_embedded.py"], "all"),
            ([b"tools/test_freight_loader.py"], "all"),
            ([b"tools/release_notes.py"], "all"),
            ([b"tools/ironpe.py"], "all"),
            ([b"tools/native_profile.py"], "all"),
            ([b"tools/recovery_core.py"], "all"),
            ([b"tools/verify_native_profile.py"], "all"),
            ([b"native/src/overlay.cpp"], "all"),
            ([b"native/build.ps1"], "all"),
            ([b".github/workflows/release.yml"], "all"),
            ([b"LICENSE"], "all"),
            ([b"THIRD_PARTY_NOTICES.txt"], "all"),
            ([b"tools/test_helpers.py", b"native/src/freight.h"], "all"),
            ([], "all"),
            ([b""], "all"),
        ]
        for paths, expected in cases:
            with self.subTest(paths=paths):
                self.assertEqual(ci.scope_for_paths(paths), expected)

    def test_non_pr_non_branch_events_always_run_all(self) -> None:
        self.assertEqual(ci.select("push", {"ref": "refs/tags/v0.1.2", "before": BEFORE_SHA, "after": AFTER_SHA}), "all")
        self.assertEqual(ci.select("workflow_dispatch", {}), "all")
        self.assertEqual(ci.select("schedule", {}), "all")
        self.assertEqual(ci.select("pull_request", {}), "all")
        self.assertEqual(ci.select("push", {}), "all")

    @mock.patch("tools.ci_scope.subprocess.run")
    def test_push_main_scopes_by_before_after_and_fails_closed(self, run_mock: mock.MagicMock) -> None:
        base_push = {"ref": "refs/heads/main", "before": BEFORE_SHA, "after": AFTER_SHA}
        for stdout, expected in (
            (b"README.md\0", "docs"),
            (b"deploy.ps1\0", "python"),
            (b"native/test/foo.cpp\0", "core_tests"),
            (b"native/src/v3mf_plugin.cpp\0", "plugin"),
            (b"native/src/proxy.cpp\0", "standalone"),
            (b"native/src/v3mf_plugin.h\0", "all"),
            (b"native/src/v3mf_panel_adapter.cpp\0", "all"),
            (b"native/third_party/v3mf/v3mf.h\0", "all"),
            (b"native/src/overlay.cpp\0", "all"),
        ):
            run_mock.return_value = subprocess.CompletedProcess([], 0, stdout, b"")
            self.assertEqual(ci.select("push", base_push), expected)
            self.assertEqual(run_mock.call_args.args[0][-2:], [BEFORE_SHA, AFTER_SHA])

        run_mock.reset_mock()
        for bad_payload in (
            {**base_push, "created": True},
            {**base_push, "forced": True},
            {**base_push, "before": "0" * 40},
            {**base_push, "before": "short"},
            {**base_push, "after": BEFORE_SHA},
            {"ref": "refs/tags/v1.0.0", "before": BEFORE_SHA, "after": AFTER_SHA},
        ):
            self.assertEqual(ci.select("push", bad_payload), "all")
        run_mock.assert_not_called()

        run_mock.return_value = subprocess.CompletedProcess([], 128, b"", b"fatal")
        self.assertEqual(ci.select("push", base_push), "all")

    @mock.patch("tools.ci_scope.subprocess.run")
    def test_draft_pr_defers_and_ready_pr_diffs_merge_parent(self, run_mock: mock.MagicMock) -> None:
        draft_pr = {"pull_request": {"draft": True, "base": {"ref": "main"}}}
        self.assertEqual(ci.select("pull_request", draft_pr), "defer")
        run_mock.assert_not_called()

        non_main_draft = {"pull_request": {"draft": True, "base": {"ref": "dev"}}}
        run_mock.return_value = subprocess.CompletedProcess([], 0, b"README.md\0", b"")
        self.assertEqual(ci.select("pull_request", non_main_draft), "docs")
        self.assertEqual(run_mock.call_args.args[0][-2:], ["HEAD^1", "HEAD"])

        ready_pr = {"pull_request": {"draft": False, "base": {"ref": "main"}}}
        for stdout, expected in (
            (b"README.md\0docs/ARCHITECTURE.md\0", "docs"),
            (b"tools/test_helpers.py\0deploy.ps1\0", "python"),
            (b"docs/CHANGELOG.md\0", "python"),
            (b"native/test/v3mf_plugin_tests.cpp\0", "core_tests"),
            (b"native/src/v3mf_plugin.cpp\0native/test/v3mf_plugin_tests.cpp\0", "plugin"),
            (b"native/src/proxy.cpp\0", "standalone"),
            (b"tools/ci_scope.py\0", "all"),
            (b"native/src/v3mf_plugin.h\0", "all"),
            (b"native/src/v3mf_panel_adapter.cpp\0", "all"),
            (b"", "all"),
        ):
            run_mock.return_value = subprocess.CompletedProcess([], 0, stdout, b"")
            self.assertEqual(ci.select("pull_request", ready_pr), expected)

        run_mock.return_value = subprocess.CompletedProcess([], 128, b"", b"fatal")
        self.assertEqual(ci.select("pull_request", ready_pr), "all")

    def test_cli_writes_github_output(self) -> None:
        with tempfile.TemporaryDirectory(prefix="ci-scope-test-") as td:
            ev_path = Path(td) / "event.json"
            out_path = Path(td) / "output.txt"
            ev_path.write_text(json.dumps({"ref": "refs/tags/v0.2.0"}), encoding="utf-8")
            env = {
                **os.environ,
                "GITHUB_EVENT_NAME": "push",
                "GITHUB_EVENT_PATH": str(ev_path),
                "GITHUB_OUTPUT": str(out_path),
            }
            proc = subprocess.run(
                [sys.executable, "-B", str(ROOT / "tools/ci_scope.py")],
                env=env,
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            self.assertIn("scope=all\n", out_path.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()

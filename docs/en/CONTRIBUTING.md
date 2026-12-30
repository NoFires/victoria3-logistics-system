# Contributing Guide

[简体中文](../CONTRIBUTING.md) | **English** · [Home](../../README.en.md) · [Status](STATUS.md) · [Master Plan](MASTER_PLAN.md) · [Architecture](ARCHITECTURE.md) · [Benchmarking](BENCHMARKING.md)

Pick tasks from [Status](STATUS.md) and check requirements via [Master Plan §2.4](MASTER_PLAN.md#24-re-read-by-topic). For player installation, upgrade notes, and uninstallation, see [README.en.md](../../README.en.md).

## Workspace and Backups

The integration branch is local `main`, verified by `git status -sb`, `git log -1`, and `git worktree list`. Only one active workspace is allowed per porting task; historical worktrees are read-only. Run commands from the repository root with your session ID and unused round number:

```powershell
$owner = '<session-id>'
$round = '<round-number>'
python tools\agent_preflight.py
python tools\agent_preflight.py --claim 'task description' --owner $owner --round $round
```

- If preflight reports an outdated upstream, unexpected edits, or another active claim, investigate first. Use `--allow-dirty` only to continue your own edits. Never force-release someone else's claim (default TTL is 8 hours).
- Before editing source code or doing bulk pruning, back up affected originals outside the repository under `v3-analysis/checkpoints/<date>-<topic>/before/` with commit hash, relative paths, and SHA-256 (`v3-analysis` sits next to the repository root). Before deploying, back up both installed DLLs, configs, and hashes separately; roll back only from verified backups.
- If a task forks, pause related edits, merges, and deploys, snapshot both sides, and perform a three-way comparison against the common base across same-build live runs, full regressions, isolated fixtures, and static evidence while preserving other authors' work. Experimental branches fork from local `main`, use `--allow-branch`, must never deploy, and require build, regression, diff notes, and user approval before merging.
- Define acceptance criteria first and reproduce bugs with minimal cases before fixing. Register new native tests in [build_tests.ps1](../../native/build_tests.ps1). Edit only task-relevant files, follow existing interfaces and style, and keep unverified ABIs, ownership, or native lifecycles disabled.

## Build Environment

Windows x64, PowerShell, MSYS2 UCRT64 GCC/G++ (C++20, `windres`), and Python 3.12. Install developer dependencies from [requirements.txt](../../requirements.txt); the [offscreen GPU test](../../tools/test_flow_gpu.py) also imports Pillow:

```powershell
python -m pip install -r requirements.txt Pillow
```

[build.ps1](../../native/build.ps1) and [test_freight_loader.py](../../tools/test_freight_loader.py) support `-Toolchain`, `V3_TOOLCHAIN`, `.local/toolchain.txt`, and `PATH` discovery (falling back to the local default or `C:\msys64\ucrt64\bin`), and `native/build.ps1` captures host Python before prepending MSYS2 to `PATH`. Fixed machine paths still exist in `$tools` in [build_tests.ps1](../../native/build_tests.ps1), `COMPILER` in [test_flow_gpu.py](../../tools/test_flow_gpu.py), `$toolchain` in [test_native_gui_runtime.ps1](../../tools/test_native_gui_runtime.ps1), and some Steam directory defaults—verify them on a new machine (`deploy.ps1 -GameRoot` does not rewrite test paths). When invoking `g++` manually, prepend UCRT64 `bin` only for the current process and save `$python = (Get-Command python).Source` first so MSYS2 Python is not picked up by accident.

| Input | Purpose |
|---|---|
| [native/src](../../native/src) · [native/test](../../native/test) | Runtime, pure models, regressions, and read-only probes |
| [data](../../data) | `heights.bin`, `positions.txt`, `provinces.bin`, `splines.bin`, and `terrain_names.txt` (all embedded) |
| [native/assets](../../native/assets) · [native/third_party](../../native/third_party) | GUI, shaders, Dear ImGui, and MinHook (all retained) |
| [tools](../../tools) | Analysis, asset generation, test, and release scripts (never invoked at player runtime) |

### `tools/` Script Classification

The repository maintains 45 scripts under `tools/` in three groups:

| Category | Count | Scripts and notes |
|---|---:|---|
| Build, test & release mainline | 31 | `package_runtime.py`, `make_arrow_colors.py`, `native_gui.py`, `verify_embedded.py`, `ironpe.py`, `native_profile.py`, `recovery_core.py`, `frame_timing.py`, `agent_preflight.py`, `check_docs.py` (links, encoding, bilingual switches, and code sync), `package_release.py` (one-step player ZIP and `SHA256SUMS.txt`), `release_notes.py` (bilingual release notes from `CHANGELOG.md`), `selftest.ps1`, `test_debug_default.ps1`, `verify_native_profile.py`, plus 16 regression scripts (`test_recovery_core.py`, `test_frame_timing.py`, `test_frame_timing_runtime.ps1`, `test_native_trade_selector.py`, `test_native_sort_abi.py`, `test_native_world_hub.py`, `test_splines.py`, `test_flow_gpu.py`, `test_flow_shader.py`, `test_freight_loader.py`, `test_freight_deploy.py`, `test_release_packaging.py`, `test_native_gui.py`, `test_native_gui_archive.py`, `test_native_gui_runtime.ps1`, `test_helpers.py`). Note: `test_flow_shader.py` and `test_helpers.py` currently hook into `build_tests.ps1 -Offline` only. |
| Dev data-gen & analysis helpers | 9 | `gen_positions.py`, `gen_provinces.py`, `gen_splines.py`, `verify_data.py` (map data generation and offline checks); `discover_local.py` (read-only PE discovery); `analyze_log.py`, `calibrate.py`, `summarize_draw_log.py`, `test_route.py` (log summaries, height calibration, and province-graph route diagnostics). |
| Historical starter & 1.13 legacy | 5 | `audit_bundle.py`, `make_arrow_asset.py`, `render_model.py` (left over from the [starter manifest](../archive/starter/PACKAGE_MANIFEST.txt); the latter two are still exercised by `test_helpers.py`—do not delete before decoupling); `Update-ModLoad.ps1`, `test_mod_load.py` (early 1.13 playset enabler and unit test, superseded by playset-free VFS mounting). |

## Offline Builds and Regression Tests

Default target is `1.15.3`. Offline builds and tests are safe while the game is running and never touch the installation directory (skip the first command to run tests alone):

```powershell
powershell -ExecutionPolicy Bypass -File native\build.ps1 -Offline
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1 -Offline
```

Offline builds write to `native/build/offline-1.15.3/dist/`, offline tests write to `native/build/tests/offline-1.15.3/`, and some tools share `native/build/tests/`. Offline tests skip deployment and DLL runtime suites, while `1.15.3` still expects the matching EXE, vanilla GUI, and textures. Both scripts accept `-Profile 1.15.1` (legacy offline mode skips exact EXE verification).

Run production builds and full regressions sequentially and diagnose any failure before proceeding. **Close all Victoria 3 instances before full regression, self-test, install, or uninstall**, and never kill a player's game process for testing:

```powershell
powershell -ExecutionPolicy Bypass -File native\build.ps1
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1
python -B tools\verify_embedded.py
powershell -ExecutionPolicy Bypass -File tools\selftest.ps1
powershell -ExecutionPolicy Bypass -File tools\test_debug_default.ps1
```

- Production builds for both profiles write root `dist/version.dll` and `dist/freight/freight.dll`. `native/build/` is rebuildable and requires a full compile after cleaning; `-ResourcesOnly` requires existing, up-to-date object files.
- Full regression includes the [sandbox deployment test](../../tools/test_freight_deploy.py). DLL runtime suites (GUI, loader, timing, and isolated-desktop readback) execute only when the production core exists—inspect which sections actually ran rather than inferring game installation from exit code `0`.
- After rebuilding delivery DLLs, re-test the same build per [Benchmarking](BENCHMARKING.md) while keeping failed and untested items visible. Deploy exclusively via [deploy.ps1](../../deploy.ps1) and confirm installed and tested hashes match.

## Documentation and Handoff

| What to record | Single source of truth |
|---|---|
| Current priorities, blockers, and handoff status | [Status](STATUS.md) |
| Requirements, scope, and unscheduled proposals | [Master Plan](MASTER_PLAN.md) · [Economy Design](ECONOMY_DESIGN.md) |
| Implementation locations and target build identity | [Architecture](ARCHITECTURE.md) · [Engine Notes](ENGINE_RE_NOTES.md) |
| Verification protocol and actual measured results | [Benchmarking](BENCHMARKING.md) · [Results](RESULTS.md) |
| Player issues and release history | [Troubleshooting](TROUBLESHOOTING.md) · [Changelog](CHANGELOG.md) |

Prefer updating existing entries with conditions, counterexamples, verification steps, and limits. Keep collaboration rules concise in [AGENTS.md](../../AGENTS.md) and maintain active handoff status in [Status](STATUS.md) without appending per-round diaries. All Markdown files use UTF-8 without BOM and LF line endings. Run `python -B tools\check_docs.py` to verify relative links, heading anchors, encoding/LF, bilingual switches, privacy paths, and code-to-doc sync, then run `git diff --check`. Commit locally per task scope, push only on user instruction, and release your claim before handoff or exit:

```powershell
python tools\agent_preflight.py --release --owner $owner
```

## Release checklist

- Never commit `dist/`, `native/build/`, `release_out/`, `.local/`, game executables, saves, raw logs, dumps, personal info, or private analysis artifacts, and never zip the whole working tree.
- The project is licensed under **MIT + No Capture License (MITNC-1.1)** in [LICENSE](../../LICENSE). Verify [THIRD_PARTY_NOTICES.txt](../../THIRD_PARTY_NOTICES.txt) alongside derived map data, GUI fragments, and shaders.
- Build the standard one-step extract-and-copy release ZIP and companion `SHA256SUMS.txt` with [tools/package_release.py](../../tools/package_release.py) (`python -B tools/package_release.py --tag <tag>`) or automatically via [.github/workflows/release.yml](../../.github/workflows/release.yml) when pushing a `v*` tag. The ZIP bundles exactly four files: `version.dll`, `freight/freight.dll`, `freight/LICENSE`, and `freight/THIRD_PARTY_NOTICES.txt` (with debug info stripped at link time).
- Before pushing a `v*` tag, add the matching entry to `docs/CHANGELOG.md` and run `python -B tools/check_docs.py` (and `python -B tools/check_docs.py --tag <tag>`) to verify links, bilingual switches, encoding, privacy hygiene, and release-note rendering.
- Include target game version, SHA-256 hashes, installation and recovery steps, default read-only economy settings, and verified limits in every release. Do not use the historical [starter manifest](../archive/starter/PACKAGE_MANIFEST.txt) to decide whether current repository files can be deleted.

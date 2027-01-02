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

[build.ps1](../../native/build.ps1), [build_tests.ps1](../../native/build_tests.ps1), [test_flow_gpu.py](../../tools/test_flow_gpu.py), [test_freight_loader.py](../../tools/test_freight_loader.py), and [test_native_gui_runtime.ps1](../../tools/test_native_gui_runtime.ps1) all use unified toolchain discovery (`-Toolchain` / `--toolchain`, `V3_TOOLCHAIN`, `.local/toolchain.txt`, `PATH`, and `C:\msys64\ucrt64\bin`) with zero hardcoded personal paths. `build.ps1` and `build_tests.ps1` capture host Python before prepending MSYS2 to `PATH`; `build.ps1` compiles `.c`/`.cpp` units in parallel via a PowerShell 5.1/7-compatible process pool (`2`–`8` workers) with optional `ccache.exe` (`CCACHE_DISABLE=1` disables it), and `build_tests.ps1` runs three stages: parallel `-c` compilation of unique `.o` units (reusing shared objects with `-ffile-prefix-map` and optional `ccache.exe`) + parallel `.exe` linking + sequential test execution (avoiding temp-file races). `build_tests.ps1` also accepts `-GameRoot` (forwarded as `--exe` to the four exact-ABI scripts) and `-CoreOnly` (used by CI), and runs `test_flow_shader.py`, `test_helpers.py`, and `test_native_gui.py` in both `-Offline` and full modes. `test_flow_gpu.py` accepts `--game-root` / `V3_GAME_ROOT` and `--out-dir`; `test_native_gui_runtime.ps1` accepts `-GameRoot`, `-Toolchain`, and `-Profile`. When invoking `g++` manually, prepend UCRT64 `bin` only for the current process and save `$python = (Get-Command python).Source` first so MSYS2 Python is not picked up by accident.

| Input | Purpose |
|---|---|
| [native/src](../../native/src) · [native/test](../../native/test) | Runtime, pure models, regressions, and read-only probes |
| [data](../../data) | `heights.bin`, `positions.txt`, `provinces.bin`, `splines.bin`, and `terrain_names.txt` (all embedded) |
| [native/assets](../../native/assets) · [native/third_party](../../native/third_party) | GUI, shaders, Dear ImGui, MinHook, and V3MF headers (`native/third_party/v3mf/`) (all retained) |
| [tools](../../tools) | Analysis, asset generation, test, and release scripts (never invoked at player runtime) |

### `tools/` Script Classification

The repository maintains 47 scripts under `tools/` in three groups:

| Category | Count | Scripts and notes |
|---|---:|---|
| Build, test & release mainline | 33 | `package_runtime.py`, `make_arrow_colors.py`, `native_gui.py`, `verify_embedded.py`, `ironpe.py`, `native_profile.py`, `recovery_core.py`, `frame_timing.py`, `agent_preflight.py`, `ci_scope.py` (7-tier fail-closed CI path classifier: `defer` / `docs` / `python` [incl. `deploy.ps1`] / `core_tests` / `plugin` [`v3mf_plugin.cpp` only; `v3mf_plugin.h`, `native/third_party/v3mf/`, `v3mf_panel_adapter.{h,cpp}`, and standalone model headers stay `all`] / `standalone` [`proxy.cpp` only] / `all`, covering PRs and `push main` while keeping `v*` tags and `workflow_dispatch` full-scope), `check_docs.py` (links, encoding, bilingual switches, expanded contributor blacklist, source/doc personal-path scan, and code sync), `package_release.py` (reproducible standalone ZIP + `SHA256SUMS.txt` and `--plugin` ZIP + `SHA256SUMS-plugin.txt`, PE32+ x64 COFF `IMAGE_FILE_DLL`/section-count/`<=128 MiB`/`RT_RCDATA` checks, V3MF `v0.6.0` / PR #39–#40 5-capability `hook,gfx,config,content,gui` dual-manifest gating, `--framework-dir`, standalone `--check-sdk-headers --v3mf-sdk <path>` verifying all 22 mirrored SDK headers by SHA-256, and `--plugin --v3mf-sdk` invoking `v3mf_build.py --check-plugin`), `release_notes.py` (bilingual release notes from `CHANGELOG.md` and `docs/en/CHANGELOG.md`, preserving 4-positional-arg compatibility for `check_docs.py` with optional `--plugin-archive`), `selftest.ps1`, `test_debug_default.ps1`, `verify_native_profile.py` (incl. `1.15.3` `GameIsMultiplayer`), plus 17 regression scripts (`test_ci_scope.py`, `test_recovery_core.py`, `test_frame_timing.py`, `test_frame_timing_runtime.ps1`, `test_native_trade_selector.py`, `test_native_sort_abi.py`, `test_native_world_hub.py`, `test_splines.py`, `test_flow_gpu.py`, `test_flow_shader.py` [18 palette × directional/balanced variants], `test_freight_loader.py`, `test_freight_deploy.py`, `test_release_packaging.py`, `test_native_gui.py`, `test_native_gui_archive.py`, `test_native_gui_runtime.ps1`, `test_helpers.py`). `.github/workflows/release.yml` routes jobs via `tools/ci_scope.py` (PRs and `push main` skip unaffected Win64 jobs; `v*` tags and `workflow_dispatch` always run full builds), runs three parallel Win64 jobs (`win64_standalone`, `win64_plugin`, `win64_core_tests`) with `ccache` caching (read-only restore on PRs, save on `push` branches/tags), aggregates the stable `Win64 Release Build` check via the `win64-gate` allowlist, and verifies/publishes both bundles in `publish`. |
| Dev data-gen & analysis helpers | 9 | `gen_positions.py`, `gen_provinces.py`, `gen_splines.py`, `verify_data.py` (map data generation and offline checks, including `data/splines.bin` header, bounds, and link-table validation); `discover_local.py` (read-only PE discovery); `analyze_log.py`, `calibrate.py`, `summarize_draw_log.py`, `test_route.py` (log summaries, height calibration, and province-graph route diagnostics). |
| Historical starter & 1.13 legacy | 5 | `audit_bundle.py`, `make_arrow_asset.py`, `render_model.py` (left over from the [starter manifest](../archive/starter/PACKAGE_MANIFEST.txt); the latter two are still exercised by `test_helpers.py`—do not delete before decoupling); `Update-ModLoad.ps1`, `test_mod_load.py` (early 1.13 playset enabler and unit test, superseded by playset-free VFS mounting). |

## Offline Builds and Regression Tests

Default target is `1.15.3`. Offline builds and tests are safe while the game is running and never touch the installation directory (skip the first command to run tests alone):

```powershell
powershell -ExecutionPolicy Bypass -File native\build.ps1 -Offline
powershell -ExecutionPolicy Bypass -File native\build.ps1 -Offline -Plugin
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1 -Offline
# Zero-source directory switch rehearsal for the future V3ModFramework rename
powershell -ExecutionPolicy Bypass -File native\build.ps1 -Offline -Plugin -FrameworkDirName V3ModFramework
python -B tools\package_release.py --plugin --framework-dir V3ModFramework --tag v0.1.2-dev --dist-dir native\build\offline-1.15.3\dist-plugin --output-dir native\build\offline-1.15.3\release_out_v3mf
```

Offline builds write to `native/build/offline-1.15.3/dist/` (with `-Plugin`, `native/build/offline-1.15.3/dist-plugin/<FrameworkDirName>/plugins/v3_freight/`, default `V3Performance`, with optional `-V3mfSdk <path>` verifying all 22 headers and running `v3mf_build.py --check-plugin`), offline tests write to `native/build/tests/offline-1.15.3/` (`build_tests.ps1` Bucket A includes `test_economy_v2_model`, Bucket D includes `test_warehouse_model`, and Bucket E includes `v3mf_panel_adapter_tests`), and some tools share `native/build/tests/`. V3MF v2 plugin builds enforce the `V3Performance` `v0.6.0` / PR #39–#40 dual-manifest contract: `min_api_version=2`, `early_init=true` (`V3MF_FLAG_EARLY_INIT=4`), `require_build=true` (`V3MF_FLAG_REQUIRE_BUILD=1`), `capabilities=["hook","gfx","config","content","gui"]` (PE `"hook,gfx,config,content,gui"`), `optional_dependencies=["v3_memory","v3_simulation","v3_rendering","v3mf-overlay"]`, and `<= 16` dependencies / optional dependencies with no self-dependency. `v3_freight.dll` keeps dynamic `LOAD_LIBRARY_SEARCH_SYSTEM32` loads for `d3d11.dll`, `D3DCOMPILER_47.dll`, and `dwmapi.dll` (zero static graphics imports, zero forbidden runtime DLLs), while `package_release.py --plugin` enforces 5-capability dual-manifest gating and PE COFF checks, supports `--check-sdk-headers --v3mf-sdk <path>` to validate all 22 mirrored headers, and accepts `--v3mf-sdk <path>` to invoke `<v3mf_sdk>/tools/v3mf_build.py --check-plugin` (`<path>` must point to the framework subdirectory containing `tools/v3mf_build.py`, e.g. `<V3Perf>/src/framework`). Editable resources (`assets/`, `native-gui/`, `data/`, `EDITING_RESOURCES.txt`, `*.zip`) live under `api->plugin_dir_utf8()`, checkpoints land in `<pluginDir>/state/<world_key>/`, legacy `binaries\freight\` user edits migrate read-only on first startup (`.legacy_migrated`), and `V3MF_EVENT_PLUGINS_LOADED` seeds 10 `v3mf.config.v1` settings losslessly via `.v3mf_config_seeded` and lazily attaches optional `v3mf.panel.v1`. The standalone transitional `version.dll + freight/freight.dll` build remains supported.

- **Offline vs live verification boundary**: Without local MSYS2 UCRT64, local checks cover pure-Python suites (`tools/check_docs.py`, `tools/test_release_packaging.py`, `tools/test_ci_scope.py`, `tools/test_freight_deploy.py`, etc.) and dual-compiler (portable Zig Clang / MSVC 2022) offline C++ unit tests; full UCRT64 `native/build.ps1`, `native/build_tests.ps1`, and real-binary `v3mf_build.py --check-plugin` / `v3mf_manager.py doctor` (D004) cross-checks require MSYS2 UCRT64 or Win64 CI. Live two-stage startup latency, `MountData`/VFS ordering, live `v3mf-overlay` coexistence, and A01–A27 live tests remain unrun.
- Offline tests skip deployment and DLL runtime suites, while `1.15.3` still expects the matching EXE, vanilla GUI, and textures. Pass `-CoreOnly` to run only the header-only/core C++ unit tests—the exact path executed by `.github/workflows/release.yml`'s `win64_core_tests` job. Both scripts accept `-Profile 1.15.1` (legacy offline mode skips exact EXE verification).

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
- After rebuilding delivery DLLs, re-test the same build per [Benchmarking](BENCHMARKING.md) while keeping failed and untested items visible. Deploy exclusively via [deploy.ps1](../../deploy.ps1) (standalone by default; `-Plugin [-FrameworkDirName V3Performance|V3ModFramework]` atomically replaces/removes only the 4 managed release files while preserving user configs, editable resources, `.legacy_migrated`, `.v3mf_config_seeded`, `state/`, and logs without touching host `version.dll` or other plugins) and confirm installed and tested hashes match.

## Documentation and Handoff

| What to record | Single source of truth |
|---|---|
| Current priorities, blockers, and handoff status | [Status](STATUS.md) |
| Requirements, scope, and unscheduled proposals | [Master Plan](MASTER_PLAN.md) · [Economy Design](ECONOMY_DESIGN.md) · [Economy Roadmap v2+](ECONOMY_ROADMAP_V2.md) · [Warehousing Design](WAREHOUSE_DESIGN.md) |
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
- Build the standard one-step standalone release ZIP and companion `SHA256SUMS.txt` with [tools/package_release.py](../../tools/package_release.py) (`python -B tools/package_release.py --tag <tag>`), bundling `version.dll`, `freight/freight.dll`, `freight/LICENSE`, and `freight/THIRD_PARTY_NOTICES.txt`. Build the V3ModFramework v2 plugin ZIP and companion `SHA256SUMS-plugin.txt` (distinct filename so dual uploads never overwrite) with `python -B tools/package_release.py --plugin --tag <tag> [--framework-dir V3Performance|V3ModFramework] [--v3mf-sdk <path>]` (`--v3mf-sdk` must point to the framework subdirectory containing `tools/v3mf_build.py`, e.g. `<V3Perf>/src/framework`), bundling `<FrameworkDir>/plugins/v3_freight/{v3_freight.dll, plugin.json, LICENSE, THIRD_PARTY_NOTICES.txt}` with `v0.6.0` dual-manifest `gfx` capability gating, forbidden-runtime rejection, non-forwarded exports, and full v2 manifest consistency checks (`min_api_version`, `early_init`, `require_build`, `game_builds`, dependency limits). Pushing a `v*` tag triggers [.github/workflows/release.yml](../../.github/workflows/release.yml) to build, verify, and publish both bundles together via `tools/release_notes.py --plugin-archive` (with debug info stripped at link time).
- Before pushing a `v*` tag, add the matching entry to `docs/CHANGELOG.md` and run `python -B tools/check_docs.py` (and `python -B tools/check_docs.py --tag <tag>`) to verify links, bilingual switches, encoding, privacy hygiene, and release-note rendering.
- Include target game version, SHA-256 hashes, installation and recovery steps, default-on single-player economy settings (plus how to switch to read-only in `freight.ini`), and verified limits in every release. Do not use the historical [starter manifest](../archive/starter/PACKAGE_MANIFEST.txt) to decide whether current repository files can be deleted.

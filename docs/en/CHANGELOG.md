# Changelog

[简体中文](../CHANGELOG.md) | **English** · [Home](../../README.en.md) · [Status](STATUS.md) · [Results](RESULTS.md) · [Engine notes](ENGINE_RE_NOTES.md)

Records player-facing and developer-facing changes by milestone. `R` numbers denote project rounds. See [Engine notes](ENGINE_RE_NOTES.md) for supported game versions and [Measured results](RESULTS.md) for current limitations. Licensed under [MIT + No Capture License (MITNC-1.1)](../../LICENSE).

## Unreleased · R316 · 2027-01-03

- **22 V3MF SDK headers synced & 5-capability dual-manifest alignment (zero standalone regression)**: mirrored all **22** upstream V3MF (`v0.6.0` / PR #39 / PR #40 / PR #42) headers byte-for-byte into `native/third_party/v3mf/` (adding `v3mf_panel.h` and `v3mf_panel_clients.h`, syncing `v3mf.h` header comment); upgraded both manifests to 5 capabilities `["hook","gfx","config","content","gui"]` (PE `"hook,gfx,config,content,gui"`) and added `"v3mf-overlay"` to `optional_dependencies` (denying `gui` degrades silently without blocking plugin load; `v3_freight.dll` keeps zero static graphics imports and zero forbidden runtime DLLs). Hardened `tools/package_release.py` with PE64 COFF checks (`IMAGE_FILE_DLL`, `1..96` sections, `<= 128 MiB`, `e_lfanew >= 0x40`) and standalone `--check-sdk-headers --v3mf-sdk <path>` 22-header SHA-256 verification; added optional `-V3mfSdk` to `native/build.ps1`.
- **Runtime hardening (R1–R5), PR #39 graphics recovery, and optional PR #40 read-only panel**:
  - Hardened `v3mf_plugin.{h,cpp}` and `log.{h,cpp}` with cascading `v3perf.{session,gui}.v1` revocation, strict `mp_flag_alt == UINT8_MAX` fail-closed blocking, zero-capability `v3mf.gui_vars.v1::mark_dirty()` fallback, `v3mf.memory.v1` process RAM diagnostics (`RAM PERF` and 1 s throttled `Diagnostics` row), monotonic `HandleSessionReset` deduplication preserving active snapshots on `'I'/'l'`, `ShadowValPublishMeta` overload, Present-thread mailbox handling for `V3MF_EVENT_CONFIG_RELOAD` (protecting pending `.v3mf_config_seeded`), read-only console command `freight [status | panel [show|hide|toggle|status]]`, out-of-lock recursion-safe throttled `v3mf.log` mirroring, and lock-free `HandleProcessExit` (zero `unregister_command`/`off_frame`); cleaned redundant forward declaration in `embedded_assets.cpp` and added Phase 1 `v3mf.vfs.v1` revocation test coverage.
  - Upgraded `gfx_host_adapter.{h,cpp}`, `map_overlay_adapter.{h,cpp}`, and `overlay.{h,cpp}` with `v3mf_gfx_host=auto|on|off` (default `auto` preferring `v3mf.gfx.v1` in plugin mode to coexist cleanly with `v3mf-overlay` without `Present` hook conflicts; `off` forces `local-dxgi`), COM same-address device revival (`OnHostDeviceRebuilt`), post-`ResizeBuffers` live device health probe (`ProbeCurrentDeviceHealth`), and `api->query_hook` guards on local fallback; kept **`preferV3mfMapOverlayService = false`** locked (upstream `c4b329e` verified `g_mo.has_backend == 0`) while reserving `hostGfxCouplesMapOverlayLost` with regression tests.
  - Added `v3mf_panel_adapter.{h,cpp}` and `v3mf_panel_adapter_tests.cpp` (wired into `build.ps1` and `build_tests.ps1` Bucket E): attaches strictly on `V3MF_EVENT_PLUGINS_LOADED`, runs on host main-thread `on_frame` via 2-arg `poll`, enforces pure ASCII / RFC 3629 127B UTF-8 truncation, clears rows when hidden, and never calls `destroy()`/`off_frame()` on revocation or process exit.
- **Economy Roadmap v2+ & offline C++20 prototype (zero edits to v1 `native_economy_write.h`)**: added bilingual [Economy Roadmap (v2+)](ECONOMY_ROADMAP_V2.md) (`docs/ECONOMY_ROADMAP_V2.md`) and standard C++20 offline prototype `native/src/economy_v2_model.h` + 15 unit tests `native/test/test_economy_v2_model.cpp` (wired into `build_tests.ps1` Bucket A), covering 3-layer coupling, order-independent BSP continuous water-filling, portable 128-bit overflow guards, and cross-track Mode B conservation; v2 transaction prices remain strictly frozen pending all 7 Stage-3 gates.
- **Warehousing feasibility architecture & deterministic engine prototype**: added bilingual [Warehousing Design](WAREHOUSE_DESIGN.md) (`docs/WAREHOUSE_DESIGN.md`) and standard C++20 deterministic engine `native/src/warehouse_model.h` + multi-branch content-addressed sidecar persistence `native/src/warehouse_persistence.h` + 15 unit tests `native/test/test_warehouse_model.cpp` (wired into `build_tests.ps1` Bucket D), covering orthogonal capacity, 3-layer decay-hole blocking, 7 anti-exploit guards, Mode A/B contracts, and idempotent 3-state S/L.
- **Verification boundary**: pure-Python packaging/PE COFF/22-header SDK/7-tier CI/docs checks and dual-compiler (portable Zig Clang GNU `-Werror` + MSVC 2022 `/W4 /WX`) offline C++ unit tests passed; full MSYS2 UCRT64 builds/`build_tests.ps1` and live `Victoria 3 1.15.3` + `v3mf-overlay` coexistence tests remain pending, and the latest public release stays `v0.1.1`.

## Unreleased · R315 · 2027-01-01 to 2027-01-02

- **V3ModFramework (V3MF v2) two-stage startup and dual-manifest alignment (standalone transitional `version.dll + freight/freight.dll` retained)**: upgraded both manifests to `min_api_version=2`, `V3MF_FLAG_REQUIRE_BUILD | V3MF_FLAG_EARLY_INIT` (`early_init: true`, `require_build: true`), `capabilities=["hook","gfx","config","content"]` (PE `"hook,gfx,config,content"`), and `optional_dependencies=["v3_memory","v3_simulation","v3_rendering"]`. Phase 1 (`is_early_init_phase`) reuses host `api->exe_sha256()` to avoid 100 MB disk hashing, runs read-only migration from legacy `binaries\freight\` (`.legacy_migrated`), and splits out `PrepareEmbeddedPreVfs` hooking `MountData`/`PreEnumerateAssets` via `InstallSafe`; Phase 2 (`V3MF_EVENT_MAIN_READY`) unpacks `data/`, initializes the overlay and read-only `freight.shadow_valuation.v1` (v2 prices stay frozen), and subscribes to `V3MF_EVENT_SESSION_RESET`/`SERVICE_REMOVED`/`CONFIG_CHANGED`/`PROCESS_EXIT`.
- **Dual-backend service adapters and graceful fallback**: added dual-backend adapters binding preferentially to `v3mf.vfs.v1` + `v3perf.game.v1::invalidate_vfs_neg_cache()`, `v3mf.config.v1` (10 player settings seeded losslessly via `.v3mf_config_seeded` without re-enabling disabled economy switches), and `v3perf.{session,gui,game}.v1` (directly including `v3mf_services.h` to fix the `uint8_t` ABI); `v3mf.gfx.v1` (shared DXGI/`WndProc`/`VK_INSERT`, plugin-owned `ImGuiContext`, zero draw cost when hidden) and `v3mf.map_overlay.v1` (declarative view batches, frame budget, session generation) integration paths are retained, while `preferV3mfGfxService = false` and `preferV3mfMapOverlayService = false` remain the current defaults (local guarded DXGI / `CArrow` pending `V3Performance` PR #39 release and `v3mf.map_overlay.v1` wiring). When services are absent/revoked or in standalone mode they fall back cleanly to local backends (`LOAD_LIBRARY_SEARCH_SYSTEM32` dynamic loads for `d3d11.dll`/`D3DCOMPILER_47.dll`/`dwmapi.dll`, zero static graphics imports, 8,192-slot `RibbonCache` + permanently retained device-lost `RetiredArrowSlots`, `freight.ini`). Unified `hook_backend.h` (`InstallSafe`/`Raw`), hardened native sort hot paths with static atomic slots and exception guards, and added missing `NotifyGuiDirty()` hooks.
- **Self-contained plugin resources, safety guards, and path de-nesting**: kept editable resources (`assets/`, `native-gui/` + `.defaults/`, `data/`, `EDITING_RESOURCES.txt`, content-addressed `*.zip`) under `api->plugin_dir_utf8()`, moved plugin checkpoints directly to `<pluginDir>/state/<world_key>/` (removing redundant `freight\` nesting), and enforced `v3perf.session.v1` plus dual `1.15.3` local flags (`0x05C9D578` `mp_role` + `0x05C9D6D0` `GameIsMultiplayer`) fail-closed across all economy write/restore entrypoints.
- **Dual-package tooling, PE capability gating, zero-source directory switch, and CI**: added `-FrameworkDirName`/`--framework-dir` (default `V3Performance`, switchable to `V3ModFramework` without source edits) to `native/build.ps1 -Plugin`, `deploy.ps1 -Plugin` (atomic 4-file deploy/uninstall preserving user files), and `tools/package_release.py --plugin`; `package_release.py --plugin` writes a separate `SHA256SUMS-plugin.txt`, supports optional `--v3mf-sdk` invoking `v3mf_build.py --check-plugin`, and aligns with `V3Performance` `v0.6.0` (PR #33/#38 merged; `gfx.c` primary-swapchain filtering and silent device-reset fixes in PR #39) dual-manifest `gfx` capability gating and v2 manifest validation; `release_notes.py` adds optional `--plugin-archive` while preserving 4-arg compatibility; `.github/workflows/release.yml` builds, verifies, and publishes both standalone and plugin bundles on PRs and version tags.
- **Verification boundary**: pure-Python packaging, PE-gating, release-notes, and doc checks passed offline; full DLL compilation, C++ unit tests, and binary `--check-plugin`/`doctor D004` checks require MSYS2 UCRT64 or Win64 CI; live two-stage startup timing, `MountData`/VFS ordering with host `cp_window()`, and A01–A27 live verification remain pending, and the latest public release stays `v0.1.1`.

## Unreleased · R314 · 2026-12-31

- Fixed capacity jumps on cyclic routes, direct coastal detours, repeated sea-gate attribution, mixed domestic quotes and rail receipts.
- Connected the read-only weekly model. It values actual arrivals after loss, checks affordable quantities and accounts for inventory in transit. The bounded 8-week non-blocking queue resets the shadow epoch on overflow instead of blocking simulation. See [campaign binding](ECONOMY_PROPOSAL.md) for optional disk history. Older checkpoints cannot silently replace a newer branch.
- Revoked stale plans on loss of session proof and retained vanilla callbacks on partial hook failures. Published snapshots together with precomputed facts. Retired native paths and active slots share the 8,192 limit after device recovery.
- Restore both DLLs on installation failure and keep verified recovery copies when rollback is blocked.

## Unreleased · R312 · 2026-12-31

Code and offline regression updates only (live `1.15.3` same-build verification pending; in-game transaction prices and writes stay on Version 1):

- **Economy invariants and write safety**: zeroed unsplit `grossInfraFallback` capacities, separated inland states (`hasSeaAccess=false` → `seaAccessFactor=nullopt`) from blockaded coasts (`0.0`), fixed `coversGate` equal-capacity pruning and cyclic `P1 > P2` fallback in `RunProgressiveBottleneck`, fixed `RerouteTransit` monotonicity/sea-gate accounting and unverified-trip leakage, switched `CommitPrice` to `std::atomic_ref<int64_t>`, added `PriceRestoreStats` diagnostics, gated `1.15.3` multiplayer checks via `kRvaGameIsMultiplayer` (`0` fail-closed on `1.15.1`), added UTF-8 BOM/whitespace trimming and fail-closed `economy_beta`/`economy_settle` parsing in `freight.ini`, and stopped clamping non-positive `1.15.3` base prices to `£1`.
- **R308 read-only shadow economy and R311 coverage**: added `freight_goods_profile.h`, `domestic_shadow_economy.h`, and `shadow_state_store.h` (plus side-by-side Dynamic C / A / 75-25 ledgers, deterministic milli-order carry with `1e5` remainders, physical weight/volume/loss profiles, inventory/in-transit/output-cap chain, and `freight/state/` atomic sidecar checkpoints—never touching `.v3` saves or switching transaction prices). Replaced whole-market mixed exclusions with per-component `[mix]`/`[est]` read-only quotes, preserving uncontaminated `buyerShares` baselines.
- **Performance, lifecycle, and UI stability**: added `NativeSnapshotTiming`/`NativeTradeTiming` breakdowns and `SetPrecomputedFacts` reuse between command thread and worker; added Robin-Hood bucket probing and `RegionCache` to `variable_probe`; skipped ImGui rendering when hidden; enforced full-pool eviction budgets in `RibbonCache`; added `IDXGIAdapter3::QueryVideoMemoryInfo` (`VRAM PERF` every 10 s); hooked `ResizeBuffers` (`vt[13]`) with device-loss pool teardown and `InitImGui`/`UploadRibbon` cleanup; added transient filter tolerance in `NativeMarketOwner`; added `V3Performance/chain_dll.txt` custom chain DLL detection; and updated `NativeEconomyClock` with mutex locking, `Disable()`, and `RestoreState()`.
- **Tooling, CI, and bilingual docs**: removed hardcoded personal paths across 5 build/test scripts with unified toolchain discovery, wired `./native/build_tests.ps1 -Offline -CoreOnly` (including both new shadow unit tests) into `.github/workflows/release.yml`, hardened `deploy.ps1` (chunked marker scan, atomic replace, transaction rollback), `package_release.py` (reproducible ZIP, PE32+ x64 / `RT_RCDATA` checks), `release_notes.py` (bilingual notes), `check_docs.py` (source path scan and expanded contributor-blacklist block), `agent_preflight.py` (file locking and input bounds), `verify_native_profile.py` (`GameIsMultiplayer`), `test_flow_shader.py` (18 variants), and `verify_data.py` (`splines.bin`). Added [docs/en/ECONOMY_PROPOSAL.md](ECONOMY_PROPOSAL.md) and aligned English documentation.

## Unreleased · R311 · 2026-12-31

- Market and state freight tooltips now show estimated delivered prices, net seller prices, unit freight and the number of quoted lots. These estimates use the quantities carried on each route and split freight by supply and demand in the connected area.
- Fixed-price and local goods, groups with native trade and ambiguous regions are excluded. In-game payments, transaction prices and AI valuation are unchanged.

## Unreleased · R310 · 2026-12-31

- Fixed how goods share detours. Spare capacity is split by outstanding demand. The final allocation determines which bottlenecks explain undelivered orders.
- Reduced repeated weekly reads and work on disconnected routes. Capture and planning now have separate timings. [Live checks](RESULTS.md#r310-weekly-cost-and-detours) cover speed changes and two 70-day runs.
- Offline quotes now account for partial loads. In-game purchases and payments are unchanged.

## Unreleased · R309 · 2026-12-31

- Single-player plans now follow game weeks. Pausing, retrying a capture or refreshing the UI cannot compound Logistics Access changes within the week. World capture and planning still block simulation.
- Read the aggregate state price modifier independently of physical capacity. Missing price data no longer discards verified rail capacity or orders.
- Record domestic allocations on primary routes and detours separately. Supply-sensitive freight quotes remain offline tests. The game still uses v1 prices and transport orders.

## Unreleased · R305 · 2026-12-31

- Fixed access penalties from rounding, allocation jumps under redundant constraints, railway capacity accounting and sea shares for disconnected states. Domestic transit shortfalls get one additional routing pass.
- Restore only unchanged Freight price writes in the current world when disabling price influence. Adjust graphics startup for the default V3 Performance chain. See [test coverage](RESULTS.md#r305-economy-and-chain-testing).

## [v0.1.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1.1) · 2026-12-30 · R303

Default-on single-player logistics economy, one-step extract release archive, Win64 CI auto-publishing, `MITNC-1.1` license, and bilingual `docs/en/` alignment.

- Single-player logistics economy is now formally enabled by default (no longer framed as experimental): `EconomySettings` defaults changed to `economy_beta=1` and `economy_settle=1` (multiplayer or unverified single-player sessions remain hard-blocked); independent toggles are preserved, `Insert → Diagnostics → Logistics Economy` provides one-click `Reset economy to defaults` and `Read-only (off)` buttons, and `native/test/economy_controls_tests.cpp` plus bilingual docs were updated accordingly.
- Aligned release packaging with V3 Performance's one-step extract-and-copy layout: added `tools/package_release.py`, `tools/release_notes.py`, `tools/test_release_packaging.py`, and `.github/workflows/release.yml`; subsequent `v*` tags build and publish Win64 player ZIPs (containing root `version.dll`, `freight/freight.dll`, `freight/LICENSE`, and `freight/THIRD_PARTY_NOTICES.txt`) plus `SHA256SUMS.txt` via GitHub Actions—extract and copy directly into `binaries\` (or rename `version.dll` to `version_orig.dll` when chaining behind V3 Performance).
- Aligned license and documentation conventions with V3 Performance: adopted **MIT + No Capture License (`MITNC-1.1`)** (new root [LICENSE](../../LICENSE)); streamlined [AGENTS.md](../../AGENTS.md); added the full English companion guide set under [docs/en/](STATUS.md) and enabled bidirectional Chinese/English switch checks across all `docs/*.md` and `tools/check_docs.py`.
- Fixed the 64-bit pointer-truncation bug in `GetFileVersionInfoByHandle` in `native/src/proxy.cpp` and added 64-bit handle forwarding and renamed `version_orig.dll` loader regressions to `tools/test_freight_loader.py`.
- Added `-Toolchain` / `V3_TOOLCHAIN` / `.local/toolchain.txt` toolchain auto-discovery and pre-`PATH` host Python capture to `native/build.ps1`, and removed unused 32-bit `hde32.c` from x64 builds; added `/.local/` and `/release_out/` to `.gitignore`; added `--tag` validation to `tools/check_docs.py`.

## 2026-12-30 · R302 Documentation and repository hygiene

- Overhauled [README](../../README.md) and added [README.en.md](../../README.en.md), unifying top navigation and verified evidence framing across `docs/`.
- Moved `docs/transport/STATUS.md` to [docs/STATUS.md](../STATUS.md) (English companion: [STATUS.md](STATUS.md)) and added the [archive guide](../archive/README.md) documenting the frozen original starter specs.
- Added `.gitattributes`, bilingual `.github/ISSUE_TEMPLATE/bug_report.md`, and stdlib-only `tools/check_docs.py`, and expanded `.gitignore` for local configs.
- Corrected `freight.ini` range descriptions, edge-rate and `type4` numbering disambiguation, V3 Performance chain-forwarding verification status, and hardcoded toolchain inventory; did not alter `v0.1` binary artifacts.

## [v0.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1) · 2026-12-30 · R301

First public release, targeting Victoria 3 `1.15.3` on Windows x64. Displays logistics routes, goods filters, and Logistics access directly inside vanilla Market and State panels. Economy writes default to OFF.

- Fixed stranded capacity after mutual cross-transit and downstream bottlenecks. Bilingual tooltips for endpoint limits now guide comparing both ends.
- Market and State views share a single capacity report. Rate-limited repeated capture failures and added world and snapshot revision checks before economy writes.
- Disables hooks on unsupported game versions; enables `Present1` only after verifying the swap-chain interface, fixes per-hook disable state handling, and falls back when system fonts are missing.
- Stops installation if another project's loader occupies `version.dll`, preserving legacy Mods, playsets, and configs. See [Installation and Uninstallation](../../README.en.md#installation-and-uninstallation).

## 2026-12-30 · R300 Documentation consolidation and audit

- Consolidated installation, usage, and uninstallation into [README](../../README.md) and [README.en.md](../../README.en.md). Moved development setup and collaboration rules to [Contributing](CONTRIBUTING.md), keeping [Status](STATUS.md) focused on priorities and re-verification gates.
- Separated vanilla, GORA, historical performance, and economy evidence by build. Documented third-party loader conflicts, stop-write residuals, and two [capacity model counterexamples](RESULTS.md#capacity-model-counterexamples). No runtime changes.

## 2026-12-12 to 13 · R298–R299 · Victoria 3 1.15.3

- Switched default profile to `1.15.3` while keeping `1.15.1` as a separate profile. Routed international trade by vanilla per-state exports and counterparty country, allowing orientable partial sea routes to render.
- Added compatibility for exact-matching loose directory-mounted GORA UI+ `1.4.9` market templates. Reduced goods-table reads and skipped empty draws while the debug panel is hidden.
- Fixed stale plans, exact-`2%` cap acceptance, missing denominators, and unsubtracted vanilla extra buy orders. Separated transport demand, planned writes, and actual writes. Price recovery after disabling both switches remained unpassed.
- Made capacity solving incremental per state, split timing into formal Present and map-pass intervals, and ran same-save reload and 20-round cache checks.

## 2026-11-12 to 13 · R294–R297 · Victoria 3 1.15.1

- Introduced non-rail net infrastructure, sea-side limits, endpoint priority over transit, Logistics access, and five shortfall causes. Added opt-in price impact and local transportation buy-order settlement.
- Surfaced Logistics access and tooltips in vanilla panels, renamed the English single-good button to `Single good`, and logged corrupt-core load failures while suppressing system modal dialogs.
- Narrowed older performance, caching, and recovery conclusions after subsequent audits; see [Historical baselines and evidence index](RESULTS.md#historical-baselines-and-evidence-index).

## Early development and original materials

Migrated from a `CArrow` preview and ImGui prototype to vanilla Market and State panels, establishing the dual-DLL design, domestic Freight demand ledger, vanilla international trade, authored map splines, and 3-tier cache. See [Master Plan §2.4](MASTER_PLAN.md#24-re-read-by-topic) for the four original specs and their text-verification checklist. Historical commands are for traceability only.

To view full pre-consolidation documents from the repository root, run `git show ea89789:docs/transport/WORKLOG.md` (and similarly for `MASTER_PLAN.md`, `VIDEO_REFERENCE.md`, and `docs/transport/ACCEPTANCE.md`). Those old paths exist only in Git history; do not restore them as active instructions.

> [!NOTE]
> The `v3-analysis/checkpoints/...` paths below refer to the author's local, non-public external backup archive names; they are not in the public repository and do not ship with player packages.

Under local `v3-analysis/checkpoints/`, `2026-12-30-r300-docs/before/` stores R300 pre-edit originals and `2026-11-12-r294-economy-stage1/before/docs_backup/docs/transport/` stores R1–R293 records. Historical evidence stays outside the repository and is not bundled in player packages.

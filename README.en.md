<div align="center">

# Victoria 3 Logistics System

[简体中文](README.md) | **English**

**Native-UI freight visualization, map flow arrows, and logistics economy system for Victoria 3 `1.15.3` on Steam (Windows x64)**

[![Release](https://img.shields.io/github/v/release/NoFires/victoria3-logistics-system?label=Release&color=blue)](https://github.com/NoFires/victoria3-logistics-system/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/NoFires/victoria3-logistics-system/release.yml?branch=main&label=Win64%20CI)](https://github.com/NoFires/victoria3-logistics-system/actions/workflows/release.yml)
[![Game](https://img.shields.io/badge/Victoria%203-1.15.3%20Steam%20Win64-informational)](#installation-and-uninstallation)
[![License](https://img.shields.io/badge/License-MITNC--1.1-orange)](LICENSE)

[Download the latest release](https://github.com/NoFires/victoria3-logistics-system/releases/latest) · [In-Game Experience](#in-game-experience) · [Installation](#installation-and-uninstallation) · [V3 Performance Coexistence](#coexisting-with-v3-performance-chain-forwarding) · [Economy & Compatibility](#logistics-economy-and-compatibility) · [Troubleshooting](#troubleshooting) · [Architecture](#architecture-and-package-contents) · [Changelog](docs/en/CHANGELOG.md) · [Development](#development)

</div>

---

Victoria 3 Logistics System adds a **Logistics** view directly inside the vanilla Victoria 3 Market and State panels, renders freight corridors on the map with native `CArrow` ribbons, and connects computed Logistics Access and railway demand to the single-player economy (price impact and local transportation settlement are **enabled by default** and can be toggled off in `freight.ini` for read-only mode). International trade follows the game's own records and selected sea routes; domestic flows are allocated by a per-market, per-good min-cost max-flow model over active connections. **No Python, launcher Mod, or playset entry required.**

**Read [Installation and Uninstallation](#installation-and-uninstallation) before copying files.** Close the game and launcher, and inspect `binaries\` for any existing `version.dll` before installing—never overwrite another project's DLL.

> [!NOTE]
> **Single-player logistics economy is enabled by default (`economy_beta=1`, `economy_settle=1`); multiplayer or unverified sessions automatically block all writes.** Price impact and local transportation settlement modify state prices and demand (in the R304 `1.15.3` test, 40 states still held cached price-impact differences 365 game days after disabling writes; R305 restored 265 states in a short run, and R312 adds `PriceRestoreStats` diagnostics offline), so back up important saves before playing. Set both keys to `0` in `freight.ini` if you only want read-only visualization.

## In-Game Experience

| What you want to know | Where to look | How to read it |
|---|---|---|
| Where coal enters a state | State → Local Prices → click the coal row's **Trade** button → **In** | Green = import, orange = export. Toggle Land / Sea to inspect individual segments of the same route. |
| Which corridors are busiest | Market → Logistics → Heat | Five relative bands (`20% / 40% / 60% / 80%` of the full-market peak segment); red marks high relative volume. Check Logistics Access to diagnose bottlenecks. |
| How much volume a category represents | Market → Logistics → search or category filter | Volume cards follow active filters while good-share percentages keep the whole-market denominator. Hovering changes only the map preview. |
| Why a shortage is happening | Hover Market or State **Logistics Access** | Breaks shortfalls into five causes: upstream supply/demand shortage, disconnected path, sea access cap, endpoint capacity cap, and transit capacity cap. Compare spare capacity at both ends before expanding railways. |

- **Width tiers and legend**: Ribbon width uses eight absolute bands over positive segment quantities (`10 / 50 / 200 / 500 / 2,000 / 5,000 / 20,000`, relative widths `0.5` to `6`). Zero quantities and unmet demand never widen ribbons. Single-good mode uses deterministic per-good colors, and net direction controls arrowheads (equal bidirectional flows omit one-way markers).
- **Geometry and units**: When a sea route lacks a verifiable port shore-end, only orientable segments are drawn (no fabricated straight lines) while preserving known quantities. `MU` measures built railway length (excluding unbuilt railway splines), and `--` indicates unavailable data. See [docs/en/ARCHITECTURE.md](docs/en/ARCHITECTURE.md).

### Verified Scope and Known Limitations (`v0.1.1` public release · R315 / V3MF v2 `main`)

The latest public release is [`v0.1.1`](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1.1) (`b4fa29d`); R305–R315, the V3MF v2 plugin migration and deep integration (`v3mf_gfx_host=auto` preferring `v3mf.gfx.v1` with PR #39/#40 hosts, `preferV3mfMapOverlayService = false` keeping local 8,192-slot `CArrow`, optional `v3mf.panel.v1` read-only panel, and `v3mf.memory.v1` diagnostics), and the offline C++20 prototypes for the [v2 Economy Roadmap](docs/en/ECONOMY_ROADMAP_V2.md) and [Warehousing Design](docs/en/WAREHOUSE_DESIGN.md) remain unreleased on `main`. The table summarizes `v0.1` (R301) baseline live checks alongside R304–R315 progress and open gates. See [docs/en/RESULTS.md](docs/en/RESULTS.md) and [docs/en/STATUS.md](docs/en/STATUS.md) (full experiment notes in [docs/RESULTS.md](docs/RESULTS.md)).

| Area | Verified on `v0.1` | Known limitations & open items |
|---|---|---|
| **Vanilla `1.15.3` Market & State UI**<br>1836 Great Britain save copy, read-only default | Captured `1,156` states and `54` goods; Market submitted `210` routes; Grain search/clear reused `210 → 41 → 210` (`0` new uploads); East Anglia state view submitted `172` routes with isolated-desktop GPU readback confirming panels and arrows | Covers a single-save short run; broader third-party UI mod combinations remain untested |
| **Same-save reload & 48h simulation**<br>48 in-game hours simulated | Reloading retired world 1 and re-captured world 2 (`210` routes visible); 48h simulation advanced to snapshot v4 with clean exit code `0`; 9 protected inputs stayed hash-identical | Cross-save switching and real DXGI device lost/reset recovery (A24) are not yet live-verified |
| **Capacity model & offline regressions**<br>R301 test suite & deploy sandbox | `779` capacity assertions + `36,000` random networks (`341,534` flows, seed `2026123001`), bilingual tooltips, stale-plan discard, embedded-resource checks, and `deploy.ps1` conflict/upgrade/rollback tests passed | R301 eliminated `18 → 0` stranded-capacity routes at `+12.8%` offline first-compute median (`316.70 → 357.10 ms`); global optimality on arbitrary cyclic graphs is unproven |
| **GORA UI+ `1.4.9` & partial sea routes** | `v0.1` passed exact directory-mounted `1.4.9` template regression; partial sea routes render orientable segments without fabricated lines | Full 4-mod live run was performed on an earlier R299 build (`e76df7cc…`); missing port shore-end cases (A12) remain open |
| **Performance (A25) & economy writes**<br>R299–R312 benchmarks & fixes | R299 three-pair 65s+ runs kept simulation slowdown `< 0.04%` (`<= 5%`); R304–R311 kept Scheme 3B extra buy orders `< 2%` (`0` oversell); R310 cut weekly capture+plan median `476.5 → 312.5 ms`; R312 adds read-only [shadow-economy](docs/en/ECONOMY_PROPOSAL.md) loop, stage timings, Robin-Hood variable probing, hidden-ImGui skip, `ResizeBuffers`/device-loss cleanup, and `VRAM PERF` offline | **A25 NOT passed** (R299 map-pass P95 delta `+3.72` to `+7.86 ms` vs `<= 2 ms` target, foreground Present samples missing); R304 showed `40` residual states 365 days after stop-write; live multiplayer write refusal, 10-year 3B, and R312 live re-verification remain open |

[Detailed results](docs/en/RESULTS.md) · [Acceptance protocol A01–A27](docs/en/BENCHMARKING.md) · [Current priorities](docs/en/STATUS.md)

## Design Principles

- **Native UI first, no launcher Mod.** Mounts locally derived GUI fragments and shaders before VFS freezes, keeping vanilla search, filters, sorting, right-click actions, and goods tooltips intact. The optional ImGui debug overlay stays hidden by default.
- **View filters never mutate economy; independent economy switches.** Searching, filtering, sorting, hovering, and hiding ribbons never alter allocations or toggle economy flags. Price impact and local transportation settlement are enabled by default in single-player and can be disabled independently in `freight.ini`.
- **Separate vanilla international and modeled domestic accounting.** International trade retains vanilla per-state export records and selected sea routes; domestic corridors are explicitly labeled as modeled allocations. Zero values, unavailable data, and missing geometry are kept distinct.
- **Strict binary verification and single-player guards.** Original game files remain untouched on disk. Startup checks the exact `victoria3.exe` SHA-256 and entry byte signatures and disables hooks on mismatch; economy writes are refused whenever multiplayer is active or single-player state cannot be verified.

## Installation and Uninstallation

For **Steam Victoria 3 `1.15.3` on Windows x64**. Close all Victoria 3 instances and the Paradox Launcher before installing or removing files.

> [!IMPORTANT]
> **Check `binaries\` first and never overwrite an existing third-party `version.dll`.** If V3 Performance or another loader already occupies `version.dll`, keep the original file and follow the coexistence steps below. Disable any legacy `ironroad_arrow` launcher Mod in your playset.

### Choose Your Setup

Open `<Victoria 3>\binaries\` (Steam Library → right-click Victoria 3 → **Manage → Browse local files**) and check what is currently there:

| Current `binaries\` state | Action | Notes |
|---|---|---|
| Fresh install, no `version.dll` present | Extract and copy per [Installation Steps](#installation-steps) | Copies `version.dll` and `freight\` directly—no scripts required |
| Existing Freight install | Remove old `version.dll` and `freight\freight.dll`, then copy the new release | Preserves `freight.ini`, logs, and user-edited resources |
| Existing **V3 Performance (bundled V3MF v2 host)** | Copy the V3MF v2 plugin bundle into `plugins/v3_freight/` | Follow [V3ModFramework (V3MF v2) Plugin Installation](#v3modframework-v3mf-v2-plugin-installation)—no `version.dll` required |
| Existing legacy **V3 Performance** (pre-V3MF v2) | Chain via V3 Performance's built-in forwarder | Follow [Coexisting with V3 Performance (Chain Forwarding)](#coexisting-with-v3-performance-chain-forwarding)—never overwrite directly |
| Existing third-party `version.dll` | **Do not overwrite; identify and back up first** | See [docs/en/TROUBLESHOOTING.md](docs/en/TROUBLESHOOTING.md#existing-versiondll) |

### Installation Steps

GitHub Releases ship pre-built Windows x64 binaries—**extract and copy to install; no compilation, Python, PowerShell script, or launcher Mod required**:

1. Open the [latest release](https://github.com/NoFires/victoria3-logistics-system/releases/latest). Under **Assets**, download the pre-built ZIP starting with `Victoria3-Logistics-System-` and the matching `SHA256SUMS.txt` (skip both `Source code` archives). Verify SHA-256 against `SHA256SUMS.txt` or [docs/en/ENGINE_RE_NOTES.md](docs/en/ENGINE_RE_NOTES.md).
2. Close all `victoria3.exe` processes and the Paradox Launcher, and disable any legacy `ironroad_arrow` playset Mod.
3. Extract the ZIP outside the game folder, then copy **`version.dll`** and the entire **`freight\`** folder directly into `<Victoria 3>\binaries\` (cancel if Windows prompts to replace an existing `version.dll`).
   - *Note: The archived `v0.1` ZIP placed the two DLLs under `dist\` alongside `deploy.ps1` (either copy `dist\version.dll` and `dist\freight\` into `binaries\`, or run `deploy.ps1 -GameRoot $game`). Subsequent CI releases place `version.dll` and `freight\` directly at the ZIP root.*
4. Confirm the layout below (`victoria3.exe` belongs to the game; the archive contains 4 files, and runtime logs/config/caches are managed inside `binaries\freight\`):

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll                    # Freight bootstrap (forwards system version.dll exports)
└── freight\
    ├── freight.dll                # Freight core (embeds GUI, shaders, and base map data)
    ├── LICENSE                    # Project license (MITNC-1.1)
    ├── THIRD_PARTY_NOTICES.txt    # Third-party license notices
    ├── loader.log                 # Bootstrap load log (created at runtime)
    ├── freight.log                # Core runtime log (rotates > 8 MiB to freight.old.log)
    ├── freight.ini                # Optional config (absent until saved/edited; economy enabled by default)
    ├── EDITING_RESOURCES.txt      # Editable resource guide (generated at runtime)
    ├── assets\                    # Editable arrows & shaders (with .defaults backups)
    ├── native-gui\                # Locally derived GUI & EN/ZH-CN localization (with .defaults)
    └── data\ & *.zip              # Extracted read-only data and content-addressed VFS caches
```

### Coexisting with V3 Performance (Chain Forwarding)

Both [V3 Performance](https://github.com/NoFires/victoria3-performance-improvement) and this project use `binaries\version.dll`. To run both together, use **V3 Performance's (`v0.5.3`+ standard release) built-in chain forwarder** to load Freight (Freight's proxy resolves `freight\freight.dll` from its own DLL directory, so renaming it still loads the core—no installer script needed).

Close the game and Paradox Launcher and back up your `binaries\` folder and saves outside the game directory first:

1. **V3 Performance already installed (simplest path)**
   - Extract the Freight release ZIP outside the game directory.
   - Rename Freight's `version.dll` (inside `dist\version.dll` for the archived `v0.1` ZIP) to **`version_orig.dll`** (if `version_orig.dll` is already taken, choose another safe `.dll` name such as `freight_version.dll` and write that single filename line into `binaries\V3Performance\chain_dll.txt`).
   - Copy **`version_orig.dll`** and the entire **`freight\`** folder into `<Victoria 3>\binaries\`, leaving V3 Performance's `version.dll` and `V3Performance\` untouched.
2. **V3 Performance not installed yet (Freight installed first)**
   - Rename Freight's existing `binaries\version.dll` to **`binaries\version_orig.dll`**.
   - Copy V3 Performance's standard release `version.dll` and `V3Performance\` folder into `binaries\` (for source deployments of V3 Performance, `./deploy.ps1 -GameDir "<Victoria 3>\binaries" -ChainName version_orig.dll` automates this).
3. **Combined `binaries\` layout**

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll                    # V3 Performance bootstrap (chain forwarder)
├── version_orig.dll               # Freight bootstrap (renamed from Freight's version.dll)
├── V3Performance\
│   ├── Play.exe                   # Launch here to activate both V3 Performance and Freight
│   ├── V3Performance.dll          # Other V3 Performance DLLs & v3perf_error.log
│   └── ...
└── freight\
    ├── freight.dll                # Freight core
    ├── LICENSE                    # Project license (MITNC-1.1)
    ├── THIRD_PARTY_NOTICES.txt    # Third-party license notices
    ├── loader.log                 # Freight bootstrap log
    └── freight.log                # Freight core log
```

4. **Launch and dual-log verification**
   - Launch via **`binaries\V3Performance\Play.exe`** so both mods activate (launching directly from Steam without `Play.exe` still forwards `version_orig.dll`, loading Freight alone).
   - In `binaries\V3Performance\v3perf_error.log`, verify both `stage=runtime reason=session_active` and, for the same `pid`, **`stage=version_chain reason=chain_ready`** (`partner_exports=17`).
   - In `binaries\freight\loader.log` and `freight.log`, verify `loaded freight.dll (error=0)` and `native GUI archive mounted`, then confirm the Market **Logistics** tab in-game.
5. **Uninstalling or upgrading while chained**
   - To remove Freight while keeping V3 Performance, delete `binaries\version_orig.dll` (plus `V3Performance\chain_dll.txt` if created) and `binaries\freight\freight.dll` directly (do not rely on `deploy.ps1 -Uninstall` alone, which leaves `version_orig.dll` behind and logs `error=126` on each launch).
   - If you remove V3 Performance first and rename `version_orig.dll` back to `version.dll`, Freight resumes standalone operation.

> [!WARNING]
> **Prerequisites and current caveats**:
> - **Standard V3 Performance player builds only**: Freight is **strictly incompatible with V3 Performance `-TaskTiming` profiling builds** (overlapping RVA hooks at `0x036AF950` and `0x00CB3DD0`).
> - Unreleased R305–R311 builds completed [short single-player comparisons](docs/en/RESULTS.md#r305-economy-and-chain-testing) with V3 Performance `0.5.4` (17-export forwarding; default chain delays graphics initialization by 9 seconds on the bootstrap thread). R312 `main` detects custom filenames from `V3Performance\chain_dll.txt`. Startup on other machines, Workshop combinations, and long-term effects remain unverified. For read-only visualization, set `economy_beta=0` and `economy_settle=0` in `freight.ini`.
> - **Version status**: The `GetFileVersionInfoByHandle` 64-bit parameter-truncation bug in `proxy.cpp` is fixed in `v0.1.1`+ and covered by isolated loader tests (including renamed `version_orig.dll` loading); archived `v0.1` predates the fix, so use `v0.1.1`+ for chaining. Public `v0.1.1` predates R305–R315 and the V3MF v2 plugin migration. Unreleased `main` completes V3MF v2 two-stage startup, dual-backend service adapters (aligned with upstream `v0.6.0` / PR #39 / PR #40: `v3mf_gfx_host=auto` prefers `v3mf.gfx.v1` so Present hooks coexist cleanly with `v3mf-overlay`, `v3mf_gfx_host=off` forces local DXGI fallback; `preferV3mfMapOverlayService` stays locked `false` keeping local 8,192-slot `CArrow`; optional read-only `v3mf.panel.v1` and `v3mf.memory.v1` diagnostics added), dual-manifest PE capability gating, and dual-package CI (while keeping the standalone transitional build intact); live plugin verification and full A01–A27 re-verification remain open. Back up `binaries\` and saves first. See [docs/en/TROUBLESHOOTING.md](docs/en/TROUBLESHOOTING.md#existing-versiondll).

### V3ModFramework (V3MF v2) Plugin Installation

If you run **V3 Performance** with the bundled **V3ModFramework (V3MF v2)** host (or a future standalone framework), install the plugin bundle instead of occupying `binaries\version.dll` (the standalone transitional `version.dll + freight/` package stays supported):

1. **Download and verify**: Download `Victoria3-Logistics-System-<tag>-v3mf-plugin-win64-v3-1.15.3.zip` and its separate **`SHA256SUMS-plugin.txt`** (distinct from standalone `SHA256SUMS.txt` so dual assets never collide).
2. **Extract and copy**: Close the game and Paradox Launcher, extract outside the game folder, and copy `V3Performance\plugins\v3_freight\` into `<Victoria 3>\binaries\V3Performance\plugins\v3_freight\` (4 files: `v3_freight.dll`, `plugin.json`, `LICENSE`, `THIRD_PARTY_NOTICES.txt`; for source deploys run `powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -Plugin -GameRoot $game`). When the framework folder later renames to `V3ModFramework`, pass `-FrameworkDirName V3ModFramework` / `--framework-dir V3ModFramework` with zero source edits.
3. **First-run approval and lossless migration**: Before first load, review and approve the declared capabilities `hook,gfx,config,content,gui` in the V3MF manager (`gui` powers only the optional read-only `v3mf.panel.v1` diagnostic panel via optional dependency `v3mf-overlay` with zero engine hooks; denying `gui` never blocks plugin loading and degrades silently). Plugin mode retains both vanilla Market/State panels (incl. GORA `1.4.9`) and the `Insert` debug overlay, binds preferentially to `v3mf.vfs.v1`/`v3mf.config.v1`/`v3mf.gfx.v1` (`v3mf_gfx_host=auto`; set `off` for local DXGI fallback), `v3mf.memory.v1`/`v3mf.gui_vars.v1`/`v3mf.panel.v1`, and `v3perf.{session,gui,game}.v1` (`v3mf.map_overlay.v1` stays locked `false` because upstream has no production `CArrowObject` backend, keeping the local guarded 8,192-slot `CArrow` pool; missing services fall back cleanly, and the read-only `freight [status | panel [show|hide|toggle|status]]` console command is available), stores editable resources/logs/`freight.ini`/`state\` inside the plugin folder, migrates user-edited files from legacy `binaries\freight\` read-only on first run (`.legacy_migrated`), and seeds settings losslessly via `.v3mf_config_seeded` without re-enabling disabled economy switches.
4. **Current verification boundary**: The latest public release remains `v0.1.1` (without the plugin archive); plugin archives will publish on subsequent tagged CI releases. Live two-stage startup timing, `MountData`/VFS ordering, live `v3mf-overlay` coexistence, and A01–A27 live verification remain pending, and v2 transaction prices stay frozen.

### Launch and Verification

1. Launch Victoria 3 normally through Steam or the Paradox Launcher (or via `binaries\V3Performance\Play.exe` when chained with V3 Performance).
2. Load a save and open the **Market** panel to confirm the **Logistics** tab appears (and the **Trade** column under State → Local Prices).
3. To verify via logs:
   - Check `binaries\freight\loader.log` for `loaded freight.dll (error=0)`.
   - Check `binaries\freight\freight.log` for your session timestamp, `native GUI archive mounted`, and `economy settings` (`beta=1.000`, `settle=1` by default; archived `v0.1` defaulted to `0`).
   - Press `Insert` only if you need the optional ImGui diagnostic overlay; it stays closed by default and is not required for gameplay.

### Upgrading and Uninstalling

Close the game and Paradox Launcher and back up any logs or settings you want to keep:

| Installation type | Removal / Upgrade |
|---|---|
| One-step extract install (standalone) | Remove `binaries\version.dll` and `binaries\freight\freight.dll` (and `freight\LICENSE`, `freight\THIRD_PARTY_NOTICES.txt`), then copy the new release to upgrade. `freight.ini`, logs, and edited resources remain in `binaries\freight\`. |
| Chained with V3 Performance | Remove `binaries\version_orig.dll` (plus `V3Performance\chain_dll.txt` if created) and `binaries\freight\freight.dll`. Keep V3 Performance files intact. |
| V3MF v2 plugin mode | Remove the 4 managed files (`v3_freight.dll`, `plugin.json`, `LICENSE`, `THIRD_PARTY_NOTICES.txt`) under `binaries\<FrameworkDir>\plugins\v3_freight\`, or run `powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -Plugin -GameRoot $game -Uninstall` (accepts `-FrameworkDirName V3ModFramework`). User configs, editable resources, `.legacy_migrated`, `.v3mf_config_seeded`, `state\`, and logs are preserved without touching host `version.dll` or other plugins. |
| Source / legacy `deploy.ps1` deployment | Run `powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -GameRoot $game -Uninstall` to remove both DLLs and restore any Freight-managed `version.dll.ironroad-backup`. |

For a full wipe, move out `binaries\freight\` manually after backing up any files you want to preserve.

## Logistics Economy and Compatibility

Single-player price impact and local transportation settlement are **enabled by default** (`economy_beta=1`, `economy_settle=1`). On a fresh install `binaries\freight\freight.ini` does not exist and enabled defaults apply. To tune parameters or switch to read-only visualization, close the game and edit `binaries\freight\freight.ini` as **UTF-8 without BOM**, using `key=value` with **no spaces**:

```ini
# Enabled by default (same behavior when freight.ini is absent)
economy_beta=1
economy_settle=1

# For read-only visualization only, set both to 0:
# economy_beta=0
# economy_settle=0
```

### freight.ini Economy Keys

All six logistics economy keys parsed by [native_economy_write.h](native/src/native_economy_write.h) (on R312 `main`, parsing strips a leading UTF-8 BOM, trims whitespace, accepts case-insensitive `1/true/yes/on` vs `0/false/no/off` for `economy_settle`, and fails closed to `0`/`false` on invalid `economy_beta`/`economy_settle`):

| Key | Default | Valid range | Purpose |
|---|---:|---|---|
| `economy_beta` | `1` | `0`–`1` | Stage 2B price-impact blend (`> 0` enables price-impact writes; `0` disables) |
| `economy_settle` | `1` | `1` = on / `0` = off | Stage 3B local `transportation` extra buy-order toggle (independent of `economy_beta`) |
| `economy_k1` | `20` | `>= 0` | Non-rail net infrastructure → base capacity multiplier (`0` disables free base pool) |
| `economy_c_trans` | `0.05` | `0.01`–`100` | `transportation` consumed per unit of rail freight (`k2 = 1 / economy_c_trans`) |
| `economy_impact_min` | `0.15` | `0`–`1` | Price-impact floor factor (`floor = beta × economy_impact_min`) |
| `economy_max_la_step` | `0.10` | `0.01`–`1` | Maximum Logistics Access (`LA`) change per snapshot in v0.1.1 and per game week for single-player writes on R309 main |

- **Switch to read-only or reset**: Press `Insert` → `Diagnostics` → `Logistics Economy`, click `Read-only (off)` to disable both economy switches and save, or click `Reset economy to defaults` to restore default-on settings; you can also edit `freight.ini` while the game is closed. See [docs/en/TROUBLESHOOTING.md](docs/en/TROUBLESHOOTING.md#restoring-read-only-defaults) and [docs/en/ECONOMY_DESIGN.md](docs/en/ECONOMY_DESIGN.md).
- **Write guards**: When both switches are `0`, economy write hooks are never installed. When enabled, writes are refused in multiplayer or whenever single-player state cannot be verified, and Scheme 3B extra buy orders are strictly capped below `2%` of state building sales. UI filters, hovering, and hiding routes never toggle economy flags.

### Mod and Version Compatibility

- **Vanilla `1.15.3` (Steam Windows x64)**: Short live session verified on `v0.1`. Unrecognized game executables fail SHA-256 verification and automatically disable native hooks and economy writes.
- **GORA UI+ `1.4.9`**: Supported only when mounted as loose files (not archived) with an exact-matching `gui/00_gora_market_panel.gui` (`1.4.9`) and unmodified Freight `native-gui\` files. `v0.1` passed exact template regression; the full 4-mod live run was on an earlier R299 build.
- **Multiplayer**: Visualization has not been live-tested in multiplayer; economy write hooks are hard-blocked outside verified single-player.
- **Other UI or map-overhaul mods**: Require separate verification (see [docs/en/RESULTS.md](docs/en/RESULTS.md)).

## Troubleshooting

Note the current launch time and inspect `<Victoria 3>\binaries\freight\loader.log`, `freight.log`, and Paradox's `error.log` / `gui.log`.

| Symptom or log entry | First check |
|---|---|
| `Another version.dll is installed` | Another loader (such as V3 Performance) occupies `binaries\version.dll`. `deploy.ps1` aborted safely without modifying existing files; see [Coexisting with V3 Performance](#coexisting-with-v3-performance-chain-forwarding) or [docs/en/TROUBLESHOOTING.md](docs/en/TROUBLESHOOTING.md#existing-versiondll). |
| `loader.log` shows `error=126` or `error=193` | `126` = missing `binaries\freight\freight.dll` or dependency; `193` = corrupt image, architecture mismatch, or security block. Check file integrity, SHA-256, and Windows Security Protection History. |
| `unsupported Victoria 3 build` or missing Logistics tab | Installed `victoria3.exe` does not match Steam `1.15.3` (`e7fe351a…`), or `native GUI` mounting failed in `freight.log`. Check game version and hashes. |
| `GORA market compatibility disabled` | GORA UI+ is not loose-mounted `1.4.9`, its template was modified, or `native-gui\` was edited. Compare against vanilla in an isolated test copy and inspect `error.log` / `gui.log`. |
| Trade volume appears, but no map arrows | Check the Show toggle, search/category filters, and state direction/land-sea filters; Single-good mode requires hovering a market row or clicking a state **Trade** button. `--` means unavailable; partial coastlines draw orientable segments only. |
| Economy did not revert immediately after disabling | Verify `freight.ini` has both `economy_beta=0` and `economy_settle=0` showing `OFF` in `freight.log` (prefer clean UTF-8 without BOM and no spaces; R312 `main` strips BOM/whitespace and fails closed on invalid toggles). Cached price-impact residuals do not guarantee immediate recovery—compare against a pre-test save copy. |
| Custom UI or colors fail to load | Read `binaries\freight\EDITING_RESOURCES.txt`, compare with `.defaults\`, and edit only plain files while the game is closed—never edit generated `.zip` caches. |

See the full [troubleshooting guide](docs/en/TROUBLESHOOTING.md). To [report an issue](https://github.com/NoFires/victoria3-logistics-system/issues/new?template=bug_report.md), include the game and DLL versions, active UI/map mods, `freight.ini` economy settings, reproduction steps, and redacted log excerpts.

<details>
<summary>Log rotation, debug overlay, and privacy notes</summary>

- `binaries\freight\loader.log` appends bootstrap `LoadLibraryExW` results and Win32 error codes (no automatic rotation).
- `binaries\freight\freight.log` flushes every `500 ms` or `32 KiB` (errors flush immediately) and rotates to `freight.old.log` on startup once it exceeds **`8 MiB`**.
- `Insert` toggles the optional ImGui diagnostic overlay (hidden by default); it does not control the vanilla Market/State Logistics tabs.
- Redact personal paths and usernames before posting logs, and never upload private saves or raw dumps.

</details>

## FAQ

**Does this mod change gameplay rules or saves? Can I switch to read-only mode?**

Yes. Single-player price impact (`economy_beta=1`) and local transportation settlement (`economy_settle=1`) are enabled by default so Logistics Access affects state price weights and rail freight creates local transportation demand; original game files on disk stay untouched, and multiplayer always blocks economy writes. To use read-only visualization only, set both keys to `0` in `freight.ini` (or click `Read-only (off)` inside the `Insert` debug panel). Because cached price-impact differences do not revert immediately after disabling writes, back up important saves beforehand ([docs/en/RESULTS.md](docs/en/RESULTS.md#economy-writes-and-stop-write-residuals)).

**How do I use this together with V3 Performance?**

Use V3 Performance's (`v0.5.3`+ standard release) built-in chain forwarding: rename this package's `version.dll` to `binaries\version_orig.dll` (or list a custom filename in `binaries\V3Performance\chain_dll.txt`), copy `freight\` into `binaries\`, and launch with V3 Performance's `version.dll` and `Play.exe`. Follow the full setup, dual-log checks, and caveats (standard build only, incompatible with `-TaskTiming` profiling builds, long-term effects still unverified) under [Coexisting with V3 Performance (Chain Forwarding)](#coexisting-with-v3-performance-chain-forwarding).

**How do I customize arrow colors, shaders, or UI text—or open the debug panel?**

Close the game, check `binaries\freight\EDITING_RESOURCES.txt`, and edit the plain files under `binaries\freight\native-gui\` and `binaries\freight\assets\`. Upgrades preserve your edits and store the shipped baselines in `.defaults\` for comparison or reset (move an edited file out and restart to regenerate defaults). Press `Insert` in-game to toggle the optional ImGui diagnostic overlay.

**Does it support multiplayer or GORA UI+?**

Visualization has not been verified in multiplayer, and economy write hooks hard-block all writes whenever multiplayer is active or single-player state cannot be confirmed. GORA UI+ compatibility is currently scoped strictly to loose directory-mounted `1.4.9` with an exact-matching `gui/00_gora_market_panel.gui`.

## Architecture and Package Contents

| Subsystem | Role & key constraints | Docs |
|---|---|---|
| **Bootstrap, V3MF v2 plugin & VFS mounting** | Standalone mode forwards all 17 `version.dll` exports to `freight\freight.dll`; V3MF v2 plugin mode uses staged startup (`early_init` → `V3MF_EVENT_MAIN_READY` → `V3MF_EVENT_PLUGINS_LOADED`) with dual-backend adapters for `v3mf.vfs.v1` / `v3mf.config.v1` / `v3mf.gfx.v1` (`v3mf_gfx_host=auto`) / optional read-only `v3mf.panel.v1` / `v3mf.memory.v1` and `v3perf.{session,gui,game}.v1` (`v3mf.map_overlay.v1` locked `false`, keeping local 8,192-slot `CArrow`), mounting arrows, shaders, and derived native GUI before VFS freezes | [ARCHITECTURE.md](docs/en/ARCHITECTURE.md) |
| **International trade** | Reads vanilla per-state export records and selected sea routes (`1.15.3` counterparty selection) at `100,000` fixed-point units per good without recomputing sea routes on a static graph | [ARCHITECTURE.md](docs/en/ARCHITECTURE.md) |
| **Domestic flow & capacity** | Per-market, per-good min-cost max-flow over active land/rail/sea/river/port links; capacity solver separates non-rail base infra from rail supply and prioritizes origin/destination flows (P1) over transit (P2) | [ECONOMY_DESIGN.md](docs/en/ECONOMY_DESIGN.md) |
| **Logistics Access & 5 factors** | Computes bidirectional `LA` and decomposes shortfalls conservatively into `UpstreamShortage`, `Disconnected`, `SeaAccessCap`, `LandCapacityCap`, and `TransitCapacityCap` with bilingual tooltips | [ECONOMY_DESIGN.md](docs/en/ECONOMY_DESIGN.md) |
| **Native `CArrow` & 3-tier cache** | Renders 148 arrow styles / 9 shader palettes via native `CArrowObject` and render-pass context; route, view, and geometry caches capped at `8,192` pooled objects and `16` builds / `2 ms` soft budget per frame | [ARCHITECTURE.md](docs/en/ARCHITECTURE.md) |
| **Logistics economy writes** | Enabled by default in single-player (can be turned off independently in `freight.ini`); drives Stage 2B price impact and Stage 3B local buy orders (`< 2%` state sales cap), verifying single-player state, world, and snapshot revision before writing | [ECONOMY_DESIGN.md](docs/en/ECONOMY_DESIGN.md) |

<details>
<summary><b>View release package manifest</b></summary>

CI releases ship two complementary Windows x64 archives with separate checksum manifests so assets never overwrite each other (see [docs/en/ENGINE_RE_NOTES.md](docs/en/ENGINE_RE_NOTES.md) for archived `v0.1` SHA-256 hashes):

- **Standalone transitional archive**: `Victoria3-Logistics-System-<tag>-win64-v3-1.15.3.zip` + `SHA256SUMS.txt` (4 files copied directly into `binaries\`):

| File | Typical size / `v0.1` hash prefix | Role |
|---|---|---|
| `version.dll` | `488,784` B · `66f011d3…` | System `version.dll` proxy loading colocated `freight\freight.dll` and writing `loader.log` |
| `freight/freight.dll` | `9,977,679` B · `c4ed6bf6…` | Core DLL embedding 10 RCDATA resources (arrows/shader ZIP, 5 base map files, native GUI fragment, EN/ZH-CN localization) |
| `freight/LICENSE` | MITNC-1.1 text | Project source and release license |
| `freight/THIRD_PARTY_NOTICES.txt` | Full license texts | Dear ImGui, stb, ProggyClean, MinHook/HDE, V3MF headers (`native/third_party/v3mf/`), and MinGW-w64/GCC runtime notices |

- **V3MF v2 plugin archive** (published on subsequent tagged releases): `Victoria3-Logistics-System-<tag>-v3mf-plugin-win64-v3-1.15.3.zip` + `SHA256SUMS-plugin.txt` (4 files copied into `binaries\`, no `version.dll`):
  - `V3Performance/plugins/v3_freight/v3_freight.dll` (dynamic system graphics loads, `v0.6.0` dual-manifest `gfx` capability-gated PE checks, 10 RCDATA resources)
  - `V3Performance/plugins/v3_freight/plugin.json` (`min_api_version: 2`, `early_init: true`, `require_build: true`, `capabilities: ["hook","gfx","config","content","gui"]`, `optional_dependencies` incl. `"v3mf-overlay"`)
  - `V3Performance/plugins/v3_freight/LICENSE` and `THIRD_PARTY_NOTICES.txt`

*(Source builds can use [deploy.ps1](deploy.ps1) at the repository root—standalone by default, or `-Plugin [-FrameworkDirName V3Performance|V3ModFramework]` for atomic plugin deploys and rollback.)*

</details>

## Development

English guides cover the main workflows. The Chinese references in `docs/` hold the full experiment history and ongoing engineering notes. Use the language link at the top of each guide to switch.

### Documentation Index

| Document | Scope |
|---|---|
| [Status & Priorities](docs/en/STATUS.md) | Active priorities (1–5), release status, and next verification gates |
| [Troubleshooting](docs/en/TROUBLESHOOTING.md) | `version.dll` conflicts, missing tabs, hidden lines, read-only recovery, editable resources |
| [Results & Limitations](docs/en/RESULTS.md) | `v0.1` live checks, R300 capacity counterexamples, economy stop-write residuals, A25 benchmarks |
| [Benchmarking](docs/en/BENCHMARKING.md) | A01–A27 acceptance matrix, isolated live testing, A25 QPC timing, economy test protocol |
| [Architecture](docs/en/ARCHITECTURE.md) | Data pipeline, international/domestic accounting, width/heat legend, threading & 3-tier cache |
| [Economy Design](docs/en/ECONOMY_DESIGN.md) | Vanilla `1.15` references, state/sea capacity, P1/P2 priority, LA formulas, Scheme 3B & v1 boundaries |
| [Economy Proposal](docs/en/ECONOMY_PROPOSAL.md) | R308/R311/R312 domestic freight pricing proposal, read-only quotes, shadow-economy loop & switchover gates |
| [Economy Roadmap (v2+)](docs/en/ECONOMY_ROADMAP_V2.md) | v1 diagnostics, 4-stage evolution & 7 Stage-3 gates, BSP continuous water-filling, 3-layer coupling & offline C++20 prototype |
| [Warehousing Design](docs/en/WAREHOUSE_DESIGN.md) | Cross-week strategic stockpiling math, orthogonal capacity, anti-exploit/decay guards, multi-branch sidecar persistence & offline C++20 engine |
| [Engine RE Notes](docs/en/ENGINE_RE_NOTES.md) | `1.15.3` / `1.15.1` hashes, capability boundaries, GUI variable bridge, CArrow lifetime & porting |
| [Master Plan](docs/en/MASTER_PLAN.md) | Product goals, doc precedence, confirmed tradeoffs, §2.4 starter re-read map, P0–P7 gates |
| [Contributing](docs/en/CONTRIBUTING.md) | Preflight claims, external backups, toolchain, offline/full test commands, `tools/` index & release checklist |
| [Changelog](docs/en/CHANGELOG.md) | Milestone & round (`R*`) change history and baseline archive index |
| [Starter Archive Guide (ZH)](docs/archive/README.md) | Guide to the frozen `docs/archive/starter/` handoff specs and SHA-256 manifest |

### Project Layout

- [native/](native/): C++20 runtime (`native/src/`), offline tests & read-only probes (`native/test/`), GUI/shader assets (`native/assets/`), third-party libraries (`native/third_party/`), and build/test scripts ([build.ps1](native/build.ps1), [build_tests.ps1](native/build_tests.ps1)).
- [data/](data/): Five base map files embedded into `freight.dll` (`heights.bin`, `positions.txt`, `provinces.bin`, `splines.bin`, `terrain_names.txt`).
- [tools/](tools/): Resource packaging, static PE profile checks, doc validation ([check_docs.py](tools/check_docs.py)), release packaging ([package_release.py](tools/package_release.py)), shader/GUI/deploy/ABI tests, and developer helpers (not used at player runtime).
- [docs/](docs/): Chinese engineering guides and verification reports, with English guides in [docs/en/](docs/en/CONTRIBUTING.md) and frozen starter specs in [docs/archive/](docs/archive/README.md). `dist/`, `native/build/`, `release_out/`, and `.local/` are Git-ignored local artifacts; private saves and raw logs stay outside the repository.

<details>
<summary><b>Expand source build, offline tests, Victoria 3 1.15.3 RVA inventory, and credits</b></summary>

### Source Build and Offline Tests

Requires Windows x64, PowerShell, MSYS2 UCRT64 (`g++` C++20, `windres`), and Python 3.12. Install developer dependencies and verify toolchain paths per [docs/en/CONTRIBUTING.md](docs/en/CONTRIBUTING.md):

```powershell
python -m pip install -r requirements.txt Pillow
# Offline build, offline tests, and documentation checks (safe while the game is running)
powershell -ExecutionPolicy Bypass -File native\build.ps1 -Offline
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1 -Offline
python -B tools\check_docs.py
```

Close all Victoria 3 instances before running the production build, full regression suite, and one-step release packaging (`native\build.ps1` supports `-Toolchain` or `V3_TOOLCHAIN`):

```powershell
powershell -ExecutionPolicy Bypass -File native\build.ps1
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1
python -B tools\verify_embedded.py
python -B tools\package_release.py --tag v0.1.1
powershell -ExecutionPolicy Bypass -File tools\selftest.ps1
powershell -ExecutionPolicy Bypass -File tools\test_debug_default.ps1
```

### Engine RVA Evidence (Victoria 3 `1.15.3`)

- **Target executable**: Steam Windows x64 `victoria3.exe` (`100,431,480` bytes)
- **SHA-256**: `e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25`
- **Preferred image base**: `0x140000000` (all addresses are RVAs for `1.15.3`; startup verifies exact SHA-256 + `25` entry signatures + `6` sort signatures and never reuses offsets across versions; legacy `-Profile 1.15.1` maintains separate offsets for `fb4ec069…`)

| Subsystem | Verified `1.15.3` RVAs | Role & source |
|---|---|---|
| **Native `CArrow` & Render Pass** | `0x03AF0190`, `0x02995F70`, `0x03AF0270`, `0x03AEF990`, `0x03AF0910`, `0x0298F790`, `0x03ADA8B0`, `0x03AF12E0`, `0x03AF0520`, `0x05439DC0`, `0x0544BEB0`, `0x05447A90`, `0x05C71210`, `0x0544E658`, `0x04AF8498`, `0x04929670` | Arrow construction, path offset, vertex/constant buffers, type lookup, pass submission, allocator (`offsets.h`, `arrow_lease.h`) |
| **VFS & Native GUI Bridge** | `0x03E39160`, `0x03E3E5A0`, `0x03E25E30`, `0x03E3D950`, `0x03D89650`, `0x00848C90`, `0x0067F440`; native sort (6): `0x01A03F30`, `0x01A041C0`, `0x01A07890`, `0x01A11A50`, `0x0203FC50`, `0x0203E8D0` | Pre-freeze asset mounting, GUI variable system, string map, Market/State native sorting (`offsets.h`, `native_logistics_sort.cpp`) |
| **Snapshot, World & International Trade** | `0x036AF950`, `0x01098026`, `0x014C5860`, `0x00CB3DD0`, `0x00D1B040`, `0x00DBCE00`, `0x00D11C30`, `0x00F3E090`, `0x00B189D0` | Completed-command capture scope, world destructor, 4-arg trade path selector, world-market hub, strait cost (`offsets.h`) |
| **Read-Only Registries & Vtables** | `0x05461BF8`, `0x047AEE20`, `0x047AD8D8`, `0x05C70D28`, `0x05CACA08`, `0x05C3FA90`, `0x0489CE80`, `0x048B30F8`, `0x048533A8`, `0x04853F80`, `0x0470D468` | Goods database slots, interface idler, market/state panel registries and object vtables (`offsets.h`, `state_market.h`) |
| **Logistics Economy (Default ON in SP)** | `0x00DACDD0`, `0x00DAD050`, `0x0148ACC0`; MP guard `0x05C9D6D0` | Stage 2B price-impact update, Stage 3B order rebuild, goods counter add, multiplayer write guard (`offsets.h`, `native_economy_write.h`) |

### Credits

- Diagnostic overlay: [Dear ImGui 1.91.5](https://github.com/ocornut/imgui/tree/v1.91.5) (MIT, including stb libraries and ProggyClean).
- Runtime hooking: [MinHook](https://github.com/TsudaKageyu/minhook) and Hacker Disassembler Engine (BSD-2-Clause).
- Windows toolchain runtime: MinGW-w64, Winpthreads, and GCC Runtime Libraries (with GCC Runtime Library Exception 3.1).

</details>

## License

[MIT + No Capture License (MITNC-1.1)](LICENSE) (`LicenseRef-MITNC-1.1`) is a source-available license with additional "No Capture" use restrictions (not an OSI open-source license). Third-party components (Dear ImGui, MinHook, V3MF headers in `native/third_party/v3mf/`, MinGW-w64/GCC runtime) retain their original licenses; see [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt) and [docs/en/CONTRIBUTING.md](docs/en/CONTRIBUTING.md#release-checklist).

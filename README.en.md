<div align="center">

# Victoria 3 Logistics System

[简体中文](README.md) | **English**

**Native-UI freight visualization, map flow arrows, and opt-in logistics economy prototype for Victoria 3 `1.15.3` on Steam (Windows x64)**

[![Release](https://img.shields.io/github/v/release/NoFires/victoria3-logistics-system?label=Release&color=blue)](https://github.com/NoFires/victoria3-logistics-system/releases/latest)
[![Game](https://img.shields.io/badge/Victoria%203-1.15.3%20Steam%20Win64-informational)](#installation-and-uninstallation)
[![Default Mode](https://img.shields.io/badge/Default-Read--Only-brightgreen)](#experimental-economy-and-compatibility)

[Download v0.1](https://github.com/NoFires/victoria3-logistics-system/releases/latest) · [In-Game Experience](#in-game-experience) · [Installation](#installation-and-uninstallation) · [V3 Performance Coexistence](#coexisting-with-v3-performance-chain-forwarding) · [Economy & Compatibility](#experimental-economy-and-compatibility) · [Troubleshooting](#troubleshooting) · [Architecture](#architecture-and-package-contents) · [Changelog](docs/CHANGELOG.md) · [Development](#development)

</div>

---

Victoria 3 Logistics System adds a **Logistics** view directly inside the vanilla Victoria 3 Market and State panels and draws freight routes on the map using native `CArrow` ribbons—so you can trace any good onto the railways, rivers, and ports carrying it. International trade follows the game's own records and selected sea routes; domestic flows are allocated by a per-market, per-good min-cost max-flow model over active connections. **Read-only by default, with no Python, launcher Mod, or playset entry required.**

**Read [Installation and Uninstallation](#installation-and-uninstallation) before copying files.** Close the game and launcher, and inspect `binaries\` for any existing `version.dll` before installing—never overwrite another project's DLL.

> [!WARNING]
> **Keep the default read-only settings (`economy_beta=0`, `economy_settle=0`).** Experimental price impact and local transportation settlement alter the game economy; in one `1.15.3` single-player test, **100 states still retained cached price-impact differences against vanilla modifiers 50 game days after disabling both**. Immediate reversion after turning them off or uninstalling is not guaranteed. Test economy options on save copies only.

## In-Game Experience

| What you want to know | Where to look | How to read it |
|---|---|---|
| Where coal enters a state | State → Local Prices → click the coal row's **Trade** button → **In** | Green = import, orange = export. Toggle Land / Sea to inspect individual segments of the same route. |
| Which corridors are busiest | Market → Logistics → Heat | Five relative bands (`20% / 40% / 60% / 80%` of the full-market peak segment); red marks high relative volume. Check Logistics Access to diagnose bottlenecks. |
| How much volume a category represents | Market → Logistics → search or category filter | Volume cards follow active filters while good-share percentages keep the whole-market denominator. Hovering changes only the map preview. |
| Why a shortage is happening | Hover Market or State **Logistics Access** | Breaks shortfalls into five causes: upstream supply/demand shortage, disconnected path, sea access cap, endpoint capacity cap, and transit capacity cap. Compare spare capacity at both ends before expanding railways. |

- **Width tiers and legend**: Ribbon width uses eight absolute bands over positive segment quantities (`10 / 50 / 200 / 500 / 2,000 / 5,000 / 20,000`, relative widths `0.5` to `6`). Zero quantities and unmet demand never widen ribbons. Single-good mode uses deterministic per-good colors, and net direction controls arrowheads (equal bidirectional flows omit one-way markers).
- **Geometry and units**: When a sea route lacks a verifiable port shore-end, only orientable segments are drawn (no fabricated straight lines) while preserving known quantities. `MU` measures built railway length (excluding unbuilt railway splines), and `--` indicates unavailable data. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

### v0.1 Verified Scope and Known Limitations

Summary of live and offline evidence for **`v0.1` (R301)** on Steam Windows x64 `1.15.3` alongside current unverified or failed gates. Full Chinese reports live in [docs/RESULTS.md](docs/RESULTS.md) and [docs/STATUS.md](docs/STATUS.md).

| Area | Verified on `v0.1` | Known limitations & open items |
|---|---|---|
| **Vanilla `1.15.3` Market & State UI**<br>1836 Great Britain save copy, read-only default | Captured `1,156` states and `54` goods; Market submitted `210` routes; Grain search/clear reused `210 → 41 → 210` (`0` new uploads); East Anglia state view submitted `172` routes with isolated-desktop GPU readback confirming panels and arrows | Covers a single-save short run; broader third-party UI mod combinations remain untested |
| **Same-save reload & 48h simulation**<br>48 in-game hours simulated | Reloading retired world 1 and re-captured world 2 (`210` routes visible); 48h simulation advanced to snapshot v4 with clean exit code `0`; 9 protected inputs stayed hash-identical | Cross-save switching and real DXGI device lost/reset recovery (A24) are not yet live-verified |
| **Capacity model & offline regressions**<br>R301 test suite & deploy sandbox | `779` capacity assertions + `36,000` random networks (`341,534` flows, seed `2026123001`), bilingual tooltips, stale-plan discard, embedded-resource checks, and `deploy.ps1` conflict/upgrade/rollback tests passed | R301 eliminated `18 → 0` stranded-capacity routes at `+12.8%` offline first-compute median (`316.70 → 357.10 ms`); global optimality on arbitrary cyclic graphs is unproven |
| **GORA UI+ `1.4.9` & partial sea routes** | `v0.1` passed exact directory-mounted `1.4.9` template regression; partial sea routes render orientable segments without fabricated lines | Full 4-mod live run was performed on an earlier R299 build (`e76df7cc…`); missing port shore-end cases (A12) remain open |
| **Performance (A25) & experimental economy**<br>R299 paired benchmarks | R299 three-pair 65s+ runs kept simulation slowdown `< 0.04%` (under the `5%` ceiling); Scheme 3B extra buy orders peaked at `1.5182%` of state sales (`< 2%`, `0` oversell) | **A25 NOT passed** (map-pass P95 delta `+3.72` to `+7.86 ms` vs `<= 2 ms` target, foreground Present samples missing); `100` states still showed price-impact residuals 50 days after disabling; 10-year live 3B simulation is unverified |

[Detailed results (ZH)](docs/RESULTS.md) · [Acceptance protocol A01–A27 (ZH)](docs/BENCHMARKING.md) · [Current priorities (ZH)](docs/STATUS.md)

## Design Principles

- **Native UI first, no launcher Mod.** Mounts locally derived GUI fragments and shaders before VFS freezes, keeping vanilla search, filters, sorting, right-click actions, and goods tooltips intact. The optional ImGui debug overlay stays hidden by default.
- **Read-only by default; view filters never mutate economy.** Both experimental economy switches default to `0`. Searching, filtering, sorting, hovering, and hiding ribbons never alter underlying allocations or game state.
- **Separate vanilla international and modeled domestic accounting.** International trade retains vanilla per-state export records and selected sea routes; domestic corridors are explicitly labeled as modeled allocations. Zero values, unavailable data, and missing geometry are kept distinct.
- **Strict binary verification and single-player guards.** Original game files remain untouched on disk. Startup checks the exact `victoria3.exe` SHA-256 and entry byte signatures and disables hooks on mismatch; economy writes are refused whenever multiplayer is active or single-player state cannot be verified.

## Installation and Uninstallation

For **Steam Victoria 3 `1.15.3` on Windows x64**. Close all Victoria 3 instances and the Paradox Launcher before installing or removing files.

> [!IMPORTANT]
> **Check `binaries\` first and never overwrite a third-party `version.dll`.** If V3 Performance or another loader already occupies `version.dll`, `deploy.ps1` aborts without touching existing files. If you still have the legacy `ironroad_arrow` launcher Mod active, disable it in your playset.

### Pre-Install Check and version.dll Coexistence

Open `<Victoria 3>\binaries\` (Steam Library → right-click Victoria 3 → **Manage → Browse local files**) and check what is currently there:

| Current `binaries\` state | Action | Notes |
|---|---|---|
| Fresh install, no `version.dll` present | Run `deploy.ps1` under [Installation Steps](#installation-steps) | Installs `version.dll` and `freight\freight.dll` |
| Existing Freight `version.dll` | Run the new package's `deploy.ps1` to upgrade | Preserves `freight.ini`, logs, and user-edited resources |
| Existing **V3 Performance** | Chain via V3 Performance's built-in forwarder | Follow [Coexisting with V3 Performance (Chain Forwarding)](#coexisting-with-v3-performance-chain-forwarding)—never overwrite directly |
| Existing third-party `version.dll` | **Do not overwrite; identify and back up first** | See [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md#已有其他-versiondll) |

### Installation Steps

1. Open the [v0.1 release page](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1), download `Victoria3-Logistics-System-v0.1-win64.zip` under **Assets**, and extract it outside the game directory. Verify the DLL SHA-256 hashes against [docs/ENGINE_RE_NOTES.md](docs/ENGINE_RE_NOTES.md). *(The source repository does not bundle `dist/`; build from source via [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md).)*
2. Close all `victoria3.exe` processes and the Paradox Launcher, and disable any legacy `ironroad_arrow` playset Mod.
3. From the extracted directory containing `deploy.ps1` and `dist\`, point `$game` to your Victoria 3 root folder (the parent of `binaries\`) and run:

```powershell
$game = "${env:ProgramFiles(x86)}\Steam\steamapps\common\Victoria 3"
powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -GameRoot $game
```

4. After installation and first launch, `binaries\` contains the following layout (`victoria3.exe` belongs to the game; runtime logs, config, and caches are managed inside `binaries\freight\`):

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll                    # Freight bootstrap (forwards system version.dll exports)
└── freight\
    ├── freight.dll                # Freight core (embeds GUI, shaders, and base map data)
    ├── loader.log                 # Bootstrap load log (created at runtime)
    ├── freight.log                # Core runtime log (rotates > 8 MiB to freight.old.log)
    ├── freight.ini                # Optional config (absent until saved/edited; read-only by default)
    ├── EDITING_RESOURCES.txt      # Editable resource guide (generated at runtime)
    ├── assets\                    # Editable arrows & shaders (with .defaults backups)
    ├── native-gui\                # Locally derived GUI & EN/ZH-CN localization (with .defaults)
    └── data\ & *.zip              # Extracted read-only data and content-addressed VFS caches
```

### Coexisting with V3 Performance (Chain Forwarding)

Both [V3 Performance](https://github.com/NoFires/victoria3-performance-improvement) and this project use `binaries\version.dll`. Freight's `deploy.ps1` stops on any foreign `version.dll` and does not chain; to run both together, use **V3 Performance's (`v0.5.3`+ standard release) built-in chain forwarder** to load Freight (Freight's proxy resolves `freight\freight.dll` from its own DLL directory, so renaming it still loads the core).

Close the game and Paradox Launcher and back up your `binaries\` folder and saves outside the game directory first:

1. **V3 Performance not installed yet (recommended order: Freight first, then V3 Performance)**
   - Install Freight via [Installation Steps](#installation-steps) (`deploy.ps1`) to place `binaries\version.dll` and `binaries\freight\freight.dll`.
   - Rename Freight's `binaries\version.dll` to **`binaries\version_orig.dll`** (or choose a custom `.dll` name such as `freight_version.dll` and write that single filename line into `binaries\V3Performance\chain_dll.txt`; for source deployments of V3 Performance, `./deploy.ps1 -GameDir "<Victoria 3>\binaries" -ChainName version_orig.dll` automates this).
   - Copy V3 Performance's standard release `version.dll` and `V3Performance\` folder into `binaries\`, **without overwriting** `version_orig.dll` or `freight\`.
2. **V3 Performance already installed (adding Freight afterward)**
   - **Do not run Freight's `deploy.ps1`** (it will abort on V3 Performance's `version.dll`).
   - Copy the two DLLs manually from the extracted Freight archive: copy `dist\version.dll` to **`binaries\version_orig.dll`** (or a custom filename listed in `binaries\V3Performance\chain_dll.txt` if `version_orig.dll` is already taken), and copy `dist\freight\freight.dll` to **`binaries\freight\freight.dll`**.
3. **Combined `binaries\` layout**

```text
Victoria 3\binaries\
├── victoria3.exe
├── version.dll                    # V3 Performance bootstrap (chain forwarder)
├── version_orig.dll               # Freight bootstrap (renamed from Freight's dist\version.dll)
├── V3Performance\
│   ├── Play.exe                   # Launch here to activate both V3 Performance and Freight
│   ├── V3Performance.dll          # Other V3 Performance DLLs & v3perf_error.log
│   └── ...
└── freight\
    ├── freight.dll                # Freight core
    ├── loader.log                 # Freight bootstrap log
    └── freight.log                # Freight core log
```

4. **Launch and dual-log verification**
   - Launch via **`binaries\V3Performance\Play.exe`** so both mods activate (launching directly from Steam without `Play.exe` still forwards `version_orig.dll`, loading Freight alone).
   - In `binaries\V3Performance\v3perf_error.log`, verify both `stage=runtime reason=session_active` and, for the same `pid`, **`stage=version_chain reason=chain_ready`** (`partner_exports=17`).
   - In `binaries\freight\loader.log` and `freight.log`, verify `loaded freight.dll (error=0)` and `native GUI archive mounted`, then confirm the Market **Logistics** tab in-game.
5. **Uninstalling or upgrading while chained**
   - To remove Freight while keeping V3 Performance, **do not rely on `deploy.ps1 -Uninstall` alone** (it removes `binaries\freight\freight.dll` while leaving `binaries\version_orig.dll` behind, which will log `error=126` on every launch); delete both `binaries\version_orig.dll` (plus `chain_dll.txt` if created) and `binaries\freight\freight.dll`.
   - If you remove V3 Performance first and rename `version_orig.dll` back to `version.dll`, Freight resumes standalone operation.

> [!WARNING]
> **Prerequisites and current caveats**:
> - **Standard V3 Performance player builds only**: Freight is **strictly incompatible with V3 Performance `-TaskTiming` profiling builds** (overlapping RVA hooks at `0x036AF950` and `0x00CB3DD0`).
> - **Keep Freight read-only**: Leave `economy_beta=0` and `economy_settle=0`; combining experimental economy writes with V3 Performance is untested.
> - **Not yet live-verified end-to-end**: Static audits show zero RVA/DXGI collisions against the standard V3 Performance build, but concurrent startup with two static MinHook instances has not yet been live-tested, and Freight `v0.1`'s `version.dll` (`proxy.cpp`) has a known 64-bit parameter-truncation bug in `GetFileVersionInfoByHandle` under forwarding (only triggered if a caller invokes that export). See [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md#已有其他-versiondll).

### Launch and Verification

1. Launch Victoria 3 normally through Steam or the Paradox Launcher (no wrapper executable or launch flags needed).
2. Load a save and open the **Market** panel to confirm the **Logistics** tab appears (and the **Trade** column under State → Local Prices).
3. To verify via logs:
   - Check `binaries\freight\loader.log` for `loaded freight.dll (error=0)`.
   - Check `binaries\freight\freight.log` for your session timestamp, `native GUI archive mounted`, and `economy settings` (`beta=0`, `settle=0` by default).
   - Press `Insert` only if you need the optional ImGui diagnostic overlay; it stays closed by default and is not required for gameplay.

### Upgrading and Uninstalling

Close the game and Paradox Launcher, then run the uninstall command from the extracted folder using the same `$game` path:

```powershell
$game = "${env:ProgramFiles(x86)}\Steam\steamapps\common\Victoria 3"
powershell -ExecutionPolicy Bypass -File .\deploy.ps1 -GameRoot $game -Uninstall
```

- Removes only Freight's `binaries\version.dll` and `binaries\freight\freight.dll`.
- Restores `version.dll.ironroad-backup` if the slot is empty and a Freight-managed backup exists.
- Retains `freight.ini`, logs, editable resources, and caches inside `binaries\freight\` so upgrades preserve your preferences. Remove `binaries\freight\` manually after backing up anything you want to keep.

## Experimental Economy and Compatibility

Economy writes are **disabled by default**. On a fresh install `binaries\freight\freight.ini` does not exist and read-only defaults apply. To experiment, close the game and edit `binaries\freight\freight.ini` as **UTF-8 without BOM**, using `key=value` with **no spaces**:

```ini
economy_beta=0
economy_settle=0
```

### freight.ini Economy Keys

All six experimental economy keys parsed by [native_economy_write.h](native/src/native_economy_write.h) (invalid values fall back to defaults):

| Key | Default | Valid range | Purpose |
|---|---:|---|---|
| `economy_beta` | `0` | `0`–`1` | Stage 2B price-impact blend (`> 0` enables price-impact writes) |
| `economy_settle` | `0` | `1` only = on | Stage 3B local `transportation` extra buy-order toggle (independent of `economy_beta`) |
| `economy_k1` | `20` | `>= 0` | Non-rail net infrastructure → base capacity multiplier (`0` disables free base pool) |
| `economy_c_trans` | `0.05` | `0.01`–`100` | `transportation` consumed per unit of rail freight (`k2 = 1 / economy_c_trans`) |
| `economy_impact_min` | `0.15` | `0`–`1` | Price-impact floor factor (`floor = beta × economy_impact_min`) |
| `economy_max_la_step` | `0.10` | `0.01`–`1` | Maximum Logistics Access (`LA`) damping change per snapshot |

- **Reset to read-only**: Press `Insert` → `Diagnostics` → `Economy Rewrite (MVP)` → `Reset economy to read-only defaults`, or close the game and set both `economy_beta=0` and `economy_settle=0` in `freight.ini`. See [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md#如何恢复只读) and [docs/ECONOMY_DESIGN.md](docs/ECONOMY_DESIGN.md).
- **Write guards**: When both switches are `0`, economy write hooks are never installed. When enabled, writes are refused in multiplayer or whenever single-player state cannot be verified, and Scheme 3B extra buy orders are strictly capped below `2%` of state building sales. UI filters, hovering, and hiding routes never toggle economy flags.

### Mod and Version Compatibility

- **Vanilla `1.15.3` (Steam Windows x64)**: Short live session verified on `v0.1`. Unrecognized game executables fail SHA-256 verification and automatically disable native hooks and economy writes.
- **GORA UI+ `1.4.9`**: Supported only when mounted as loose files (not archived) with an exact-matching `gui/00_gora_market_panel.gui` (`1.4.9`) and unmodified Freight `native-gui\` files. `v0.1` passed exact template regression; the full 4-mod live run was on an earlier R299 build.
- **Multiplayer**: Visualization has not been live-tested in multiplayer; economy write hooks are hard-blocked outside verified single-player.
- **Other UI or map-overhaul mods**: Require separate verification (see [docs/RESULTS.md](docs/RESULTS.md)).

## Troubleshooting

Note the current launch time and inspect `<Victoria 3>\binaries\freight\loader.log`, `freight.log`, and Paradox's `error.log` / `gui.log`.

| Symptom or log entry | First check |
|---|---|
| `Another version.dll is installed` | Another loader (such as V3 Performance) occupies `binaries\version.dll`. `deploy.ps1` aborted safely without modifying existing files; see [Coexisting with V3 Performance](#coexisting-with-v3-performance-chain-forwarding) or [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md#已有其他-versiondll). |
| `loader.log` shows `error=126` or `error=193` | `126` = missing `binaries\freight\freight.dll` or dependency; `193` = corrupt image, architecture mismatch, or security block. Check file integrity, SHA-256, and Windows Security Protection History. |
| `unsupported Victoria 3 build` or missing Logistics tab | Installed `victoria3.exe` does not match Steam `1.15.3` (`e7fe351a…`), or `native GUI` mounting failed in `freight.log`. Check game version and hashes. |
| `GORA market compatibility disabled` | GORA UI+ is not loose-mounted `1.4.9`, its template was modified, or `native-gui\` was edited. Compare against vanilla in an isolated test copy and inspect `error.log` / `gui.log`. |
| Trade volume appears, but no map arrows | Check the Show toggle, search/category filters, and state direction/land-sea filters; Single-good mode requires hovering a market row or clicking a state **Trade** button. `--` means unavailable; partial coastlines draw orientable segments only. |
| Economy did not revert immediately after disabling | Verify `freight.ini` is UTF-8 without BOM with no spaces and both `economy_beta=0` and `economy_settle=0` show `OFF` in `freight.log`. Cached price-impact residuals do not guarantee immediate recovery—compare against a pre-test save copy. |
| Custom UI or colors fail to load | Read `binaries\freight\EDITING_RESOURCES.txt`, compare with `.defaults\`, and edit only plain files while the game is closed—never edit generated `.zip` caches. |

See the full troubleshooting guide ([docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md), ZH). To [report an issue](https://github.com/NoFires/victoria3-logistics-system/issues/new?template=bug_report.md), include the game and DLL versions, active UI/map mods, `freight.ini` economy settings, reproduction steps, and redacted log excerpts.

<details>
<summary>Log rotation, debug overlay, and privacy notes</summary>

- `binaries\freight\loader.log` appends bootstrap `LoadLibraryExW` results and Win32 error codes (no automatic rotation).
- `binaries\freight\freight.log` flushes every `500 ms` or `32 KiB` (errors flush immediately) and rotates to `freight.old.log` on startup once it exceeds **`8 MiB`**.
- `Insert` toggles the optional ImGui diagnostic overlay (hidden by default); it does not control the vanilla Market/State Logistics tabs.
- Redact personal paths and usernames before posting logs, and never upload private saves or raw dumps.

</details>

## FAQ

**Does this mod change gameplay rules, economy, or saves?**

Not in the default read-only configuration (`economy_beta=0`, `economy_settle=0`). No economy write hooks are installed and original game files and saves remain untouched. Only opt-in experimental economy flags alter price impact or local transportation buy orders; always test those on save copies because cached price-impact differences can persist after disabling ([docs/RESULTS.md](docs/RESULTS.md#经济写入与停写)).

**How do I use this together with V3 Performance?**

Use V3 Performance's (`v0.5.3`+ standard release) built-in chain forwarding: rename Freight's `dist\version.dll` to `binaries\version_orig.dll` (or list a custom filename in `binaries\V3Performance\chain_dll.txt`), place `binaries\freight\freight.dll`, and launch with V3 Performance's `version.dll` and `Play.exe`. Follow the full setup, dual-log checks, and caveats (standard build only, keep Freight read-only, and `v0.1` is not yet live-verified) under [Coexisting with V3 Performance (Chain Forwarding)](#coexisting-with-v3-performance-chain-forwarding).

**How do I customize arrow colors, shaders, or UI text—or open the debug panel?**

Close the game, check `binaries\freight\EDITING_RESOURCES.txt`, and edit the plain files under `binaries\freight\native-gui\` and `binaries\freight\assets\`. Upgrades preserve your edits and store the shipped baselines in `.defaults\` for comparison or reset (move an edited file out and restart to regenerate defaults). Press `Insert` in-game to toggle the optional ImGui diagnostic overlay.

**Does it support multiplayer or GORA UI+?**

Visualization has not been verified in multiplayer, and experimental economy hooks hard-block all writes whenever multiplayer is active or single-player state cannot be confirmed. GORA UI+ compatibility is currently scoped strictly to loose directory-mounted `1.4.9` with an exact-matching `gui/00_gora_market_panel.gui`.

## Architecture and Package Contents

| Subsystem | Role & key constraints | Docs (ZH) |
|---|---|---|
| **Bootstrap & VFS mounting** | `version.dll` forwards all 17 system exports and loads `freight\freight.dll`; mounts embedded arrows, shaders, and locally derived native GUI during `MountData` before VFS freezes | [ARCHITECTURE.md](docs/ARCHITECTURE.md) |
| **International trade** | Reads vanilla per-state export records and selected sea routes (`1.15.3` counterparty selection) at `100,000` fixed-point units per good without recomputing sea routes on a static graph | [ARCHITECTURE.md](docs/ARCHITECTURE.md) |
| **Domestic flow & capacity** | Per-market, per-good min-cost max-flow over active land/rail/sea/river/port links; capacity solver separates non-rail base infra from rail supply and prioritizes origin/destination flows (P1) over transit (P2) | [ECONOMY_DESIGN.md](docs/ECONOMY_DESIGN.md) |
| **Logistics Access & 5 factors** | Computes bidirectional `LA` and decomposes shortfalls conservatively into `UpstreamShortage`, `Disconnected`, `SeaAccessCap`, `LandCapacityCap`, and `TransitCapacityCap` with bilingual tooltips | [ECONOMY_DESIGN.md](docs/ECONOMY_DESIGN.md) |
| **Native `CArrow` & 3-tier cache** | Renders 148 arrow styles / 9 shader palettes via native `CArrowObject` and render-pass context; route, view, and geometry caches capped at `8,192` pooled objects and `16` builds / `2 ms` soft budget per frame | [ARCHITECTURE.md](docs/ARCHITECTURE.md) |
| **Opt-in experimental economy** | Both hooks off by default; independent toggles for Stage 2B price impact and Stage 3B local buy orders (`< 2%` state sales cap), verifying single-player state, world, and snapshot revision before writing | [ECONOMY_DESIGN.md](docs/ECONOMY_DESIGN.md) |

<details>
<summary><b>View release package manifest (v0.1)</b></summary>

The `v0.1` player archive (`Victoria3-Logistics-System-v0.1-win64.zip`) ships these files; see [docs/ENGINE_RE_NOTES.md](docs/ENGINE_RE_NOTES.md) for full SHA-256 verification commands:

| File | Size / Hash prefix | Role |
|---|---|---|
| `deploy.ps1` | PowerShell installer | Running-process check, `version.dll` conflict protection, atomic deploy, and safe rollback |
| `dist/version.dll` | `488,784` B · `66f011d3…` | System `version.dll` proxy loading `binaries\freight\freight.dll` and writing `loader.log` |
| `dist/freight/freight.dll` | `9,977,679` B · `c4ed6bf6…` | Core DLL embedding 10 RCDATA resources (arrows/shader ZIP, 5 base map files, native GUI fragment, EN/ZH-CN localization) |
| `README.md` | Install & usage guide | Quick start, configuration, and uninstall reference |
| `THIRD_PARTY_NOTICES.txt` | Full license texts | Dear ImGui, stb, ProggyClean, MinHook/HDE, and MinGW-w64/GCC runtime notices |

</details>

## Development

Engineering documentation is maintained in Chinese under `docs/` as the single source of truth.

### Documentation Index

| Document | Scope (Chinese) |
|---|---|
| [docs/STATUS.md](docs/STATUS.md) | Active priorities (1–5), release status, and next verification gates |
| [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md) | `version.dll` conflicts, missing tabs, hidden lines, read-only recovery, editable resources |
| [docs/RESULTS.md](docs/RESULTS.md) | `v0.1` live checks, R300 capacity counterexamples, economy stop-write residuals, A25 benchmarks |
| [docs/BENCHMARKING.md](docs/BENCHMARKING.md) | A01–A27 acceptance matrix, isolated live testing, A25 QPC timing, economy test protocol |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Data pipeline, international/domestic accounting, width/heat legend, threading & 3-tier cache |
| [docs/ECONOMY_DESIGN.md](docs/ECONOMY_DESIGN.md) | Vanilla `1.15` references, state/sea capacity, P1/P2 priority, LA formulas, Scheme 3B & v2 roadmap |
| [docs/ENGINE_RE_NOTES.md](docs/ENGINE_RE_NOTES.md) | `1.15.3` / `1.15.1` hashes, capability boundaries, GUI variable bridge, CArrow lifetime & porting |
| [docs/MASTER_PLAN.md](docs/MASTER_PLAN.md) | Product goals, doc precedence, confirmed tradeoffs, §2.4 starter re-read map, P0–P7 gates |
| [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md) | Preflight claims, external backups, toolchain, offline/full test commands, `tools/` index & release checklist |
| [docs/CHANGELOG.md](docs/CHANGELOG.md) | Milestone & round (`R*`) change history and baseline archive index |
| [docs/archive/README.md](docs/archive/README.md) | Guide to the frozen `docs/archive/starter/` handoff specs and SHA-256 manifest |

### Project Layout

- [native/](native/): C++20 runtime (`native/src/`), offline tests & read-only probes (`native/test/`), GUI/shader assets (`native/assets/`), third-party libraries (`native/third_party/`), and build/test scripts ([build.ps1](native/build.ps1), [build_tests.ps1](native/build_tests.ps1)).
- [data/](data/): Five base map files embedded into `freight.dll` (`heights.bin`, `positions.txt`, `provinces.bin`, `splines.bin`, `terrain_names.txt`).
- [tools/](tools/): Resource packaging, static PE profile checks, doc validation ([check_docs.py](tools/check_docs.py)), shader/GUI/deploy/ABI tests, and developer helpers (not used at player runtime).
- [docs/](docs/): Chinese engineering guides, verification reports, and frozen starter specs; root [deploy.ps1](deploy.ps1) handles install/uninstall. `dist/` and `native/build/` are Git-ignored local artifacts; private saves and raw logs stay outside the repository.

<details>
<summary><b>Expand source build, offline tests, Victoria 3 1.15.3 RVA inventory, and credits</b></summary>

### Source Build and Offline Tests

Requires Windows x64, PowerShell, MSYS2 UCRT64 (`g++` C++20, `windres`), and Python 3.12. Install developer dependencies and verify toolchain paths per [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md):

```powershell
python -m pip install -r requirements.txt Pillow
# Offline build, offline tests, and documentation checks (safe while the game is running)
powershell -ExecutionPolicy Bypass -File native\build.ps1 -Offline
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1 -Offline
python -B tools\check_docs.py
```

Close all Victoria 3 instances before running the production build and full regression suite:

```powershell
powershell -ExecutionPolicy Bypass -File native\build.ps1
powershell -ExecutionPolicy Bypass -File native\build_tests.ps1
python -B tools\verify_embedded.py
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
| **Opt-In Experimental Economy (Default OFF)** | `0x00DACDD0`, `0x00DAD050`, `0x0148ACC0`; MP guard `0x05C9D6D0` | Stage 2B price-impact update, Stage 3B order rebuild, goods counter add, multiplayer write guard (`offsets.h`, `native_economy_write.h`) |

### Credits

- Diagnostic overlay: [Dear ImGui 1.91.5](https://github.com/ocornut/imgui/tree/v1.91.5) (MIT, including stb libraries and ProggyClean).
- Runtime hooking: [MinHook](https://github.com/TsudaKageyu/minhook) and Hacker Disassembler Engine (BSD-2-Clause).
- Windows toolchain runtime: MinGW-w64, Winpthreads, and GCC Runtime Libraries (with GCC Runtime Library Exception 3.1).

</details>

## License and Third-Party Notices

**No project license has been selected yet.** Do not assume additional grant terms for the project source code until a license is chosen. Full third-party license texts appear in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt); release checklist requirements for derived data, GUI, and shaders are documented in [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md#发布检查).

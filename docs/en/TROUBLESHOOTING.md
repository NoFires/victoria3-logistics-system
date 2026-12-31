# Troubleshooting

[简体中文](../TROUBLESHOOTING.md) | **English** · [Home](../../README.en.md) · [Results](RESULTS.md) · [Engine notes](ENGINE_RE_NOTES.md) · [Status](STATUS.md)

Check issues step by step from startup and resource mounting to UI display. Record your launch time before inspecting logs so you do not mistake entries from an earlier session for the current state. See [Installation and Uninstallation](../../README.en.md#installation-and-uninstallation) for setup and removal commands. The project is licensed under [MIT + No Capture License (MITNC-1.1)](../../LICENSE).

## Verify the download and installation

Close Victoria 3 and the Paradox Launcher before installing or verifying files. Download the pre-built Windows x64 ZIP (`Victoria3-Logistics-System-<tag>-win64-v3-1.15.3.zip`) and `SHA256SUMS.txt` from the [same release](https://github.com/NoFires/victoria3-logistics-system/releases). Open PowerShell in your download folder and substitute the actual archive filename below:

```powershell
Get-FileHash -Algorithm SHA256 -LiteralPath '.\Victoria3-Logistics-System-v0.1.1-win64-v3-1.15.3.zip'
```

- Compare `Hash` with the line for **that ZIP filename** in `SHA256SUMS.txt` (case-insensitive). Each bundled file (`version.dll`, `freight/freight.dll`, `freight/LICENSE`, and `freight/THIRD_PARTY_NOTICES.txt`) also has its own checksum in `SHA256SUMS.txt`. For the archived `v0.1` release, compare DLL hashes against [Engine notes](ENGINE_RE_NOTES.md). If any checksum differs, stop and download the archive again.
- Extract outside the game folder and confirm that `victoria3.exe`, `version.dll`, and `freight\` sit directly inside `binaries\` (never overwrite another project's `version.dll`).

## Existing version.dll

Freight and other patches that share the same bootstrap filename (including standard V3 Performance installs) both default to `binaries\version.dll`. Freight's [deploy script](../../deploy.ps1) checks every running `victoria3.exe` process (including instances started from other folders) and aborts immediately if it sees an unrecognized `version.dll` or `freight.dll`—it **never overwrites or chains another loader**. Close the game, back up your existing loader, any existing `version.dll.ironroad-backup`, and the `freight\` folder outside the game directory, and record their SHA-256 hashes first.

- If you decide to switch to Freight, remove the conflicting loader using its own uninstall procedure and verify your backups are intact before installing. Both the bootstrap and core DLLs are identified via dedicated log strings; the script uses temporary files to update the core first and the bootstrap second—if interrupted, verify both hashes separately. Uninstallation restores a legacy `version.dll.ironroad-backup` only when the `version.dll` slot is vacated and that backup exists.
- **Coexisting with V3 Performance (via V3 Performance chain forwarding)**: See [Coexisting with V3 Performance (Chain Forwarding)](../../README.en.md#coexisting-with-v3-performance-chain-forwarding) for full steps. Rename Freight's `version.dll` to `binaries\version_orig.dll` (or write a custom `.dll` filename into `binaries\V3Performance\chain_dll.txt`; R312 `main` detects custom names with path-traversal protection) and copy it alongside `freight\` into `binaries\`. V3 Performance `v0.5.3`+ standard release's `version.dll` forwards loading when you launch via `V3Performance\Play.exe`; verify both `v3perf_error.log` (`stage=version_chain reason=chain_ready`) and `freight\loader.log` (`error=0`). To remove Freight later while keeping V3 Performance, delete `version_orig.dll` and `freight\freight.dll` directly (do **not** run `deploy.ps1 -Uninstall` alone, which leaves `version_orig.dll` behind and logs `error=126` on every launch). **Three strict limitations apply**: (1) standard V3 Performance player builds only—**strictly incompatible with `-TaskTiming` profiling builds** (both hook `0x036AF950` and `0x00CB3DD0`); (2) short single-player live runs with V3 Performance `0.5.4` completed on R305–R311 (17-export forwarding, default 9-second graphics probe delay on the bootstrap thread; see [Results](RESULTS.md#r305-economy-and-chain-testing)), while long-term combined economy verification, cross-year stop-write recovery, and other startup speeds remain unverified (set `economy_beta=0` and `economy_settle=0` in `freight.ini` for read-only visualization); (3) the 64-bit truncation bug in `proxy.cpp`'s `GetFileVersionInfoByHandle` is fixed in `v0.1.1`+ (archived `v0.1` predates the fix), so use `v0.1.1`+ for chaining and back up `binaries\` and saves beforehand.
- `v0.1` leaves legacy `ironroad_arrow` files, launcher configs, and playsets untouched. If the old Mod is still active, disable it in the Paradox Launcher.

## Missing Logistics tab in the Market panel

1. Check the actually launched EXE, bootstrap, and core DLL against the [version table](ENGINE_RE_NOTES.md). Inspect `binaries\freight\loader.log`: Win32 error `126` means a missing module or dependency; `193` means an invalid image format (check missing or corrupt files and x64 architecture).
2. Check `binaries\freight\freight.log` in the same folder for this launch's version check and `native GUI` mount result. Unknown game builds disable hooks and wait for porting. `Insert` toggles only the optional ImGui debug overlay and does not control the vanilla Market/State tabs.
3. When using GORA UI+, check `GORA market compatibility` in `freight.log`. Current compatibility requires loose directory mounting and an exact match for `gui/00_gora_market_panel.gui` from `1.4.9`. Edited Freight GUI files, other templates, or archived packages may fail matching. Compare against vanilla in an isolated copy, then inspect Paradox's `error.log` and `gui.log`.

## Trade volume appears, but no lines on the map

- Check the **Show** toggle, search box, category filters, and state direction (`Both` / `In` / `Out`) and `Land` / `Sea` filters. **Single good** mode requires hovering a Market goods row or clicking the state **Trade** column; with no good selected, the map remains empty.
- `--` means data is currently unavailable. Some sea routes lack a verifiable port shore-end, so the renderer draws only orientable segments. Zero quantities are never drawn. See [Architecture](ARCHITECTURE.md).
- Red indicates high relative volume on the heat scale, not capacity shortage. Logistics access counts only shippable targets, so a state can show a large supply/demand mismatch while still displaying `100%` Logistics access. Check counterparties first, then both endpoints and transit states.
- **Endpoint limit** means origin or destination capacity is saturated. Expanding railways in your own state may not help when the opposite endpoint is full. A single constrained shipment counts toward both endpoint states' Logistics access; do not sum those two state figures into a market-wide shortfall.

## Restoring read-only defaults

Open `Insert → Diagnostics → Logistics Economy`, select `Read-only (off)` to disable both economy writes and save in one click, or select `Reset economy to defaults` to restore the enabled defaults (`economy_beta=1`, `economy_settle=1`). If you want to keep other calibration values, close the game and set both `economy_beta=0` and `economy_settle=0` in `binaries\freight\freight.ini` (prefer `key=value` with no spaces and **UTF-8 without BOM**; R312 `main` strips a leading BOM, trims whitespace, and fails closed to `0`/`false` on invalid `economy_beta` or `economy_settle`).

Without an existing config file, Freight runs with economy writes enabled by default; the file appears only after first saving from the debug panel, manual creation, or migrating an older config. Review retained settings before reinstalling, and check `economy settings` in `freight.log` after launch. A scheme reporting `OFF` stops further writes for that scheme, but already altered economy state and caches are not guaranteed to revert immediately. Use a vanilla save copy for an unmodified baseline. See [Economy writes and stop-write residuals](RESULTS.md#economy-writes-and-stop-write-residuals).

## Edited UI files or colors

Read `binaries\freight\EDITING_RESOURCES.txt`. Close the game before editing plain files under `native-gui/gui/`, `native-gui/localization/`, and `assets/gfx/`; changes apply on restart. Upgrades preserve modified files while keeping current shipped baselines in the matching `.defaults` folder for comparison. To reset a single file, back it up, move it out of the edit directory, and restart to verify regeneration. Never edit auto-generated `.zip` archives directly.

Outer shader scripts use `#` comments, while HLSL `Code` blocks use `//`. On parse errors, inspect `error.log` and start from the first error referencing that asset.

## Quick log and config reference

| File (under `binaries\freight\`) | Behavior and troubleshooting notes |
|---|---|
| `loader.log` | Appends one load-result line from `version.dll` per launch (**no automatic rotation**). Win32 error `126` = missing `freight.dll` or dependency; `193` = corrupt image, architecture mismatch, or blocked by security software / Smart App Control. |
| `freight.log` / `freight.old.log` | Buffered writes (flushes every `500 ms` or `32 KiB`; error lines flush immediately). On startup, if `freight.log` exceeds `8 MiB`, it rotates and overwrites `freight.old.log`. Check version validation, `native GUI` mount status, `GORA market compatibility`, and `economy settings` first. |
| `freight.ini` | Created only after first saving in the debug panel, creating it manually, or migrating a legacy config. On R312 `main`, parsing strips a leading UTF-8 BOM, trims whitespace around `=`, accepts case-insensitive `1/true/yes/on` and `0/false/no/off` for `economy_settle`, and fails closed (`0`/`false`) on invalid `economy_beta`/`economy_settle` (older builds such as `v0.1.1` matched `key=value` strictly without trimming or BOM stripping). Keep manual edits as clean `key=value` in UTF-8 without BOM. |

When [reporting an issue](https://github.com/NoFires/victoria3-logistics-system/issues/new?template=bug_report.md), include the game and DLL versions, active UI/map mods, affected market or state, good, reproduction steps, and redacted log lines around the error. Keep raw logs local and never publish personal paths or private saves.

# Engine Adaptation and Build Identity

[简体中文](../ENGINE_RE_NOTES.md) | **English** · [Home](../../README.en.md) · [Architecture](ARCHITECTURE.md) · [Results](RESULTS.md) · [Status](STATUS.md)

## 1.15.3 Delivery Baseline

Windows x64. The first two DLL rows are the files shipped in the [v0.1 release](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1); the last two rows record the historical R299 live-test baseline. The current public release is [`v0.1.1`](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1.1) (`b4fa29d`), while R305–R312 remain unreleased on `main` (see [Results](RESULTS.md) for R304–R311 build hashes: R304 core `b4b6ed93…`, R305 core `42ca3742…`, R309 core `ffcd036c…`, R310 core `8cf058d7…`, R311 core `ae6f2ed5…`). Each core DLL targets exactly one game build, and any rebuild requires recording new hashes. Verify workspace outputs, installed files, and loaded process modules separately.

| File | Bytes | SHA-256 |
|---|---:|---|
| `victoria3.exe` | 100,431,480 | `e7fe351a1428a6fc402c3c3369e682671a3483c76cebc1969df50c84e8056a25` |
| `dist/version.dll` | 488,784 | `66f011d32fd62dfb3cb1b86032bce779e01bcbc3ebbdd60cb98c49e06b4828f1` |
| `dist/freight/freight.dll` | 9,977,679 | `c4ed6bf6cf5d568123bad18ef5d3dcb5ce7d84b2d892d9a1ec14cd3d198b62a3` |
| R299 `dist/version.dll` | 781,109 | `32a1d87ce8ae310e05f12b70c4d4f3695847f818ca5ca577fceeff6eeeac63a0` |
| R299 `dist/freight/freight.dll` | 55,349,751 | `f4fc0cae4e49fafaae08b85e08773615b573e29088e6e68c78b904e94d55b942` |

Run from the repository root against the default Steam path (replace `$bin` for other library folders). These commands are read-only:

```powershell
$bin = "${env:ProgramFiles(x86)}\Steam\steamapps\common\Victoria 3\binaries"
Get-FileHash -Algorithm SHA256 -LiteralPath "$bin\victoria3.exe", '.\dist\version.dll', '.\dist\freight\freight.dll'
Get-Process -Name victoria3 -ErrorAction SilentlyContinue | Select-Object Id, Path
```

The legacy `-Profile 1.15.1` build targets the `100,221,048`-byte EXE with SHA-256 `fb4ec0698afd3d3b1a785926d57bd5d68c95a4afd04b56f6bd45abd7a5672b15`. Its offsets, GUI templates, trade checks, and acceptance evidence are completely separate.

## Capability Boundaries

| Area | Known conditions and failure handling |
|---|---|
| Bootstrap & logging | [proxy.cpp](../../native/src/proxy.cpp) loads the core relative to its own DLL directory. Check exported symbols and `loader.log`. If the core is missing or corrupt, keep forwarding system exports and avoid startup image-error dialogs. |
| Build & mounting | [profile.h](../../native/src/profile.h), [offsets.h](../../native/src/offsets.h), and [game.cpp](../../native/src/game.cpp) maintain profile selection, byte signatures, and runtime build identity. Mismatches disable build-specific hooks and economy writes. Logs, asset extraction, or graphics initialization do not prove version verification passed. |
| Resource protection | [editable_resources.h](../../native/src/editable_resources.h) manages player edits and `.defaults` baselines. Configs and caches write via temp files and atomic replace. Check version keys, content hashes, I/O errors, and corrupt caches; never edit vanilla GUI files or bypass VFS freeze. |
| Vanilla & GORA | [embedded_assets.cpp](../../native/src/embedded_assets.cpp) inspects active mounted directories; [native_gui.cpp](../../native/src/native_gui.cpp) verifies exact `1.15.3` vanilla templates, GORA `1.4.9` contents, and user edits. Single-file compatibility bundles are derived only on exact match. |
| Read window | Copies run inside the completed-command scope and re-verify full handles, world, goods table, shipping, and graph identity. Conditional yields do not prove all tasks finished. Merged adjacent reads still re-verify every segment and discard the entire batch on any change. |
| International trade | `1.15.3` uses per-state details and counterparty-aware vanilla route selection. Do not reuse `1.15.1` standalone export-table checks; matching keys alone do not prove quantity-field equivalence. Offline replays without native callbacks must list unrouted flows separately. |
| Land/sea continuity | Unkeyed land segments require current reference witnesses. Distinguish built railways, port access, and non-port roles; sea-zone membership alone cannot orient a shore end. When a state's `portTransfers` is missing, keep verifiable segments and quantities without fabricating coastlines. |
| Economy writes | [Write guards](../../native/src/native_economy_write.h) verify scene phase, native world, machine state, and state handles; `1.15.3` also checks the full multiplayer flag via `kRvaGameIsMultiplayer` (`0x05C9D6D0`, set to `0` on `1.15.1` to fail closed at compile time). `CommitPrice` uses `std::atomic_ref<int64_t>` and `RestorePrices` reports `PriceRestoreStats` residuals. Unknown fields refuse writes. Setting changes invalidate prior plans, and real recovery requires tracking vanilla recalculation. |

### Domestic price evidence in 1.15.3

All addresses below are RVAs for this baseline. The per-good loop in `0xDAECF0` builds a pricing context for the state and good at `0xDAEE3E`, obtains the final price at `0xDAEE50`, and passes the result via `0x148AAB0` to the counter at state market data `+0x9D0` (corresponding to state offset `+0x9E8`). `0xDACDD0` updates access and weights only; modifying it alone cannot price goods independently.

`0xC8DA50` reads the signed 16-bit base price at goods offset `+0x44` (non-positive clamped to `1` in vanilla; on R312 `main`, `goods_catalog.h` preserves `<= 0` as `0` so invalid prices are never fabricated as `£1`) and takes the fixed-price branch for bit `0x04` at `+0x40`. `0xC8CED0` returns zero blend weight for local-only goods and reads pricing context `+0x60/+0x68` otherwise. The performance patch's investment valuation also constructs this context and can bypass vanilla initialization; compare both vanilla and patched paths when verifying investment deltas.

[Independent domestic quotes](ECONOMY_PROPOSAL.md) use copied data only and never call or mutate these entry points. The supply/demand curve uses default parameters and does not replicate extra price-cap branches. Cached values cannot identify the payer and carrier of a specific shipment and do not authorize settlement.

### GUI Variable Bridge (D17/D18)

The [variable probe](../../native/src/variable_probe.h) verifies getter, entry layout, key, and thread ownership first. Debug probes require explicit opt-in. Production lookups query only needed keys and compare full strings after hash match. Before writing UI text, verify the setter, string allocator, and object lifetime separately. Writing GUI variables from the Present thread during map load caused early process exits; keep UI-thread ownership and disable bindings on failure. UI actions must never fabricate values or feed back into the flow allocator.

### CArrow and Device Lifetime

- Independently verify constructor, type registration, object size and alignment, path points and context, allocator, capacity, buffer replacement, and ownership on free. Reject invalid counts, non-finite coordinates, degenerate paths, or stale worlds. Point and context storage must outlive native references.
- Base classes may not enable per-object constant uploads. Check vtable slots against army and supply arrow types; duplicate stub implementations cannot be resolved by first hit. Limit adaptations to verified per-object copies. Never patch shared tables, reconstruct registered objects in place, or invoke unverified destructors.
- Pass the current call's complete context before the native pass consumes it—omitting context on append caused crashes. Preserve original arguments and target calls, guard against recursion, deduplicate target passes per frame, and never resubmit in Present or reuse stale contexts.
- Test world reload, return to main menu, resize (`ResizeBuffers` hook at `vt[13]` on R312 `main`), device lost/reset (clearing retired pools and monitoring `IDXGIAdapter3::QueryVideoMemoryInfo` via `VRAM PERF`), and exit separately. Clearing a view only stops owned submissions and must not free slots still referenced by the engine. Close the game before replacing DLLs.

## Version Porting

1. Record the EXE, GUI templates, both DLLs, map, and mod set. Re-read the original discovery chain via [Master Plan §2.4](MASTER_PLAN.md#24-re-read-by-topic). Treat static matches as candidates for verification—never accept a first hit blindly or carry addresses across versions.
2. Independently confirm parameters, return values, thread affinity, lifetimes, and rejection guards from the target binary's RTTI, callers, and cross-references. Current source code is the authority for offset tables; keep private analysis artifacts outside the repository.
3. Run static identity validation, then run the sort, counterparty selector, and hub-isolation fixtures via [offline builds and regression tests](CONTRIBUTING.md#offline-builds-and-regression-tests). Keep unverified native calls disabled.

```powershell
python -B tools\verify_native_profile.py --profile 1.15.3
```

4. Run read-only probes only against an authorized, paused game copy. [live_panel_probe.cpp](../../native/test/live_panel_probe.cpp) checks state and market fields; [live_shipping_probe.cpp](../../native/test/live_shipping_probe.cpp) accepts `--world-trade <goods_count> --port-access`. These live probes are separate from the offline regression suite.
5. Re-verify loading, single-ribbon rendering, panels, cross-world and device-reset rebuilds, and same-build performance per [Benchmarking](BENCHMARKING.md).

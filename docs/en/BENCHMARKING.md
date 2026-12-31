# Acceptance protocol and benchmarking

[简体中文](../BENCHMARKING.md) | **English** · [Home](../../README.en.md) · [Build & regressions](CONTRIBUTING.md) · [Measured results](RESULTS.md) · [Status](STATUS.md)

## Recording evidence

Record the date, commit, SHA-256 hashes of the game executable and both DLLs, map and mods, save scenario, steps, expected and actual values, evidence path, and limitations for every item. Re-bind live measurements whenever the core DLL changes; never carry forward conclusions from an earlier build. The table below defines pass criteria.

Verify layer by layer: static identity → model tests → isolated native fixtures → DLL loading → native submission → live visual confirmation → interaction, lifecycle, and performance. Forwarding exports proves only that the bootstrap loads, and submission counts do not substitute for rendered map arrows. Mark results as `PASS`, `FAIL`, `NOT_RUN`, `BLOCKED`, or `NOT_APPLICABLE` (with reason), and explicitly list untested conditions for partial coverage.

## A01–A27 checklist

| ID | Check | Pass criteria |
|---|---|---|
| A01 | Handover | Read all original specs in full; audit current state, requirement gaps, and backups. |
| A02 | Build & exports | Target build is reproducible; system exports and proxy forwarding are correct. |
| A03 | Self-contained install | Boots with the two DLLs alone, original game files untouched, no extra playset or player tools required. |
| A04 | Safe disablement | Degrades safely and logs reasons on unknown EXE, template mismatch, corrupt cache, or missing/corrupt core DLL. |
| A05 | Native entry points | Market, State, and goods entries work without opening the ImGui debug overlay. |
| A06 | Vanilla behavior | Search, categories, ascending/descending sort, right-click actions, detail views, back navigation, and focus work normally. |
| A07 | UI loading | English and Simplified Chinese tabs are visible, bindings work, and game logs show no added parse or callback errors. |
| A08 | Native objects | Construction, `SetPath`, allocator, constants, vtables, and submit context have same-build evidence. |
| A09 | Single arrow & submit | Route remains independently visible after removing calibration armies/tooltips; submitted once per target pass. |
| A10 | Geometry | Zoom, camera pan, reverse direction, long paths, seams, and terrain elevation render correctly. |
| A11 | Rivers | Routing, distance measurement, and rendering use the same authored river-bank spline. |
| A12 | Railways & breaks | Excludes unbuilt railways and verifies build/demolish updates. Missing shore-ends or broken routes draw no fabricated straight lines while retaining known quantities. |
| A13 | Snapshots | Copies inside a safe window, rejects generation changes, holds no engine objects on background threads, and never publishes stale results. |
| A14 | Quantities | Covers supply/demand conservation, reallocation, cross-market isolation, precision, rounding, overflow, and all five shortfall causes. |
| A15 | Provenance | Distinguishes vanilla vs. modeled values, zero vs. unavailable, and demand vs. planned writes. |
| A16 | Ribbon width | Verifies zero and both sides of all seven thresholds. When allocation is unchanged, increasing demand, weight, or distance does not widen lines. |
| A17 | Legends | State flow direction, equal bidirectional flows, market heat, single good, native green, fixed denominator, and railway deduplication are correct. |
| A18 | Filtering | Rapid hovering submits only the final selection; leaving restores the base view without mutating underlying allocations. |
| A19 | Closing | Immediately cancels pending tasks for that view; late results cannot restore old routes, and other views remain unaffected. |
| A20 | 3-tier cache | Zero new uploads on unchanged view, reopen, sort, or same-save unchanged geometry; invalidates when intermediate curves change. |
| A21 | Cold build | At most `16` build attempts per logic frame, `2 ms` shared soft budget across passes, logging overruns. |
| A22 | Bounded object pool | Global pool `<= 8,192`, protects active objects, rejects incompatible reuse and per-frame failure retries. |
| A23 | Memory | Process and GPU memory stay stable across repeated cycles with no sustained D3D allocation errors or dangling references. |
| A24 | Lifecycle | No stale object references after same-save reload, cross-save switch, main menu, zoom, minimize, or real device change. |
| A25 | Performance | Meets both frame-interval and simulation-speed thresholds below. |
| A26 | Recovery | Verifies original bootstrap and launch behavior after install, upgrade, uninstall, and rollback while protecting user inputs. |
| A27 | Freight demand ledger | Multi-good sources are traceable, `target = fulfilled + unmet`, no self-recursion or double counting, and filters do not alter totals. |

## Live scenarios and environment protection

- Use an isolated save copy, user directory, and non-input desktop. Automation uses only verified window messages, test cursor hooks, and render-thread readback. Never steal user focus, move the physical mouse, overwrite player settings, or force-kill the game.
- Record PID, launch time, and loaded modules. Record presence and SHA-256 hashes for `autosave_exit`, `pdx_settings`, `freight.ini`, `content_load.json`, and `continue_game.json`. Close only your own test session cleanly and verify the exit code and inputs. Protect current state first if external changes occur.
- In the [R304 test](RESULTS.md#price-and-buy-order-recovery), NVIDIA App recognized an isolated game copy and still rewrote the formal user directory's `pdx_settings.json` after exit. Even with `-userdir`, back up the formal settings file outside the repository beforehand, wait for external optimizers to finish after exit, and re-verify hashes. Investigate differences before restoring so newer player changes are not overwritten.
- Test vanilla and GORA separately. Targeted scripts include `python -B tools\test_native_gui.py`, `python -B tools\test_flow_gpu.py`, and `powershell -ExecutionPolicy Bypass -File tools\test_native_gui_runtime.ps1 -GoraFile '<path-to-template>'`. Also test directory and ZIP map mods, state-definition edits, geometry changes under the same key, province ownership, and override precedence. Passing template matching and map decoding still requires live in-game panel verification.
- Across reloads, verify world ID, revision, cancellation of stale tasks, new snapshot, new submission, and actual visible rendering. Do not mark pass from a final screenshot alone after timeouts. Window resizing cannot substitute for real DXGI device loss.
- Separately test install conflicts, varied working directories, read-only directories, config migration, user-edit preservation, and real rollback. Keep the previous working build; follow [Installation and Uninstallation](../../README.en.md#installation-and-uninstallation).

## A25 timing and caching

Fix the save, date, camera, resolution, graphics settings, speed, and other mods, distinguishing cold build, warm-up, and steady state. Alternate Market closed and Logistics tab open across `3` pairs (`6` windows), each `>= 65` contiguous seconds. Every pair must meet formal Present frame-interval P95 delta `<= 2 ms` and simulation slowdown `<= 5%`. Simulation speed is game-time delta divided by wall time, and slowdown is `1 − open_speed / closed_speed`.

Set `IRONROAD_FRAME_TIMING=1` only before launching a timing session. After exit, parse both clocks across the recorded QPC bounds with [frame_timing.py](../../tools/frame_timing.py), substituting the log path and start/end counts for the same window:

```powershell
python -B tools\frame_timing.py --log $log --start-qpc $start --end-qpc $end --require-seconds 65
python -B tools\frame_timing.py --log $log --start-qpc $start --end-qpc $end --require-seconds 65 --map-pass
```

- Check thread, swap chain, world, QPC frequency, and contiguity. Report median, P95, and P99. If an occluded window records only test Presents, mark formal Present samples as missing. Keep map-pass intervals separate—never splice them with Present intervals or interpret them as exclusive GPU time.
- Also measure vanilla Goods tab, Logistics tab with lines hidden, and Logistics tab with lines shown. To attribute overhead to the plugin, add a Freight-free vanilla control. Short diagnostic windows cannot replace the six formal windows.
- On the initial large-market cold build, record requested, visible, failed, dropped, pool capacity, attempts, CPU time, and over-budget frames. After warm-up, hold the same snapshot steady for `60 s`, reopen the same view at least `20` times, and inspect upload, reuse, and memory trends in `DRAW PERF` (plus periodic `VRAM PERF` samples from `IDXGIAdapter3::QueryVideoMemoryInfo` every 10 s on R312 `main`, alongside `NativeSnapshotTiming` / `NativeTradeTiming` command-thread breakdowns).

## Economy experiments

Measure the both-OFF baseline first, then test price-impact-only, settlement-only, both-ON, and both-OFF recovery. Compare vanilla modifiers, cache, supply/demand, actual writes, prices, and railway net profit in the same state. Verify in-flight plans invalidate when toggled, and keep observing vanilla recalculation after stop-write. Multiplayer and unconfirmed single-player sessions must refuse writes.

Cover supply/demand shortfalls, upstream/downstream bottlenecks, cross-transit, zero sales, the exact `2%` boundary, high prices, zero spare capacity, reload, and uninstall. Long-term acceptance uses a real 10-year simulation verifying each period that actual buy-order value remains strictly below `2%` of state building sales, introduces no new oversell, and creates no detour arbitrage. See [Economy design](ECONOMY_DESIGN.md) for detailed formulas.

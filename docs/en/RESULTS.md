# Measured results and known limitations

[简体中文](../RESULTS.md) | **English** · [Home](../../README.en.md) · [Current priorities](STATUS.md) · [Build identity](ENGINE_RE_NOTES.md) · [Acceptance & benchmarking](BENCHMARKING.md) · [Changelog](CHANGELOG.md)

> [!NOTE]
> This document records live checks, offline regressions, and performance benchmarks across builds targeting Victoria 3 `1.15.3` (Windows x64). Inline archive identifiers such as `v3-analysis/checkpoints/...` and `perf2-*.json` refer to the author's local, non-public verification archives, not missing files in this repository.

## R311 independent domestic quotes

Using the same Steam `1.15.3` installation, V3 Performance `0.5.4`, empty playset, and `1837` save as R310 (core SHA-256 `ae6f2ed52cd0f10897ca2a8c07df27f23e753261ed7b5f7334f37e84048533cf`), the three [independent quote](ECONOMY_PROPOSAL.md) estimates covered `249/3,784`, `249/3,785`, and `269/3,812` domestic lots (~7.1% at the final sample). At load (`59892120`), `3,032` lots lacked a domestic cost split (mixed with vanilla trade or split multi-hub regions), `110` lacked route/capacity evidence, `155` carried zero goods, and `238` failed other pricing/precision checks. The difference between buyer and seller totals matched estimated freight at each sample; no carrier received these amounts. The low coverage precludes conclusions about economic welfare.

| Game hour | Quoted / domestic lots | Buyer paid | Seller net | Buyer freight | Seller freight |
|---|---:|---:|---:|---:|---:|
| 59892120 | 249 / 3,784 | 27,751.27800 | 22,726.35379 | 2,148.38753 | 2,876.53668 |
| 59892168 | 249 / 3,785 | 27,771.91355 | 22,747.03792 | 2,149.93186 | 2,874.94377 |
| 59892336 | 269 / 3,812 | 28,884.70080 | 23,589.36262 | 2,243.64580 | 3,051.69238 |

The final build matched on all three quote digests, amounts, and exclusion counts over 14 game days at speeds 1, 3, 5, and a paused 3 → 5 → 3 sequence. Existing write plan digests and 13 fields per state at both endpoints matched R310. The original binaries, settings, and saves matched their previous hashes after cleanup. Bilingual templates passed offline tests. The account linking dialog was left untouched, so tooltip layout, Workshop combinations, and long-term effects remain unverified.

## R310 weekly cost and detours

On the same Steam installation, `1837` save, empty playset, and V3 Performance `0.5.4` as R309 (core SHA-256 `8cf058d7ff281dfc9bd95a0e74ca9fd387fe2a45a2723dfac75284898ffff53a`), all four runs matched the earlier three plan summaries and 13 fields per state at load and day 14. Speeds 3 and 5 continued to day 70. Both R310 runs agreed on all 11 plan summaries (final `79a63e1468c15d4a`, 2 detours) and on 1,154 states at day 70. All four runs used the 17-export chain. The original binaries, settings, and saves matched their pre-test hashes after cleanup.

| Speed | R309 ms per capture+plan | R310 ms per capture+plan |
|---|---|---|
| 1 | 485, 437, 422 | 328, 296, 281 |
| 3 | 500, 469, 469 | 344, 297, 297 |
| 5 | 500, 500, 453 | 344, 375, 391 |
| 3 → 5 → 3 | 484, 422, 485 | 328, 281, 296 |

Across 12 matching captures per build, median command-thread time for capture and planning fell from `476.5` to `312.5 ms` (`34.4%`). Across all 28 R310 observations, separate medians were `169.5 ms` for capture and `132.4 ms` for planning. Part of the speed 5 run overlapped offline tests. Overall simulation speed, A25, Workshop combinations, and long-term economic effects remain unverified.

In an offline two-good regression with demand of 150 and 50 and capacity of 100, the final split went from about 66.2 and 33.8 to 75 and 25. Tests also cover bottleneck attribution after detours and quotes based on the fraction carried. These quotes do not move money in the game.

## R309 game weeks and freight quotes

Using the original Steam `1.15.3` installation and V3 Performance `0.5.4` (core SHA-256 `ffcd036cb2580a4d0c48cd5aa2b6c71cd46eaf8922e314d00f7c731f9acc1cc5`), the same `1837` single-player save ran for 14 game days at each of speeds 1, 3, and 5 and with pauses to switch from 3 to 5 and back. All three plan digests (`2c797b789965e24c`, `cd862bc52c787829`, `863e6b91549ab7dc`) and 13 fields per state at start and end matched across the four runs. The command thread spent `422–500 ms` on each capture and plan. A25 performance acceptance remains open. The empty playset did not cover the save's missing mods.

The offline suite passed. With the same locked origin price and a 60% buyer freight share, expanding rail capacity from 20 to 60 units lowered the illustrative bill from £440 to £320. Changing MAPI alone left the offline quote unchanged. The game still uses v1 controlled writes. See [measurements and scope](../RESULTS.md#r309-按游戏周计算与运费试算) and [ECONOMY_PROPOSAL.md](ECONOMY_PROPOSAL.md).

## R305 economy and chain testing

The unreleased build ran on the Steam installation of Victoria 3 `1.15.3` with V3 Performance `0.5.4` (bootstrap `a354d500…`, core `42ca3742…`). Both sessions used the same 1836 Great Britain save. For full hashes and test limits see the [Chinese results](../RESULTS.md#r305-经济修复与联合验证).

- With both settings enabled on day 48, three states placed `113.09483` extra orders. The peak share of state building sales was `1.5033%`. Switching to read-only stopped the plan. The next successful command snapshot restored `265` cached price impacts. On day 49 extra orders were zero. Seven states still differed from current vanilla modifiers, compared with six in the read-only run. These counts alone cannot identify the cause. Cross-year recovery and ten-year profitability remain unverified.
- The standard chain delays the graphics probe by nine seconds on the bootstrap thread. Both sessions showed repeated Present callbacks. Other startup speeds and custom chain names remain untested. The Steam installation and original settings were restored.
- All 16 targeted C++ suites passed. The historical replay carried `49,077.40` of `109,348.88` requested units with no observed capacity or conservation violations. The previous R304 result was `49,091.85` (below). A single reroute pass does not guarantee optimal allocation.

## R304 main-branch economy review · 2026-12-31

Rebuilt from `b4fa29d` (`v0.1.1`) via `native/build.ps1 -Offline` (bootstrap `63de2017…`, core `b4b6ed93…`) on vanilla `1.15.3` with an isolated user directory, non-input desktop, and 1836 Great Britain save copy (no launcher mods). Full tables and archive paths live in the [Chinese results](../RESULTS.md#主干经济复核--r304--2026-12-31).

### Price and buy-order recovery

Starting with both switches ON by default (initial paused plan: 3 states, `127.96` orders, `0` writes), toggling to read-only stopped writes (counts froze at `1,020` price and `202` buy-order writes), yet `40` states still showed cache differences `365` days after stop-write (versus `11` in a separate read-only control run; `35` of `37` tracked states matched the control's vanilla modifier while retaining stale cached impacts—e.g. state 11 stayed at `51.099%` vs `95%`).

| Stage | Day | States with delta | Read-only control delta states | Extra buy orders | Peak sales share |
|---|---:|---:|---:|---:|---:|
| Both OFF 10 d | 10 | 0 | 0 | 0 | — |
| Settle only 28 d | 38 | 7 | 7 | 119.79175 | 1.514% |
| Price only 28 d | 66 | 202 | 5 | 0 | — |
| Both ON 33 d | 99 | 235 | 4 | 76.74706 | 0.701% |
| Stop-write +12 d | 111 | 139 | 5 | 0 | — |
| Stop-write +50 d | 149 | 133 | 4 | 0 | — |
| Stop-write +120 d | 219 | 121 | 10 | 0 | — |
| Stop-write +365 d | 464 | 40 | 11 | 0 | — |

After both test sessions exited cleanly, **NVIDIA App recognized the isolated game copy and rewrote the formal user directory's `pdx_settings.json`**. It was restored to its pre-test SHA-256 and all nine protected inputs matched. Offline replay of the R299 `1.15.3` snapshot (`1,156` states, `68,982` flows, `109,348.88` requested) under runtime defaults (`k1=20, c_trans=0.05, β=1`) carried **`49,091.85` units**, of which **`35,942.76` (`73.2%`)** came from unmatched same-market maritime estimates (unverified per-pair routes). Five synthetic counterexamples exposed the pre-fix rounding residual in `T - U`, redundant-constraint allocation jump, unsplit railway zero-sales / missing-index fallback, isolated-state sea-share dilution, and missing domestic transit detour pass (addressed in R305–R312).

## v0.1 · R301 · 2026-12-30

Targets Victoria 3 `1.15.3` on Windows x64. [Build identities](ENGINE_RE_NOTES.md) are kept separate from the earlier R299 samples below.

### Player package live check

Extracted from the release ZIP, installed with the bundled `deploy.ps1`, and launched on vanilla `1.15.3` in an isolated game directory and user directory using an 1836 Great Britain save copy. Verified both actually loaded DLL paths, file SHA-256 hashes, and default `beta=0`, `settle=0`. No launcher mods were loaded.

| Action | Observed result |
|---|---|
| First load | Captured `1,156` states and `54` goods. Vanilla Market panel displayed the Logistics tab and submitted `210` initial routes. |
| Search "Grain" and clear | `210 → 41 → 210` routes. Clearing reused all `210` routes with `0` new uploads. |
| Inspect East Anglia Local Prices & Trade | State view submitted `172` routes. Isolated-desktop GPU readback confirmed the state panel and incoming/outgoing map arrows were visible. |
| Reload same save and reopen Market | World 1 retired; world 2 re-captured and submitted `210` routes. Both map and panel rendered. |
| Simulate `48` game hours then pause | Snapshot advanced to revision `4`; Market resubmitted `210` routes. Clean exit with code `0`; no crash observed. |

All nine protected inputs retained identical presence and SHA-256 hashes (main installation, original save, settings, playset, and test save copy). This run covers a short single-save session. Game logs also recorded missing building textures and key-lookup errors, with no established link to Freight. Cross-save switching, long-term economy, real device recovery, third-party mod combinations, and A25 performance still require separate acceptance testing.

### Fixes and regressions

- [Capacity regressions](../../native/test/logistics_capacity_tests.cpp): `779` assertions passed. Under the mutual cross-transit case below, requests of `50`, `99`, and `100` each carried `50` and `50`. Under the acyclic downstream-bottleneck case, carried `80` and `20`. Also verified two-stage cascading release, endpoint priority, sea limits, and reverse ordering.
- `36,000` offline random networks totaling `341,534` flows (seed `2026123001`): zero reverse-order allocation discrepancies, over-capacity allocations, conservation errors, unsatisfied flows with spare path capacity, or direct flows displaced by transit flows. Conflicts can still occur under mutual cross-transit, so this does not prove optimal allocation on every cyclic graph.
- [Bilingual UI tooltips](../../native/test/logistics_ui_tests.cpp) separate endpoint limits from transit congestion and prompt comparing both ends. Stale economy plans are discarded on new snapshot publication, and repeated capture failures on the same request are rate-limited—both covered by targeted fail-then-pass tests.
- The capacity solver and startup paths were adjusted after the initial offline suite passed; capacity tests and replay were re-run on the final algorithm. Release DLLs passed embedded-resource checks, loader and config migration, native GUI archive verification, and isolated-desktop RGBA and BGRA readback. Installer sandbox regressions covered refusing foreign overwrites, upgrades, restoring existing backups, and preserving settings.

### Performance and cost

Alternated `7` paired offline replays on the same `1.15.3` snapshot (`1,156` states, `68,982` flows, total requested volume `109,348.88`). `BuildNativeTradeFacts` first-compute median rose from `316.696 ms` to `357.098 ms` (`+12.8%`). Total carried volume rose from `17,018.16` to `17,039.38`. Routes left unsatisfied despite available path capacity dropped from `18` to `0`. None of the `67,276` direct flows were misattributed to transit loss. Independent state-load recomputation error was `< 10⁻⁷`.

Separately retained `32` state views over a synthetic capacity report of the same scale: report instances dropped from `33` to `1`, cutting net element payload by `~127 MiB`, and the `7`-run batch build median fell from `20.299 ms` to `1.317 ms`. This measurement excludes route solving, rendering, and container overhead, and cannot be converted into live frame rate or total process memory.

## R300 offline verification · 2026-12-30

Based on `ea89789` (`1.15.3`). `native/build_tests.ps1 -Offline` passed, covering `497` capacity assertions, economy write guards, vanilla GUI templates, offscreen GPU tests, loader checks, and three isolated ABI tests. Static validation matched `25 + 6` signatures and `10` RTTI entries, and `verify_embedded.py` confirmed the core DLL embeds the five matching map files and Freight's own GUI assets. Player DLLs were not rebuilt or deployed, and no live game tests ran in this round.

### Capacity model counterexamples

A standalone C++20 harness invoked [EvaluateLogisticsCapacity](../../native/src/logistics_capacity.h) directly. All paths are land-only, each uses a distinct good, and origin export / destination import targets equal the requested volume. Setting `k1=1` allows total infrastructure to specify state capacity directly, with railway, occupation, and supply/demand gaps set to zero.

**Released transit capacity was not reallocated.** States A and B each have `100` capacity; C and D each have `800`. Paths `A → B → C` and `B → A → D` each consume capacity once at A and once at B.

| Request per path | Path 1 carried | Path 2 carried | Idle at A and B each | Feasible reference |
|---:|---:|---:|---:|---|
| 50 | 50 | 50 | 0 | 50 each |
| 99 | 1 | 1 | 98 | 50 each |
| 100 | 0 | 0 | 100 | 50 each |

Acyclic paths reproduced the same issue: A, B, C, and D each have capacity `100`, while E has capacity `20`. `A → B → C` and `B → E → D` each request `100`; actual carried amounts were `0` and `20`. Keeping the second flow at `20`, the first flow could still use the `80` idle capacity in B.

The solver reserved capacity for P1 first, then lowered `currentCeil` under P2 limits; when other routes released capacity in a later round, the lowered ceiling never rose again. This affected capacity-layer carried volume, shortfalls, Logistics access (LA), and transport plans. Frequency in real saves was not measured.

**Expansion advice could point to the wrong state.** `A → B` requests `100` while A's capacity stays fixed at `40`. Increasing B's capacity from `200` to `400` still delivered only `40` in both cases, while B recorded `landCapacityCap=60`. The model charged the tighter endpoint limit to both states' shortfalls, and [UI code](../../native/src/logistics_ui.cpp) mapped that largest shortfall to advice recommending expanding local railways or maintaining roads. Model numbers were reproduced and text mapping was verified in source; the scenario was not reproduced live in-game.

Both reflect pre-fix behavior; R301 added regressions. External checkpoint `2026-12-30-r300-docs` retains `capacity_review.cpp`, `capacity_review.out`, and `offline.log` (assertions there confirmed the old defect; fix tests target feasible results).

## R299 live tests and build · 2026-12-12 to 13

Vanilla baseline Victoria 3 `1.15.3`, core `f4fc0cae…`, bootstrap `32a1d87c…`. Live measurements below came from that isolated copy; R300 re-verified samples and build hashes.

| Scenario | Verified | Missing evidence |
|---|---|---|
| Vanilla Market & State panels | Categories `41 → 9 → 41`, Grain `1` row / `47` routes, clear back to `210`. Ascending/descending sort and three color modes worked. East Anglia `Both 201`, `In 92`, `Out 109`, `Land 50`, `Sea 151`. | Broader UI overlay combinations |
| Same-save reload A24 | World 1 rev `21` → world 2 rev `22`, re-captured `1,156` states, `210` routes reused and visible. | Cross-save switching, real device loss and recovery |
| GORA UI+ `1.4.9` | Earlier core `e76df7cc…` live-tested loose 4-mod combo; original KPIs coexisted with 6th tab, Grain `40` routes, clear back to `210`. Final core passed exact template regression. | Live 4-mod test on final core |
| Maps & deployment | Five map-mod fixtures and four isolated loader checks | In-game swap and rollback on the same build |

A paused read-only vanilla probe recorded `1,156` states, `305` markets, and `54` goods. Offline replay split `4,162` trade pairs into `3,414` complete, `392` partial, and `356` remaining, with raw fixed-point quantities `589,543,476`, `111,820,970`, and `175,892,627` (total `877,257,073`). The remaining group included `288` multi-candidate unresolved pairs. Live runtime additionally selects paths by counterparty country, so this table does not equal player-visible route counts.

## Economy writes and stop-write residuals

Single-player process, same world, isolated save copy. Differences represent per-state cached price-impact delta against vanilla modifier tables and cannot be interpreted directly as commodity price shifts. All durations are in-game time.

| Sample point | States with price-impact delta | States with extra transport buy orders | Oversell caused by extra buy orders |
|---|---:|---:|---:|
| Initial both OFF | 0 | 0 | 0 |
| Both ON for `33` days | 245 | 3 | 0 |
| `12.25` days after both OFF | 154 | 0 | 0 |
| `50` days after both OFF | 100 | 0 | 0 |

The final active sample added `119.91954` buy orders total; peak paused share was `1.5182%` of state building sales. After disabling both switches, plans turned off, yet `97` states at the final sample still kept the exact same base modifier and delta as before stop-write. **Immediate reversion after disabling or uninstalling cannot be guaranteed.** Sampling did not cover every write instant. The `3,650`-step exogenous shock tested model boundaries only; real 10-year price and railway-profit trajectories remain untested.

## Performance and caching

Vanilla UI, isolated non-input desktop, `2560×1440`. Same save and English Channel camera, alternating Market closed and Logistics tab open, advancing simulation at least `65` seconds per arm. The occluded environment received only DXGI test Presents. The table uses independent native map-pass intervals (nearest-rank P95 by QPC) with matching, contiguous thread, world, and swap chain; no valid foreground Present samples exist. Simulation speed equals game-date delta divided by elapsed wall time over the same window; negative slowdown means slightly faster.

| Pair | Contiguous seconds (closed / open) | Intervals (closed / open) | Closed P95 | Open P95 | Delta | Sim slowdown |
|---|---|---|---:|---:|---:|---:|
| 1 | 65.19 / 65.35 | 1545 / 1344 | 43.3280 ms | 51.1834 ms | +7.8554 ms | −0.0065% |
| 2 | 65.36 / 65.38 | 1471 / 1372 | 45.5130 ms | 50.1808 ms | +4.6678 ms | 0.0087% |
| 3 | 65.38 / 65.37 | 1570 / 1437 | 43.8015 ms | 47.5218 ms | +3.7203 ms | 0.0306% |

All three simulation slowdowns stayed under `5%`. All three map-pass deltas exceeded `2 ms`. **A25 did not pass.** Map-pass intervals cover all game work between frames and cannot be interpreted as exclusive GPU time.

On the same build, reopening the paused Market `20` times reused all `210` routes every time (`0` uploads, `0` failures, pool fixed at `210`). Process working set over the final `6` rounds was `8346.86–8346.94 MiB`. During simulation, quantity changes rebuilt geometry on demand: cumulative pool reached `378` by the end of six arms, max `16` attempts per frame, peak upload frame `483 µs`, and `0` over-budget frames.

### Isolating panel vs. route overhead

Paused on the same save date, `>= 15 s` contiguous per window, camera and cursor fixed. Round 1 ran lines shown → lines hidden → panel closed; Round 2 swapped the first two.

| Round | Panel closed | Panel open, lines hidden | Panel open, lines shown | Shown minus hidden |
|---|---:|---:|---:|---:|
| 1 | 42.9998 ms | 46.2885 ms | 46.5451 ms | 0.2566 ms |
| 2 | 44.0846 ms | 46.5497 ms | 47.6054 ms | 1.0557 ms |

Switching the same Market through vanilla Goods tab → Logistics tab → vanilla Goods tab produced P95 values of `50.3637`, `49.6576`, and `47.7896 ms`. Even with lines hidden, the Market panel adds measurable overhead. Because the DLL remained loaded during the vanilla Goods tab comparison, extension polling cost cannot be ruled out. Future testing should separate panel updates, map submission, and native rendering, and short diagnostic windows cannot replace the six-arm protocol. Raw data: `perf2-diagnostic.json` and `perf2-goods.json`.

### Offline improvements

On the same `1,156`-state, `68,982`-flow dataset, first-compute median fell from `2728.826 ms` to `315.877 ms` (`−88.4%`). Snapshot verification median under the same synthetic read order fell from `29.250 ms` to `15.687 ms`. Reads on a `41`-row single-market goods fixture fell from `786` to `460`. These measure allocation, copying, and reading separately and cannot be summed or converted into live frame rates.

## Historical baselines and evidence index

- **`1.15.1` · R296–R298**. Core `eafb15bc…` live economy testing lasted only `32.5` game days. Three-pair P95 deltas were `+0.2821`, `+0.3989`, and `+0.3171 ms` over `63`-second windows (shorter than the current `65`-second rule). Legacy cache and memory logs lacked core-hash binding, and same-save reload lacked new-world snapshot and submission evidence. The older table's `25` pass and `2` partial marks cannot be carried forward.
- **`1.15.0` and earlier**. Legacy offsets, `38` partial sea-route samples, and earlier deployment results serve traceability only. Five static anchors from R272 were excluded in R273. See [Changelog](CHANGELOG.md) for locating archived materials.

R301 build, replay, and test evidence are stored in `2026-12-30-r301-freight/`. Raw evidence stays locally under `v3-analysis/checkpoints/`. For R299 review, start at `2026-12-12-r299-logistics/`.

| Evidence | Relative location |
|---|---|
| Economy writes | `econ1153/sample-{start2,active2,restore2,offlater}.json`, `live/econ2-*` |
| Performance, cache, and reload | `live/perf2-arms.json`, `live/perf2-cache.json`, `live/perf2-freight.log`, `live/perf2-rebound.png` |
| Trade and panels | `shipping1153/partial/`, `live/gora-*`, `panels/g4-g8/final-f4fc0cae/` |
| Segmented regressions | `perfRegression.log`, `finalgates.log`, `gateAgainJob.log` (originally interrupted by a parallel game run, then completed in segments) |
| Legacy comparison | `part-b-results.json` and `a25-perf-report.json` under sibling `2026-11-13-r296-stage4-final/` |

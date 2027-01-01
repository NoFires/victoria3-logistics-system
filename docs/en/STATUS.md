# Current status and next steps

[简体中文](../STATUS.md) | **English** · [Home](../../README.en.md) · [Master plan](MASTER_PLAN.md) · [Economy proposal](ECONOMY_PROPOSAL.md) · [Results](RESULTS.md) · [Acceptance protocol](BENCHMARKING.md) · [Changelog](CHANGELOG.md)

**2026-12-31 · R314 · [v0.1.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1.1) · Victoria 3 1.15.3**

The archived `v0.1` player package completed live verification on vanilla `1.15.3` covering the Market tab, filters, State panel, map arrows, same-save reload, and a short simulation run with a clean process exit (`v0.1` defaulted to both economy switches OFF). On `main` from R303 onward, single-player logistics economy writes are enabled by default (`economy_beta=1`, `economy_settle=1`; multiplayer blocks writes). The latest public release remains `v0.1.1`; R314 was checked locally without replacing the installed files. v1 acceptance is not yet complete; v2 stays frozen. Licensed under [MIT + No Capture License (MITNC-1.1)](../../LICENSE).

R314 links both DLLs for 1.15.3. The [weekly model](ECONOMY_PROPOSAL.md) now runs after the Version 1 plan is accepted, with no feedback into live prices or orders. By default history stays in memory. The game snapshot has no verified persistent campaign ID. Only a process explicitly bound with `V3_FREIGHT_SHADOW_CAMPAIGN` can use disk checkpoints. Live testing with V3 Performance is pending.

The [v0.1 build](ENGINE_RE_NOTES.md) fixed stranded transit capacity and misleading expansion advice. Endpoint, transit, and sea capacity regressions passed. Market and State views share a single capacity report, economy writes recheck world and snapshot revisions, and installation refuses to overwrite foreign loaders. Inspect your current installation before deploying to avoid affecting V3 Performance.

## Priority queue

| Priority | Issue and evidence | Next step and pass criteria |
|---|---|---|
| 1 | [R310 capture and planning](RESULTS.md#r310-weekly-cost-and-detours) took 281–391 ms on the command thread. R314 delivers snapshots together with precomputed facts. The weekly shadow queue is bounded and non-blocking (8 weeks); overflow logs a rate-limited warning and resets the shadow epoch instead of stalling the simulation command thread. | Measure live stage and queue times on 1.15.3. Compare weekly plans and inventory at speeds 1, 3 and 5. |
| 2 | [Price recovery](RESULTS.md#r305-economy-and-chain-testing) restored 265 states in a short run; vanilla caches also showed differences. | Repeat same-save, same-date cross-year stop-write residual checks **and live multiplayer write-refusal verification**, and monitor 10-year Scheme 3B sales share, prices, rail net profit, and convergence. |
| 3 | [A25 performance](RESULTS.md#performance-and-caching) did not pass: all three map-pass deltas exceeded budget and formal Present samples are missing; R312 adds Robin-Hood variable probing, hidden-ImGui skip, and `VRAM PERF` (unmeasured live). | Separate vanilla panel, extension polling, and route-submission costs. Complete six visible windows (`>= 65 s` each) on the same build with P95 delta `<= 2 ms` and simulation slowdown `<= 5%`. |
| 4 | A12 missing port shore-ends, A24 device recovery, and cross-save switching are unverified live (R312 adds `ResizeBuffers` and device-loss teardown offline). | Trace shore-end selection on the current version. New saves must capture a new world snapshot and submit routes; real DXGI device recovery must verify retired resources are not reused. |
| 5 | GORA 4-mod live check used an earlier core build; some deployment and map-mod checks have isolated evidence only. | Re-verify 4-mod GORA, map mods, in-place upgrades, and rollback on the same target build, closing A01–A27 item by item. |

## Latest handoff

- **R314** passed 17 offline C++ suites including 1,520 capacity checks. The six-state cycle carried 150 then 151 units after an expansion from 100 to 101. A constrained coastal corridor carried 20 by sea and 80 by road. Delayed and normal consumers produced the same weekly digests for 20 simulated weeks. Keep transaction prices unchanged until payer deductions, carrier receipts and AI valuation align with [V3 Performance #26](https://github.com/NoFires/victoria3-performance-improvement/issues/26).
- **R305 ([Results](RESULTS.md#r305-economy-and-chain-testing))**: completed default-on SP, hot toggle to read-only, read-only control, and rollback on the Steam installation with V3 Performance `0.5.4` (16 test suites passed; default chain delayed graphics initialization by 9 seconds on the bootstrap thread; local-only test timing). Preserve final snapshot validation and weekly scheduling, and keep re-checking [Master Plan §2.4](MASTER_PLAN.md#24-re-read-by-topic) against original specs 00–03. Public release remains `v0.1.1`; R305–R314 builds stay local until full live re-verification.

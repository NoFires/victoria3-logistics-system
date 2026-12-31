# Current status and next steps

[简体中文](../STATUS.md) | **English** · [Home](../../README.en.md) · [Master plan](MASTER_PLAN.md) · [Results](RESULTS.md) · [Acceptance protocol](BENCHMARKING.md) · [Changelog](CHANGELOG.md)

**2026-12-31 · R309 · [v0.1.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1.1) · Victoria 3 1.15.3**

[R309](RESULTS.md#r309-game-weeks-and-freight-quotes) uses game weeks for single-player plans and checks price data independently of rail capacity. The next priority is to cut command-thread capture and planning costs. Domestic detour volumes are available for validation. Independent pricing and freight settlements remain offline experiments.

The archived `v0.1` player package completed live verification on vanilla `1.15.3` covering the Market tab, filters, State panel, map arrows, same-save reload, and a short simulation run with a clean process exit (`v0.1` defaulted to both economy switches OFF). On `main` from R303 onward, single-player logistics economy writes are enabled by default (`economy_beta=1`, `economy_settle=1`; multiplayer blocks writes). v1 acceptance is not yet complete; v2 stays frozen. Licensed under [MIT + No Capture License (MITNC-1.1)](../../LICENSE).

The [v0.1 build](ENGINE_RE_NOTES.md) fixed stranded transit capacity and misleading expansion advice. Endpoint, transit, and sea capacity regressions passed. Market and State views share a single capacity report, economy writes recheck world and snapshot revisions, and installation refuses to overwrite foreign loaders. Inspect your current installation before deploying to avoid affecting V3 Performance.

## Priority queue

| Priority | Issue and evidence | Next step and pass criteria |
|---|---|---|
| 1 | [New build first-compute overhead](RESULTS.md#performance-and-cost) rose `12.8%`; allocation priority on extreme cyclic graphs needs review. | Measure gate-constraint comparison counts on the same snapshot while preserving endpoint priority, spare-capacity reuse, and 5-factor conservation. |
| 2 | [Price recovery](RESULTS.md#r305-economy-and-chain-testing) restored 265 states in a short run. | Repeat the cross-year comparison and monitor sales share, prices and rail profit over ten years. |
| 3 | [A25 performance](RESULTS.md#performance-and-caching) did not pass: all three map-pass deltas exceeded budget and formal Present samples are missing. | Separate vanilla panel, extension polling, and route-submission costs. Complete six visible windows (`>= 65 s` each) on the same build with P95 delta `<= 2 ms` and simulation slowdown `<= 5%`. |
| 4 | A12 missing port shore-ends, A24 device recovery, and cross-save switching are unverified. | Trace shore-end selection on the current version. New saves must capture a new world snapshot and submit routes; real device recovery must verify retired resources are not reused. |
| 5 | GORA 4-mod live check used an earlier core build; some deployment and map-mod checks have isolated evidence only. | Re-verify 4-mod GORA, map mods, in-place upgrades, and rollback on the same target build, closing A01–A27 item by item. |

## Latest handoff

R305 passed 16 targeted test suites and ran with V3 Performance 0.5.4 on the Steam installation. The default chain waits nine seconds before probing the graphics interface. Startup behavior on other machines remains unverified. See [results](RESULTS.md#r305-economy-and-chain-testing) for the read-only comparison. The build remains local. The current public release is v0.1.1.

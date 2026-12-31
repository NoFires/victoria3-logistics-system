# Current status and next steps

[简体中文](../STATUS.md) | **English** · [Home](../../README.en.md) · [Master plan](MASTER_PLAN.md) · [Results](RESULTS.md) · [Acceptance protocol](BENCHMARKING.md) · [Changelog](CHANGELOG.md)

**2026-12-31 · R310 · [v0.1.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1.1) · Victoria 3 1.15.3**

[R310](RESULTS.md#r310-weekly-cost-and-detours) reduces median capture and planning time by 34.4% in matched samples and fixes how goods share detours. Four speed settings agreed over 14 days. Speeds 3 and 5 agreed over 70 days on plan summaries and sampled state fields. In-game prices still use the state MAPI adjustment. Independent quotes for partial loads and freight payments remain offline experiments.

The archived `v0.1` player package completed live verification on vanilla `1.15.3` covering the Market tab, filters, State panel, map arrows, same-save reload, and a short simulation run with a clean process exit (`v0.1` defaulted to both economy switches OFF). On `main` from R303 onward, single-player logistics economy writes are enabled by default (`economy_beta=1`, `economy_settle=1`; multiplayer blocks writes). v1 acceptance is not yet complete; v2 stays frozen. Licensed under [MIT + No Capture License (MITNC-1.1)](../../LICENSE).

The [v0.1 build](ENGINE_RE_NOTES.md) fixed stranded transit capacity and misleading expansion advice. Endpoint, transit, and sea capacity regressions passed. Market and State views share a single capacity report, economy writes recheck world and snapshot revisions, and installation refuses to overwrite foreign loaders. Inspect your current installation before deploying to avoid affecting V3 Performance.

## Priority queue

| Priority | Issue and evidence | Next step and pass criteria |
|---|---|---|
| 1 | [Weekly capture and planning](RESULTS.md#r310-weekly-cost-and-detours) still take 281–391 ms on the command thread. | Profile both stages and recheck priority, sea limits and conservation of all five loss categories on congested cyclic networks. |
| 2 | [Price recovery](RESULTS.md#r305-economy-and-chain-testing) restored 265 states in a short run. | Repeat the cross-year comparison and monitor sales share, prices and rail profit over ten years. |
| 3 | [A25 performance](RESULTS.md#performance-and-caching) did not pass: all three map-pass deltas exceeded budget and formal Present samples are missing. | Separate vanilla panel, extension polling, and route-submission costs. Complete six visible windows (`>= 65 s` each) on the same build with P95 delta `<= 2 ms` and simulation slowdown `<= 5%`. |
| 4 | A12 missing port shore-ends, A24 device recovery, and cross-save switching are unverified. | Trace shore-end selection on the current version. New saves must capture a new world snapshot and submit routes; real device recovery must verify retired resources are not reused. |
| 5 | GORA 4-mod live check used an earlier core build; some deployment and map-mod checks have isolated evidence only. | Re-verify 4-mod GORA, map mods, in-place upgrades, and rollback on the same target build, closing A01–A27 item by item. |

## Latest handoff

Preserve final snapshot validation and scheduling by game week. Before settlement, verify origin quotes, trading parties, carrier receipts, save recovery and investment valuation with [V3 Performance #26](https://github.com/NoFires/victoria3-performance-improvement/issues/26). R310 remains local. The public release is v0.1.1.

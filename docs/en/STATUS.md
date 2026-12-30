# Current status and next steps

[简体中文](../STATUS.md) | **English** · [Home](../../README.en.md) · [Master plan](MASTER_PLAN.md) · [Results](RESULTS.md) · [Acceptance protocol](BENCHMARKING.md) · [Changelog](CHANGELOG.md)

**2026-12-30 · R303 · [v0.1](https://github.com/NoFires/victoria3-logistics-system/releases/tag/v0.1) · Victoria 3 1.15.3**

The archived `v0.1` player package completed live verification on vanilla `1.15.3` covering the Market tab, filters, State panel, map arrows, same-save reload, and a short simulation run with a clean process exit (`v0.1` defaulted to both economy switches OFF). On `main` from R303 onward, single-player logistics economy writes are enabled by default (`economy_beta=1`, `economy_settle=1`; multiplayer blocks writes). v1 acceptance is not yet complete; v2 stays frozen. Licensed under [MIT + No Capture License (MITNC-1.1)](../../LICENSE).

The [v0.1 build](ENGINE_RE_NOTES.md) fixed stranded transit capacity and misleading expansion advice. Endpoint, transit, and sea capacity regressions passed. Market and State views share a single capacity report, economy writes recheck world and snapshot revisions, and installation refuses to overwrite foreign loaders. Inspect your current installation before deploying to avoid affecting V3 Performance.

## Priority queue

| Priority | Issue and evidence | Next step and pass criteria |
|---|---|---|
| 1 | [New build first-compute overhead](RESULTS.md#performance-and-cost) rose `12.8%`; allocation priority on extreme cyclic graphs needs review. | Measure gate-constraint comparison counts on the same snapshot while preserving endpoint priority, spare-capacity reuse, and 5-factor conservation. |
| 2 | [Price recovery](RESULTS.md#economy-writes-and-stop-write-residuals) still shows residuals. Scheme 3B lacks a 10-year live test. | Track same-state vanilla recalculation, live sales ratio, prices, and railway net profit on an isolated copy. Explain normal refresh cycles and residuals first; do not add unverified state-wide back-writes. |
| 3 | [A25 performance](RESULTS.md#performance-and-caching) did not pass: all three map-pass deltas exceeded budget and formal Present samples are missing. | Separate vanilla panel, extension polling, and route-submission costs. Complete six visible windows (`>= 65 s` each) on the same build with P95 delta `<= 2 ms` and simulation slowdown `<= 5%`. |
| 4 | A12 missing port shore-ends, A24 device recovery, and cross-save switching are unverified. | Trace shore-end selection on the current version. New saves must capture a new world snapshot and submit routes; real device recovery must verify retired resources are not reused. |
| 5 | GORA 4-mod live check used an earlier core build; some deployment and map-mod checks have isolated evidence only. | Re-verify 4-mod GORA, map mods, in-place upgrades, and rollback on the same target build, closing A01–A27 item by item. |

## Latest handoff

**R303** fully aligned the repository with `V3 performance improve` conventions (one-step extract installation, Win64 CI auto-release, `MITNC-1.1` license, concise `AGENTS.md`, and complete `docs/en/` bilingual documentation) and switched single-player logistics economy writes to enabled by default (`economy_beta=1`, `economy_settle=1`, dropping experimental framing while keeping multiplayer hard-blocked and allowing opt-out to read-only in `freight.ini` or the debug overlay): updated `native/src/native_economy_write.h`, `native/src/overlay.cpp`, and `native/test/economy_controls_tests.cpp`; fixed the 64-bit parameter-truncation bug in `GetFileVersionInfoByHandle` in `native/src/proxy.cpp` and added `GetFileVersionInfoByHandle` parity and renamed `version_orig.dll` loader regressions to `tools/test_freight_loader.py`; added `-Toolchain` / `V3_TOOLCHAIN` auto-discovery and host Python capture to `native/build.ps1` and removed unused 32-bit `hde32.c`; added root `LICENSE` (`MITNC-1.1`), the full `docs/en/` English guide set, `tools/package_release.py`, `tools/release_notes.py`, `tools/test_release_packaging.py`, and `.github/workflows/release.yml` (pushing `v*` tags automatically builds and publishes the one-step `version.dll` + `freight/` archive and `SHA256SUMS.txt`); streamlined `AGENTS.md` and synced both READMEs. Local signed-off `v0.1` binaries in `dist/` remain untouched (`main` passed offline build and unit-test regressions, pending live verification of default-on economy and V3 Performance chain coexistence after the next release). See [Results](RESULTS.md) for `v0.1` verified scope and [Changelog](CHANGELOG.md) for history.

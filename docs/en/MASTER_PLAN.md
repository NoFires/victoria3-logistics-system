# Freight Master Plan

[简体中文](../MASTER_PLAN.md) | **English** · [Home](../../README.en.md) · [Status](STATUS.md) · [Contributing](CONTRIBUTING.md) · [Benchmarking](BENCHMARKING.md) · [Results](RESULTS.md)

## 1. Product Goals

Help players see where goods originate, which corridors carry them, and where bottlenecks occur directly inside Victoria 3's vanilla Market, State, and Goods panels, with Logistics Access price impact and local `transportation` buy orders enabled by default in single-player mode (disable in `freight.ini` to switch back to read-only). Delivery ships two DLLs: bootstrap (`version.dll`) and core (`freight/freight.dll`).

| Scope | Capabilities to deliver | Constraints |
|---|---|---|
| Phase 1 Visualization | Vanilla search, categories, sorting, hover, tooltips, show/hide, and native `CArrow` map ribbons | Filters change presentation only. International trade keeps vanilla quantities and selected routes; domestic corridors are explicitly labeled as model allocations. |
| Phase 2 *Logistics Rewrite* v1 | Bidirectional Logistics Access, state and sea capacity, two independent economy switches, and shortfall causes | Active development mainline. Enabled by default in single-player (`beta=1`, `settle=1`); disable in `freight.ini` to switch back to read-only; verify single-player, world, plan, and live spare supply before writing. |
| Version 2 | Per-good freight weights, real fee deduction, water-transport revenue, pre-build previews, international transit, terrain & war | See [Economy Design §8](ECONOMY_DESIGN.md#8-version-2-roadmap). Frozen until v1 Stages 1–4 pass full acceptance and ship. |

## 2. Requirements and Source Materials

### 2.1 Onboarding

On first takeover, read this plan, [Economy Design](ECONOMY_DESIGN.md), and the four original starter documents below in full, followed by [AGENTS.md](../../AGENTS.md), [Contributing](CONTRIBUTING.md), and [Status](STATUS.md). Cross-check [Architecture](ARCHITECTURE.md), [Engine Notes](ENGINE_RE_NOTES.md), [Benchmarking](BENCHMARKING.md), and [Results](RESULTS.md) as needed.

### 2.2 Precedence

Latest user instructions take top priority, followed by this Master Plan and Economy Design, and then the frozen starter documents. Implementation ground truth is always the current source code, target binary, and same-build live measurements. Record any discrepancy while clearly separating requirements, current behavior, and missing evidence. Prior session processes, approvals, deployments, and push state do not carry over via docs.

### 2.3 Confirmed Tradeoffs

- Production UX uses vanilla panels, reusing verified search, category, sorting, price, right-click, and goods tooltip behaviors. ImGui stays closed by default for diagnostics only. No external launcher resource Mod is required.
- International trade follows the game's selected sea routes and canal access rather than recomputing sea paths on a static graph. Domestic flows allocate over active same-market connections. Unknown values, known zeros, and missing geometry are kept distinct. Map overhauls rebuild identity from loaded definitions, provinces, railways, ports, and splines and reject mismatched cached graphs.
- The 2026-10-22 reference video sets the filter → overview → good-detail workflow, five-band heat scale, tiered ribbon widths, and zero stale-line residue after switching goods. Demo numbers are not for calibration. Production panels report commodity quantities, list distance work separately as a model metric, and measure railway length in `MU`.
- Domestic Freight tracks target, satisfied, and unmet demand per base good without recursion. Version 1 registers no new game good. International volume, domestic allocation, and capacity accounting remain separate; see [Architecture](ARCHITECTURE.md).
- Automated verification isolates user desktop, settings, and saves. Confirm allowed experiment scope per task, and continue independent offline work if the game environment is busy.

### 2.4 Re-read by topic

The original starter package is preserved as historical requirements. Its relative paths, prototype commands, and discovery notes reflect that snapshot only; see [Contributing](CONTRIBUTING.md) for current build and test steps.

[Archive overview](../archive/README.md) · [00 Start Here](../archive/starter/00_START_HERE.md) · [01 Implementation Prompt](../archive/starter/01_IMPLEMENTATION_PROMPT.md) · [02 Native Discovery](../archive/starter/02_NATIVE_DISCOVERY.md) · [03 Testing & Troubleshooting](../archive/starter/03_TESTING_AND_TROUBLESHOOTING.md) · [Package Manifest](../archive/starter/PACKAGE_MANIFEST.txt)

Re-read the mapped source files in full before starting a new topic or P-stage, recovering context, absorbing requirement changes, or discovering broken ABI/lifetime assumptions. Take the union for cross-cutting tasks; skip redundant re-reads across consecutive small edits. Record read scope, constraints, discrepancies, and minimum pass criteria at handoff.

| Topic | Starter docs | Focus sections |
|---|---|---|
| Onboarding P0, deploy P1, delivery P7 | 00, 01, 02, 03 | Inspect and record, What success means, Required deliverables, Test in layers, Reporting completion |
| Vanilla & debug UI P5 | 01, 03 | Bring up ImGui, Architecture and ownership, Language-neutral control flow, Known symptoms |
| Snapshot, allocation P4, threading & lifetime | 01, 02, 03 | Architecture and ownership, Freight overlay behavior, What success means, non-automated boundaries, layered testing |
| CArrow P2, map & rivers P3, widths & colors P6 | 01, 02, 03 | Construction, constant buffers, submit context, Geography and route fidelity, Discovery recipes, Creating a local arrow type, Known symptoms |
| 3-tier cache, scheduling, performance P3 | 01, 03 (add 02 for map work) | Full Performance requirements section, ownership & control flow, Offline helper tests, Performance measurement, Known symptoms |
| Handoff discipline | 00, 01, 03 | Validation of this handoff, Inspect and record, Required deliverables, Reporting completion |

## 3. Phase 1 Acceptance Order

Dependencies and minimum gates below must be rebound on the same build via [Benchmarking](BENCHMARKING.md) after every binary change.

| Stage | Minimum pass criteria |
|---|---|
| P0 Baseline | Traceable build identity, code diff, known limits, and recoverable external backups. |
| P1 Loading | Valid exports, embedded assets, and early VFS mount; safe disable on unknown builds; clean rollback. |
| P2 Single native ribbon | Verified ABI, storage, and threading; draws independently without calibration objects; submits once per target pass. |
| P3 Geography & caching | Routing, distance, and drawing share the same real splines across reversals, rivers, ports, seams, map overhauls, and breaks; bounded pool and frame budgets. |
| P4 Snapshot & allocation | Safe copy with consistent identity and generation; conservation, traceability, market isolation, and no stale-world resurrection. |
| P5 Interface | Complete production workflow with debug UI closed; preserves vanilla window lifecycle, EN/ZH search, goods navigation, and focus. |
| P6 Presentation | Fixed width tiers, colors, denominators, and railway deduplication; filters never mutate allocations. |
| P7 Delivery | Single build satisfies A01–A27, performance, memory, device reset, install, and rollback with version, hashes, evidence, and limits. |

## 4. Gameplay Review Candidate

**Critical-good dependency.** Explain on a state's good row that "out of 100 allocated coal, 80 pass through State A." Deduplicates transit states per domestic shipment while excluding origin and destination states. Because corridors overlap, per-state percentages do not sum to 100%; volume lacking path evidence is listed separately as unknown. Useful for comparing industrial concentration across transit corridors, not as a blockade cut-off predictor. Discussion candidate only—not scheduled.

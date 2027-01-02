# Warehouse System Feasibility and Architecture Design (v3 Frozen Specification)

[简体中文](../WAREHOUSE_DESIGN.md) | **English** · [Home](../../README.en.md) · [Master Plan](MASTER_PLAN.md) · [Architecture](ARCHITECTURE.md) · [Economy Design](ECONOMY_DESIGN.md) · [Economy Proposal](ECONOMY_PROPOSAL.md) · [Engine Notes](ENGINE_RE_NOTES.md) · [Status](STATUS.md)

> **Document Status and Evidence Boundary (Victoria 3 `1.15.3` + V3ModFramework `v0.6.0+` / `c4b329e` Baseline)**
>
> - **Specification version**: This document is the frozen **v3 complete feasibility and architecture specification** after multi-round adversarial red-team review and Gate-1 verification. It aligns field-for-field with the offline deterministic C++20 engine `native/src/warehouse_model.h`, multi-branch sidecar persistence `native/src/warehouse_persistence.h`, 15-category offline test suite `native/test/test_warehouse_model.cpp`, and the cross-module dual-mode POD contract locked with `docs/en/ECONOMY_ROADMAP_V2.md`.
> - **Delivered scope (Stage 0)**: This milestone delivers only the standalone offline C++20 fixed-point model, save-isolation sidecar persistence layer, offline regression tests, and these bilingual design documents. It makes **zero changes** to Version 1 default single-player economy writes (`economy_beta=1`, `economy_settle=1`), the standalone transitional build (`version.dll` + `freight/freight.dll`), or dual-flag multiplayer fail-closed guards.
> - **Explicitly unverified / pending reverse-engineering boundaries**: On the `1.15.3` baseline, the repository has **not** reverse-engineered a `CStateMarketData` modifier sell-order sub-table offset, has **no** verified write offset for national treasury or building cash reserves, has **no** `.v3` save serialization hook, and has **no** cross-process stable campaign ID or `.v3` filename export. Live two-sided order injection (Stage 2) and full double-entry monetary neutrality (Stage 3) remain frozen behind their hard gates and are never enabled prematurely.

---

## 1. Problem Statement and Product Positioning

Vanilla Victoria 3 uses a flow-only weekly economy: unused weekly supply disappears immediately, while any shortfall immediately triggers price spikes and input-shortage penalties without an inter-week physical buffer. Once logistics capacity caps, naval blockades, and multi-week transit are added, four concrete gameplay and economic pain points emerge:

1. **War blockade and maritime cutoff buffering**: Overseas colonial states, island fortresses (such as Singapore, Malta, or Gibraltar), and isolated islands suffer `seaAccessFixed -> 0` under full naval blockade. Without pre-positioned local stock, week 1 of war triggers severe shortage penalties and military production collapse. Warehousing aims to provide a bounded **2–8 week** survival buffer from pre-war stockpiling.
2. **Inter-week military and strategic stockpiling**: During peace, unmobilized demand for `small_arms`, `artillery`, and `ammunition` is tiny, then surges several-fold on mobilization. Warehousing enables gentle peacetime accumulation of military goods plus strategic staples (`grain`, `coal`, `iron`, `steel`) and controlled wartime release to smooth mobilization shockwaves.
3. **Transition window when conscription or war halves transport capacity**: Wartime railway labor loss, port damage, or route disruption can sharply cut total and maritime capacity (`C_total` / `C_sea`); local physical inventory gives industry time to adjust production methods or expand transport.
4. **Peak-shaving across trade and construction cycles**: Bounded intake and release outside a wide hysteresis deadband dampen transient extreme price spikes without distorting long-run supply-demand equilibrium.

### 1.1 Non-Goals and Hard Red Lines

- **No treasury arbitrage money printer**: Without verified treasury or building cash-reserve write offsets, buy-low/sell-high price spreads are never credited to treasury and zero-cost perpetual subsidies are strictly forbidden.
- **No `.v3` save mutation or vanilla file overwrites**: Original `.v3` saves are never written, and vanilla or GORA `1.4.9` game assets are never overwritten.
- **No regression to standalone builds or multiplayer 0-OOS**: Both the warehouse math engine and sidecar persistence must run 100% independently of V3MF; multiplayer or unverifiable single-player sessions always fail closed.
- **No interference with Version 1 economy quotas**: Warehouse settings use an independent `warehouse_*` prefix, never enter [native/src/native_economy_write.h](../../native/src/native_economy_write.h) or reuse `economy_*` keys, and never consume Version 1 Scheme 3B's `< 2%` railway `transportation` buy-order budget.

---

## 2. Fixed-Point Physical and Economic Mathematical Model

To guarantee **bit-exact determinism** across toolchains (MSYS2 UCRT64 GCC, MSVC 2022, portable Zig Clang), game speeds, and sessions, the core warehouse engine forbids `double`/`float` and forbids bare `__int128`.

### 2.1 Global Fixed-Point Scales, Portable 128-bit Arithmetic, and Self-Contained Physical Table

#### Global Scale Constants (Aligned Across Economy v2 and Warehousing)

| Constant | Value | Semantics and Naming Suffix |
|---|---:|---|
| `kWarehouseQuantityScale` | `1,000` | All quantities, capacities, occupied space, throughput, and stock use **`*Milli`** (`1` order unit = `1,000`) |
| `kWarehouseRateScale` | `100,000` | All prices, monetary amounts, upkeep, ratios, weights, sea access, and coverage weeks use **`*Fixed`** (`£1` or `100%` = `100,000`) |
| `kWarehouseSpaceScale` | `1,000` | Per-good storage space factors use **`*Milli`** (`1.0` standard space unit = `1,000`) |

#### Portable Signed/Unsigned 128-bit Arithmetic and Zero External Coupling

- **Header isolation**: `native/src/warehouse_model.h` is a pure standard C++20 header-only unit (namespace `v3`). It **must never `#include "freight_goods_profile.h"`, `freight.h`, Win32, or V3MF headers** (`freight_goods_profile.h` depends on `freight.h` and uses `double` with `0.0` durable loss).
- **Portable 128-bit helpers (`namespace warehouse_detail`)**: Uses `__extension__ __int128` / `unsigned __int128` under `#if defined(__SIZEOF_INT128__)` and pure C++20 64-bit decomposition on MSVC/other compilers. Provides **signed** `MulDivFloorI64`, `MulDivCeilI64`, `MulDivTruncI64`, and saturating arithmetic so potentially negative `realEntityCashWindfallFixed` and `marketCashWindfallFixed` values never wrap or trigger UB even at 100M+ population scales.

#### Storability Filter, Self-Contained 50+ Goods Table, and Ceiling Space Accounting

1. **Dynamic non-storable exclusion**: Any good with `localOnly || !tradeable || fixedPrice` at runtime (including `transportation`, `electricity`, `services`, `merchant_marine`, `gold`, and custom mod local services) has `storable = false`. The engine keys strictly by stable string `goodKey` and never hardcodes a good count or load-order-sensitive `goodId`.
2. **Self-contained 50+ vanilla goods `int64_t` fallback table**: Covers all vanilla tradeable and local goods with fixed-point `spaceFactorMilli` and weekly base decay rate `baseStorageLossRateFixed` (`100,000 = 100%`):

| Good Category | Representative `goodKey` | Default `baseStorageLossRateFixed` | Stage 2 Live Auto-Order Policy |
|---|---|---:|---|
| Highly perishable (seafood) | `fish` | `5,000` (`5.00%/week`) | **Hard-blocked from auto-buy** (`>= 1,500`) |
| Highly perishable (meat/produce) | `meat`, `fruit` | `4,000` (`4.00%/week`) | **Hard-blocked from auto-buy** (`>= 1,500`) |
| Moderately perishable (processed food) | `groceries` | `1,500` (`1.50%/week`) | **Hard-blocked from auto-buy** (`>= 1,500`) |
| Dry staples | `grain` | `500` (`0.50%/week`) | Allowed under bounded controls |
| Dry cash crops | `sugar`, `tobacco` | `300` (`0.30%/week`) | Allowed under bounded controls |
| Dry beverages | `coffee`, `tea` | `200` (`0.20%/week`) | Allowed under bounded controls |
| Durable industrial / military / consumer goods | `coal`, `iron`, `steel`, `tools`, `small_arms`, `artillery`, `ammunition`, `oil`, `rubber`, etc. | `100` (`0.10%/week`, ~`5.07%/year`) | Allowed under bounded controls (configurable `[0, 99999]`) |
| Unknown Workshop goods (fallback) | Any unlisted tradeable non-fixed-price good | `spaceFactorMilli = 1,000`, `baseStorageLossRateFixed = 100` (`0.10%/week`) | Allowed (overridable via `warehouse_good_<key>_*`) |

3. **Ceiling space occupancy** (prevents small quantities from truncating to zero occupied space):

$$\text{spaceMilli}(q_{\text{milli}}, g) = \text{MulDivCeilI64}\big(q_{\text{milli}},\ \text{spaceFactorMilli}(g),\ 1000\big)$$

---

### 2.2 Orthogonal Deduplicated State Capacity and Overflow Evacuation

Vanilla `grossInfra` already includes `railInfra`. To prevent railway double-counting, 0-railway start deadlocks, overhaul-mod building-key zeroing, negative infrastructure anomalies, and megastate overflow, state storage capacity uses strict clamping and orthogonal decomposition:

```text
grossNonNeg  = max(0, grossInfraMilli)
railClamped  = clamp(railInfraMilli, 0, grossNonNeg)
nonRailGross = grossNonNeg - railClamped
portClamped  = max(0, portLevel)
depotClamped = max(0, depotLevel)

C_wh_raw(s)  = 4 * nonRailGross
             + 10 * railClamped
             + 80000 * portClamped
             + 250000 * depotClamped        // unit: milli
C_wh(s)      = min(C_wh_raw(s), 100000000)  // hard cap: 100,000 standard space units
```

- **0-railway resilience and overhaul-mod safety**: Inland states with zero railways still receive base local granary/depot space from `nonRailGross` (e.g., `3,000 milli` → `12,000 milli` = 12 units). If an overhaul mod renames railway or port keys so `railClamped = 0`, that infrastructure remains inside `nonRailGross` at `4x` rather than collapsing to zero.
- **Per-good share caps without forced deletion**: A single good may occupy at most `35%` of state warehouse capacity in normal operation, rising to `50%` for military goods in wartime or under explicit player targets. **Tightening share caps or shifting priority toward military goods never deletes or evaporates existing food or industrial stock**; lower-priority goods simply pause new intake and vacate space naturally via release and decay.
- **Fallback input protection**: When `grossInfraFallback == true`, the state fails closed by **freezing all intake and release for that week**, preserving existing stock under regular decay only.
- **Port/railway demolition overflow handling (no refund exploit)**: When capacity shrinks so `occupiedSpaceMilli > C_wh(s)`, the state sets `overflowEvacuation = true` with **zero monetary refund**, applies extra open-air decay `+5,000` (`+5%/week`) to overflow risk, prioritizes surplus goods in the throughput-capped release pool, and **locks all new intake statewide until `occupiedSpaceMilli <= C_wh(s)` plus `4` additional cooldown weeks** (tracked persistently via `overflowCooldownRemaining`).

---

### 2.3 Strict Mass Conservation, Minimum Small-Stock Decay, and EMA Strategic Floor

#### Four-Step Deterministic Weekly Transition

For every `(stateId, goodKey)` at each game-week boundary `t -> t + 1` (`week = hour / 168`):

1. **Opening decay (closes zero-decay small-stock exploit)**:
   Let `effectiveRate = clamp(baseLoss + overflowExtraLoss, 0, 99999)`. Whenever `stock_t > 0` and `effectiveRate > 0`, decay rounds **up with a `>= 1 milli` floor**:
   $$\text{decay}_t = \text{clamp}\Big(\text{MulDivCeilI64}(\text{stock}_t,\ \text{effectiveRate},\ 100000),\ 1,\ \text{stock}_t\Big)$$
   This eliminates permanent zero-decay storage on `< 1,000 milli` micro-lots.
2. **Available opening stock**: `avail_t = stock_t - decay_t` (`0 <= avail_t <= stock_t`).
3. **Mutually exclusive intake/release**: In the same week, `in_t == 0 || out_t == 0` is strictly enforced per `(state, good)`.
4. **Closing mass-conservation invariant**:
   $$\text{stock}_{t+1} = \text{stock}_t + \text{in}_t - \text{out}_t - \text{decay}_t$$
   Every update asserts `stock_{t+1} >= 0`, `decay_t <= stock_t`, and `conservationErrorMilli == (stock_{t+1} - stock_t) - (in_t - out_t - decay_t) == 0` at both per-slot and global levels; any violation fails closed for the week.

#### Persisted Slot State and EMA + Military Strategic Floor

`WarehouseSlotState` is maintained and serialized per `(stateId, goodKey)`:
- `stockMilli`: closing physical stock;
- `emaDemandMilli`: exponentially smoothed weekly demand baseline (`λ = 20%`, initialized to `baseBuy_0` on week 0) to damp single-week spikes and bullwhip oscillation;
- `cooldownWeeks`: remaining direction-reversal cooldown weeks;
- `lastDirection`: last non-zero direction (`None` / `Intake` / `Release`);
- `uint32_t weeksSinceLastRelease`: consecutive weeks without actual release (resets to `0` on release, saturating `+1` per non-release week; persisted across save/load so the 4-week decay-black-hole guard is never lost);
- `pendingInboundMilli`: reference in-transit inbound replenishment for Mode B reconciliation;
- `lastTouchedSeq`: monotonic logical sequence number (zero wall-clock dependence).

To solve peacetime unmobilized `baseBuy ≈ 0` leaving arsenals empty on day 1 of war, military goods (`category == Military`) combine EMA demand with a strategic floor:

$$\text{targetStockMilli} = \max\Big(\text{MulDivFloorI64}(\text{targetWeeksFixed},\ \text{emaDemandMilli},\ 100000),\ \text{strategicFloorMilli}\Big)$$

where `strategicFloorMilli` defaults to `15%` of the good's available per-good state capacity quota (adjustable by player or AI).

---

### 2.4 Throughput Caps, Dual-Source Eligible Bases, and Weighted-`w` Integer Binary Search

#### State and Per-Good Throughput Caps

- **Normal statewide throughput**: Total weekly occupied space moved (intake + release) is capped at `25% * C_wh(s)`; under emergency/blockade release, the release side expands temporarily to `50% * C_wh(s)`.
- **Shared throughput and capacity priority**: Emergency military/staple release > overflow evacuation > normal high-price release > normal low-price intake.
- **Per-good normal turnover**: Weekly intake or release for a single good is capped at `50%` of its per-good target space cap.

#### Mode A Exact Isolated-Blockade Weight and `S_elig` / `D_elig`

If intake were bounded solely by `stateBaseSell` and release solely by `stateBaseBuy`, consumer hubs and island fortresses (`stateBaseSell == 0`, e.g., London, Singapore, Malta) could never stockpile in peacetime, and pure resource-extracting states (`stateBaseBuy == 0`) could never release into a scarce market. Version 3 explicitly introduces clean market baselines `(marketBaseSellMilli, marketBaseBuyMilli)`, vanilla price-blend weight `priceWeightFixed` (`w ∈ [0, 100000]`), `seaAccessFixed` (`std::optional<int64_t>`), and `bool hasLandConnection = true`:

```text
isolatedByBlockade = (seaAccessFixed.has_value() && *seaAccessFixed == 0 && !hasLandConnection)
wAccFixed          = isolatedByBlockade ? 0 : clamp(priceWeightFixed, 0, 100000)
```

Mode A defines access-weighted eligible supply and demand bases:

$$S_{\text{elig}} = S_{\text{state}} + \left\lfloor \frac{w_{\text{acc}} \cdot \max(0,\ S_{\text{mkt}} - S_{\text{state}})}{100000} \right\rfloor,\qquad D_{\text{elig}} = D_{\text{state}} + \left\lfloor \frac{w_{\text{acc}} \cdot \max(0,\ D_{\text{mkt}} - D_{\text{state}})}{100000} \right\rfloor$$

- **Peacetime consumer hubs / island fortresses**: With `wAccFixed > 0`, `S_elig` enables bounded peacetime stockpiling from an abundant market.
- **Fully blockaded overseas islands**: When `seaAccessFixed == 0 && !hasLandConnection`, `wAccFixed = 0` forces `S_elig == S_state` and `D_elig == D_state`, eliminating phantom cross-sea buying while preserving local production on large self-producing islands.
- **Pure producer states**: High market scarcity allows smooth market release via `D_elig`.
- (In **Mode B** coupled with Economy v2, local self-intake stays `<= max(0, opSurplus)`, consumer states replenish via Economy v2 Tier 2 low-priority physical shipments arriving after transit delay/loss, and producer states release via `maxExportReleaseMilli` paying real inter-state capacity and freight.)

#### Exact Weighted-`w` 75% Vanilla Price Curve and Pure-Integer Binary Search

Under vanilla Victoria 3 (`0xC8DA50`), single-pool prices lie in `[0.25 P_0, 1.75 P_0]`: for $S \ge D$, $P(S, D) = P_0 \cdot (1 - 0.75 \cdot \min(1, (S - D) / D))$; for $D > S$, $P(S, D) = P_0 \cdot (1 + 0.75 \cdot \min(1, (D - S) / S))$ (clamped at bounds when $S = 0$ or $D = 0$). Blended local price is:

$$P_{\text{local}}(\Delta) = \text{MulDivFloorI64}\big(w,\ P_{\text{mkt}}(\Delta),\ 100000\big) + \text{MulDivFloorI64}\big(100000 - w,\ P_{\text{state}}(\Delta),\ 100000\big)$$

Because $P_{\text{local}}$ is monotonically non-decreasing in buy delta $\Delta B$ and monotonically non-increasing in sell delta $\Delta S$, the engine replaces approximate closed-form inversions with **deterministic pure-integer binary search** (`SolvePriceBoundedBuyDeltaMilli` / `SolvePriceBoundedSellDeltaMilli`, at most `30` iterations, `< 150 ns`) over $[0, \Delta_{\max}]$, finding the exact largest integer $\Delta^*$ that never pushes $P_{\text{local}}$ past $P_{\text{buy\_max}}$ or below $P_{\text{sell\_min}}$ across every $w \in [0, 1]$ and `0.25` / `1.75` saturation kink.

---

### 2.5 Macro Cash-Windfall Honesty, 3-Layer Decay Black-Hole Interlock, and Mandatory Stage 2 Upkeep

#### Acknowledging the Macro Windfall Without Fiscal Write Offsets

Before Victoria 3 `1.15.3` has verified treasury or building cash-reserve write offsets, pure order injection shifts real-entity net cash flow:

$$\Pi_{\text{real}} = (S_{\text{real}} - D_{\text{real}}) \cdot P$$

Injecting buy orders during surplus ($S_{\text{real}} > D_{\text{real}}$, raising $P$) and sell orders during shortage ($D_{\text{real}} > S_{\text{real}}$, lowering $P$) both expand $\Pi_{\text{real}}$. Left unchecked, weekly full-stock replenishment of decaying goods would create a "decay black-hole perpetual subsidy" paying upstream producers out of thin air.

Version 3 enforces **first-class dual-scope windfall auditing + five hard safeguards**:

1. **Dual-scope macro windfall auditing** (computed on every `WarehouseOrderDelta` and `WarehouseWeekResult`):
   - State-level real-entity windfall:
     $$\text{realEntityCashWindfallFixed} = \text{MulDivTruncI64}\big(S_{\text{state}} - D_{\text{state}},\ P_{\text{local,post}} - P_{\text{local,base}},\ 1000\big)$$
   - Market-wide spillover windfall (closes cross-state price-spillover blind spots):
     $$\text{marketCashWindfallFixed} = \text{MulDivTruncI64}\big(S_{\text{mkt}} - D_{\text{mkt}},\ P_{\text{mkt,post}} - P_{\text{mkt,base}},\ 1000\big)$$
   - Upkeep-adjusted net injection: `netMacroInjectionFixed = realEntityCashWindfallFixed - upkeepCostFixed`, aggregated alongside `totalMarketCashWindfallFixed`.
2. **Three-layer decay black-hole interlock**:
   - **Rule 1 — High-decay goods blocked from live auto-buy**: Any good with `baseStorageLossRateFixed >= 1500` (`>= 1.5%/week`, covering `fish`, `meat`, `fruit`, `groceries`) is **hard-blocked from automatic buy injection in Stage 2** (allowed only in Stage 1 shadow observation or Stage 3 real-debit / building-pack modes).
   - **Rule 2 — Overflow evacuation statewide buy lock**: Any capacity shrinkage or arriving shipment triggering `overflowEvacuation == true` locks all new intake statewide until `occupiedSpaceMilli <= maxCapacityMilli` plus **`4` additional cooldown weeks**, blocking "demolish railway → open-air decay → re-buy subsidy" loops.
   - **Rule 3 — 80% hysteresis top-up + anti-decay-refill lock**: For any `(state, good)`, if `stock >= 80% * targetStock` and `weeksSinceLastRelease >= 4`, **pure decay-replacement buy orders are hard-forbidden**. Stock must drift naturally below `80% * targetStock` or undergo real release before bounded replenishment resumes.
3. **Independent `< 1.0%` statewide sales hard cap**: Total Stage 2 warehouse buy-order value across all goods in a state stays strictly `< 1.0% * stateBuildingSalesFixed`, strictly separated from Version 1 Scheme 3B's `< 2.0%` railway budget (zero encroachment on 3B).
4. **Mandatory Stage 2 real upkeep loop (non-optional)**: Enabling Stage 2 live writes requires binding one of two real upkeep channels:
   - **Path 2A (pure C++)**: Convert occupied-space and handling upkeep into extra local `transportation` buy orders `upkeepTransportBuyMilli`, **strictly prioritized behind Version 1 Scheme 3B** (consuming only leftover `< 2.0%` headroom, never reducing 3B writes; when headroom runs out, non-emergency warehouse intake throughput scales down proportionally so free warehousing is impossible).
   - **Path 2B (optional content pack)**: Pay upkeep through native fiscal/employment costs via an optional `building_logistics_warehouse` building.
5. **Honest positioning**: Stage 2 live two-sided injection (still gated on reverse-engineering the sell-order sub-table) is positioned as an **opt-in, default-OFF single-player strategic buffer**; full 100% double-entry monetary neutrality merges with Economy v2 Stage 3 (`docs/en/ECONOMY_ROADMAP_V2.md`).

---

### 2.6 Seven-Layer Anti-Arbitrage Interlock and Configuration Rules

1. **No treasury arbitrage payout**: Live mode never injects buy/sell spread profits into treasury; offline accounting verifies that under 52-week oscillating prices, deadbands + upkeep + handling + decay + price feedback hold net arbitrage profit `<= 0`.
2. **Mandatory hysteresis deadband**: `ParseWarehouseConfig` enforces `sellPriceFloorFixed - buyPriceCeilingFixed >= 15% * P_0` (trade default: buy `<= 0.90 P_0`, sell `>= 1.15 P_0`, 25% deadband; strategic military default: buy `<= 1.00 P_0`, sell `>= 1.25 P_0`, 25% deadband), clamping invalid narrower deadbands fail-closed with a warning.
3. **Same-week mutual exclusion + direction-reversal cooldown**: Same-week buy and sell are mutually exclusive; reversing direction triggers `cooldownWeeks = 2` (only emergency/blockade release may bypass `Intake -> Release`, never `Release -> Intake`).
4. **Weighted-`w` exact integer binary search**: A single week's order never overshoots its own ceiling or floor, preventing cobweb oscillation.
5. **Clean vanilla baselines**: Decisions anchor exclusively on uncontaminated `CState+0x170` (base buy) and `CState+0x1D0` (building sell), never on polluted totals (`+0x80` / `+0xD0`).
6. **Zero-stock cold start and zero demolition refunds**: New campaigns, fresh warehouses, and out-of-window/corrupted cold starts begin at `stock = 0`; shrinking capacity never refunds cash.
7. **Strict conservation and fail-closed gating**: Any conservation violation, multiplayer flag, unverified session, or `grossInfraFallback` halts writes immediately.

#### Configuration Isolation and Next-Week Policy Drafts

- All warehouse settings use an independent **`warehouse_*`** prefix (e.g., `warehouse_enabled`, `warehouse_mode`, `warehouse_buy_ceiling_pct`, `warehouse_sell_floor_pct`, `warehouse_target_weeks_military`, `warehouse_good_<key>_*`) parsed by `ParseWarehouseConfig`. They **must never** be added to [native/src/native_economy_write.h](../../native/src/native_economy_write.h) or reuse `economy_*` (preserving `tools/check_docs.py` and `v3mf_config_bridge` invariants).
- **Deferred policy drafts (`pendingPolicyDraft`)**: Panel, hotkey, or reload changes to toggles, target weeks, or emergency release write only to `pendingPolicyDraft` and commit atomically at the **next game-week boundary (`hour / 168`)**, preserving bit-exact consistency across 1x/3x/5x speeds and pause toggles.

---

## 3. Verified `1.15.3` Engine Offsets and V3MF (`c4b329e`) Service Boundaries

Every address and service capability below is verified directly from [native/src/offsets.h](../../native/src/offsets.h), [docs/en/ENGINE_RE_NOTES.md](ENGINE_RE_NOTES.md), and V3ModFramework `v0.6.0+` (`c4b329e`) source code. No unverified hook or offset is assumed.

### 3.1 `1.15.3` Engine Memory and Hook Matrix (Verified vs Pending RE)

| Category | Object / Entry | `1.15.3` Offset / Status | Verified Conclusion and Warehouse Boundary |
|---|---|---|---|
| **Verified (read-only baselines)** | `CState` DB and clean supply/demand | `CStateDb = 0x05C3FA90`; `smd = +0x18`; market access `+0x58`; sea access `+0x68`; **clean building+pop buy `+0x170` (`smd+0x158`)**; **clean building sell `+0x1D0` (`smd+0x1B8`)**; gross infra `+0x1D98`; infra usage `+0x1DC8` | **Live-verified**; warehouse logic must anchor on `+0x170` / `+0x1D0` and never read order-polluted totals `+0x80` / `+0xD0` |
| **Verified (read-only topology)** | Buildings, countries, goods catalog | `world+0x2DB8`, `bldgDb = 0x05CAC5B8`, `bldgEconDb = 0x05CACD38`, `CountryDb = 0x05C3E220`, dynamic `GoodsCatalog` decode | **Live-verified**; note `CGoodsCounter` 2×64-bit mask currently caps live decode at 128 goods, while offline model & persistence never hardcode 128 or `goodId` |
| **Verified (ticks & lifecycle)** | Safe capture window & world dtor | `kRvaAccessScopeEnd = 0x036AF950`, `kRvaCommandScopeReturn = 0x01098026`, `kRvaDestroyNativeWorld = 0x014C5860`, game hour `machine+0x08` (`week = hour / 168`) | **Live-verified**; `AccessScopeEnd` performs snapshot copy only; warehouse simulation runs on an independent background single thread without adding to main simulation cost (~`281–391 ms`) |
| **Verified (MP gate)** | Dual single-player flags | `kRvaMpRole = 0x05C9D578` (8-bit), `kRvaGameIsMultiplayer = 0x05C9D6D0` (32-bit; `0` compile-time fail-closed on `1.15.1`) | **Live-verified**; stacked with `v3perf.session.v1::is_singleplayer()` for fail-closed MP blocking |
| **Verified (buy injection)** | `StateRebuildOrders` + `GoodsCounterAdd` | `0x00DAD050` + `0x0148ACC0` → updates `smd+0x258` (extra buy table) and `smd+0x68` (total buy `CState+0x80`) | **Live-verified**; `GoodsCounterAdd` accepts arbitrary `goodId`, reusable for Stage 2 intake buy orders and Path 2A upkeep orders |
| **Pending RE (hard blocker)** | **`CStateMarketData` modifier sell-order sub-table** | **Unverified** (only read-only total sell `smd+0xB8` / `CState+0xD0` and building sell `smd+0x1B8` are verified) | **Hard red line**: Never blindly write `smd+0xB8` and **never ship one-sided buy-only live writes** until the sell-side sub-table is reverse-engineered and regression-tested |
| **Pending RE (hard blocker)** | **Treasury / weekly balance / building cash-reserve write offsets** | **Zero verified offsets in repository** | Direct treasury debits/credits and arbitrage payouts are prohibited; Stage 2 uses Path 2A/2B upkeep and full monetary neutrality waits for Stage 3 |
| **Absent (engine constraint)** | **`.v3` save hooks / campaign ID / slot filename** | **No `.v3` serialization hook**; neither `V3MF_LifecycleEvent` nor `V3SessionResetEventV1` exposes `.v3` paths or cross-process `campaign_id` | Persistence uses content-addressed sidecar storage (Section 4); never mutate `.v3` or persist raw `world` pointers |

### 3.2 V3ModFramework (`c4b329e`) Public Service Boundaries

| Service | Real Capabilities and Defaults | Threading and Invocation Rules | Warehouse Role and Prohibitions |
|---|---|---|---|
| `v3perf.session.v1` + `V3MF_EVENT_SESSION_RESET` | Zero extra capabilities; `session_host` auto-fallbacks when `V3TaskQueue` is absent | Main-thread events + lock-free atomic queries (5 session hooks) | **Primary session sync source** (clears hot state on load/reload/resync; standalone falls back to `kRvaDestroyNativeWorld` + `worldPtr`/`hour`) |
| `v3mf.panel.v1` ([v3mf_panel.h](../../native/third_party/v3mf/v3mf_panel.h)) | Requires **`gui` capability** (aligned with the 5-capability plugin contract `hook,gfx,config,content,gui`) + `optional_dependencies: ["v3mf-overlay"]`; ABI `PanelRow=32B`, `PanelEvent=16B`, `Panel=56B` | `v3mf-overlay` is non-early (`early_init: false`), so binding **must wait for `V3MF_EVENT_PLUGINS_LOADED`** (`MAIN_READY` returns `NULL`); **main-thread host callback windows only (`on_frame`/`on_event`/`run_on_main`)**, never DXGI `Present`/`WndProc`/worker threads; clear handles on exit/removal and **never call `destroy()`/`off_frame()`**; real `poll` takes **2 args** `poll(panel, &evt)`; capped at 4 panels × 64 rows × 127 UTF-8 bytes, 4 row kinds (`TEXT`/`BUTTON`/`CHECKBOX`/`GROUP`), pure ASCII labels | **Optional lightweight emergency float window**; no sliders or multi-column tables, never sole primary UI; silently degrades on standalone or missing `v3mf-overlay` |
| `v3mf.gui_vars.v1` | Zero extra caps for `mark_dirty()`/`dirty_epoch()` (`gui` needed for writes) | Host memory KV + dirty epoch only; **does not write engine `GetVariableSystem`** | Secondary fallback for `v3perf.gui.v1::mark_gui_dirty()` if revoked |
| `v3mf.config.v1` | `config` capability (already declared) | Lossless sync with `freight.ini` | Optional global warehouse option mirror; `freight.ini` remains dual-mode SSOT |
| `v3mf.vfs.v1` | `content` capability (already declared) | Mounts derived native GUI adapters or future optional `building_logistics_warehouse` pack | Retains local `MountData` fallback |
| `v3mf.task.v1` | **Zero extra capabilities**, lazy-started (`clamp(cores/2, 1, 4)` threads) | SEH-wrapped callbacks; zero game-engine calls allowed inside tasks | Optional acceleration for offline/Stage 1/3 compute with bit-exact parity vs single-threaded execution |
| `v3mf.lifecycle.v1` | `[lifecycle] enabled` **defaults to OFF (`0`)** | Exposes `save_format` and transition names only; no `.v3` filename | Optional auxiliary signal only; never a persistence hard dependency |
| `v3mf.data.v1` / `v3mf.objects.v1` | `[data] enabled` **defaults to OFF (`0`)**, requires `data` cap, single-player main thread only | `db_chain()` rejects parentheses/arguments (**cannot read parameterized script variables**); returns localized text under locks | **Forbidden for weekly full-map scans or stock variable reads**; low-frequency diagnostics / `open_panel` only |
| `v3mf.script.v1` | `[script] enabled` **defaults to OFF (`0`)**, requires `script` cap, single-player main thread only | `<= 32 KiB` text limit, takes global `SC_RNG` lock; any fault permanently disables runner | **Strictly rejected for full warehouse persistence**; optional future 64-bit anchor or read-only trigger only |

### 3.3 Engine Integration Route Comparison

| Candidate Route | Technical Mechanism | Trade-offs | Verdict |
|---|---|---|---|
| **Primary: Pure C++ deterministic engine → shadow simulation → paired bounded order injection** | Stage 0 offline engine & tests; Stage 1 background single-thread read-only shadow; Stage 2 paired buy/sell injection after sell-side sub-table RE | 100% dual-track, zero vanilla overwrites, overhaul-mod compatible, auto-clears in 1 week on uninstall; Stage 2 requires Path 2A/2B upkeep and windfall guardrails | **Sole recommended primary route** |
| **Optional enhancement (Path 2B / Stage 3): Lightweight building content pack** | Optional `building_logistics_warehouse` via `v3mf.vfs.v1` or mod providing `depotLevel` and native employment/fiscal upkeep | Native fiscal maintenance loop | **Optional extension; never a V1 hard dependency** (protects overhaul mods and standalone) |
| **Rejected: Modifier parasitism or direct treasury/cash-reserve memory writes** | Storing numbers in modifier slots or patching unverified fiscal offsets | Overwritten on engine recalculation, unverified offsets, corrupts ledger and AI valuation | **Rejected** |

---

## 4. Multi-Branch Content-Addressed Sidecar Persistence Specification

### 4.1 Persistence Route Comparison

| Route | Mechanism | Dual-Track | Save/Load, Branching, and Isolation | Verdict |
|---|---|---|---|---|
| **Route 1A: Multi-branch content-addressed sidecar (`WarehouseStateStore`)** | Extends [shadow_state_store.h](../../native/src/shadow_state_store.h) zero-`.v3`-write & atomic-replace rules into a `(world_key, weekIndex, stateDigest)` multi-branch DAG with 64-bit filename prefixes | **100% standalone + plugin** | Covers linear advance, idempotent mid-week S/L, A/B multi-slot save-scumming, Ironman overwrites, tag switches, and mod reordering; honest cold-start fail-closed boundary on cross-machine copies or out-of-window rollbacks | **Recommended primary base** |
| **Route 1B: Sidecar + optional 64-bit in-save anchor** | On plugin mode with `[script]` enabled, stores a single 64-bit `branch_token` inside `.v3` for extreme isomorphic disambiguation | Plugin-only optional | Requires custom `v3mf_` script bridge (`data.c` rejects parameterized reads) | **Optional future enhancement (non-V1)** |
| **Route 2: Full script-variable parasitism** | Writes ~35k `(state, good)` variables via `v3mf.script.v1` weekly | Plugin-only, OFF by default | `SC_RNG` contention, 32 KiB limit, stutter, save bloat, no fast readback | **Rejected** |
| **Route 3: Direct `.v3` mutation or modifier parasitism** | Writes `.v3` directly or hijacks engine caches | Unavailable | Corrupts saves or gets wiped by periodic rebuilds | **Rejected** |

### 4.2 Path Isolation, Zero External Link Dependencies, and Dual-Track Migration Boundary

- **Self-contained header-only implementation**: `native/src/warehouse_persistence.h` bundles pure C++20 FIPS 180-4 SHA-256 and Win32 (temp file + `_commit` + `MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH)`) / POSIX atomic writes with **zero `bcrypt`, `crypt32`, or `util.cpp` link dependencies**, keeping Bucket D single-TU builds clean.
- **Hard `.v3` save block**: `AtomicWriteFile` calls `EndsWithV3Save` and refuses any `.v3`/`.V3` target path.
- **Dual-track storage roots**:
  - Standalone: `binaries/freight/state/<world_key>/wh/`
  - V3MF plugin: `<pluginDir>/state/<world_key>/wh/`
  - Uninstall scripts preserve `state/` and user settings permanently.
- **Cross-track migration honesty**: Existing `MigrateLegacyResources` copies `freight.ini`, `assets/`, and `native-gui/`, and **does not migrate legacy `binaries/freight/state/`**. Switching from standalone to plugin triggers a clean fail-closed cold start tagged `ColdStartReason::LegacyUnmigrated`, never silently loading stale cross-directory state.

### 4.3 World Fingerprint, Pollution-Free `stateDigest`, and Generic Start Week

1. **`WarehouseWorldFingerprint` → `ComputeWarehouseWorldKey`**:
   Hashes `gameBuild`, `goodsCatalogHash` (sorted by `goodKey`), `stateTopologyHash` (state IDs and stable map topology), optional manual `campaignTag`, and an explicit **`int64_t startWeekIndex = -1`** (zero raw process pointers).
   - **Generic start-week collision defense (overhaul-mod safe)**: Rather than hardcoding `1836`, cold-start `ColdStartReason::FreshStart` triggers whenever `startWeekIndex >= 0 && weekIndex == static_cast<uint64_t>(startWeekIndex)`. This prevents back-to-back new campaigns on the same start date from colliding while supporting custom start years in overhaul mods. Once `week > startWeekIndex`, 700+ states and AI building/order evolution naturally separate campaign digests.
2. **High-entropy pollution-free `ComputeObjectiveStateDigest` (strict allowlist / denylist)**:
   - **Allowlist** (`weekIndex` + all states sorted ascending by `stateId`, hashed via pure C++20 SHA-256):
     `(stateId, ownerCountryId, marketId, totalBuildingLevel, grossInfraQuantized, stateBaseBuyQuantized, stateBaseSellQuantized, popBucket)`.
   - **Strict pollution denylist (forbidden)**: `CState+0x60` (MAPI price-impact cache), `CState+0x80` (order-injected total buy), `CState+0xD0` (total sell), `smd+0x258` (extra buy table), `CState+0x9E8` (local price array), and any process pointer. Toggling Version 1 economy or warehousing never perturbs `stateDigest`.

### 4.4 File Format, Branch Eviction, and Three-State Idempotent S/L Machine

#### File Naming and Integrity Checks

- **Checkpoint filename**: `wh_w<20d>_<digest16>.chk` (20-digit zero-padded week + 64-bit / 16-hex `stateDigest` prefix to prevent 32-bit filename collisions). Both the file header and `wh_index.dat` validate the full **64-hex `stateDigest` and `parentDigest`**.
- **Trailing integrity envelope**: Every `.chk` file and `wh_index.dat` ends with `SHA256 <64-hex> <byteLen>`; any byte tamper or truncation fails closed with `ColdStartReason::ChecksumCorrupted`.
- **Mod-reorder and tag-switch immunity**:
  - Each checkpoint writes a `GOOD <localIdx> <goodKey>` header table and rebinds slots by stable `goodKey`, preventing `goodId` drift when mod load order changes.
  - Inventory primary keys are **`(stateId, localGoodIdx)`** (no `playerCountryId`), so switching countries or observer tags leaves physical stocks intact with zero loss or cross-country leakage.
  - Serializes the full `WarehouseSlotState` (**including `weeksSinceLastRelease`**) plus per-state `overflowEvacuation` and `overflowCooldownRemaining`.

#### Multi-Branch Active-Chain Eviction and Retention Window

- **Per-week branch slots**: `kMaxBranchesPerWeek = 4`. Matching `(weekIndex, stateDigest)` updates in place. When full, eviction **protects any branch referenced as `parentDigest` by a later week in `wh_index.dat`** and evicts only the orphan branch with the smallest monotonic `lastTouchedSeq` (zero wall-clock dependence), preserving manual A/B save slots without out-of-order write errors.
- **Rolling + sparse quarterly retention**: Retains the latest `32` consecutive weeks plus up to `16` quarterly sparse anchors spaced every `13` weeks (~4 years). Quarterly anchors serve exact reloads of those manual saves (`ExactCurrentWeek` / `ExactPrevWeek`) and are **never used to fast-forward across multi-week gaps**.

#### Three-State Idempotent S/L Loader (`LoadForWeek`)

| Load Result | Match Condition | Engine Action | Failure Prevented |
|---|---|---|---|
| **`ExactCurrentWeek`** | Matches `week == currentWeek && stateDigest == currentStateDigest` | Restores that week's already-settled closing state and plan with **`advanced = false`**, zero duplicate decay, and zero duplicate orders | Eliminates double decay or double order injection on mid-week reloads (e.g., Week 100 Day 3) |
| **`ExactPrevWeek`** | Matches `week == currentWeek - 1 && stateDigest == expectedParentDigest` | Uses that branch's closing stock as opening state, advances to `currentWeek`, and links via `parentDigest` | Supports linear play and clean 1-week rollback branching |
| **`ColdStart`** | Start week, no matching branch, gap `> 1` week, corrupted checksum, or unmigrated legacy `state/` | Fails closed to **zero-stock cold start** with explicit `ColdStartReason` (`FreshStart` / `NoMatchingBranch` / `GapExceedsOneWeek` / `ChecksumCorrupted` / `LegacyUnmigrated`) | Never reuses future-week, foreign-branch, or gap-skipped stock |

- **In-process reload / main-menu reset**: Plugin builds subscribe to `V3MF_EVENT_SESSION_RESET` and verify `v3perf.session.v1::session_gen()`; both builds monitor `kRvaDestroyNativeWorld` (`0x014C5860`) and `worldPtr`/`hour` regression, immediately clearing hot RAM state and pending plans before re-running fingerprint matching.

---

## 5. Single-Player / Multiplayer 0-OOS Boundary, Three-Layer UI, and Zero-Stutter AI Management

### 5.1 Single-Player Exclusive Writes and Multiplayer 0-OOS (Fail-Closed)

- **Dual single-player verification**: All warehouse writes and state transitions verify both: (1) host `v3perf.session.v1::is_singleplayer()` (failing closed on `UINT8_MAX` unknown); and (2) local `ValidateEconomySession` dual flags (`0x05C9D578 == 0 && 0x05C9D6D0 == 0`, `phase == 4`, `machineFlag == 0`, and full world handle; `-Profile 1.15.1` sets `kRvaGameIsMultiplayer = 0` compile-time fail-closed).
- **Zero multiplayer contamination**: Whenever multiplayer is detected or transition flags disagree, pending plans are revoked, all memory writes and `v3mf.{script,data,objects}.v1` calls are blocked, and zero engine RNG is touched, guaranteeing **0 OOS**.
- **Future multiplayer sync gate (Stage 3+ evaluation)**: Although pure fixed-point math produces identical cross-machine `stateDigest`/`planDigest`, unlocking multiplayer writes remains prohibited until cross-peer config/digest handshake verification and real two-machine 120-day + hotjoin + resync tests pass with zero desync.

### 5.2 Three-Layer Non-Intrusive UI Architecture (Vanilla & GORA `1.4.9` Safe)

1. **Layer 1 — Native GUI Derived Adapter (Primary Dual-Track Display)**:
   Reuses [native/src/native_gui.cpp](../../native/src/native_gui.cpp) SHA-256 exact derivation (supporting vanilla 1.15.3 and GORA `1.4.9` anchors while preserving the four required widget names `ironroad_state_freight_cell`, `ironroad_state_filters`, `ironroad_market_logistics_content`, `ironroad_flow_legend`, zero game-file overwrites). Embeds read-only warehouse occupancy, strategic coverage weeks, and emergency state inside the existing `ironroad_logistics` tab, refreshing via `GetVariableSystem` + `v3perf.gui.v1::mark_gui_dirty()` (falling back to zero-cap `v3mf.gui_vars.v1::mark_dirty()`).
2. **Layer 2 — Optional `v3mf.panel.v1` Lightweight Emergency Panel (Plugin-Only Enhancement)**:
   Enabled only when the plugin holds the 5-capability contract (`hook,gfx,config,content,gui`) and optional `v3mf-overlay` is loaded, bound lazily on `V3MF_EVENT_PLUGINS_LOADED`. All calls occur strictly inside main-thread host callbacks (`on_frame`/`on_event`/`run_on_main`), draining events via the real 2-arg `poll(panel, &evt)` with pure ASCII labels, preset buttons (`[Off] [2w] [4w] [8w]`, `[Emergency Release]`), and checkboxes; edits write to `pendingPolicyDraft` for next-week commit. Silently degrades on standalone builds, denied `gui`, or absent `v3mf-overlay`.
3. **Layer 3 — ImGui Debug Overlay (`VK_INSERT`) and `freight.ini` (100% Always-Available Fallback)**:
   Provides dense per-state × per-good storage tables, windfall audit readouts, threshold tuning, and independent `warehouse_*` persistence (optionally mirrored via `v3mf.config.v1`), remaining fully operational even under unsupported third-party UI overhaul mods.

### 5.3 Zero-Stutter AI Auto-Management (`O(1)` Deterministic State Machine)

AI nations require no pathfinding or tree search. Every `(state, good)` updates in constant time, targeting **`< 2 ms` per week for 1,000 states × 50 goods** on a dedicated background thread (zero added `AccessScopeEnd` latency, within the 120-day speed-5 budget):

| Good Class | Default AI Target | Automatic Intake / Release Policy |
|---|---|---|
| Military strategic goods (`category == Military` or strategic allowlist) | `4` weeks (plus `15%` quota strategic floor) | Gentle intake at `<= 1.00 P_0`; automatic emergency release on high local premium (`>= 1.25 P_0`) or sea disruption (`seaAccessFixed < 50000`) |
| Core industrial & dry staples (`coal`, `iron`, `steel`, `tools`, `sulfur`, `grain`, `oil`, `rubber`) | `2` weeks | Gentle intake at `<= 0.90 P_0`; controlled release at `>= 1.20 P_0` |
| Perishables & luxuries (`baseStorageLossRateFixed >= 1500` or `category == Luxury`) | `0` weeks (OFF by default) | Prevents spoilage waste and subsidy loops; manual player opt-in only |
| High-stress priority preemption | Dynamic bias | Under war or severe shortage, shared state capacity and throughput favor military and staple goods while pausing non-critical intake (never force-deleting existing stock) |

---

## 6. Cross-Module Mode A / Mode B POD Contract, Phased Roadmap, and Verification Boundaries

### 6.1 Dual-Mode Dependency-Free POD Contract (Locked Character-for-Character with `docs/en/ECONOMY_ROADMAP_V2.md`)

`native/src/warehouse_model.h` and `native/src/economy_v2_model.h` **never `#include` each other**. They align strictly through shared fixed-point scales (`*Milli = 1e3`, `*Fixed = 1e5`) and isomorphic POD records:

- **Mode A (Standalone / V1 Vanilla Market Mode)**:
  - Entry: `EvaluateWarehouseStandaloneWeek(config, input, prevState) -> WarehouseWeekResult`
  - Consumes `WarehouseStateGoodInput` (clean state/market baselines, `priceWeightFixed`, `seaAccessFixed`, `hasLandConnection`, `inTransitInboundIntakeMilli`, `stateBuildingSalesFixed`, `existing3bTransportBuyFixed`, `grossInfraFallback`, `emergencyRelease`, etc.) and emits `WarehouseOrderDelta` plus `WarehouseWeekResult` (`buyDeltaMilli`, `sellDeltaMilli`, `netReleaseMilli`, `upkeepTransportBuyMilli`, `upkeepCostFixed`, `realEntityCashWindfallFixed`, `marketCashWindfallFixed`, `totalMarketCashWindfallFixed`, `closingStockMilli`, `decayMilli`, `occupiedSpaceMilli`, `coverageWeeksFixed`, `effectiveSupplySecurityFixed`, and `conservationErrorMilli == 0`).

- **Mode B (Coupled Economy v2 Two-Phase Handshake)**:
  - **Phase 1 (Warehouse → Economy v2)**: `PrepareCoupledWeekIntent(config, input, prevState) -> WarehouseWeekIntent` (applies opening decay first and **subtracts Economy v2's authoritative `inTransitInboundIntakeMilli`** when computing net replenishment need and free-space reservation, preventing transit-loss drift and multi-week over-ordering).
  - **Phase 2 (Economy v2 → Warehouse)**: `CommitCoupledWeek(config, intent, commit, prevState) -> WarehouseWeekResult`.

#### Locked Field-by-Field POD Definitions

**`WarehouseWeekIntent` (Phase 1: Warehouse → Economy v2)**

| Field Type & Name | Scale / Semantics |
|---|---|
| `uint32_t stateId` | Target state ID |
| `std::string goodKey` | Stable semantic good key |
| `int64_t availStockAfterDecayMilli` | Opening stock remaining after decay (`milli`) |
| `int64_t decayMilli` | Opening decay already deducted this week (`milli`) |
| `int64_t maxLocalReleaseMilli` | Max in-state direct release (zero freight, zero inter-state capacity) |
| `int64_t maxExportReleaseMilli` | Max producer-state export release (uses real Economy v2 inter-state capacity & freight) |
| `int64_t maxLocalSurplusIntakeMilli` | Max local self-intake (`<= max(0, opSurplus)`) |
| `int64_t maxCrossStateIntakeMilli` | Max cross-state replenishment request for consumer/island states (Economy v2 Tier 2 low priority; **excluded from dynamic C denominator `D`**) |
| `int64_t maxIntakeLandedPriceFixed` | Maximum acceptable landed unit price for intake (`1e5`) |
| `int64_t minReleasePriceFixed` | Minimum trigger price floor for release (`1e5`) |
| `int64_t intakeBudgetFixed` | Weekly intake monetary budget cap for this slot (`1e5`) |
| `bool emergencyRelease` | Whether emergency/blockade release is active |
| `bool emergencyStrategicIntake` | Whether strategic military priority intake is active |

**`WarehouseWeekCommit` (Phase 2: Economy v2 → Warehouse)**

| Field Type & Name | Scale / Semantics |
|---|---|
| `uint32_t stateId` | Target state ID |
| `std::string goodKey` | Stable semantic good key |
| `int64_t actualLocalReleaseMilli` | Settled in-state direct release (zero freight, zero cash transfer) |
| `int64_t actualExportReleaseMilli` | Settled cross-state export release |
| `int64_t actualLocalSurplusIntakeMilli` | Settled local surplus self-intake |
| `int64_t actualCrossStateArrivedIntakeMilli` | Cross-state replenishment arriving this week (**admitted unconditionally in full**) |
| `int64_t actualCrossStateShippedIntakeMilli` | New cross-state replenishment dispatched this week (enters transit only; **never added to `closingStock` early**) |
| `int64_t actualCrossStateTransitLossMilli` | Realized transit loss on inbound cross-state replenishment (closes zero-leak transit reconciliation) |
| `int64_t weightedIntakeCostFixed` | Weighted unit cost of goods admitted this week (`1e5`) |

#### Mode B Cross-Module Hard Invariants

1. **No overselling**: `actualLocalReleaseMilli + actualExportReleaseMilli <= availStockAfterDecayMilli`.
2. **Zero transit-loss leak**: Economy v2 (the in-transit SSOT) and warehousing reconcile `inTransitInbound_next == inTransitInbound + shipped - arrived - transitLoss` with exact `0` drift across weeks.
3. **Unconditional arrival admission on capacity shrink**: `CommitCoupledWeek` admits `actualCrossStateArrivedIntakeMilli` **in full** (never clipping arriving goods to a shrunken cap), preserving exact joint cross-module mass conservation (`== 0` error):
   $$\Delta(\text{whStock} + \text{econInTransit}) = \text{produced} + \text{intlIn}_{\text{eff}} - \text{intlOut}_{\text{eff}} - \text{actualUsed} - \text{whDecay} - \text{econTransitLoss}$$
   If admission pushes `occupiedSpaceMilli > maxCapacityMilli`, the state automatically enters `overflowEvacuation` (locking new intake until clear + `4` cooldown weeks, `+5%/week` open-air decay, priority release) without evaporating physical goods.
4. **Dual-metric Logistics Access and mutually exclusive price smoothing**: Releases feed `effectiveSupplySecurityFixed` (reflecting true industry blockade resilience) and are **strictly excluded from `rawTransportLA`** (never masking genuine railway deficits from players or AI); price smoothing is strictly mutually exclusive between Mode A (engine order injection) and Mode B (Economy v2 `S_eff`/`D_eff` pricing), preventing double smoothing.

---

### 6.2 Phased Roadmap and CI / Build Integration Boundaries

| Stage | Core Deliverables | Hard Entry & Freeze Gates |
|---|---|---|
| **Stage 0 (Current offline delivery)** | `native/src/warehouse_model.h`, `native/src/warehouse_persistence.h`, `native/test/test_warehouse_model.cpp` (integrated into `native/build_tests.ps1` Bucket D at Wave 3), `docs/WAREHOUSE_DESIGN.md`, and `docs/en/WAREHOUSE_DESIGN.md` | Dual-compiler clean build (Zig Clang `-Wall -Wextra -Werror` and MSVC `/std:c++20 /permissive- /EHsc /W4 /WX`) across `1.15.3`/`1.15.1` passing all 15 test categories; `tools/check_docs.py` clean; preserves CI 7-tier path routing (docs-only → `docs`, test-only → `core_tests`, `native/src/*.h` → fail-closed `all`; never relax `tools/ci_scope.py`) |
| **Stage 1 (Live read-only shadow)** | Independent background sidecar thread decoupled from V1 `economy_*` switches, displaying statewide occupancy, blockade survival weeks, and proposed deltas in native GUI / ImGui / optional `v3mf.panel.v1` | Zero added `AccessScopeEnd` synchronous latency; 120-day live speed-5 test confirming mass conservation, zero oscillation, and zero multi-slot S/L bleed |
| **Stage 2 (V1 opt-in live strategic buffer)** | Paired bounded buy/sell order injection (single-player default OFF, opt-in ON), bound to mandatory Path 2A or Path 2B upkeep | **Requires independent reverse-engineering and regression verification of the 1.15.3 sell-order sub-table first** (never ship buy-only writes); 10-year windfall audit pass; multiplayer fail-closed 0-OOS verified |
| **Stage 3 (V2 trade coupling & monetary neutrality)** | Transitions to Mode B coupled with Economy v2 (`docs/en/ECONOMY_ROADMAP_V2.md` Stage 3 real debits, carrier payouts, unified AI valuation, and optional `building_logistics_warehouse` pack) | Unlocked only after all 7 Economy v2 Stage 3 hard gates pass live |

---

### 6.3 Mandatory 15-Category Offline Test Matrix and Honest Verification Boundaries

`native/test/test_warehouse_model.cpp` executes deterministic offline verification across **15 mandatory categories** (creating temporary files strictly under `std::filesystem::temp_directory_path()` and deleting them before exit):

1. **Strict mass conservation**: Exact `== 0` error across both Mode A and Mode B joint conservation stubs.
2. **Durable decay & minimum micro-lot decay**: `0.10%/week` durable decay and `>= 1 milli` floor on `1 milli` stock (closing zero-decay truncation).
3. **Differentiated spoilage & Stage 2 high-decay block**: Perishable / dry staple / durable decay rates plus automatic buy-injection hard block for `>= 1.5%/week`.
4. **Decay black-hole defense**: Full-stock (`>= 80%`) + `weeksSinceLastRelease >= 4` decay-refill lock, demolition overflow 4-week buy lock, and `realEntityCashWindfallFixed` audit.
5. **52-week anti-arbitrage stress**: Oscillating prices with deadband + reversal cooldown + weighted-`w` exact integer binary search + upkeep/handling → net arbitrage profit `<= 0` and zero cobweb oscillation.
6. **Consumer hub / island fortress stockpiling & wartime blockade**: `stateBaseSell == 0` peacetime accumulation and wartime `seaAccessFixed == 0` buy lock + 4-week survival release.
7. **Pure producer market release**: `stateBaseBuy == 0` smooth release via `D_elig` during market scarcity.
8. **Orthogonal capacity & edge-case guards**: Zero railway double-counting, 0-railway non-zero base, overhaul-mod unknown building/good fallbacks, negative infra clamping, demolition open-air decay without refunds, and wartime 50% cap without force-deleting food.
9. **100M+ population extreme stress**: `100,000`-unit capacity hard cap and signed/unsigned portable 128-bit zero-overflow checks.
10. **Peacetime military EMA + strategic floor**: Prevents empty arsenals when mobilizing from low peacetime demand.
11. **Mode B two-phase handshake**: Zero-freight local release, Tier 2 cross-state replenishment excluded from dynamic C, `rawTransportLA` vs `effectiveSupplySecurityFixed` separation, and mutually exclusive price smoothing.
12. **Full persistence defenses**: `EndsWithV3Save` blocking `.v3`, corrupted checksum cold start, generic `startWeekIndex` fresh-start guard, A/B same-week branch isolation, 4-slot active-chain eviction priority, mid-week S/L `ExactCurrentWeek` zero double-decay, multi-week gap cold start, mod `goodId` reorder recovery via `goodKey`, country tag-switch zero stock loss, persisted `weeksSinceLastRelease`, and 64-bit `digest16` filenames.
13. **Config parsing & deferred drafts**: Independent `warehouse_*` parsing, `< 15%` deadband fail-closed clamping, and next-week `pendingPolicyDraft` commit.
14. **Performance micro-benchmark & bit-exact determinism**: Weekly step latency for 1,000 states × 50 goods plus bit-exact `stateDigest` repeatability across independent runs.
15. **Multi-week transit & isolated island edge cases (P1-C6 / P1-C7)**: Zero `pending` leak across multi-week transit losses, unconditional arrival admission on shrunken capacity maintaining `conservationErrorMilli == 0` while entering `overflowEvacuation`, full-blockade island `wAccFixed == 0` blocking phantom cross-sea buying, and exact `marketCashWindfallFixed` market-level windfall verification.

> **Honest Verification Boundary Statement**: Passing the Stage 0 offline test matrix and dual-compiler checks proves only the correctness and determinism of the **offline math engine, conservation laws, anti-arbitrage interlocks, and sidecar persistence format**. It does **not** claim completion of 1.15.3 sell-side sub-table reverse engineering, live 120-day speed-5 gameplay validation, or MSYS2 DLL end-to-end integration; all live write capabilities remain gated behind Section 6.2.

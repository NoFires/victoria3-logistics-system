# Logistics Rewrite Economy Deep-Improvement Roadmap (v2+)

[简体中文](../ECONOMY_ROADMAP_V2.md) | **English** · [Current Economy Design](ECONOMY_DESIGN.md) · [Domestic Freight Proposal](ECONOMY_PROPOSAL.md) · [Engine Constraints](ENGINE_RE_NOTES.md) · [Status](STATUS.md)

This document specifies the **v2+ economy evolution blueprint, fixed-point mathematical solver contract, cross-module warehouse interface, and live-write admission gates** for *Victoria 3 Logistics System* built on top of the completed **V3ModFramework (V3MF v0.6.0+ / PR #39–#40)** and the Victoria 3 `1.15.3` baseline. It does not replace [Current Economy Design](ECONOMY_DESIGN.md) (Version 1 `v1.4` specification); it serves as the single architectural roadmap governing the staged transition from Version 1 to Version 2+.

---

## 1. Scope, Evidence Discipline, and Non-Negotiable Red Lines

### 1.1 Four-Tier Evidence Boundaries

To avoid presenting unverified assumptions or offline models as live in-game capabilities, this roadmap explicitly distinguishes four evidence categories throughout:

| Category | Meaning | Covered Scope in This Roadmap |
|---|---|---|
| **Verified source / live measurements** | Directly audited in current repository source or recorded live runs (e.g., R304/R309/R310/R312) | Version 1 write points, Scheme 3B caps, command-thread latency, V3MF service ABIs and capability gates |
| **Offline C++20 mathematical prototype** | Frozen mathematical specification verified by standalone offline unit tests with **zero live engine writes** | `` `native/src/economy_v2_model.h` ``, `` `native/test/test_economy_v2_model.cpp` `` |
| **Engineering design decisions** | Architecture, staged gates, cross-module POD contracts, and config isolation approved by multi-round red-team review | Four-stage roadmap, seven Stage 3 gates, Mode A/Mode B warehouse contract, `economy_v2_*` config prefix |
| **Unverified engine RE gaps** | Not yet reverse-engineered and live-verified on `1.15.3`; corresponding write paths remain **permanently frozen** until proven | Four `1.15.3` engine write prerequisites in Section 3.3 (including full price-cache bypass audit) |

### 1.2 Non-Negotiable Engineering Red Lines

1. **Zero regression to Version 1 default single-player economy writes**:
   - Version 1 keeps `economy_beta=1` and `economy_settle=1` enabled by default in single-player. Its six `economy_*` INI keys (`economy_beta`, `economy_settle`, `economy_k1`, `economy_c_trans`, `economy_impact_min`, `economy_max_la_step`) and `native/src/native_economy_write.h` write/restore logic **remain untouched**.
   - New v2 settings use the dedicated `economy_v2_*` prefix parsed separately, never modifying `native/src/native_economy_write.h` so Version 1 key-sync checks remain intact.
2. **100% standalone transitional build compatibility**:
   - Every capability backed by V3MF services (`v3mf.task.v1`, `v3mf.panel.v1`, etc.) must degrade silently to single-threaded execution or the existing ImGui overlay when running standalone or without optional host plugins, and single-threaded vs. multi-threaded math results must remain **bit-identical**.
3. **Multiplayer fail-closed (0 OOS baseline)**:
   - Every write and restore entry continues combining host `v3perf.session.v1::is_singleplayer()` with local dual-flag memory verification (`0x05C9D578` 8-bit `mp_role == 0` **and** `0x05C9D6D0` 32-bit `GameIsMultiplayer == 0`, plus `phase == 4`, `machineFlag == 0`, and world-handle checks).
   - Any unreadable address, mismatched transitional flags, or unverified build profile (such as `1.15.1` lacking the dual-flag offset) refuses writes immediately and revokes session state.
4. **Version 2 live transaction prices remain strictly frozen**:
   - Until all **7 Stage 3 admission gates** (Section 3.2) and all **4 engine RE prerequisites** (Section 3.3) pass live verification, Version 2 transaction prices, dynamic freight billing, and shadow ledgers **must never write back to the game engine**.

---

## 2. Empirical Diagnosis of Version 1 (Victoria 3 `1.15.3` Baseline)

Auditing `native/src/` alongside recorded [Results](RESULTS.md) (R299/R304/R309/R310/R312) confirms that Version 1 establishes a safe dual-write loop, while revealing five concrete structural gaps that motivate the v2+ redesign:

### 2.1 Scheme 3B Cost-Attribution Break and Dulled Incentives

- Version 1 write point 2 (`kRvaStateRebuildOrders = 0x00DAD050` -> `kRvaGoodsCounterAdd = 0x0148ACC0`) injects extra statewide `transportation` buy orders into `smd+0x258` (`CState+0x270`) and `smd+0x68` (`CState+0x80`) without touching `+0x170` (`vanillaBuy`).
- **Structural gap**: There is no per-shipper deduction (buildings, pops, government) and no targeted cross-state or cross-country carrier revenue crediting; road, cart, river, and coastal shipping have no owning carrier entity.
- **Dulled profitability signal**: Pre-write guards enforce extra buy-order value **strictly below 2%** of statewide building sales (`50 * buyQtyFixed * transPriceFixed < buildingSalesFixed * 100000` at `1e5` scale), and when local `transportation` price reaches **`>= £51` (`5100000` fixed, `+70%` above base `£30`)** or hits the 2% cap, P1 endpoint orders stop and only capped P2 transit orders remain. This prevents runaway inflation but weakens railway expansion profitability under heavy load.

### 2.2 Single-Scalar Statewide Price Lever and `0.75` Anchor Positive Bias

- Version 1 write point 1 (`kRvaStateUpdateAccessAndImpact = 0x00DACDD0`) writes a single statewide scalar to `CState+0x60` via `std::atomic_ref<int64_t>`. It cannot differentiate goods by weight/volume, origin distance, or domestic vs. international flows; production domestic MCMF (`freight.cpp`) still uses uniform `weight = 1.0` and `freightPerOrder = 1.0` across all goods without wiring physical profiles.
- **Measured positive bias (R304)**: States with no transportable volume (`H <= 1e-12`) set `rawLa = 1.0`; combined with `delta = beta * (LA - 0.75)`, this creates a `+0.25` lift, causing **186 out of 187** zero-cargo states in R304 to receive a higher price weight than vanilla. Fixing this silently would alter the accepted Version 1 baseline, so it must stay behind an opt-in gate or move to v2.

### 2.3 Oversized Unverified Maritime Estimation and Cycle Non-Monotonicity

- **73.2% unverified sea estimation (R304)**: Proportional sea matching of residual same-market supply and demand accounts for **73.2% (35,942.76 orders)** of carried volume in R304 without per-pair vanilla shipping-lane proof or verified carrier ownership. Billing unverified flows directly in v2 would create zero-cost phantom routes that crowd out real railways.
- **Cycle non-monotonicity (R304)**: While `RunProgressiveBottleneck` (`logistics_capacity.h`) plus single-pass `RerouteTransit` is order-independent and conserves five gap categories, **2 out of 145** single-state capacity expansions in R304 still showed slight local endpoint volume decreases—an expected non-convex lexicographic (`P1 > P2`) local Braess artifact on cyclic networks.

### 2.4 Four Mathematical Hazards in the Existing Shadow Solver (`domestic_shadow_economy.h`)

1. **Ascending `stateId` greedy bias**: Iterating `marketStates[market]` in ascending state ID order and mutating `stateRemCap`/`legRemCap`/`remainingExport` sequentially lets low-ID states monopolize cheap railways and low-cost origins, forcing higher-ID states onto expensive alternatives or shortfalls.
2. **Uncapped downstream demand in origin pricing**: Distributing component-wide `operatingDemand` back to origins to compute `originPriceFixed` ignores downstream transport bottlenecks and buyer budget ceilings, artificially inflating origin prices during severe congestion.
3. **Safety-stock bullwhip amplification**: Setting `targetStock = stockTargetWeeks * localUseTarget` (`stockTargetWeeks = 2`) directly from single-week consumption amplifies wartime mobilization or production-method switches into violent restocking surges.
4. **Hard clamping of international exports**: Clamping `effectiveIntlDelta` whenever vanilla world-market exports exceed local physical stock reveals the missing layered settlement boundary between vanilla's virtual world pool and physical stock pools.

### 2.5 Wiring Disconnects, Synchronous Command-Thread Latency, and S/L Gaps

- **Two uncalled production hooks**:
  1. `PublishShadowValuation` has **zero production call sites** (`v3mf_plugin.cpp` registers `freight.shadow_valuation.v1`, so external `acquire_latest()` currently always returns `nullptr`), and its fixed 4-slot `.bss` pool capped at **4,096 entries** overflows in late-game worlds (`>500 states x 50 goods`);
  2. `ParseShadowEconomyConfig` (`freight_goods_profile.h`) has **zero call sites** in `overlay.cpp`, locking runtime physical tables to compiled defaults.
- **Shadow queue coupled to Version 1 write switches**: `EnqueueShadowWeek` runs only when Version 1 `active == true` (`economyBeta > 0 || economySettle`), and disabling Version 1 writes invokes `ResetShadowWeeks()`, preventing standalone read-only v2 shadow observation.
- **Command-thread synchronous stall (R310 / R309)**: Running `CopyNativeSnapshot` and `RefreshEconomyWritePlan` synchronously inside `kRvaAccessScopeEnd` (`0x036AF950`) measured a median **312.5 ms/week** in R310 (**169.5 ms** capture + **132.4 ms** plan) and **281–391 ms/week** at speed 5 (up to 391 ms), totaling roughly **5.4–6.7 s** over 120 days (~17.14 weeks) and threatening the [Benchmarking](BENCHMARKING.md) A25 limit of `<= 5.0%` simulation slowdown.
- **Cross-save S/L baseline loss**: Version 1 `NativeEconomyClock` retains `previousLa` and `previousShares` only in RAM (reset on reload/restart); Version 2 `ShadowSession` lacks a native engine campaign ID, persisting only when `V3_FREIGHT_SHADOW_CAMPAIGN` is explicitly set and binding only to the process's first world.

---

## 3. Four-Stage Evolution Roadmap and Stage 3 Admission Gates

### 3.1 Four-Stage Progressive Plan (Zero Disruption to Version 1)

| Stage | Codename | Scope and Behavioral Boundary | Impact on Version 1 |
|---|---|---|---|
| **Stage 0** | **V1-Hardening** | Decouple the read-only shadow pipeline from Version 1 write switches; wire `ParseShadowEconomyConfig` and `PublishShadowValuation` (diagnostics read-only); separate low-frequency static topology caches from weekly dynamic snapshots to bring synchronous command-thread cost down to `<= 25–35 ms/week`; keep any zero-cargo `0.75` bias fix behind an **opt-in default-OFF experimental gate**. | **Zero change to default writes** |
| **Stage 1** | **V2-Shadow (Offline Kernel)** | Deliver the standalone pure standard C++20 fixed-point evolution kernel (`` `native/src/economy_v2_model.h` ``) and 14 mandatory offline test suites (`` `native/test/test_economy_v2_model.cpp` ``) covering BSP parallel water-filling, three-layer maritime/land coupling, cobweb damping, and Mode B warehouse joint conservation. | **Offline only; zero game writes** |
| **Stage 2** | **V2-Hybrid / Advisory** | Run the v2 kernel read-only in parallel with Version 1 on live single-player snapshots; expose comparisons through `freight.shadow_valuation.v1` (diagnostics) and untruncated `v2` (full-map RCU) for read-only benchmarking against V3 Performance `invest_eval_fast`; verify the four engine RE prerequisites. | **Read-only side-by-side; V1 stays live** |
| **Stage 3** | **V2-Live (Explicit Switch)** | Unlocked only after all **7 admission gates** and **4 RE prerequisites** pass live; enabled via explicit configuration switch using atomic per-`(market, good)` all-or-nothing mutual exclusion. | **Explicit opt-in with atomic rollback** |

### 3.2 Seven Hard Admission Gates for Stage 3 (Frozen Until All Pass)

1. **Version 1 sign-off complete**: All Version 1 Stages 1–4 items and A01–A27 pass without blocking defects.
2. **All 4 `1.15.3` engine write prerequisites live-verified** (Section 3.3), each supporting failure-safe abort and atomic restore upon disable.
3. **Cross-speed and S/L bit-level determinism**: Running at speed 1 / 3 / 5, changing speeds mid-run, pausing, and reloading saves reproduce bit-identical weekly `planDigest` and ledgers.
4. **10-year (520-week) macro welfare and counterexample pass**: Base-price real GDP per capita and real consumption per capita outperform vanilla and Version 1 without sustained deterioration for low-income SoL or four archetype regions (industrial core, inland resource state, coastal hub, island/colonial state), plus passing extreme counterexamples.
5. **A25 performance pass**: Live Present frame interval **P95 delta `<= 2.0 ms`** (6 windows x `>= 65 s`) and 120-day speed-5 simulation slowdown **`<= 5.0%`** (including co-execution with V3 Performance).
6. **Zero regression on overhaul mods**: Clean coexistence with GORA `1.4.9` and major Workshop mods adding goods, buildings, or map states (zero crashes, zero UI corruption, zero silent truncation).
7. **Multiplayer 0 OOS proof**: Fail-closed zero writes and zero RNG consumption verified over 120-day multiplayer testing with zero `4:Counters` / `Pops` desyncs.

### 3.3 Four Unverified `1.15.3` Engine Write Prerequisites (Honest Boundary)

> **Explicit boundary**: The four items below are **unverified engine capabilities**. Until live `1.15.3` signatures, layouts, and rollback tests are independently confirmed, Stage 3 live writes remain **permanently frozen**—no guessed offsets are permitted.

| ID | Unverified `1.15.3` Engine Entry | Required Live Verification & Bypass Audit |
|---|---|---|
| **RE-1** | Per-state, per-good isolated price write entry (static anchors `0xDAECF0` / `0xDAEE50` -> `CState+0x9E8`) | Verify safe per-good local-price injection **and audit every vanilla consumer—building P&L settlement, pop purchasing power, world-market / trade-center arbitrage valuation, and AI construction forecasting—to confirm whether any path bypasses `0xDAECF0`/`0xDAEE50` and reads stale cached local prices (`CState+0x9E8` or secondary copies)**. Stage 3 stays frozen until every bypass is closed. |
| **RE-2** | Atomic building cash-pool / pop / government debit and carrier building credit entry | Verify shipper debits and carrier building credits (railways/ports) settle atomically at the same boundary with zero money creation/destruction and clean rollback on disable. |
| **RE-3** | Shared single cost snapshot for vanilla AI (`0xC8CED0` / `0xC8DA50`) and V3 Performance `invest_eval_fast` (`0x0c86710`) | Verify both paths consume one committed untruncated snapshot (`freight.shadow_valuation.v2`) for landed input prices, net ex-works output prices, and marginal railway expansion savings with **0 side effects and 0 RNG calls**. |
| **RE-4** | `CStateMarketData` sell-side auxiliary counter table offset | Required for symmetric two-sided Mode A warehouse order injection (mirroring buy-side `smd+0x258` without corrupting vanilla base sell orders). Until verified, one-sided live buy injection is forbidden to prevent macro cash windfalls. |

### 3.4 Stage 3 Hard Mutual-Exclusion Rules (Preventing Double Charging)

Stage 3 applies **all-or-nothing mutual exclusion** per `(market, good)`:

1. **Reject unverified flows**: Any `(market, good)` group containing unverified sea estimation (the 73.2% bucket) or unverified carriers is rejected from Stage 3 live takeover and remains read-only or on Version 1 fallback.
2. **Four atomic synchronized switches**: Any `(market, good)` group taken over by Stage 3 must atomically:
   - Bypass vanilla MAPI blended local pricing (preventing double discounting);
   - Stop Version 1 Scheme 3B extra `transportation` buy orders for covered flows (restoring `CState+0x60` via CAS once all goods in the market switch);
   - Never stack Mode A virtual warehouse orders on top of Mode B formula stabilization (Mode A order injection vs. Mode B `S_eff / D_eff` are **strictly mutually exclusive**);
   - Cap output strictly via `effectiveOutputCap = min(vanillaCap, availRatio)` (never multiplying both caps).

---

## 4. Version 2 Core Mathematical Model and BSP Parallel Water-Filling

This section defines the mathematical specification of the offline C++20 kernel `` `native/src/economy_v2_model.h` ``. All state and ledgers use **pure integer fixed-point arithmetic**, eliminating floating-point and FMA divergence across compilers and CPUs.

### 4.1 Fixed-Point Scales, Portable 128-Bit Overflow Protection, and Goods Profiles

- **Global integer scales**:
  - Quantities, capacities, cargo weight/volume footprints: `*Milli` (`kQuantityScale = 1000`, so 1 game order = `1000 milli`).
  - Prices, currency, rates, shares, weights, access ratios: `*Fixed` (`kFixedScale = 100000`, so `£1.00` or `100%` = `100000 fixed`).
  - Semantic primary key: `(stateId, goodKey)` everywhere (immune to `goodId` reordering across mod load lists).
- **Portable 128-bit arithmetic and fail-closed overflow**:
  - Raw `__int128` is forbidden (for MSVC portability). `econ_v2_detail` provides **signed and unsigned** 128-bit helpers (`WideMulDivFloorI64`, `WideMulDivCeilI64`, `WideMulDivRoundI64`, `CheckedAddI64`, `CheckedSubI64`, `CheckedMulI64`), using `__extension__ __int128` under `#if defined(__SIZEOF_INT128__)` and standard 64-bit decomposition or `<intrin.h>` on MSVC.
  - Any intermediate or accumulated value exceeding `int64_t` fails closed with **`EconomyV2Status::Overflow`** instead of wrapping silently.
- **Goods definition and modal load factor `k_m(g)`**:
  - `EconomyV2GoodDef` skips `localOnly || !tradeable || fixedPrice` goods. Default `strategicTierMultiplierFixed`: `Military`/`Staple` = `125000` (`1.25x`), `Industrial` = `110000` (`1.10x`), `General` = `100000` (`1.00x`), `Luxury` = `85000` (`0.85x`).
  - Modal capacity footprint factor for good $g$ on mode $m$ (in milli):

```text
k_m(g) = max(100, ceil(weightMilli(g) * 1000 / stdWeightMilli(m)),
                  ceil(volumeMilli(g) * 1000 / stdVolumeMilli(m)))
```

### 4.2 State Capacity and High-Cost Emergency Cart Floor (`C_cart_floor`)

Regular state capacity preserves Version 1's deduplicated net infrastructure formula:

```text
nonRailNetInfraMilli(s) = max(0, grossInfraMilli(s) - railInfraMilli(s) - infraUsageMilli(s))
C_base(s)               = MulDivFloor(nonRailNetInfraMilli(s), k1Fixed, 100000)
C_rail(s)               = MulDivFloor(spareRailTransSellMilli(s), 100000, cTransFixed)
C_total(s)              = C_base(s) + C_rail(s)
C_sea(s)                = 0                                                      (inland nullopt or 100% blockade *seaAccess == 0)
                        = MulDivFloor(MulDivFloor(C_total(s), clamp(*seaAccess, seaAccessMin, 100000), 100000),
                                      merchantMarineFactorFixed, 100000)         (other coastal states)
```

- **Zero-rail / full-infrastructure and wartime paralysis escape valve (`C_cart_floor`)**:
  - When an 1836 inland state industrializes with zero railways (`nonRailNetInfra == 0 && C_rail == 0`) or wartime labor shortages paralyze railways, zero regular capacity would otherwise deadlock construction materials and emergency grain completely.
  - v2 adds a separate **high-cost emergency cart/pack-animal floor pool**:

```text
C_cart_floor(s) = clamp(cartFloorMinMilli + MulDivFloor(alphaCartFixed, max(0, grossInfraMilli(s)), 100000),
                        cartFloorMinMilli, cartFloorMaxMilli)
```

  - Defaults: `cartFloorMinMilli = 20000` (20 units), `alphaCartFixed = 50000` (`0.5`), `cartFloorMaxMilli = 120000` (120 units).
  - **Strict pool separation and price penalty**: `C_cart_floor` activates only after regular `C_base + C_rail` is exhausted, billed at `emergencyCartRate = max(3.5 * railBaseRate, 2.0 * roadUnitRate)` with `operatorKnown = false, simulatedOnly = true`. Its fees accrue solely to `unattributedCarrierFeeFixed` and are **never credited to level-0 railway buildings**, signaling high transport scarcity to players and AI without undercutting real railways.

### 4.3 Multi-Good Shared `Cap_outbound_reachable(s, g)` and Triple Anti-Cobweb Damping

1. **Tight multi-good shared outbound capacity split (no N-fold inflation)**:
   Total outbound physical capacity of state $s$ is bounded by both remaining state capacity and the sum of live outgoing edge capacities:

```text
C_out_pool(s) = min(max(0, C_total(s) + C_cart_floor(s) - C_intl_used(s)),
                    sum_{e in out(s)} C_edge_avail(e))
```

   On a 100% blockaded island with no land edges, $\sum C_{\text{edge,avail}} = 0 \implies C_{\text{out\_pool}}(s) = 0$, ensuring true local surplus lowers origin price instead of inflating on unreachable demand.
   Computing each good's raw outbound capacity requirement under its minimum modal load factor `reqCap(s, g) = ceil(D_ext_raw(s, g) * k_min(g) / 1000)` and `ReqSum(s) = sum_g reqCap(s, g)`:

```text
Cap_out_cap(s, g)            = reqCap(s, g)                                       (if ReqSum(s) <= C_out_pool(s))
                             = floor(reqCap(s, g) * C_out_pool(s) / ReqSum(s))    (otherwise)
Cap_outbound_reachable(s, g) = floor(Cap_out_cap(s, g) * 1000 / k_min(g))
```

   This guarantees $\sum_g \lfloor \text{Cap\_outbound\_reachable}(s, g) \cdot k_{\min}(g) / 1000 \rfloor \le C_{\text{out\_pool}}(s)$ unconditionally.

2. **Three explicit anti-cobweb stabilizers (honest non-contraction boundary)**:
   - Origin external export demand applies **50% EMA smoothing** ($\lambda = 50\%$) before clamping to `Cap_outbound_reachable(s, g)`;
   - Target origin price uses Victoria 3 `1.15.3`'s 75% bounded price band (`[0.25 * basePrice, 1.75 * basePrice]`, independent of MAPI/vanilla access), followed by a **weekly step clamp** `maxOriginPriceStepFixed = 10000` (`±10% * basePrice / week`, configurable);
   - Dynamic C buyer freight share applies **50% damping**: `a_t = round((a_{t-1} + D / (D + S)) / 2)` computed strictly from pre-clearing cross-state operating deficit `D` and exportable surplus `S` (excluding routine warehouse restocking and `mixed` international components).
   - **Mathematical honesty**: A nonlinear multi-week transit-lagged economy with hard budget constraints is **not a proven global contraction mapping**. Instead of claiming contraction, v2 proves damped convergence empirically via mandatory test #11 (52 weeks, 2–4 week transit lag, tight bilateral budgets, and a 50% demand step, asserting zero `0.25 <-> 1.75` limit-cycle oscillation).

### 4.4 Bounded Marginal Value, Continuous Lipschitz Water-Filling, and Two-Phase BSP (`K_max = 6`)

1. **Bounded willingness-to-pay and alternative price (eliminating island divergence)**:
   Destination state $d$'s finite maximum willingness-to-pay `W_max(d, g)` equals an explicit `maxBuyerLandedPerUnitFixed` if provided, otherwise `MulDivFloor(strategicTierMultiplierFixed(g), MulDivFloor(175000, basePriceFixed(g), 100000), 100000)`.
   With bounded alternative threshold $P_{\text{alt}}(d, g) = \min(W_{\max}(d, g), P_{\text{second\_best}}(d, g))$ (taking $W_{\max}(d, g)$ directly when no backup route exists), route $r$'s marginal value per unit capacity is clamped to $[0, V_{\text{cap}}]$:

```text
v(r) = clamp(floor(max(0, P_alt(d, g) - (P_origin(s, g) + f_r)) * 1000 / k_r), 0, V_cap)
```

   ($k_r \ge 100$ prevents division by zero). Island luxury goods without land detours can never diverge to $\infty$ or starve emergency grain ports.

2. **Priority tiers and continuous weighted pro-rata water-filling (eliminating `1e-5` cliffs; zero virtual tolls)**:
   - Hard priority tiers: **Tier 0 (vanilla international `statePairs`) > Tier 1 (domestic operating deficits) > Tier 2 (domestic cross-state routine restocking)**; within each state, **P1 (endpoint) > P2 (pure transit)**.
   - Within the same tier, hard sorting cutoffs on $v(r)$ are eliminated in favor of strictly positive, Lipschitz-continuous competitive weights (`1e5` fixed; defaults `W_base = 100000` [1.0 floor], `W_bonus = 200000` [up to +2.0 gain], `V_ref = 3000000` [£30]):

```text
w_i = MulDivFloor(reqCap_i, W_base + clamp(MulDivFloor(v_i, 100000, V_ref), 0, W_bonus), 100000)
```

   - For any overloaded resource $C_{\text{rem}}$, exact finite-step integer water-filling finds water level $\lambda$ such that $\sum_i \min(\text{reqCap}_i, \lfloor \lambda w_i \rfloor) \le C_{\text{rem}}$; saturated flows lock at $\text{reqCap}_i$, unsaturated flows split proportionally to $w_i$, and integer remainders resolve deterministically via largest-remainder plus canonical key `(marketId, goodKey, srcStateId, dstStateId, routeHash)`.
   - **Strict Q9 compliance (zero virtual congestion surcharge)**: Competitive weights govern allocation shares only; billed freight always equals real leg unit rates plus handling fees.

3. **Two-phase BSP bounded iteration (`K_max = 6` rounds) with order-independent multi-resource clearing**:
   - **Phase A (lock-free read-only parallel; executable via `v3mf.task.v1` sharded by `(market, good)`)**: Workers read only the frozen round snapshot `ReadOnlyCapView` (remaining state/sea/cart/edge/origin capacities, origin prices, and unit rates), compute routes (up to `<= 8` non-dominated `(cost, weeks)` labels for perishables), budget pre-checks, and weights, and emit `IntentBatch(market, good)` with **zero shared writes and zero lock contention**.
   - **Phase B (barrier + order-independent multi-resource water-filling)**: After collecting all `IntentBatch` records, the coordinator **never deducts shared resources sequentially in arbitrary iteration order**. Instead, it solves an independent continuous weighted water-filling cap `alloc_res(i)` for every constrained shared resource (origin supply, each edge, state `C_sea`, state `C_total`, `C_cart_floor`, and bilateral buyer/seller budgets), takes the **`min`** across all caps along each flow's path, and commits settled lots in canonical `(marketId, goodKey, srcStateId, dstStateId, routeHash)` order before advancing residuals to round $r+1$.
   - **Formal guarantees**: Zero resource oversubscription, 100% input-permutation invariance (shuffling states, edges, or goods yields identical outputs), and **0-bit difference** between 1-thread sequential and 4-thread parallel execution (`planDigest` match).

### 4.5 Modal Dynamic Rates, Anti-Split Rounding, and Double-Entry Money Conservation

- **Modal rates and dynamic road floor (blocking railway death spirals)**:
  - **Rail**: Priced from endpoint mean `localTransPriceFixed`, `cTransFixed`, and `distRef`; `operatorKnown = true` when `operatorBuildingHandle != 0`.
  - **Road**: Enforces dynamic lower bound `roadUnitRate(e) = max(roadBaseRate, MulDivRound(roadPremiumRatioFixed, railRefRate(e), 100000))` (default `roadPremiumRatioFixed = 160000` [`1.60x`], config hard-clamped `>= 125000` [`1.25x`]), guaranteeing road remains strictly more expensive than rail even if railway `transportation` hits its `+75%` price cap.
  - **EmergencyCart**: `max(3.5 * railBaseRate, 2.0 * roadUnitRate)`, `operatorKnown = false`.
  - **River / VerifiedCoastal**: Base modal rates modulated by sea-access blockade and merchant-marine factors.
- **Anti-split rounding guard and minimum lot threshold**:
  - `kMinLotQuantityMilli = 10` prevents `1 milli` dust lots from churning zero-value transactions; sub-threshold residuals stay in local unmet/surplus ledgers to preserve 0-error mass conservation.
  - Every valid lot with positive quantity, distance, and rate bills each leg using **`WideMulDivCeilI64` with floor `>= 1 fixed` (`1e-5 £`)** and deterministic largest-remainder multi-leg distribution by `(edgeId, legIdx)`, guaranteeing that splitting 1,000 orders into 100 lots of 10 never lowers total freight fees.
- **Double-entry money conservation (exact 0 error with carrier attribution)**:
  - Distinguishing verified carriers (`attributedCarrierRevenueFixed`) from unowned modes (`unattributedCarrierFeeFixed`: road, `C_cart_floor`, unowned waterways), every lot and market total strictly satisfy:

```text
buyerPaidFixed - sellerReceivedFixed
  == buyerFeeFixed + sellerFeeFixed
  == sum(leg.feeFixed + leg.handlingFeeFixed)
  == attributedCarrierRevenueFixed + unattributedCarrierFeeFixed
```

- **Honest Braess boundary note**: On arbitrary cyclic multi-commodity networks, non-convex `P1 > P2` priority constraints cannot universally rule out local Braess anomalies; the kernel exposes `monotonicityAnomalyCount` for transparent auditing rather than claiming unproven global convexity.

---

## 5. Three-Layer Coupling: Domestic Freight x Maritime Shipping x World Trade

To resolve Version 1's 73.2% unverified sea estimation and international accounting split, v2 enforces three explicit physical layers:

| Layer | Scope & Input | Capacity Deduction & Priority | Billing, Dynamic C & Stage 3 Boundary |
|---|---|---|---|
| **Layer 1: International trade & merchant marine** | Vanilla `CState+0x898` international `statePairs` (`EconomyV2IntlPair1e5`) | **Tier 0 highest physical priority**; converted losslessly from `1e5` to `milli` via cross-week `PairRemainder in [0, 99]`, deducting coastal origin/destination `C_sea` and `C_total` scaled by `merchantMarineFactorFixed` | `mixed` international components never update domestic Dynamic C buyer shares; cross-week remainders enter exact mass conservation |
| **Layer 2: Verified domestic coastal vs. isolated unverified sea estimate** | (1) Verified domestic coastal lanes (`VerifiedCoastal`); (2) residual proportional same-market sea estimates | (1) Competes in Tier 1/2 BSP under `seaAccessFixed` (100% blockade `== 0` halts sailings) and `merchantMarineFactorFixed`; (2) **strictly isolated in `unverifiedSeaEstimatedMilli`** | (1) Billed normally; (2) **forced `simulatedOnly = true`, zero fees, never competes with rail, excluded from Dynamic C, barred from Stage 3 live writes** |
| **Layer 3: Domestic overland & river** | Rail / Road / River / overflow `EmergencyCart` | Competes under Tier 1 (operating) > Tier 2 (restocking) and P1 > P2 via BSP continuous water-filling using `k_m(g)` footprints | Full origin pricing, Dynamic C share, real freight billing, and double-entry attribution |

Every `(market, good)` satisfies the joint three-layer mass conservation identity (`conservationErrorMilli == 0`):

```text
Delta(inTransit) + Delta(warehouseStock)
  == produced + intlIn_eff - intlOut_eff - actualUsed - storageLoss - transitLoss
```

(`intlIn_eff` and `intlOut_eff` account for cross-week `1e5` `PairRemainder` carryovers so no fractional mass is lost.)

---

## 6. Completed V3ModFramework (V3MF v0.6.0+ / PR #39–#40) Safety Matrix

The matrix below is verified directly against upstream framework source (`c4b329e`), documenting real ABI bounds, capability gates, thread rules, and **explicitly non-existent APIs**:

| V3MF Service | Verified Prerequisite & Capability Gate | Thread / Lifecycle Bounds | Safe Economy v2 Usage & Fallback |
|---|---|---|---|
| **`v3mf.task.v1`** | **0 extra capabilities**; always available on host | Lazy thread pool (`clamp(cores/2, 1, 4)` workers, 256 queue / 512 records); SEH-wrapped callbacks; `v3mf_task_shutdown_nonblocking()` prevents `RtlExitUserProcess` deadlock; workers must never read engine memory | **Primary enabler**: Runs BSP Phase A `(market, good)` shards lock-free in parallel; main thread joins deterministically at `N+1` via `wait_task`. Standalone falls back to 1 thread with **0-bit `planDigest` difference**. |
| **`v3mf.panel.v1`** | Not built into host; supplied by optional `v3mf-overlay` (`gfx`); consumer queries via `v3mf_panel_get(api)` and holds **`V3MF_CAP_GUI`** (reusing 5 capabilities `hook,gfx,config,content,gui` + `optional_dependencies: ["v3mf-overlay"]`) | 56B ABI; pure-ASCII 2-arg `poll`; bound lazily on `V3MF_EVENT_PLUGINS_LOADED` and driven on main-thread `on_frame`; max 4 panels x 64 rows (`<=127B` text); zero cost while hidden; `Ctrl+F8` toggle avoids `VK_INSERT` | **Optional read-only diagnostic panel**: Displays v2 shadow reconciliation, conservation errors, bottleneck states, and dual LA metrics. Degrades **100% silently to ImGui** when standalone, missing `v3mf-overlay`, or denied `gui`. |
| **`v3mf.objects.v1`** & **`v3mf.data.v1`** | Requires `framework.ini` **`[data] enabled=1` (OFF by default)** + `V3MF_CAP_DATA` (`open_panel` also needs `V3MF_CAP_GUI`); `1.15.3` single-player dual-flag only | **Main thread only** inside host `object_enter` callback windows (never command/worker threads); only 7 object types (**no Goods / TradeRoute / Spline**); returns localized UTF-8 text; any engine SEH permanently trips the service for the process | **Never usable for 1,156 x 54 full-map weekly scans**; optionally used for low-frequency spot diagnostics and one-click jump to bottleneck state/market (`open_panel`). |
| **`v3mf.script.v1`** | Requires **`[script] enabled=1` (OFF by default)** + `V3MF_CAP_SCRIPT`; `1.15.3` single-player only | **Main thread only**; acquires global RNG lock (`0x5439e60+16`) and slot, returning `V3MF_EBUSY` while simulation is busy; single fault permanently disables runner | **Never a core economy dependency**; strictly optional fallback for registering `v3mf_freight_*` read-only triggers for Workshop mod interoperability. |
| **`v3mf.memory.v1`** | **0 extra capabilities**; works even when `v3_memory` is disabled | Dynamically resolves `K32GetProcessMemoryInfo` / `psapi.dll`; thread-safe read-only | Optional diagnostic readout for monitoring economy snapshot and scratch-workspace memory footprint. |
| **`freight.shadow_valuation.v1` -> `v2`** | Plugin-published read-only shared service (alongside `v3perf.{session,gui,game}.v1` and `v3mf.lifecycle.v1`) | **`v1`** uses a 4-slot `.bss` pool capped at **4,096 entries** (sets `kShadowValFlagTruncated` on overflow); **`v2`** upgrades to dynamic untruncated full-map RCU double buffering | **`v1` is strictly diagnostic-only in Stages 0–2**; upgrading to untruncated **`v2`** is a hard Stage 3 prerequisite for AI and V3 Performance `invest_eval_fast` so entries 4097+ never fall back to vanilla MAPI and split market valuations. |

> **Anti-hallucination boundary — V3MF does NOT provide**:
> 1. Any API to write custom binary sections into `.v3` save files;
> 2. Any generic ABI to mutate building cash pools, national treasuries, or per-good local transaction prices;
> 3. Any cross-client multiplayer state synchronization or handshake channel.

---

## 7. Cross-Module Mode A / Mode B Contract with Warehousing (Track C)

Economy v2 (Track B) and Warehousing (Track C, specified in `` `docs/WAREHOUSE_DESIGN.md` `` and `` `docs/en/WAREHOUSE_DESIGN.md` ``) enforce **zero cross-`#include`, pure value-passed PODs, and strict single-source-of-truth separation**:

- **Single Source of Truth (SSOT)**:
  - **Warehousing** owns physical inventory (`stockMilli`), storage/throughput caps, decay rules, sidecar anti-cross-save persistence, and anti-arbitrage guards.
  - **Economy v2** owns network flow clearing, freight billing, and the in-transit queue (including per-`(stateId, goodKey)` inbound restocking in-transit quantity **`inTransitInboundIntakeMilli`**).
- **Dual Modes**:
  - **Mode A (Standalone / Version 1 transition)**: Executed independently by `` `native/src/warehouse_model.h` `` using `seaAccessFixed`, `coverageWeeksFixed`, and vanilla base buy/sell orders (`+0x170` / `+0x1D0`). Live order injection stays disabled until RE-4 verifies the sell-side auxiliary counter table offset.
  - **Mode B (Two-phase handshake coupled with Economy v2)**: Field-for-field identical POD structs across Track B and Track C (`*Milli = 1e3`, `*Fixed = 1e5`, semantic key `(stateId, goodKey)`):

### 7.1 Locked Mode B POD Contracts

**Phase 1 (Warehouse -> Economy v2): `WarehouseWeekIntent`**

| Field | Type | Semantics & Double-Accounting Guard |
|---|---|---|
| `stateId` | `uint32_t` | Target state ID |
| `goodKey` | `std::string` | Stable semantic good key (immune to mod load-order shifts) |
| `availStockAfterDecayMilli` | `int64_t` | Available stock after applying weekly warehouse decay (milli) |
| `decayMilli` | `int64_t` | Weekly storage decay (fed into joint mass conservation check) |
| `maxLocalReleaseMilli` | `int64_t` | Local direct release cap: **0 freight, 0 goods payment, 0 cross-state capacity** (never re-charges owned stock) |
| `maxExportReleaseMilli` | `int64_t` | Origin-warehouse cross-state export release cap: billed through real freight & settlement |
| `maxLocalSurplusIntakeMilli` | `int64_t` | Local intake cap absorbing only genuine same-state surplus (0 cross-state capacity) |
| `maxCrossStateIntakeMilli` | `int64_t` | Cross-state restock cap: Economy v2 **Tier 2 low priority**, **excluded from Dynamic C denominator `D`** |
| `maxIntakeLandedPriceFixed` | `int64_t` | Maximum acceptable landed price for restocking (`1e5`) |
| `minReleasePriceFixed` | `int64_t` | Minimum price threshold triggering stock release (`1e5`) |
| `intakeBudgetFixed` | `int64_t` | Available weekly cash budget for restocking (`1e5`) |
| `emergencyRelease` | `bool` | Wartime / blockade emergency release flag |
| `emergencyStrategicIntake` | `bool` | Wartime strategic stockpiling flag (hard-capped at 15% of sellable surplus, still paying real budget & freight) |

**Phase 2 (Economy v2 -> Warehouse): `WarehouseWeekCommit` + In-Transit SSOT Feedback**

| Field | Type | Semantics & Anti-Leak Contract |
|---|---|---|
| `stateId` | `uint32_t` | Target state ID |
| `goodKey` | `std::string` | Stable semantic good key |
| `actualLocalReleaseMilli` | `int64_t` | Actual local direct release offsetting local deficit (0 freight, 0 goods payment) |
| `actualExportReleaseMilli` | `int64_t` | Actual cross-state export release cleared with real freight |
| `actualLocalSurplusIntakeMilli` | `int64_t` | Actual same-state surplus stored locally |
| `actualCrossStateArrivedIntakeMilli` | `int64_t` | **Actual cross-state restocking arriving this week after transit loss** (never booked early on shipment week) |
| `actualCrossStateShippedIntakeMilli` | `int64_t` | Newly shipped cross-state restocking entering Economy v2 in-transit queue |
| `actualCrossStateTransitLossMilli` | `int64_t` | Transit loss on in-transit restocking (**closes permanent in-transit reservation leak**) |
| `weightedIntakeCostFixed` | `int64_t` | Weighted landed unit cost of actual intake (`1e5`) |

Economy v2 also supplies **`inTransitInboundIntakeMilli`** per `(stateId, goodKey)` into the next week's Warehouse Phase 1, strictly preserving the cross-week in-transit identity:

```text
inTransitInbound_next == inTransitInbound
                       + actualCrossStateShippedIntakeMilli
                       - actualCrossStateArrivedIntakeMilli
                       - actualCrossStateTransitLossMilli
```

### 7.2 Six-Step Weekly Settlement Sequence, Dual LA Metrics, and Joint Conservation Proof

1. **Step 1 (Decay & intent declaration)**: Warehouse deducts live `inTransitInboundIntakeMilli` from free capacity, applies weekly `decayMilli`, and emits `WarehouseWeekIntent`.
2. **Step 2 (Local release & local surplus netting)**: Local operating deficits draw first from `actualLocalReleaseMilli <= maxLocalReleaseMilli` (0 freight, 0 payment, 0 cross-state capacity, eliminating self-stock double payment and buy-low/sell-high exploits); genuine local surplus after operating demand may enter `actualLocalSurplusIntakeMilli`.
3. **Step 3 (Tier 2 cross-state restocking & export integration)**: `maxExportReleaseMilli` joins origin market supply under real freight; `maxCrossStateIntakeMilli` enters strictly as **Tier 2** (receiving only post-Tier-1 residual supply and capacity) and **never enters Dynamic C denominator `D`**.
4. **Step 4 (Economy v2 BSP clearing & arrival settlement)**: Economy v2 matures arriving lots (deducting transit loss to produce `actualCrossStateArrivedIntakeMilli`), dispatches new `actualCrossStateShippedIntakeMilli`, records `actualCrossStateTransitLossMilli`, and returns `WarehouseWeekCommit`.
5. **Step 5 (Dual LA metrics & mutually exclusive price stabilization)**:
   - **`rawTransportLaFixed`**: Pure physical transport fulfillment ratio; **never counts warehouse release as transport capacity**, preventing temporary drawdowns from masking railway deficits and misleading players or AI.
   - **`effectiveSupplySecurityFixed`**: Effective supply security including warehouse release, driving `outputCap = min(vanillaCap, availAfterWh / requiredInput)`.
   - **Mutually exclusive stabilization**: Mode A two-sided order injection and Mode B formula `S_eff = S_op + whRelease` / `D_eff = D_op + whIntake` are **strictly mutually exclusive** (never double-stabilized).
6. **Step 6 (Algebraic proof of zero-error joint mass conservation)**:
   - Warehouse: $\Delta \text{whStock} = \text{localIntake} + \text{crossArrived} - \text{localRelease} - \text{exportRelease} - \text{whDecay}$.
   - Economy in-transit: $\Delta \text{econInTransit} = \text{domesticShipped} + \text{crossShipped} - \text{domesticArrived} - \text{crossArrived} - \text{econTransitLoss}$.
   - Market balance: $\text{produced} + \text{intlIn\_eff} - \text{intlOut\_eff} + \text{localRelease} + \text{exportRelease} + \text{domesticArrived} = \text{actualUsed} + \text{localIntake} + \text{domesticShipped} + \text{crossShipped}$.
   - Summing all three cancels `localRelease`, `exportRelease`, `localIntake`, `crossArrived`, `crossShipped`, `domesticShipped`, and `domesticArrived` identically, leaving the exact zero-error joint conservation law:

```text
Delta(whStock + econInTransit)
  == produced + intlIn_eff - intlOut_eff - actualUsed - whDecay - econTransitLoss
```

---

## 8. Performance Budget, AI, GORA Coexistence, Multiplayer 0 OOS, and Offline Verification

### 8.1 120-Day Speed-5 Performance Budget (Targeting A25)

| Stage / Thread | Current V1 Live (R310) | v2 Target Budget | Engineering Mechanism |
|---|---|---|---|
| **Static / low-frequency topology** | Re-decoded weekly in `CopyNativeSnapshot` | **`< 2 ms`** (refreshed only on world/rail/port change) | Split static `SplineNetwork`/`SeaGeography` views from weekly dynamic arrays; cache CSR adjacency |
| **Synchronous command-thread capture** | **169.5 ms** (**312.5 ms** total; **344–391 ms** at speed 5) | **`<= 25–35 ms/week`** | Copy compact dynamic order/capacity arrays only; never run full v2 solver synchronously on the command thread |
| **Two-beat async solve (`v3mf.task.v1`)** | Single worker with `std::map` heap churn | 1 core `<= 45 ms`; **2–4 cores `<= 15 ms`** | Flat dense arrays + CSR edges + preallocated scratch buffers (zero hot-path `malloc`); BSP Phase A parallelized by `(market, good)` |
| **`N+1` boundary commit** | — | **`< 2 ms`** | Deterministic `wait_task` barrier at `N+1` before atomic swap; **never skip weeks or fall back on wall-clock timeout** (preserves 1/3/5-speed bit identity) |
| **Whole-game target (A25)** | Open | Present P95 delta **`<= 2.0 ms`**; 120-day speed-5 slowdown **`<= 5.0%`** | Eliminates long command-thread stalls and frame-time spikes |

### 8.2 AI Adaptation and V3 Performance Alignment

- During Stages 0–2, vanilla AI and V3 Performance's `invest_eval_fast` (`0x0c86710`) continue reading Version 1's shared `CState+0x60` and `transportation` orders consistently.
- Before unlocking Stage 3, untruncated **`freight.shadow_valuation.v2`** must feed landed input costs, net ex-works output prices, and marginal railway capacity savings to both vanilla AI (`0xC8CED0`/`0xC8DA50`) and `invest_eval_fast` with 0 side effects and 0 RNG consumption, while `rawTransportLaFixed` keeps railway expansion signals unmasked by temporary warehouse drawdowns.

### 8.3 GORA `1.4.9` and Workshop Overhaul Mod Coexistence

- **No 128-good model cap**: The v2 kernel indexes goods dynamically via `goodKey` and dense vectors rather than fixed 2x64-bit masks; unknown Workshop goods fall back safely to `k = 1.0`, `loss = 0`, and `General` strategic tier.
- **Configurable carrier building keys**: Railway and port capacity sources accept configurable building key lists instead of hardcoding `building_railway` alone.
- **Non-invasive files and isolated config**: Never overwrites vanilla MAPI `base_values` or static modifier files; all new v2 settings use the `economy_v2_*` prefix separate from `native/src/native_economy_write.h`.

### 8.4 Multiplayer 0 OOS Boundary and Future Admission

- **Current and early v2**: Strictly single-player dual-flag (`0x05C9D578` + `0x05C9D6D0`) plus `v3perf.session.v1` fail-closed; multiplayer performs zero writes, zero `v3mf.{data,objects,script}.v1` calls, and zero RNG consumption.
- **Future synchronized multiplayer gate (`V3MF_FLAG_MULTIPLAYER_SAFE` forbidden until proven)**: Fixed-point determinism and bit-identical `planDigest` are necessary but insufficient; enabling multiplayer would additionally require **cross-client config and sidecar digest synchronization** plus live two-machine 120-day, hotjoin, and resync testing with zero `4:Counters` / `Pops` desyncs.

### 8.5 Mandatory 14-Category Offline C++20 Verification Matrix

The offline prototype (`` `native/src/economy_v2_model.h` `` and `` `native/test/test_economy_v2_model.cpp` ``—pure standard C++20, zero `<windows.h>`, zero raw `__int128`, compiling cleanly with zero warnings under both Zig Clang `-std=c++20 -O2 -Wall -Wextra -Werror` and MSVC 2022 `/std:c++20 /permissive- /EHsc /W4 /WX` for `1.15.3` and `1.15.1`) must pass all 14 mandatory test categories:

| # | Mandatory Test Category | Key Assertions |
|---|---|---|
| 1 | **Market-wide mass conservation** | Includes cross-week `1e5` `PairRemainder` (`[0, 99]`), storage decay, and transit loss; `conservationErrorMilli == 0` |
| 2 | **Double-entry money conservation** | Every lot and market total satisfies `buyerPaid - sellerReceived == buyerFee + sellerFee == sum(legFees) == attributed + unattributed` (0 error) |
| 3 | **Permutation invariance (zero state-ID bias)** | Shuffling state IDs, edges, and goods produces 0-bit identical deliveries, per-state costs, and `planDigest` |
| 4 | **Bounded marginal value & cliff-free water-filling** | Unbacked island luxuries never starve emergency grain ports; `1e-5` perturbations in `v_i` shift allocations smoothly with no `100% -> 0%` cliff |
| 5 | **True multi-threaded BSP bit identity** | 4-thread `std::thread` Phase A vs. 1-thread sequential execution yields **0-bit difference** across all ledgers and `planDigest` |
| 6 | **Anti-split rounding & dust-lot threshold** | Splitting 1,000 orders into 100 x 10 never lowers total fees (`ceil >= 1 fixed`); `< kMinLotQuantityMilli (10)` dust lots do not churn and preserve 0-error mass conservation |
| 7 | **`C_cart_floor` unblocking & dynamic road floor** | Zero-rail full-infra inland state unblocks via `C_cart_floor` credited solely to `unattributedCarrierFeeFixed`; road stays `>= 1.60x` (hard floor `>= 1.25x`) even when rail hits `+75%` |
| 8 | **Three-layer maritime/international coupling** | International `statePairs` deduct coastal Tier 0 & `merchant_marine`; verified domestic coastal settles normally; unverified sea estimates stay `simulatedOnly` with zero fees and zero Dynamic C pollution |
| 9 | **MAPI orthogonality & deduplicated output cap** | Varying vanilla MAPI `0%–100%` leaves settled v2 trades bit-identical; output cap uses `min(vanillaCap, availRatio)` |
| 10 | **Shared multi-good `Cap_outbound_reachable`** | Congested and fully blockaded origins clamp effective external demand tightly against edge/state pools with zero N-fold inflation |
| 11 | **52-week lagged tight-budget cobweb damping** | Under 2–4 week transit lags, tight bilateral budgets, and a 50% demand step, triple damping converges without `0.25 <-> 1.75` limit cycles |
| 12 | **Cross-track Mode B warehouse joint conservation** | Using locked `WarehouseWeekIntent` / `WarehouseWeekCommit`, verifies 0-fee/0-payment local release, real-freight export release, Tier 2 restocking excluded from Dynamic C, multi-week in-transit restocking with `actualCrossStateTransitLossMilli` zero leak, dual `rawTransportLaFixed` vs. `effectiveSupplySecurityFixed`, and 0 joint conservation error |
| 13 | **Extreme stress & 128-bit overflow guard** | Qing-scale extreme (`5e8 milli * 5e7 fixed`) runs without wraparound; intentional `> INT64_MAX` triggers fail-closed `EconomyV2Status::Overflow`; full sea blockade reroutes to land/release; wartime capacity halving remains stable |
| 14 | **520-week steady state & scale microbenchmark** | 10-year (520-week) run shows zero money drift or negative stock; 200-state x 20-good benchmark runs in milliseconds with deterministic repeat `planDigest` |

> **Verification boundary statement**: Passing all 14 offline C++20 test categories proves mathematical soundness, parallel determinism, overflow safety, and cross-module warehouse conservation only—**it does not constitute live engine integration or Stage 3 write sign-off**. Live `1.15.3` write safety, 120-day speed-5 A25 budgets, and two-machine multiplayer 0 OOS must be proven independently against all gates in Sections 3.2–3.3.

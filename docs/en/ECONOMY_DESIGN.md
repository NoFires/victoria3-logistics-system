# Logistics Rewrite Economy Design

[简体中文](../ECONOMY_DESIGN.md) | **English** · [Home](../../README.en.md) · [Master Plan](MASTER_PLAN.md) · [Architecture](ARCHITECTURE.md) · [Status](STATUS.md) · [Results](RESULTS.md)

Version 1 lets local railways carry endpoint and transit freight demand and lets Logistics Access affect local state prices. **Single-player mode enables both economy switches by default (`economy_beta=1`, `economy_settle=1`); multiplayer refuses writes automatically, and setting both to `0` in `freight.ini` switches back to read-only.** Version 1 Stages 1–4 still have [open gates](STATUS.md), and Version 2 remains frozen. This document records the Phase 2 *Logistics Rewrite* v1 specification revision `v1.4` alongside implementation differences for Victoria 3 `1.15.3` (`v1.4` is the economy design revision, distinct from player release `v0.1` and game version `1.15.3`). Measured numbers live in [Results](RESULTS.md).

## 0. Scope

Vanilla continues to decide buy/sell demand, international trade, and sea routes. The model computes transportable volume and shortfalls. Vanilla UI filters, hover previews, and color palettes change presentation only. The logistics economy has only two write points: the derived `state_market_access_price_impact` modifier and extra local `transportation` buy orders. Both switches default to ON and operate independently, and writes are refused in multiplayer or whenever single-player state cannot be verified.

## 1. Vanilla Parameter Reference

Verified against early `1.15` game files for comparison and test fixtures. Re-check definitions, runtime modifiers, and units whenever migrating game versions.

| Mechanism | Vanilla definition and values (Victoria 3 `1.15`) | Source |
|---|---|---|
| Price-impact modifier | `state_market_access_price_impact`, base **0.75**, modified by tech `+0.10`/`+0.05`, Traditionalism `-0.15`, major river/natural harbor traits `+0.05`, Road Maintenance `+0.05`, disasters `-0.05` | `00_code_static_modifiers.txt:49`, etc. |
| Local price formula | Price weight `w = market_access × price_impact`, `P_local = w × P_market + (1 - w) × P_state` | `concepts_l_simp_chinese.yml:547` |
| Infrastructure sources | State base `+3`, population (per 100k), major river trait `+15`/`+20`, Port `+3`/`+4`/`+5`, Urban Center `+1`/`+2`, Railway `+20`/`+25`/`+30`/`+40`/`+55` | `11_private_infrastructure.txt`, etc. |
| Railway transport output | `transportation` (base price `30`, `local = yes`), Early Trains **+20**, Steam **+25** (Railroad Syndicate `+30`), Electric **+35**, Diesel **+40** | `00_goods.txt:202`, `11_private_infrastructure.txt:100-303` |
| World-market access | Coastal states route via world-market hubs with distance decay (floor **0.25**), sea-node ice (`-15%`/`-33%`), and blockade strength scaling | `00_defines.txt:433-451` |

## 2. State Capacity and Priority

[State inputs](../../native/src/native_state_capacity.h) supply gross infrastructure, railway contribution, building usage, available `transportation` supply, sea access, and price modifiers. The [production entry](../../native/src/native_trade_view.cpp) is `BuildNativeTradeFacts`; the pure model solver is [EvaluateLogisticsCapacity](../../native/src/logistics_capacity.h).

```text
Non-rail net infra = max(0, Gross Infra - Railway Infra Contribution - Local Building Usage)
C_base  = Non-rail net infra * k1
S_trans = min(Actual railway sales, max(0, Total statewide transportation sales - Vanilla base buy orders))
C_rail  = S_trans / c_trans
C_total = C_base + C_rail
C_sea   = C_total * clamp(World-market sea access, seaAccessMin, 1)
```

Railway-generated infrastructure is excluded from the free base pool so it is never double-counted. Sea flows consume both the sea-side cap and total state capacity. States without valid sea parameters (inland states with `hasSeaAccess = false` → `seaAccessFactor = nullopt`, distinct from coastal states at `0.0` blockade) cannot carry candidates requiring sea access. When railway sales are zero, `transportation` produced by other buildings cannot substitute for railway supply. The `grossInfraFallback` flag marks unsplit inputs: on R312 `main`, `EvaluateLogisticsCapacity` zeroes `nonRailNetInfrastructure`, `baseCapacity`, `railCapacity`, and `totalCapacity` (`seaCapacity = nullopt`) and skips economy writes for that state.

1. Domestic shipments from [Phase 1 final flows](ARCHITECTURE.md) consume capacity in every traversed state, counted once per shipment per state. International `statePairs` consume sea-side and total capacity at origin and destination states.
2. When residual same-market supply and demand remain unmatched, the capacity layer aggregates pairable volume per market and good and generates proportional sea candidates between endpoints with positive sea access. This estimates sea-side capacity only without proving per-pair vanilla routes and never writes back to Phase 1 map lines or the Freight demand ledger.
3. Each state prioritizes origin/destination flows (`P1`) over pure transit flows (`P2`), which share remaining capacity. Within each tier, flows allocate proportionally to requested volume under constraints and settle only when every state along the route can honor its share. Unused capacity freed by downstream bottlenecks returns to the same pool while unsettled flows keep sharing by original request size.
4. Settle routes that do not displace endpoint demand first. In an interlock, remove strictly dominated gates and reserve a proportional share at the tightest constraint. Move transit capacity to endpoints only within the spare budget of all affected gates. Two-state coastal flows can use an overland detour. Count a sea gate once per state per route. Global optimality and monotonicity on arbitrary cycles remain unproven.

For railway capacity, use the smaller of actual railway sales and spare statewide transportation supply. Missing railway data blocks capacity and writes for the affected state. Only sea-eligible endpoints share a maritime match. For domestic transit shortfalls the model tries one more route between the same physical endpoints. Goods share spare capacity in proportion to outstanding demand. The final shortfall reflects the ports each path used and the total volume carried at each endpoint. The map retains the initial route. The access denominator sums delivered volume and physical gaps directly to avoid cancellation in `T - U`.

## 3. Logistics Access and Price Impact

For each state, `T` is bidirectional send/receive target volume, `A` is bidirectional satisfied volume, and `U` is upstream supply/demand shortfall (no producer or no buyer). Pure transit is excluded from local `LA`. Subtracting `U` avoids double-penalizing supply/demand imbalance.

```text
Transportable target H = A + disconnected + sea + land + transit gaps
rawLA                  = 1                              if H <= 1e-12
                       = clamp((A + s) / (H + s), 0, 1) otherwise
LA                     = clamp(rawLA, prev_LA - step, prev_LA + step)
delta                  = beta * (LA - 0.75)
price_impact           = clamp(vanilla_modifier_sum + delta, beta * impact_min, 1)  when beta > 0
price_weight           = vanilla_market_access * price_impact
```

`s` is the model smoothing target (default `0`). Without prior history, `LA` starts at `rawLA`. Single-player writes use a fixed baseline for each 168-hour game period, including retries and settings changes. A world change or date rollback clears the history. Saves do not preserve it yet. Market `LA` cards weight states by `H`, while state badges show the local value. A same-market flow creates endpoint demand at both ends, whereas the trade volume card counts it once.

Version 1 uses 0.75 as its fixed LA reference and reads the live state total including Workshop modifiers. The first direct modifier may be an additive term. A missing price key or invalid cache blocks price writes and restoration for that state (`PriceRestoreStats` tracks `restored`, `skippedUnreliable`, `missingState`, `casFailed`, and `refusedSession` on R312 `main`). Verified rail capacity and transport orders remain available. [Independent domestic freight quotes](ECONOMY_PROPOSAL.md) run live as read-only tooltips (R311) alongside the R312 read-only shadow-economy loop (`domestic_shadow_economy.h`); neither switches actual in-game transaction prices.

Setting `beta = 0` disables price-impact writes while leaving transport settlement governed by its own switch. At `beta = 1` and `LA = 1`, vanilla technology and law modifiers still apply (for example, net `-0.10` in Section 6 yields `90%` final price impact). Zero vanilla market access still yields zero price weight.

## 4. Scheme 3B and Extra Buy Orders

```text
Q_used  = Carried P1 + Carried P2
Q_base  = min(Q_used, C_base)
Q_rail  = max(0, Q_used - C_base)
D_trans = min(S_trans, Q_rail * c_trans)
```

The [model](../../native/src/logistics_capacity.h) computes demand and capped plans first. [Before writing](../../native/src/native_economy_write.h), the runtime re-verifies state identity, session, world, live spare supply, and building sales. UI readouts show model demand and planned volume; actual injected buy orders can be smaller.

- Total state sales are approximated by summing each building's goods sell volume multiplied by its local price. Extra buy-order value must stay **strictly below 2%**: at matching `1e5` fixed-point scale in the same period, `50 * order_qty * transport_price < total_sales * 100000`. Missing denominators or prices stop orders.
- When hitting the sales cap or when local `transportation` price is `>= 51`, `P1` orders stop and only `P2` remains within the strict cap. Live injection is also bounded by `max(0, total_sell - max(base_buy, vanilla_rebuilt_total_buy))`.
- Scheme 3B adds local buy orders only—it does not implement Scheme 3A fee deduction or cross-country transfers. `scheme3ACount` tracks constrained states and does not measure actual railway profit.
- With both switches OFF at startup, economy write hooks are not installed. Enabling either switch attempts to install both hooks and gates each write against the active plan. Until both hooks are confirmed enabled they only forward vanilla calls. Failed installation retains the original callbacks. Losing proof of single-player status revokes the plan and clock before throttling. Changing settings invalidates existing plans, and both entry points re-check world identity and snapshot revision before fetching a plan and before writing. When price influence is disabled, the next successful command-boundary snapshot revalidates single-player status, the world and each full state handle. It restores the current clamped vanilla modifier only where the cache still matches Freight's last write in that world. Existing buy orders decay on vanilla rebuilds.

## 5. Shortfall Causes and Player Counters

Each state's `T - A` shortfall decomposes conservatively into five causes; missing geometry affects only draw coverage. Market and state [tooltips](../../native/src/logistics_ui.cpp) surface advice for the dominant cause.

| Model field | Meaning | First check |
|---|---|---|
| `UpstreamShortage` | Insufficient supply or excess export lacking buyers | Add production for deficits, or find buyers for surplus |
| `Disconnected` | Counterparty exists but no active route connects them | Land links, ports, and market membership |
| `SeaAccessCap` | Sea-side capacity cap at origin or destination | Port access at both ends, sea ice, and blockades |
| `LandCapacityCap` | Total capacity shortfall at origin or destination | Compare spare capacity at both ends before expanding |
| `TransitCapacityCap` | Intermediate transit bottleneck | Inspect spare transport in transit states before adding transit rail |

## 6. Four-Stage Inland State B Test Fixture

This fixture uses [unit-test parameters](../../native/test/logistics_capacity_tests.cpp), which differ from Section 7's in-game defaults. Each row is evaluated independently without damping history from prior stages.

Inland State B has non-rail net infrastructure `20` (major river `+15`, base + population `+5`), Traditionalism `-0.15`, Road Maintenance `+0.05`, vanilla market access `90%`, and endpoint target `T = 260`. Parameters: `k1 = 4`, `c_trans = 0.5` (`k2 = 2`), `beta = 1`, `impact_min = 0.15`.

| Stage action (`1.15` PMs) | `S_trans` | `C_base` | `C_rail` | `C_total` | Satisfied `A` | `LA` | `D_trans` | `final_impact` | Price weight | `k1=0` control `C_total` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0. 1836 start (no rail) | 0 | 80 | 0 | **80** | 80 | 30.77% | 0 | 20.77% | 18.69% | **0** (`LA=0%`) |
| 1. Build Lv.1 Early Trains (`+20` trans.) | 20 | 80 | 40 | **120** | 120 | 46.15% | **20** | 36.15% | 32.54% | **40** |
| 2. Expand to Lv.3 Early Trains (`+60` trans.) | 60 | 80 | 120 | **200** | 200 | 76.92% | **60** | 66.92% | 60.23% | **120** |
| 3. Upgrade to Lv.3 Electric Trains (`+105` trans.) | 105 | 80 | 210 | **290** | 260 | **100.00%** | **90** | **90.00%** | **81.00%** | **210** |

Upgrading railways leaves `C_base` unchanged. The final row retains `30` units of spare total capacity for transit. `D_trans` is a model estimate; actual live buy orders remain subject to Section 4's caps.

## 7. Runtime Parameters and v1 Acceptance

Out of all runtime and debug keys in `binaries\freight\freight.ini`, the economy subsystem parses only the six `economy_*` keys below (rendering, calibration, and diagnostic keys are parsed by [overlay.cpp](../../native/src/overlay.cpp)), with ranges enforced by [EconomySettings::Read](../../native/src/native_economy_write.h). Prefer `key=value` with no spaces in **UTF-8 without BOM**. On R312 `main`, the parser strips a leading UTF-8 BOM, trims whitespace around `=`, accepts case-insensitive `1/true/yes/on` and `0/false/no/off` for `economy_settle`, and fails closed (`0`/`false`, reporting `outInvalid`) on invalid `economy_beta` or `economy_settle`. `seaAccessMin = 0.10` and `laSmoothTarget = 0` are internal model constants.

| Config key | Default | Valid range and role |
|---|---:|---|
| `economy_beta` | `1` | `0`–`1`; controls price-impact blend (`0` disables) |
| `economy_settle` | `1` | `1` enables / `0` disables local `transportation` settlement |
| `economy_k1` | `20` | Non-negative (`>= 0`); `0` disables free base capacity |
| `economy_c_trans` | `0.05` | `0.01`–`100`; `transportation` consumed per unit of rail freight (`k2 = 1 / c_trans`) |
| `economy_impact_min` | `0.15` | `0`–`1`; price-impact floor factor (`floor = beta * economy_impact_min`) |
| `economy_max_la_step` | `0.10` | `0.01`–`1`, maximum `LA` change per game week for single-player writes |

| Stage | Acceptance criteria |
|---|---|
| 1. Capacity | Pass infra split, P1/P2 priority, transit spare reuse, sea + total caps, order independence, and five-cause conservation |
| 2. Price | Verify per-state inputs, international + same-market sea capacity, bidirectional `LA`, bilingual tooltips, single-player write scope, and vanilla refresh after stop-write |
| 3. Settlement | Stay strictly below `2%` contemporaneous sales share with zero oversell; track prices, railway net profit, detour arbitrage, and convergence over a 10-year live simulation |
| 4. Delivery | Rebind A01–A27 on the same build; re-test cross-save, device reset, performance, uninstall/recovery, and publish actual limitations |

## 8. Version 2 Roadmap

Evaluate only after Version 1 Stages 1–4 complete acceptance and delivery. R311 surfaces [independent domestic estimates](ECONOMY_PROPOSAL.md) in the market and state goods tooltips (extended in R312 with per-component mixed-market handling, deterministic milli-order carry with `1e5` remainders, physical weight/volume/loss profiles, side-by-side Dynamic C / A / 75-25 shadow ledgers, inventory/in-transit/output-cap modeling, and a weekly worker connected in R314 with checkpoints for explicitly identified campaigns). These use the runtime base price, local orders, confirmed shipments, and local transport rates with the default ±75% price range (clamped at 2:1 imbalance) and no MAPI weight. Version 1 still sets actual prices and transport orders. Switching settlement requires agreement between AI valuation, payments, and carrier receipts, verified by global real output and consumer welfare.

| Priority | Direction | Problems to solve |
|---:|---|---|
| 1 | Per-good freight weights | Differentiate coal, iron, grain, wood, and light goods via `freightPerOrder`; calibrate capacity coefficients and AI siting |
| 2 | Fee sources & early water transport | Scheme 3A puts local freight fees on Urban/Trade Centers and allocates transit fees to shippers; give wagons and river shipping revenue and check detour arbitrage |
| 3 | Pre-build what-if previews | Compare `LA`, spare transit capacity, and expected freight cost when hovering rail expansion, train PM upgrades, port builds, or Road Maintenance |
| 4 | International transit | Evaluate port-sharing fees, treaty land bridges, and neutral entrepot trade with explicit payers and recipients |
| 5 | Terrain, port tiers & war | Let terrain affect land cost rates, port levels and convoys constrain sea capacity, and war devastation degrade railway capacity |

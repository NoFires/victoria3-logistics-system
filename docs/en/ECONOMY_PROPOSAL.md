# Domestic Freight and Local Economy

[简体中文](../ECONOMY_PROPOSAL.md) | **English** · **R308 design confirmed · R311 independent in-game estimate** · [Current model](ECONOMY_DESIGN.md) · [Status](STATUS.md) · [Regression basis](RESULTS.md#r311-independent-domestic-quotes)

**Switching gate.** AI investment valuation, actual buyer/seller deductions and receipts, and carrier revenue attribution must all align before transaction prices switch. Until then, the game continues to apply Version 1 state price-impact modifiers and `transportation` buy orders. Independent quotes are strictly for reconciliation and never settle money. The sections below describe the current implementation first, followed by target rules and worked examples.

## Viewing Independent Quotes in Game

Hover over the freight volume of a good in the Market or State panel to inspect the delivered buyer price, net seller price, unit freight, and `quoted lots / total lots` for priced shipments. Amounts are weighted by carried commodity quantity. The State view counts only goods originating from or delivered to that state; transit shipments are not sold again. `--` indicates no verifiable quote is available. Quotes reuse the same snapshot as the map and never renegotiate on filter or hover changes.

- **Scope.** The [allocator](../../native/src/native_domestic_model.h) computes supply and demand per market, good, and connected network. Mixed components can show estimated quotes after accounting for verified international flows. They do not overwrite the buyer-share baseline. Fixed-price, local-only, and untradable goods are excluded.
- **Origin price.** The [independent pricing curve](../../native/src/freight_quote.h) reads the runtime base price. Supply includes origin sell orders and imports. Demand includes local buy orders, exports and verified domestic shipments. International quantities retain 1e5 precision and incur no domestic charge. All batches of the same good from the same origin share one quote. When supply equals demand, the quote equals base price; imbalance equals `max / min - 1`, capped at `1`. Depending on whether demand or supply is larger, the base price adjusts up or down by `75% × imbalance`, clamping at the limit when either side is zero. This follows the `1.15.3` default price range and clamp ratio; mods that change those two settings independently are not yet tracked. MAPI, market access, and `LA` are never used as price-blending weights.
- **Carriage.** [Per-route costing](../../native/src/native_trade_view.cpp) accumulates, separately for primary and detour carried quantities, each segment's weighted map distance multiplied by the mean local `transportation` price at both endpoints. Provisionally, every `100` weighted map units per unit of capacity consumes `economy_c_trans` units of `transportation`. This conversion factor is not yet calibrated, and road and sea segments borrow the `transportation` service price as an estimate. Missing service prices on any actually used endpoint skip that lot. Unclear capacity conversion prevents determining total outgoing volume for that origin-good pair.
- **Cost split and delivery.** The tooltip estimates current shipments. The [weekly worker](../../native/src/shadow_session.h) separately simulates inventory, cargo in transit and fees. It fills operating demand before replenishment, accounts for pending arrivals and prices delivered goods after loss. Perishable routing keeps at most eight cost/time candidates per state. Missed weeks do not replay production or consumption.
- **Save identity.** The default history is in memory. For a controlled cross-process replay, set the process environment variable `V3_FREIGHT_SHADOW_CAMPAIGN` to a unique stable ASCII label of up to 128 bytes per campaign and branch. Only the first simulated world per process can use it. Restart with a different label for another campaign. Do not set a global shared label. Version and goods IDs also scope the last 16 checkpoints under `freight/state/`. Only an exact previous week can be restored. Missing history starts empty. The writer refuses out-of-order overwrites. Vanilla saves and the Version 1 clock remain untouched.
- **Scheduling.** A bounded non-blocking queue (up to 8 pending weeks) preserves weekly order without stalling the simulation command thread; when full, it logs a rate-limited warning, advances the shadow epoch, and resets the queued session from the current week rather than silently skipping weeks. Startup or storage errors leave the current Version 1 plan intact. The checkpoint and latest pointer are separate atomic replacements. Verify carrier receipts, payer deductions and AI valuation together before enabling new transaction prices.

**Implement domestic logistics pricing and settlement separately inside Freight to replace MAPI price blending on domestic transportable goods.** Each shipment carries a single goods payment; extra charges paid by the buyer and discounts borne by the seller both go entirely to carriers. Difficult transport raises freight rates, delays delivery, or causes shortages. Building railways saves transport resources; relocating to coal regions lowers coal-inbound cost while potentially raising outbound finished-goods freight. Players and autonomous investment should both see this tradeoff.

| Decision | Rule adopted in this proposal |
|---|---|
| Confirmed goal | Price domestic transportable goods from real available supply, purchased demand, and carrier services. Remove MAPI blending and Freight's state-level price modifier from those transactions. |
| Selected Q10.1 A | Rail, road, river, and coastal shipping compete on reachability, freight rate, transit time, and spare capacity. Revenue goes to the actual operating building; no duplicate virtual rail companies are created inside a state. |
| Approved Q7 Dynamic C | Set buyer/seller freight shares from effective cross-state demand and exportable supply. Buyer-pays (A) and fixed `75/25` remain as comparison baselines. |
| Mandatory constraints | Even uncongested distance carries a cost. Distinguish weight, volume, and spoilage per good. Shortages draw down inventory first. Settlement advances only with game time. |
| Approved Q6 | Offset intra-state supply and demand first within the same market, then choose cross-state sources by expected buyer delivered unit cost. Keep vanilla international trade. |
| Approved Q8 | Wagons and water transport also carry costs. When the service provider cannot be verified, show simulated charges only. |
| Approved Q9 | Reflect congestion first via full low-cost routes, detours, queuing, and transport-service market prices. Do not layer an extra congestion surcharge yet. |

## 1. How Logistics Replaces MAPI

The [vanilla price weight](ECONOMY_DESIGN.md#1-vanilla-parameter-reference) equals market access multiplied by MAPI. When both are `100%`, local price equals market price. Setting MAPI alone to `100%` still blends prices whenever market access is below `100%`; setting it to `0%` uses pure state-local prices. In vanilla, a steel mill buys at the consuming state's coal price and a mine sells at the producing state's coal price, so the inter-state spread never flows automatically to railways. That spread moves with supply and demand and cannot be interpreted as a fixed-percentage economic loss.

### Replacement Rules

1. **Quote from real goods.** Per state and good, use the prior period's verified exportable supply and effective demand with the vanilla supply/demand pricing curve to compute next period's origin quote `P`. Local demand subtracts quantities already covered by incoming shipments and own inventory before adding confirmed export demand. Current-period supply counts stock available before sales, so an export order is never subtracted from supply twice. Quotes stay fixed within a period.
2. **Share one origin quote per lot.** Intra-state purchases incur no inter-state freight. Distant steel mills choose suppliers by each mine's origin quote plus buyer-borne freight. Scarcity in the consuming state shifts its local quote, willingness to buy, and next-period orders; already purchased coal is not re-settled at the high local price. Factories mixing multiple coal lots account for cost from the lots actually consumed.
3. **Access means transportability.** Market membership, transit rights, blockades, ports, and railways determine usable corridors and deliverable quantities. For replaced transactions, market access, MAPI, and Logistics Access (`LA`) are no longer multiplied directly into transaction prices. Any segment capacity already enforced by vanilla is deducted only once. After a link breaks, no new cross-state orders are signed; both ends price from their physical supply and demand while goods in transit are handled at their actual location.
4. **Bound the replacement scope.** Local-only goods such as `transportation` retain vanilla supply and demand, and international trades and legs stay on vanilla. Delivered imports may transship domestically, charging only the added domestic leg. Other effects of technologies, laws, and state traits remain intact. Effects that depend solely on MAPI must be reviewed individually before mapping them to capacity, transit time, or handling cost, avoiding double-counting against existing infrastructure.

Let `q` be lossless delivered quantity, `F` actual freight, and `B` the buyer-borne share. The identities below hold before taxes and subsidies; spoilage requires separate verification of title and liability.

```text
Buyer outlay    = q × P + B
Seller proceeds = q × P − (F − B)
Buyer outlay − Seller proceeds = F = sum of per-segment carrier revenues
```

### Accounting for One Coal Shipment

Borrow the carried quantities from the [existing detour test](../../native/test/native_trade_view_tests.cpp). A steel mill wants `150` units of coal, while the mine can export only `100`. Rail carries `20`, road carries `80`, and the remaining `50` are a supply shortfall. **All prices, costs, and supply/demand values below are illustrative**, assuming stable supply and demand, sufficient budgets, full lossless delivery, verifiable operators on both routes, and no prior payment for the same freight service.

- The vanilla baseline assumes `100%` market access in both states, a market price of `£28`, and pre-blend prices of `£36` in the consuming state and `£16` at the origin. At `75%` MAPI, the consuming state pays `£30` and the origin receives `£25`. On `100` equal units, the `£500` inter-state spread is for comparison only and cannot be extracted or paid to carriers. At `100%` MAPI, both states pay `£28`.
- The replacement example assumes an origin quote of `£27.50` (`£2,750` goods value). The quote comes from supply and demand rather than averaging the two states. To isolate freight effects, this quote stays fixed before and after rail expansion.
- Rail earns `20 × £2 = £40` and road earns `80 × £5 = £400`, totaling `£440` (`£4.40` average). Once rail saturates, each extra unit of coal costs `£5` more to haul.

| Rule | Mill total outlay | Mine net proceeds | Total carrier revenue | Delivered / net unit price |
|---|---:|---:|---:|---:|
| Vanilla baseline | £3,000 | £2,500 | — | £30 / £25 |
| Replacement, A buyer-pays | £3,190 | £2,750 | £440 | £31.90 / £27.50 |
| Replacement, fixed `75/25` | £3,080 | £2,640 | £440 | £30.80 / £26.40 |
| Replacement, Dynamic C `60/40` | £3,014 | £2,574 | £440 | £30.14 / £25.74 |
| After rail expansion, Dynamic C `60/40` | £2,942 | £2,622 | £320 | £29.42 / £26.22 |

Before expansion, the steel mill pays `£14` more than vanilla while the mine receives `£74` more. After expanding rail from `20` to `60`, road carries only `40`; the steel mill pays `£58` less than vanilla, the mine receives `£122` more, and total carrier revenue falls from `£440` to `£320`. Total delivered quantity remains `100`—the remaining `50` require higher production or another supplier. Whether the whole economy benefits depends on the resource and output comparison in Section 6.

### How Dynamic C Splits Freight

**Look at commodity supply and demand before negotiating freight.** Per market, good, and connected region, take period `N` pre-matching effective quantities: `D` is funded cross-state import demand and `S` is genuinely exportable supply after local use and existing commitments. Exclude disconnected states, duplicate in-transit orders, unbuilt capacity, and pure safety-stock replenishment. Count every unit once. Using matched trade volume would force `D = S` and collapse every split to `50/50`.

```text
When D > 0 and S > 0: target buyer share = D / (D + S)
Next-period quoted share a = (prior quoted share + target buyer share) / 2
Buyer minimum L = max(0, lot freight F − seller affordable cap)
Buyer maximum U = min(F, buyer affordable cap)
If L ≤ U: buyer pays B = clamp(round(a × F), L, U), seller pays F − B
```

- **Supply/demand shifts.** Demand-to-supply ratios of `1:3`, `1:1`, and `3:1` settle at buyer shares of `25%`, `50%`, and `75%`. Jumping abruptly from balance to `3:1` moves the next period to `62.5%`. The first valid quote uses the target share directly. Periods without a valid signal leave the share unchanged; pure restocking keeps the existing share, or tentatively splits `50/50` when no history exists. No new orders are issued when no goods can pair. Partition changes re-quote with the new partition while existing contracts settle as agreed.
- **Ability to pay.** Buyer cap is remaining purchase budget after paying for the goods. Seller cap is the non-negative balance of goods proceeds minus avoidable costs and existing commitments. Check both balances per lot, lock quotes and budgets, and prevent multiple routes from double-spending the same funds. Account only for new freight; the legacy `£500` vanilla price spread is never distributed.
- **Exceptions.** With `£440` freight and a `60%` target share, the mill normally pays `£264` and the mine `£176`. If the mill can afford at most `£350` and the mine can concede at most `£120`, the feasible buyer interval is `£320`–`£350`, yielding actual payments of `£320` and `£120` (buyer-pays A cannot move the full lot). If the mine holds only `£80`, total capacity falls short by `£10`; the system must reroute, switch suppliers, or reduce volume and recompute cost. The treasury does not automatically cover the gap.

This ratio is a proposed bargaining rule. Capacity shortages change total freight; commodity supply and demand decide only its split. When both ends share equal budget flexibility, whether a trade clears depends solely on whether `F` exceeds the sum of affordable caps. Any extra value from dynamic splitting must be judged through subsequent production, purchasing power, and investment—not merely from clearing a single lot.

### Accounting for Partial Delivery

In lossless examples, identical goods consume capacity under the same coefficient. Goods payment scales as `order_qty × (primary_carried + detour_carried) / required_capacity`. Freight and seller costs count only the carried share. If `100` heavy units require `200` units of capacity and rail plus road carry `20` and `80`, `50` units actually arrive. At the prices above, goods value is `£1,375`, freight remains `£440`, the mill pays `£1,639`, and the mine nets `£1,199`.

Offline quotes reject zero carriage, over-carriage, and remainders that cannot round cleanly to integer milli-orders. Partial deliveries cross-multiply to verify quantities within a tolerance of `10⁻⁷` milli-orders. Two half milli-orders may not each round up, and original orders exceeding `2⁵³` milli-orders are refused floating-point proportional scaling. Future per-lot remainder allocation and spoilage handling must also verify actual delivery and carriers. Game `transportation` records are not treated here as payment receipts.

## 2. Choosing Suppliers and Routes

1. **Bound the sources.** Following [domestic allocation accounting](ARCHITECTURE.md), aggregate by market, state, and good. Local output plus vanilla imports first offset local use and vanilla exports. Once inventories are introduced, use Section 3's carry-over and replenishment formulas. Allocate domestic segments only for residual cross-state quantities. Self-supplied local consumption incurs no cross-state freight. International routes, volumes, transit rights, and international legs remain with vanilla.
2. **Compute segment load and quote.** For transport mode `m`, each unit consumes `k = max(weight / standard_load, volume / standard_volume)` units of capacity. Segment flow `q` consumes `q × k`. Unit freight sums `distance × k × per_capacity_per_distance_rate` across segments, plus actual handling fees. Heavy goods and bulky light goods bind on their tightest constraint, multiplying distance only once. Existing `weight` and `freightPerOrder` fields must never be double-multiplied. Current path weights express relative cost only; pound quotes must be calibrated from actual transport-service usage and prior prices.
3. **Compare buyer delivered cost.** Check both endpoints' budgets per Section 1, then rank by `expected_buyer_total_outlay / expected_usable_arrival`. Arrivals deduct spoilage from transit time and perishability; routes with zero expected arrival are excluded. Without spoilage, delivered unit cost is `origin_quote P + budget_adjusted_buyer_freight B / lot_qty`.
4. **Share finite capacity.** Preserve endpoint priority over transit, using leftover capacity for transit and splitting ties proportionally to requests. Road, rail, and water each observe their own service caps while jointly deducting shared hub and sea-access caps. When a low-cost route saturates, reroute the remaining volume; break cost ties by earlier arrival, then stable ID. Record shortfalls when no feasible path exists. Only one detour pass runs today; quantify the gain and cost of additional passes before expanding.
5. **Preserve the path actually taken.** Each lot records good, quantity, actual segments, operating buildings, dispatch/arrival dates, and charges. Split revenues from actual per-segment services, charge each transfer once, and count end-to-end cargo volume once. Map rendering, quote review, and revenues all read the same lot record. Current [detour logic](../../native/src/native_trade_view.cpp) backfills carried quantities; the preferred route alone is not sufficient for invoicing.

**When to switch suppliers.** Suppose a closer mine quotes `£28.50` with `£1` unit freight alongside the distant mine's `£27.50` quote, both at a `60%` buyer share. Distant rail arrives at `£28.70`, the closer mine at `£29.10`, and distant road at `£30.50`. Use distant rail first, switch to the closer mine once rail saturates, and fall back to distant road only after the closer mine is exhausted.

Existing river splines still require verification of navigability and operating entities. In the [R304 sample](RESULTS.md), `73.2%` of carried volume came from sea estimates over unmatched same-market supply and demand without per-pair route proof. Estimated flows must remain separated—never charge simply because both ends touch the sea, and never declare a cutoff purely from missing route evidence. Whenever a market-good group contains unverifiable competing routes, keep the whole group in read-only trial mode so unowned roads or waterways cannot undercut railways at zero price.

## 3. Inventory, Prices, and Shutdowns

Start validation on the coal → railway → steel mill chain. Each period, receive due arrivals first, deduct spoilage, produce or consume from actually available stock, then dispatch shipments from surplus, in-transit tracking, and next-period demand. Orders express intent; only verified available stock may leave the origin. Initial inventories accumulate from real surpluses—loading a save grants zero free stock. Start testing with a two-period inventory target; period length and target both remain to be calibrated.

```text
International net input = vanilla delivered imports − vanilla delivered exports
Ending inventory = opening inventory + output + international net input + domestic arrivals − actual use − domestic dispatches − storage spoilage
Ending in-transit = opening in-transit + domestic dispatches − domestic arrivals − transit spoilage
Replenishment demand = max(0, expected use + target ending inventory − usable balance − due domestic arrivals − expected local output − expected international net input)
```

Replenishment measures only the gap inside the same forecast horizon and replaces raw net demand rather than adding to it. Importing `100` and consuming `100` locally leaves both inventory and domestic in-transit unchanged. Meet current actual use first, then use leftovers to rebuild safety stock, preventing opening stockpiling from crowding out production and pops. Restocking requires real purchases and cash; consuming already purchased inventory never double-charges goods value or freight. Transit time depends on segments, mode, and transfers; delayed cargo stays in transit. Keep spoilage liability and in-transit ownership in trial mode until verified.

A steel mill consumes `100` coal per period with `80` in opening inventory. A disruption cuts arrivals to `60` per period before recovery. Assuming coal is the sole bottleneck and vanilla applies no extra output penalty:

| Period | Opening stock | Arrivals | Coal used | Ending stock | Output cap |
|---|---:|---:|---:|---:|---:|
| Disrupted 1 | 80 | 60 | 100 | 40 | 100% |
| Disrupted 2 | 40 | 60 | 100 | 0 | 100% |
| Disrupted 3 | 0 | 60 | 60 | 0 | 60% |
| Recovery 1 | 0 | 100 | 100 | 0 | 100% |
| Recovery 2 | 0 | 140 | 100 | 40 | 100% |

- **Prices.** Longer routes directly enter new order freight. If two connected states satisfy only `20` of `100` demanded units, the consumer can offset demand only with those `20` plus releasable inventory. Unmet demand raises next period's local quote while origin backlog lowers the origin quote. Track supply shortages and capacity shortages separately without layering an extra price penalty onto shortfalls.
- **Production.** Take the tightest availability ratio across mandatory inputs and cap output at `min(input_ratio, vanilla_cap)`. If vanilla already limits output to `70%` and delivered coal supports `60%`, the cap is `60%`—never multiply the same shortfall into `42%`. Coal shortages hit coal-using buildings first; clothing and other sectors feel indirect effects via real inputs, wages, and demand.
- **Investment.** Both players and AI recompute marginal cost, deliverable output, and net profit over the expanded cargo volume. Evaluating a steel mill must inspect both coal/iron inbound and steel outbound. If a new factory saturates rail, show the next viable route. Carrier revenue flows into existing building income/expenses so profit and cash reserves drive hiring and expansion. Subsidies, downsizing, and private level contraction stay on vanilla rules; losing money on one route does not demolish a railway directly.

**Player UI** remains in vanilla Market, State, and Building panels. Hovering a steel mill's coal cost inspects per-source quotes, carried volumes and freight, suggested supply/demand share, actual split and adjustment reason, weighted delivered price, days of inventory coverage, and projected impact of expanding railways. Separate estimated figures from posted ledger amounts.

## 4. Conditions for Real Fee Deduction

The [current Version 1 model](ECONOMY_DESIGN.md) writes only state-level price impact and extra local `transportation` buy orders. It cannot prove that a specific factory paid freight or a specific railway collected it. Compute A and C side by side on identical inputs first without modifying saves.

| Aspect to verify | Required condition before writing |
|---|---|
| Who pays | Industrial inputs charge the buying building; pop consumption charges the corresponding consumption budget; government purchases charge the buying budget. Prefer traceable cross-state purchase shares. When only state totals exist, estimate proportionally from buy/sell shares and label as estimates. Residents of transit states never pay freight on passing cargo. |
| Who collects | Prefer verified native `transportation` purchasing and revenue paths. Verify operator, service consumption, revenue, and existing orders on each final segment. If the local transport market cannot attribute income to the actual carrier, verify a targeted engine settlement entry first. Never credit both transport sales and separate cash. |
| How many times | Settle per lot and accepted delivery quantity. Partial deliveries settle only the received share; cancellations release budget; refunds reverse the original entry. Deduct any vanilla payment already made for the same service. Separate production-method self-use of `transportation` from cross-state freight. `transportation` never spawns recursive freight; real railway inputs like coal take effect in subsequent periods. |
| How to replace legacy mechanics | Retire Freight's state-wide price modifier and corresponding 3B buy orders first, verifying cache and order restoration. For taken-over goods, switch supply/demand quoting, goods settlement, freight, AI valuation, and UI together. Verify vanilla pricing no longer settles the same lot twice. Editing state-level MAPI caches alone cannot separate domestic vs. international trade, sources, or counterparties; keep trial mode when inseparable and restore vanilla on disable. |
| How to reconcile | Align native flow periods and quantity precision first. Convert domestic milli-orders and international `1e5` fixed-point units separately while keeping remainders. Store money in native fixed-point units and distribute rounding remainders in a deterministic order. Per lot, buyer surcharge plus seller discount must equal the sum of new per-segment revenues. Lock quotes and check budgets before dispatch; shrink deliverable volume when funds run short. Debits and credits must succeed atomically. |

Test fixtures must also cover mixed self-supply and imports: when a state uses `100` coal (`70` local, `30` cross-state), charge freight only on the `30`. Whenever cross-state shares cannot be isolated, batches cannot commit or roll back atomically, or price/output entries remain unverified, that feature must stay disabled for writes.

### Coexisting with Workshop Mods

**Compatibility aims to preserve mods' files, load results, and non-MAPI economic effects.** For taken-over domestic trades, neither base MAPI nor additive modifiers enter pricing or convert into freight. Bonuses whose sole effect is MAPI become inactive on those trades, and the UI must show that explicitly. When logistics pricing is disabled, native paths continue using the active mod configuration—never forcing values back to `0.75` or `1`.

| Workshop modification | Handling and verification |
|---|---|
| Replacing or shifting base values | Do not overwrite `base_values` or state-wide MAPI caches, and never infer final values from filenames, subscription IDs, or scan order. Price from physical supply and demand rather than MAPI-blended local prices. |
| Technologies, laws, PMs, or state traits | Preserve their real output, input, infrastructure, and other effects. Admit into capacity or cost only effects independently proven to impact transport, avoiding double-counting the same river or railway. |
| New goods and map overhauls | Identify goods and networks dynamically at runtime. Keep unknown goods, missing links, and verified cutoffs separate. International legs and local-only goods stay on vanilla; taken-over domestic legs must not re-enter vanilla goods settlement. |
| Another mod also rewrites trade or pricing paths | Verify first whether all domestic buyers, sellers, AI, and freight for that market-good can switch together. If inseparable, keep the entire group on native logic and show Freight estimates only. Existing contracts and in-transit lots must clear or revert cleanly to avoid double-charging across toggles, disables, or reloads. |

**Version 1 compatibility boundary.** [State capacity capture](../../native/src/native_state_capacity.h) verifies physical transport and state price aggregates independently. When MAPI cannot be read, keep verified rail and infrastructure data and skip price writes/restoration for that state. The first entry of a state's direct modifier list may omit MAPI or hold only a `-10%` addend. Version 1 uses `0.75` only as the `LA` reference while reading live vanilla and Workshop totals from the aggregate. Legacy [cache-restoration guards](../../native/src/native_economy_write.h) touch only values this component previously wrote and still owns.

**Static samples.** Local Workshop scripts show *Basileia Romaion 1736* (`2880120246`) replacing the base value with `0.60`, *Better Politics Mod* (`2932134122`) injecting `-0.20` into the base term, and *Morgenroete* (`2889925770`) attaching modifiers inside production methods. These confirm only that the patterns exist—not active load state, effective runtime values, or live compatibility.

**Compatibility acceptance.** On fixed fixtures holding cargo, network, budgets, and other modifiers constant, test base values `0`, `0.60`, `0.75`, `1`, stacked negative modifiers, out-of-range values, and missing entries. Verify identical capacity, origin quotes, buyer/seller ledgers, pop consumption estimates, building profits, and investment scores across vanilla and optimization patches. Then modify real capacity to confirm results respond. Compare disabled behavior against the same mod set without Freight. Full campaigns may still diverge indirectly via real supply and demand.

## 5. Game Speed and Optimization Patches

**The same save and the same game-time command sequence must produce identical per-period results at speeds `1`, `3`, `5`, and across mid-run speed switches.** Wall-clock time drives only UI refresh and performance telemetry.

R309 moved Version 1's [economy calculation](../../native/src/native_snapshot.h) to the first valid command completion of each game week. At the same game timestamp, with prior value `0.20`, target `1`, and max step `0.10`, three repeated captures shifted offline from `0.30, 0.40, 0.50` to three identical `0.30` outputs. Cross-save recovery and future per-lot settlement require separate acceptance.

1. Verify the timing semantics of native orders and cashflows first. Prototype on fixed game weeks, copying required values after native economy tasks converge. Period `N` freezes inputs and the `N+1` boundary consumes that single result uniformly. Access engine objects only inside verified windows; UI toggles, pausing, filters, and frame rate must never advance economy state.
2. Sort by stable IDs with deterministic rounding and tie-breaking. When background work runs slowly, finish the same computation at a safe boundary—never skip a period or fall back to stale output on wall-clock timeout. Background threads must never depend on a main thread waiting on them. Reconcile once per period; vanilla order rebuilds restore only that lot's expected quantity without double-charging.
3. Saves must recover period index, settled markers, inventory, in-transit lots, locked splits and budgets, prior plan, partition quote shares, and price-smoothing history. Reloading restores that save's state; switching saves drops old jobs. Parameter edits take effect next period; disabling stops new charges immediately, and re-enabling must never re-charge. Refuse writes on multiplayer, unknown identity, incomplete recovery, or version mismatch.
4. Jointly verify with [V3 Performance #26](https://github.com/NoFires/victoria3-performance-improvement/issues/26). Vanilla and optimized autonomous-investment scorers must read the same committed cost, without writing economy state or consuming extra RNG values. Avoid double-hooking tick progression. Run primary tests on the Steam installation with the optimization patch rather than duplicating the game folder.

## 6. Deciding Whether the Whole Economy Benefits

**Splits shift income; transport efficiency creates net gains.** Prioritize three channels: lower-cost routes move the same freight using less fuel, rolling stock, and labor; inventories and detours reduce input-starved shutdowns; and better siting turns the same construction investment into more consumable goods. Pop payments to railways, railway wages, and government subsidies never count directly as newly created wealth.

### Break-Even for Railway Expansion

Continuing Section 1, suppose at base prices rail and road consume `£1` and `£3` of real resources per unit hauled. Each added unit of rail capacity incurs `£1.25` per period in fixed resource cost (construction amortization and maintenance, without double-counting variable costs). Assume equal delivered quantity and quality, with road able to absorb all leftover cargo.

```text
Freight shifted to rail = min(delivered, expanded rail cap) − min(delivered, prior rail cap)
Net resource gain per period = freight shifted × (£3 − £1) − added rail cap × £1.25
```

Expanding rail from `20` to `60` adds `£50` in fixed cost per period. At `100` delivered units, `40` shift to rail, saving `£80` in resources for a net gain of `£30`. Delivery of `45` breaks even; `30` loses `£30` net. When expansion also raises total delivered volume, count the extra final output and its inputs separately—never double-count both delivered coal and steel smelted from it as final gain.

If operators pay those exact resource costs, the railway gains `£80` in revenue while spending `£40` more in operations and `£50` more in fixed costs, cutting its own profit by `£10`. Road loses `£80` in profit while shippers save `£120`, keeping the three-party sum at `+£30`. **Private investment checks its own profit; public works also weigh chain-wide gains and fiscal burden.** Such corridors warrant player guidance on public investment rather than automatic subsidies.

### Suggested Global Acceptance

On the same Steam build and optimization patch, compare vanilla economy, current Freight, MAPI-only `100%`, and full logistics replacement. Within full replacement, compare buyer-pays, fixed `75/25`, and Dynamic C under identical rates, capacity, inventory, AI, and native hooks. Also compare fixed vs. dynamic quotes under identical budget-adjustment rules to isolate relaxed payment bounds from supply/demand shifts.

| Metric | Suggested pass criteria |
|---|---|
| Global real output | Measure each industry's output minus intermediate inputs at common base prices, divided by total population; deduct actual transport services from users' intermediate inputs. Average real value added per capita over years `6–10` must exceed both vanilla and current Freight; inspect totals and population separately. |
| Pops and regions | Global real final consumption per capita at base prices must beat both baselines. Report lower-strata standard of living, staple affordability, and shortage days separately. Break out agricultural, industrial, inland, and island regions—sustained deterioration in any category requires investigation and retuning. |
| Stability & attribution | Run the same save and inputs for `10` years across multiple start dates. Separate year-1 transitions from long-term results while tracking unemployment, shutdowns, inventories, price oscillation, rail profit, and fiscal subsidies. Gains must trace to delivery, spoilage, production, or resource efficiency and exceed run-to-run variance. |

**Counterexamples must also pass.** Suppose both states sell at `£30`, the mine requires at least `£29.50` net, and the mill accepts at most `£30.50` delivered, leaving only `£1` for freight. Even with abundant capacity, `£2` freight blocks the trade. Track shutdowns and employment after inventory exhaustion, checking first for double-charging, actual service usage, and alternative routes. Never assume removing MAPI helps every transaction.

Higher nominal GDP, carrier revenue, or subsidies alone—or missing verifiable physical quantities—cannot pass acceptance. Do not enable the new model by default until aggregate benefit is proven.

## 7. Acceptance Order

Finish closing Version 1 under the [original acceptance table](ECONOMY_DESIGN.md#7-runtime-parameters-and-v1-acceptance) while Version 2 remains frozen. Resolve cross-speed risks and native readouts first, then validate the new proposal in the order below. For any failure, keep verifiable estimates and the root cause.

| Order | Minimum pass criteria |
|---|---|
| 1 · Timing | Align game timestamps on the same save across speeds `1`, `3`, `5`, pause/speed swaps, UI toggles, background delay, and reload before/after settlement. Compare inputs, per-route volumes, inventory, fees, actual writes, investment scores, and choices per period; isolate the first divergence. Record optimization-patch on/off separately; speed-5 benchmarks never replace cross-speed validation. |
| 2 · Routing & inventory | Reproduce rail `20` / road `80` and post-expansion `60/40`. Test cutoffs, recovery, multi-good contention, disconnected states, pure shortages, and unverified sea links separately. Market-wide `Δ(inventory + in-transit)` must equal output plus net imports minus consumption and spoilage, with domestic dispatches canceling out. |
| 3 · Money & prices | Holding physical supply/demand, access, and capacity fixed, changing only MAPI or market-access price weights must leave replaced goods' ledgers unchanged. Cutting the route must drop new cross-state volume and added freight to zero. Cover supply/demand inversion, shared budgets, mixed self-supply, refunds, and reload; confirm local-only goods and international legs remain untouched. |
| 4 · Operations & performance | Evaluate real economic gain per Section 6, separating operator profit from chain-wide resource cost. Meet [A25](BENCHMARKING.md) thresholds: frame-time P95 delta `≤ 2 ms` and simulation slowdown `≤ 5%`. |

**Items pending calibration.** Illustrative rates, resource usage, inventory horizon, and settlement frequency.

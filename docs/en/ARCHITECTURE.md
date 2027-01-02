# Architecture and Freight Accounting

[简体中文](../ARCHITECTURE.md) | **English** · [Home](../../README.en.md) · [Master Plan](MASTER_PLAN.md) · [Economy Design](ECONOMY_DESIGN.md) · [Economy Roadmap v2+](ECONOMY_ROADMAP_V2.md) · [Warehousing Design](WAREHOUSE_DESIGN.md) · [Engine Notes](ENGINE_RE_NOTES.md) · [Benchmarking](BENCHMARKING.md)

## From Selection to Map Route

| Stage | Source entry | Constraints |
|---|---|---|
| Loading & resources | Standalone: [proxy.cpp](../../native/src/proxy.cpp) → [dllmain.cpp](../../native/src/dllmain.cpp) → [embedded_assets.cpp](../../native/src/embedded_assets.cpp); V3MF v2 plugin: [v3mf_plugin.cpp](../../native/src/v3mf_plugin.cpp) + [v3mf_config_bridge.cpp](../../native/src/v3mf_config_bridge.cpp) + [v3mf_panel_adapter.cpp](../../native/src/v3mf_panel_adapter.cpp) → [embedded_assets.cpp](../../native/src/embedded_assets.cpp) | Standalone mode forwards `version.dll` exports and stores files under `binaries/freight/`. V3MF v2 plugin mode (`min_api_version=2`, `early_init`, `require_build`, `capabilities=["hook","gfx","config","content","gui"]`, `optional_dependencies` incl. `"v3mf-overlay"`) runs in stages: Phase 1 reuses host `exe_sha256()`, migrates user edits from legacy `binaries/freight/` read-only (`.legacy_migrated`), and runs `PrepareEmbeddedPreVfs` (preferring `v3mf.vfs.v1` and calling `v3perf.game.v1::invalidate_vfs_neg_cache()`); Phase 2 (`V3MF_EVENT_MAIN_READY`) unpacks `data/`, seeds 10 `v3mf.config.v1` settings losslessly (`.v3mf_config_seeded`), registers read-only `freight.shadow_valuation.v1` and the read-only `freight` console command; `V3MF_EVENT_PLUGINS_LOADED` lazily attaches optional read-only `v3mf.panel.v1` (driven strictly on host main-thread `on_frame`, degrading silently when `gui` is denied or `v3mf-overlay` is absent). Runtime root comes from `api->plugin_dir_utf8()` (zero-source switch between `V3Performance` and `V3ModFramework`), with checkpoints directly under `<pluginDir>/state/<world_key>/`. |
| Vanilla panels | [native_gui.cpp](../../native/src/native_gui.cpp) · [templates & localization](../../tools/native_gui.py) · [native sort](../../native/src/native_logistics_sort.cpp) | Mounts locally derived resources before VFS freezes (including exact GORA `1.4.9` compatibility). Reuses vanilla widgets, goods tooltips, right-click actions, and window lifecycle; plugin mode signals GUI dirty state via `v3perf.gui.v1` (falling back to zero-capability `v3mf.gui_vars.v1::mark_dirty()` if revoked; no-op in standalone), and native sort hot paths use static atomic slots with exception isolation. |
| Capture | [native_snapshot.h](../../native/src/native_snapshot.h) · [native_world_trade.h](../../native/src/native_world_trade.h) · [state capacity](../../native/src/native_state_capacity.h) | Copies world, state, market, goods, and network data inside the validated window, verifying identity before and after. Read-only inspection refreshes every 30 s and retries after 1 s. New worlds, requests and transitions to pause allow an immediate read-only capture. |
| Computation | [freight_worker.cpp](../../native/src/freight_worker.cpp) · [native_trade_view.cpp](../../native/src/native_trade_view.cpp) | `BuildNativeTradeFacts` merges vanilla records, domestic allocations, and capacity inputs. The worker reads only its own snapshot and discards stale results. Market and state views for a snapshot share one read-only capacity report. |
| Presentation | [logistics_ui.cpp](../../native/src/logistics_ui.cpp) · [logistics_session.cpp](../../native/src/logistics_session.cpp) | `BuildNativeTradeView` derives filtered views; production panels hold views per visible window, and hovering only overrides the preview temporarily. |
| Map & rendering | [ribbon_cache.h](../../native/src/ribbon_cache.h) · [game.cpp](../../native/src/game.cpp) · [overlay.cpp](../../native/src/overlay.cpp) · [gfx_host_adapter.cpp](../../native/src/gfx_host_adapter.cpp) · [map_overlay_adapter.cpp](../../native/src/map_overlay_adapter.cpp) · [v3mf_panel_adapter.cpp](../../native/src/v3mf_panel_adapter.cpp) | Plugin mode defaults to `v3mf_gfx_host=auto`, preferring `v3mf.gfx.v1` (shared DXGI/`WndProc`/`VK_INSERT`, zero `Present` hook collision with `v3mf-overlay`, COM pointer-reuse recovery, and post-`ResizeBuffers` health probing; `v3mf_gfx_host=off` or missing service falls back to local dynamic D3D11 via `LOAD_LIBRARY_SEARCH_SYSTEM32` with zero static graphics imports and `query_hook` collision guards). `preferV3mfMapOverlayService` stays locked `false` (upstream has no live `CArrowObject` backend), retaining the local 8,192-slot `RibbonCache` and permanently retained device-lost `RetiredArrowSlots`. Production map ribbons work with zero panel draw cost while ImGui and optional `v3mf.panel.v1` are hidden. |
| Single-player economy & offline prototypes | [logistics_capacity.h](../../native/src/logistics_capacity.h) → [native_economy_write.h](../../native/src/native_economy_write.h); offline prototypes: [economy_v2_model.h](../../native/src/economy_v2_model.h) · [warehouse_model.h](../../native/src/warehouse_model.h) · [warehouse_persistence.h](../../native/src/warehouse_persistence.h) | v1 groups game hours into 168-hour periods; every write/restore entrypoint enforces `v3perf.session.v1` (incl. `mp_flag_alt == UINT8_MAX` fail-closed) plus dual local flags (`0x05C9D578` + `0x05C9D6D0`), and v2 transaction prices stay frozen. Economy v2 ([roadmap](ECONOMY_ROADMAP_V2.md)) and Warehousing ([design](WAREHOUSE_DESIGN.md)) currently live strictly as pure standard C++20 offline prototypes and unit tests with zero production write edits. |

## Where Commodity Quantities Come From

**International trade** preserves vanilla per-state export records and the game's selected sea routes. One good unit equals `100,000` fixed-point units. On `1.15.3`, multi-candidate sea routes are selected by counterparty country, and known quantities are preserved even when full geometry is unavailable.

**The domestic model** uses the [domestic network adapter](../../native/src/native_domestic_model.h) to sum vanilla imports and exports per market, state, and good, then integer-divides each by `100` into milli-orders. Effective supply is local output plus vanilla imports; effective demand is local consumption plus vanilla exports.

```text
Available Export  = max(Effective Supply - Effective Demand, 0)
Target Import     = max(Effective Demand - Effective Supply, 0)
Allocated Import  = sum of freight flows delivered to that state and good
Unmet Import      = Target Import - Allocated Import
```

The [allocator](../../native/src/freight.cpp) solves min-cost max-flow only over residual supply and demand within the same market and good, then decomposes the final flow into freight shipments. It uses currently active land connections and domestic port sea routes; multiple hubs share a state's supply and demand caps. Unit-distance cost rates for ground, built railway, sea, coastal/river, and port transfer correspond to the five [model parameters](../../native/src/freight.h) `costPerDistance = {1, 0.4, 0.25, 0.25, 1}` (the current domestic adapter builds edges for ground `0`, built railway `1`, sea `2`, and port transfer `4`, folding coastal/river splines into their corresponding vanilla links). Display multiplies domestic milli-orders by `100` to align with international precision.

Spline, domestic network, sea geography and state capacity decoders share a final validation pass during combined capture. Standalone reads retain local checks. Observations are checked before native selection. No cached building type or network header survives a capture.

With physical access nodes the allocator validates the full graph, then builds arcs only in active endpoints' connected components. It preserves transit hubs without orders and the original edge order for ties.

| Readout | Aggregation rule |
|---|---|
| Market trade volume | Vanilla commodity volume plus final domestic allocated volume, counted once per shipment. Search and category filters update cards; hover does not. |
| State logistics column | Volume of shipments originating from or ending in the selected state, counted once each. Direction and land/sea filters change only the map; mixed routes render their matching segments. |
| Good share | Good volume divided by total whole-market volume. Filters and hover keep the full-market denominator. |
| Domestic Freight demand ledger | Multiplies each good's target import by `freightPerOrder` before allocation and converts delivered volume with the same factor afterward, keeping the shortfall. Default factor is `1`; does not multiply by distance, does not recurse, and registers no game good. |
| Work and cost | Work equals order quantity × good weight × distance; cost applies per-segment rates separately. Neither feeds into production volume cards or ribbon widths. |
| Logistics Access (`LA`) | Computed by the capacity model over transportable bidirectional send/receive targets under capacity caps; see [Economy Design](ECONOMY_DESIGN.md). |

For example, if a state has a target import of `100` and domestic allocation delivers `60`, the demand ledger keeps `40` unmet. If the target rises to `200` while allocation stays unchanged, unmet demand becomes `140` and the ribbon stays in the same width tier. The capacity model may constrain those `60` units further without writing back to Phase 1 map lines.

## Land/Sea Geometry and Legend

- Runtime state handles, state definitions, and derived map IDs are kept separate. Geometry is derived from the session's loaded definitions, provinces, railways, ports, and splines. Map overhauls must re-verify geometry and resource override order even when keys match; hardcoded ID tables are prohibited when multiple states share a region.
- [Sea geography](../../native/src/native_sea_geography.h) and the [domestic network](../../native/src/native_domestic_model.h) reuse vanilla links. Raw splines are stitched in travel direction, preserving bends, river/coastal paths, and seams. When only one shore end of a port route can be oriented, only verifiable segments are drawn, keeping complete, partial, and missing geometry distinct. Borrowing another port or bridging gaps with straight lines is forbidden.
- Built railway length sums constructed vanilla links (`type == 4`) whose two endpoints both belong to the active market (mapped to internal flow-graph edge `type == 1`, distinct from internal port-transfer edge `type == 4`), including intra-state segments. Deduplicated along 2D polylines and measured in `MU`. An existing railway spline on the map does not imply a built railway.
- [Ribbon width](../../native/src/flow_width.h) tiers positive segment commodity quantities into eight absolute bands stepping at `10`, `50`, `200`, `500`, `2,000`, `5,000`, and `20,000`, with relative widths `0.5`, `0.75`, `1`, `1.5`, `2`, `3`, `4`, and `6`. Zero is not drawn; unknown quantities are never zero-filled. Width values are not screen pixels.
- Market heat scales against the full-market peak segment quantity, splitting at `20%`, `40%`, `60%`, and `80%` into green, light green, yellow, orange, and red. Hover keeps the reference scale. State view colors imports green and exports orange. Net flow direction sets arrowheads; equal bidirectional flows omit one-way markers. Single-good mode uses deterministic per-good ID colors, and native green mode does not encode heat.

## Threading, Caches, and Lifecycle

Render callbacks must never scan states or buildings, run flow allocation or Dijkstra, wait on simulation locks, or execute GUI script effects. The UI submits small commands and reads copied results. Worker outputs carry world identity, revision, and request generation and are checked for staleness on receipt, during computation, and before submission.

| Cache | Changes that invalidate it | Cases that must reuse it |
|---|---|---|
| Routing | World, graph connectivity, built status, costs, or passage rules | Sorting, showing, or hiding only |
| View aggregation | Economy snapshot, allocation, scope, good, or filter state | Same revision and selection |
| Native geometry | World or device generation, exact point sequence, style, or width/color tier | Volume shifts within the same tier, reopening the same view |

The native object pool is capped at `8,192` entries; active and pending entries are protected from eviction. Only compatible arrow types are reused, and failed builds never retry every frame. Input coalescing targets ~`100 ms` settle time with a `250 ms` maximum wait; closing or releasing the owner cancels pending work immediately. Cold builds are capped at `16` per logical frame under a `2 ms` soft budget shared across passes. Closing a panel does not free all caches. World switches cancel in-flight jobs first; device resets are handled separately. See [Benchmarking](BENCHMARKING.md) for acceptance criteria and performance sampling.

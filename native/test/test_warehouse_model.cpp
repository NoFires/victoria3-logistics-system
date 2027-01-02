// Offline unit tests for warehouse_model.h and warehouse_persistence.h (15 mandatory suites).
// Pure C++20 ASCII, zero Win32 test assumptions, temporary files cleaned via RAII guard.

#include "warehouse_model.h"
#include "warehouse_persistence.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

using namespace v3;

#define CHECK(expr)                                                                  \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr);                   \
      std::exit(1);                                                                  \
    }                                                                                \
  } while (0)

namespace {

struct ScopedTempDir {
  std::filesystem::path path;
  explicit ScopedTempDir(const std::string& tag) {
    static std::atomic<uint64_t> seq{0};
    const auto now = static_cast<uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    path = std::filesystem::temp_directory_path() /
           ("v3_wh_test_" + tag + "_" + std::to_string(now) + "_" +
            std::to_string(seq.fetch_add(1, std::memory_order_relaxed) + 1ULL));
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    CHECK(!ec);
  }
  ~ScopedTempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
};

WarehouseStateInput MakeState(uint32_t sid,
                              int64_t grossInfraMilli = 100000,
                              int64_t railInfraMilli = 50000,
                              int64_t portLevel = 2,
                              int64_t depotLevel = 0,
                              int64_t buildingSalesFixed = 500000000000LL,
                              int64_t existing3bFixed = 0) {
  WarehouseStateInput s;
  s.stateId = sid;
  s.grossInfraMilli = grossInfraMilli;
  s.railInfraMilli = railInfraMilli;
  s.portLevel = portLevel;
  s.depotLevel = depotLevel;
  s.stateBuildingSalesFixed = buildingSalesFixed;
  s.existing3bTransportBuyFixed = existing3bFixed;
  return s;
}

WarehouseStateGoodInput MakeGood(uint32_t sid,
                                 const std::string& key,
                                 int64_t sBuy,
                                 int64_t sSell,
                                 int64_t mBuy,
                                 int64_t mSell,
                                 int64_t wFixed = 100000) {
  WarehouseStateGoodInput g;
  g.stateId = sid;
  g.goodKey = key;
  g.stateBaseBuyMilli = sBuy;
  g.stateBaseSellMilli = sSell;
  g.marketBaseBuyMilli = mBuy;
  g.marketBaseSellMilli = mSell;
  g.priceWeightFixed = wFixed;
  return g;
}

// 1. Strict mass conservation identity (Mode A standalone + Mode B joint economy stub).
void Test01MassConservation() {
  WarehouseConfig cfg;
  cfg.mode = WarehouseMode::Stage2OrderInjection;
  WarehouseStateSnapshot snap;
  snap.slots[{1, "coal"}].stockMilli = 20000;
  snap.slots[{1, "coal"}].emaDemandMilli = 10000;
  snap.slots[{1, "coal"}].emaInitialized = true;

  for (uint64_t w = 1; w <= 12; ++w) {
    WarehouseWeekInput in;
    in.weekIndex = w;
    in.states.push_back(MakeState(1));
    const bool shortage = (w % 3 == 0);
    in.goods.push_back(MakeGood(1, "coal",
                                shortage ? 18000 : 10000,
                                shortage ? 6000 : 25000,
                                shortage ? 200000 : 100000,
                                shortage ? 80000 : 220000,
                                100000));
    const auto res = EvaluateWarehouseStandaloneWeek(cfg, in, snap);
    CHECK(res.totalConservationErrorMilli == 0);
    CHECK(res.deltas.size() == 1u);
    const auto& d = res.deltas[0];
    CHECK(d.conservationErrorMilli == 0);
    CHECK(d.closingStockMilli >= 0);
    CHECK(!(d.buyDeltaMilli > 0 && d.sellDeltaMilli > 0));
    CHECK(d.closingStockMilli == d.openingStockMilli + d.buyDeltaMilli - d.sellDeltaMilli - d.decayMilli);
    snap = res.nextState;
  }

  // Mode B joint conservation stub:
  // delta(whStock + econInTransit) == produced + intlIn_eff - intlOut_eff - actualUsed - whDecay - econTransitLoss
  cfg.mode = WarehouseMode::CoupledEconomyV2;
  WarehouseStateSnapshot whSnap;
  whSnap.slots[{2, "iron"}].stockMilli = 15000;
  whSnap.slots[{2, "iron"}].emaDemandMilli = 10000;
  whSnap.slots[{2, "iron"}].emaInitialized = true;

  const int64_t produced = 12000;
  const int64_t intlInEff = 3000;
  const int64_t intlOutEff = 1000;
  const int64_t econInTransitBefore = 4000;
  const int64_t econTransitLoss = 200;
  const int64_t arrivedFromTransit = 3800; // 4000 - 200
  const int64_t newShippedToTransit = 2500;
  const int64_t localSurplusIntake = 1500;
  const int64_t localRelease = 2000;
  const int64_t exportRelease = 500;

  WarehouseWeekInput bIn;
  bIn.weekIndex = 20;
  bIn.states.push_back(MakeState(2));
  auto g2 = MakeGood(2, "iron", 14000, 12000, 100000, 100000, 80000);
  g2.inTransitInboundIntakeMilli = econInTransitBefore;
  bIn.goods.push_back(g2);

  const auto plan = PrepareCoupledWeekIntent(cfg, bIn, whSnap);
  CHECK(plan.intents.size() == 1u);
  WarehouseWeekCommit commit;
  commit.stateId = 2;
  commit.goodKey = "iron";
  commit.actualLocalReleaseMilli = localRelease;
  commit.actualExportReleaseMilli = exportRelease;
  commit.actualLocalSurplusIntakeMilli = localSurplusIntake;
  commit.actualCrossStateArrivedIntakeMilli = arrivedFromTransit;
  commit.actualCrossStateShippedIntakeMilli = newShippedToTransit;
  commit.actualCrossStateTransitLossMilli = econTransitLoss;

  const auto bRes = CommitCoupledWeek(cfg, plan, {commit}, whSnap);
  CHECK(bRes.totalConservationErrorMilli == 0);
  CHECK(bRes.totalPendingReconciliationErrorMilli == 0);

  const int64_t whBefore = 15000;
  const int64_t whAfter = bRes.nextState.slots.at({2, "iron"}).stockMilli;
  const int64_t whDecay = plan.intents[0].decayMilli;
  const int64_t econInTransitAfter = econInTransitBefore + newShippedToTransit - arrivedFromTransit - econTransitLoss;
  // Market flow balance: actualUsed = produced + intlInEff - intlOutEff + localRelease + exportRelease
  //                                   - localSurplusIntake - newShippedToTransit
  const int64_t actualUsed = produced + intlInEff - intlOutEff + localRelease + exportRelease -
                             localSurplusIntake - newShippedToTransit;
  const int64_t lhs = (whAfter + econInTransitAfter) - (whBefore + econInTransitBefore);
  const int64_t rhs = produced + intlInEff - intlOutEff - actualUsed - whDecay - econTransitLoss;
  CHECK(lhs == rhs);
}

// 2. Durable 0.10%/week decay + >= 1 milli floor for tiny stock (closes zero-loss rounding exploit).
void Test02DurableDecayAndTinyFloor() {
  const auto coalDef = ResolveWarehouseGoodDef("coal");
  CHECK(coalDef.baseStorageLossRateFixed == 100);
  CHECK(ComputeWeeklyDecayMilli(100000, 100) == 100);
  CHECK(ComputeWeeklyDecayMilli(1, 100) == 1);
  CHECK(ComputeWeeklyDecayMilli(5, 100) == 1);
  CHECK(ComputeWeeklyDecayMilli(500, 100) == 1);
  CHECK(ComputeWeeklyDecayMilli(999, 100) == 1);
  CHECK(ComputeWeeklyDecayMilli(1001, 100) == 2);
  CHECK(ComputeWeeklyDecayMilli(0, 100) == 0);

  WarehouseConfig cfg;
  cfg.defaultPolicy.enabled = false; // Observe pure storage decay only.
  WarehouseStateSnapshot snap;
  snap.slots[{1, "coal"}].stockMilli = 3;
  for (uint64_t w = 1; w <= 3; ++w) {
    WarehouseWeekInput in;
    in.weekIndex = w;
    in.states.push_back(MakeState(1));
    in.goods.push_back(MakeGood(1, "coal", 1000, 1000, 10000, 10000));
    const auto res = EvaluateWarehouseStandaloneWeek(cfg, in, snap);
    CHECK(res.totalConservationErrorMilli == 0);
    CHECK(res.deltas[0].decayMilli == 1);
    snap = res.nextState;
  }
  CHECK(snap.slots.at({1, "coal"}).stockMilli == 0);
}

// 3. Perishable vs dry staple vs durable decay + Stage 2 high-decay automatic buy block.
void Test03PerishableDifferentiationAndStage2Block() {
  CHECK(ResolveWarehouseGoodDef("fish").baseStorageLossRateFixed == 5000);
  CHECK(ResolveWarehouseGoodDef("meat").baseStorageLossRateFixed == 4000);
  CHECK(ResolveWarehouseGoodDef("fruit").baseStorageLossRateFixed == 4000);
  CHECK(ResolveWarehouseGoodDef("groceries").baseStorageLossRateFixed == 1500);
  CHECK(ResolveWarehouseGoodDef("grain").baseStorageLossRateFixed == 500);
  CHECK(ResolveWarehouseGoodDef("sugar").baseStorageLossRateFixed == 300);
  CHECK(ResolveWarehouseGoodDef("tobacco").baseStorageLossRateFixed == 300);
  CHECK(ResolveWarehouseGoodDef("coffee").baseStorageLossRateFixed == 200);
  CHECK(ResolveWarehouseGoodDef("tea").baseStorageLossRateFixed == 200);
  CHECK(ResolveWarehouseGoodDef("steel").baseStorageLossRateFixed == 100);

  WarehouseConfig cfg;
  cfg.mode = WarehouseMode::Stage2OrderInjection;
  cfg.blockHighDecayAutoOrdersInStage2 = true;

  WarehouseWeekInput in;
  in.weekIndex = 1;
  in.states.push_back(MakeState(1));
  in.goods.push_back(MakeGood(1, "fish", 10000, 30000, 50000, 150000));
  in.goods.push_back(MakeGood(1, "meat", 10000, 30000, 50000, 150000));
  in.goods.push_back(MakeGood(1, "groceries", 10000, 30000, 50000, 150000));
  in.goods.push_back(MakeGood(1, "grain", 10000, 30000, 50000, 150000));
  in.goods.push_back(MakeGood(1, "coal", 10000, 30000, 50000, 150000));

  const auto resStage2 = EvaluateWarehouseStandaloneWeek(cfg, in, WarehouseStateSnapshot{});
  CHECK(resStage2.totalConservationErrorMilli == 0);
  for (const auto& d : resStage2.deltas) {
    if (d.goodKey == "fish" || d.goodKey == "meat" || d.goodKey == "groceries") {
      CHECK(d.blockedHighDecayStage2);
      CHECK(d.buyDeltaMilli == 0);
    } else {
      CHECK(!d.blockedHighDecayStage2);
      CHECK(d.buyDeltaMilli > 0);
    }
  }

  // Shadow mode still permits observing perishable dynamics without blocking.
  cfg.mode = WarehouseMode::ShadowOnly;
  const auto resShadow = EvaluateWarehouseStandaloneWeek(cfg, in, WarehouseStateSnapshot{});
  for (const auto& d : resShadow.deltas) {
    if (d.goodKey == "fish") {
      CHECK(!d.blockedHighDecayStage2);
      CHECK(d.buyDeltaMilli > 0);
    }
  }
}

// 4. Decay-blackhole perpetual-motion defense + <1% sales cap + Path 2A 3B non-encroachment.
void Test04DecayBlackholeAndSalesUpkeepGuards() {
  WarehouseConfig cfg;
  cfg.mode = WarehouseMode::Stage2OrderInjection;
  cfg.upkeepMode = WarehouseUpkeepMode::TransportBuy2A;

  // (a) >= 80% target with weeksSinceLastRelease >= 4 forbids pure decay refill.
  WarehouseStateSnapshot snap;
  auto& sl = snap.slots[{1, "coal"}];
  sl.stockMilli = 36000;        // 90% of target 40000
  sl.emaDemandMilli = 10000;
  sl.emaInitialized = true;
  sl.weeksSinceLastRelease = 4; // No release in last 4 weeks.

  WarehouseWeekInput in;
  in.weekIndex = 10;
  in.states.push_back(MakeState(1));
  in.goods.push_back(MakeGood(1, "coal", 10000, 30000, 50000, 150000));
  const auto resRefill = EvaluateWarehouseStandaloneWeek(cfg, in, snap);
  CHECK(resRefill.deltas[0].blockedDecayOnlyLoop);
  CHECK(resRefill.deltas[0].buyDeltaMilli == 0);
  CHECK(resRefill.deltas[0].realEntityCashWindfallFixed == 0);

  // (b) Demolishing capacity triggers overflowEvacuation, locking intake until cleared + 4 extra weeks.
  WarehouseStateSnapshot ovSnap;
  ovSnap.slots[{1, "coal"}].stockMilli = 100000; // space = 160,000 milli
  ovSnap.slots[{1, "coal"}].emaDemandMilli = 50000;
  ovSnap.slots[{1, "coal"}].emaInitialized = true;

  WarehouseWeekInput shrinkIn;
  shrinkIn.weekIndex = 20;
  // Capacity drops to 40,000 milli with thin demand so state remains in overflowEvacuation at week end.
  shrinkIn.states.push_back(MakeState(1, 10000, 0, 0, 0));
  shrinkIn.goods.push_back(MakeGood(1, "coal", 1000, 50000, 5000, 200000));
  auto ovRes = EvaluateWarehouseStandaloneWeek(cfg, shrinkIn, ovSnap);
  CHECK(ovRes.stateSummaries[0].overflowEvacuation);
  CHECK(ovRes.stateSummaries[0].overflowCooldownRemaining == 4u);
  CHECK(ovRes.deltas[0].buyDeltaMilli == 0);
  CHECK(ovRes.deltas[0].decayMilli >= ComputeWeeklyDecayMilli(100000, 5100));

  // Restore large capacity: stock now <= maxCap, must still block intake for 4 full cooldown weeks!
  WarehouseStateSnapshot curSnap = ovRes.nextState;
  for (uint64_t step = 1; step <= 4; ++step) {
    WarehouseWeekInput recIn;
    recIn.weekIndex = 20 + step;
    recIn.states.push_back(MakeState(1, 200000, 100000, 4, 0));
    recIn.goods.push_back(MakeGood(1, "coal", 50000, 200000, 100000, 400000));
    const auto r = EvaluateWarehouseStandaloneWeek(cfg, recIn, curSnap);
    CHECK(r.deltas[0].blockedOverflowLock);
    CHECK(r.deltas[0].buyDeltaMilli == 0);
    curSnap = r.nextState;
  }
  // Week 5 after clearing overflow: cooldown reaches 0, intake unlocks.
  {
    WarehouseWeekInput recIn;
    recIn.weekIndex = 25;
    recIn.states.push_back(MakeState(1, 200000, 100000, 4, 0));
    recIn.goods.push_back(MakeGood(1, "coal", 50000, 200000, 100000, 400000));
    const auto r = EvaluateWarehouseStandaloneWeek(cfg, recIn, curSnap);
    CHECK(!r.deltas[0].blockedOverflowLock);
    CHECK(r.deltas[0].buyDeltaMilli > 0);
  }

  // (c) Independent < 1.0% state building sales hard cap + Path 2A 3B budget protection.
  WarehouseWeekInput capIn;
  capIn.weekIndex = 30;
  // Building sales = GBP 1,000 (100,000,000 fixed) -> 1% buy cap = GBP 10 (1,000,000 fixed);
  // 2% shared 3B cap = GBP 20 (2,000,000 fixed); existing 3B already uses GBP 20 -> rem3b = 0!
  capIn.states.push_back(MakeState(1, 100000, 50000, 2, 0, 100000000LL, 2000000LL));
  capIn.goods.push_back(MakeGood(1, "coal", 10000, 40000, 50000, 200000));
  const auto rCap = EvaluateWarehouseStandaloneWeek(cfg, capIn, WarehouseStateSnapshot{});
  CHECK(rCap.stateSummaries[0].remaining3bBudgetFixed == 0);
  CHECK(rCap.stateSummaries[0].upkeepTransportBuyMilli == 0);
  CHECK(rCap.stateSummaries[0].intakeCompressedForUpkeep);
  CHECK(rCap.deltas[0].buyDeltaMilli == 0); // Non-emergency intake compressed to 0, zero encroachment on 3B.

  // P1-1: Existing stock + rem3bBudgetFixed == 0 MUST also clamp per-item delta upkeep/transport to 0
  // and MUST NOT deduct unpaid upkeep from netMacroInjectionFixed.
  {
    WarehouseStateSnapshot stockedSnap;
    stockedSnap.slots[{1, "coal"}].stockMilli = 50000;
    stockedSnap.slots[{1, "coal"}].emaDemandMilli = 10000;
    stockedSnap.slots[{1, "coal"}].emaInitialized = true;
    const auto rZero3b = EvaluateWarehouseStandaloneWeek(cfg, capIn, stockedSnap);
    CHECK(rZero3b.stateSummaries[0].remaining3bBudgetFixed == 0);
    CHECK(rZero3b.stateSummaries[0].upkeepTransportBuyMilli == 0);
    CHECK(rZero3b.stateSummaries[0].totalUpkeepCostFixed == 0);
    CHECK(rZero3b.deltas[0].upkeepTransportBuyMilli == 0);
    CHECK(rZero3b.deltas[0].upkeepCostFixed == 0);
    CHECK(rZero3b.deltas[0].netMacroInjectionFixed == rZero3b.deltas[0].realEntityCashWindfallFixed);
    CHECK(rZero3b.totalUpkeepCostFixed == 0);
    CHECK(rZero3b.totalNetMacroInjectionFixed == rZero3b.totalRealEntityCashWindfallFixed);
  }

  // With ample 3B room (existing3b = 0), buy value is still strictly <= 1.0% of state building sales.
  capIn.states[0].existing3bTransportBuyFixed = 0;
  const auto rSales = EvaluateWarehouseStandaloneWeek(cfg, capIn, WarehouseStateSnapshot{});
  CHECK(rSales.stateSummaries[0].buyValueCappedBySales);
  CHECK(rSales.stateSummaries[0].totalBuyValueFixed <= 1000000LL);
  CHECK(rSales.stateSummaries[0].upkeepTransportBuyMilli >= 0);
}

// 5. Anti-arbitrage stress test over 52 oscillating price weeks:
//    (a) High-frequency oscillation + hostile narrow-deadband config -> net speculative profit <= 0;
//    (b) Extreme exogenous +/-40% boom-bust swings -> binary-search price bounds & cooldown hold with 0 adjacent flips.
void Test05AntiArbitrageOscillation52Weeks() {
  // (a) Hostile trader attempts narrow deadband (4%) & zero cooldown on 52 weeks of +/-14% oscillation.
  {
    std::vector<std::string> warnings;
    WarehouseConfig cfg = ParseWarehouseConfig(
        "warehouse_mode = shadow\n"
        "warehouse_buy_ceiling_fixed = 98000\n"
        "warehouse_sell_floor_fixed = 102000\n"
        "warehouse_cooldown_weeks = 0\n",
        WarehouseConfig{}, &warnings);
    CHECK(!warnings.empty());
    CHECK(cfg.defaultPolicy.sellPriceFloorRatioFixed - cfg.defaultPolicy.buyPriceCeilingRatioFixed >=
          kWarehouseMinDeadbandRateFixed);

    WarehouseStateSnapshot snap;
    snap.slots[{1, "coal"}].stockMilli = 15000;
    snap.slots[{1, "coal"}].emaDemandMilli = 10000;
    snap.slots[{1, "coal"}].emaInitialized = true;

    const int64_t coalP0 = ResolveWarehouseGoodDef("coal").basePriceFixed;
    const int64_t initialValue = warehouse_detail::MulDivFloorI64(15000, coalP0, 1000);
    int64_t cashFlowFixed = 0;

    for (uint64_t w = 1; w <= 52; ++w) {
      // +/-7% around P0 (~13.5% peak-to-trough price swing): hostile narrow config is clamped to >=15% deadband,
      // preventing profitable round-trip arbitrage once upkeep/handling/decay are accounted.
      const bool highPhase = (w % 2 == 1);
      const int64_t buy = highPhase ? 10900 : 10000;
      const int64_t sell = highPhase ? 10000 : 10900;
      WarehouseWeekInput in;
      in.weekIndex = w;
      in.states.push_back(MakeState(1));
      in.goods.push_back(MakeGood(1, "coal", buy, sell, buy * 10, sell * 10, 100000));
      const auto res = EvaluateWarehouseStandaloneWeek(cfg, in, snap);
      CHECK(res.totalConservationErrorMilli == 0);
      const auto& d = res.deltas[0];
      const int64_t buyCost = warehouse_detail::MulDivCeilI64(d.buyDeltaMilli, d.postLocalPriceFixed, 1000);
      const int64_t sellRev = warehouse_detail::MulDivFloorI64(d.sellDeltaMilli, d.postLocalPriceFixed, 1000);
      cashFlowFixed += (sellRev - buyCost - d.upkeepCostFixed);
      snap = res.nextState;
    }

    const int64_t terminalValue = warehouse_detail::MulDivFloorI64(
        snap.slots.at({1, "coal"}).stockMilli, coalP0, 1000);
    const int64_t netSpeculativeProfit = cashFlowFixed + terminalValue - initialValue;
    CHECK(netSpeculativeProfit <= 0);
  }

  // (b) Extreme exogenous +/-40% boom-bust swings: strict price-bounded binary search & zero adjacent flip-flop.
  {
    WarehouseConfig cfg;
    cfg.mode = WarehouseMode::ShadowOnly;
    cfg.defaultPolicy.buyPriceCeilingRatioFixed = 90000;
    cfg.defaultPolicy.sellPriceFloorRatioFixed = 115000;
    cfg.defaultPolicy.turnaroundCooldownWeeks = 2u;

    const int64_t coalP0 = ResolveWarehouseGoodDef("coal").basePriceFixed;
    const int64_t buyCapPrice = warehouse_detail::MulDivFloorI64(coalP0, 90000, 100000);
    const int64_t sellFloorPrice = warehouse_detail::MulDivFloorI64(coalP0, 115000, 100000);

    WarehouseStateSnapshot snap;
    WarehouseDirection prevWeekDir = WarehouseDirection::None;
    int adjacentFlips = 0;

    for (uint64_t w = 1; w <= 52; ++w) {
      const bool highPhase = ((w / 3) % 2 == 1);
      const int64_t buy = highPhase ? 14000 : 8000;
      const int64_t sell = highPhase ? 8500 : 14000;
      WarehouseWeekInput in;
      in.weekIndex = w;
      in.states.push_back(MakeState(1));
      in.goods.push_back(MakeGood(1, "coal", buy, sell, buy * 10, sell * 10, 100000));
      const auto res = EvaluateWarehouseStandaloneWeek(cfg, in, snap);
      CHECK(res.totalConservationErrorMilli == 0);
      const auto& d = res.deltas[0];
      if (d.buyDeltaMilli > 0) CHECK(d.postLocalPriceFixed <= buyCapPrice);
      if (d.sellDeltaMilli > 0) CHECK(d.postLocalPriceFixed >= sellFloorPrice);
      const WarehouseDirection curDir = (d.buyDeltaMilli > 0) ? WarehouseDirection::Intake
                                      : (d.sellDeltaMilli > 0) ? WarehouseDirection::Release
                                      : WarehouseDirection::None;
      if (curDir != WarehouseDirection::None && prevWeekDir != WarehouseDirection::None &&
          curDir != prevWeekDir) {
        ++adjacentFlips;
      }
      prevWeekDir = curDir;
      snap = res.nextState;
    }
    CHECK(adjacentFlips == 0);
  }
}

// 6. Consumer state / island fortress (stateBaseSell == 0) pre-war buildup + 100% blockade 4-week endurance.
void Test06ConsumerIslandPreWarAndBlockade4Weeks() {
  WarehouseConfig cfg;
  cfg.mode = WarehouseMode::ShadowOnly;
  cfg.defaultPolicy.targetWeeks = 4u;
  cfg.defaultPolicy.weeklyIntakeCapRatioFixed = 30000; // 30% per week buildup

  WarehouseStateSnapshot snap;
  // Pre-war peace: Singapore/Malta has 0 local production (stateBaseSell == 0), market abundant.
  for (uint64_t w = 1; w <= 6; ++w) {
    WarehouseWeekInput in;
    in.weekIndex = w;
    in.states.push_back(MakeState(77, 100000, 20000, 3, 0));
    auto g = MakeGood(77, "grain", 10000, 0, 100000, 260000, 85000);
    g.seaAccessFixed = 100000;
    g.hasLandConnection = false;
    in.goods.push_back(g);
    const auto res = EvaluateWarehouseStandaloneWeek(cfg, in, snap);
    CHECK(res.totalConservationErrorMilli == 0);
    if (w <= 4) CHECK(res.deltas[0].buyDeltaMilli > 0);
    snap = res.nextState;
  }
  const int64_t preWarStock = snap.slots.at({77, "grain"}).stockMilli;
  CHECK(preWarStock >= 35000); // ~3.5-4 weeks of grain stockpiled despite stateBaseSell == 0!

  // Wartime 100% naval blockade (seaAccessFixed == 0, hasLandConnection == false):
  // Must buy 0 and sustain local release across 4 weeks.
  int weeksCovered = 0;
  for (uint64_t w = 7; w <= 10; ++w) {
    WarehouseWeekInput in;
    in.weekIndex = w;
    in.states.push_back(MakeState(77, 100000, 20000, 3, 0));
    auto g = MakeGood(77, "grain", 10000, 0, 100000, 260000, 85000);
    g.seaAccessFixed = 0;
    g.hasLandConnection = false;
    in.goods.push_back(g);
    const auto res = EvaluateWarehouseStandaloneWeek(cfg, in, snap);
    CHECK(res.totalConservationErrorMilli == 0);
    CHECK(res.deltas[0].isolatedByBlockade);
    CHECK(res.deltas[0].wAccFixed == 0);
    CHECK(res.deltas[0].buyDeltaMilli == 0);
    if (res.deltas[0].sellDeltaMilli > 0) ++weeksCovered;
    snap = res.nextState;
  }
  CHECK(weeksCovered == 4);
}

// 7. Producer state (stateBaseBuy == 0) releases smoothly to high-price market via D_elig + binary search.
void Test07ProducerStateReleasesToMarket() {
  WarehouseConfig cfg;
  cfg.mode = WarehouseMode::ShadowOnly;

  WarehouseStateSnapshot snap;
  snap.slots[{5, "iron"}].stockMilli = 30000;
  snap.slots[{5, "iron"}].emaDemandMilli = 0;
  snap.slots[{5, "iron"}].emaInitialized = true;

  WarehouseWeekInput in;
  in.weekIndex = 1;
  in.states.push_back(MakeState(5));
  // Producer mining state: stateBaseBuy == 0, market severe shortage (mBuy=200k vs mSell=90k).
  in.goods.push_back(MakeGood(5, "iron", 0, 40000, 200000, 90000, 90000));

  const auto res = EvaluateWarehouseStandaloneWeek(cfg, in, snap);
  CHECK(res.totalConservationErrorMilli == 0);
  const auto& d = res.deltas[0];
  CHECK(d.sellDeltaMilli > 0);
  CHECK(d.buyDeltaMilli == 0);
  const int64_t ironP0 = ResolveWarehouseGoodDef("iron").basePriceFixed;
  const int64_t sellFloor = warehouse_detail::MulDivFloorI64(ironP0, cfg.defaultPolicy.sellPriceFloorRatioFixed, 100000);
  CHECK(d.postLocalPriceFixed >= sellFloor);
}

// 8. Orthogonal capacity + 0-rail + overhaul mod fallback + negative infra + overflow decay + wartime 50% no deletion.
void Test08OrthogonalCapacityAndModResilience() {
  WarehouseConfig cfg;

  // No railway double counting: gross=50k, rail=30k -> nonRail=20k -> 4*20k + 10*30k = 380k.
  CHECK(ComputeStateWarehouseCapacityMilli(cfg, MakeState(1, 50000, 30000, 0, 0)) == 380000);
  // 0-rail opening does not collapse to 0.
  CHECK(ComputeStateWarehouseCapacityMilli(cfg, MakeState(1, 20000, 0, 0, 0)) == 80000);
  // Overhaul mod renamed railway (railInfraMilli=0): falls back to 4*grossInfraMilli.
  CHECK(ComputeStateWarehouseCapacityMilli(cfg, MakeState(1, 50000, 0, 0, 0)) == 200000);
  // Negative infra/port/depot safely clamped to 0.
  CHECK(ComputeStateWarehouseCapacityMilli(cfg, MakeState(1, -5000, -1000, -3, -2)) == 0);
  // Rail > gross clamped to gross.
  CHECK(ComputeStateWarehouseCapacityMilli(cfg, MakeState(1, 20000, 99999, 0, 0)) == 200000);

  // Unknown workshop good falls back to k=1000, loss=100; localOnly/non-tradeable/fixedPrice excluded.
  const auto modGood = ResolveWarehouseGoodDef("workshop_rare_alloy");
  CHECK(modGood.spaceFactorMilli == 1000);
  CHECK(modGood.baseStorageLossRateFixed == 100);
  CHECK(modGood.Storable());
  CHECK(!ResolveWarehouseGoodDef("transportation").Storable());
  CHECK(!ResolveWarehouseGoodDef("gold").Storable());

  // Runtime localOnly / !tradeable / fixedPrice flags exclude good; grossInfraFallback freezes ops.
  {
    WarehouseWeekInput in;
    in.weekIndex = 1;
    auto st = MakeState(1, 50000, 10000, 1, 0);
    st.grossInfraFallback = true;
    in.states.push_back(st);
    in.goods.push_back(MakeGood(1, "coal", 10000, 30000, 50000, 150000));
    const auto rFb = EvaluateWarehouseStandaloneWeek(cfg, in, WarehouseStateSnapshot{});
    CHECK(rFb.deltas[0].buyDeltaMilli == 0 && rFb.deltas[0].sellDeltaMilli == 0);

    st.grossInfraFallback = false;
    in.states[0] = st;
    auto gFixed = MakeGood(1, "workshop_rare_alloy", 10000, 30000, 50000, 150000);
    gFixed.fixedPrice = true;
    in.goods[0] = gFixed;
    const auto rFix = EvaluateWarehouseStandaloneWeek(cfg, in, WarehouseStateSnapshot{});
    CHECK(rFix.deltas[0].buyDeltaMilli == 0);
  }

  // Wartime military boost 35% -> 50% NEVER deletes already-stored grain when space is tight.
  {
    WarehouseConfig wCfg;
    wCfg.defaultPolicy.wartimeMilitaryBoost = true;
    WarehouseStateSnapshot snap;
    // State capacity = 100,000 milli (gross=25k, rail=0).
    // Grain occupies 70,000 * 1.2 = 84,000 milli (already > 50% of state capacity).
    snap.slots[{1, "grain"}].stockMilli = 70000;
    snap.slots[{1, "grain"}].emaDemandMilli = 10000;
    snap.slots[{1, "grain"}].emaInitialized = true;

    WarehouseWeekInput in;
    in.weekIndex = 5;
    in.states.push_back(MakeState(1, 25000, 0, 0, 0));
    in.goods.push_back(MakeGood(1, "grain", 10000, 10000, 100000, 100000));
    in.goods.push_back(MakeGood(1, "small_arms", 10000, 40000, 50000, 200000));
    const auto res = EvaluateWarehouseStandaloneWeek(wCfg, in, snap);
    CHECK(res.totalConservationErrorMilli == 0);
    for (const auto& d : res.deltas) {
      if (d.goodKey == "grain") {
        // Only normal 0.5% decay (350 milli), zero forced deletion!
        CHECK(d.sellDeltaMilli == 0);
        CHECK(d.closingStockMilli == 70000 - ComputeWeeklyDecayMilli(70000, 500));
      }
    }
  }
}

// 9. Great Qing billion-pop extreme values (100,000 hard cap + signed/unsigned portable 128-bit zero overflow).
void Test09QingExtremeAndPortable128Bit() {
  WarehouseConfig cfg;
  const int64_t qingCap = ComputeStateWarehouseCapacityMilli(cfg, MakeState(999, 50000000LL, 50000000LL, 50, 20));
  CHECK(qingCap == kWarehouseMaxCapacityMilli);

  // Verify signed MulDivFloor/Ceil/Trunc on negative & huge 128-bit intermediates.
  static_assert(warehouse_detail::MulDivTruncI64(-7, 1, 3) == -2);
  static_assert(warehouse_detail::MulDivFloorI64(-7, 1, 3) == -3);
  static_assert(warehouse_detail::MulDivCeilI64(-7, 1, 3) == -2);
  static_assert(warehouse_detail::MulDivTruncI64(7, 1, 3) == 2);
  static_assert(warehouse_detail::MulDivFloorI64(7, 1, 3) == 2);
  static_assert(warehouse_detail::MulDivCeilI64(7, 1, 3) == 3);

  volatile int64_t vBigA = 500000000000LL;
  volatile int64_t vBigB = 50000000000LL;
  volatile int64_t vDenom = 100000LL;
  const int64_t bigPos = warehouse_detail::MulDivTruncI64(vBigA, vBigB, vDenom);
  CHECK(bigPos == 250000000000000000LL);
  const int64_t bigNeg = warehouse_detail::MulDivTruncI64(-vBigA, vBigB, vDenom);
  CHECK(bigNeg == -250000000000000000LL);
  // Overflow saturates safely instead of UB wrapping.
  volatile int64_t vMax = warehouse_detail::kI64Max;
  volatile int64_t vOne = 1;
  CHECK(warehouse_detail::MulDivTruncI64(vMax, vMax, vOne) == warehouse_detail::kI64Max);
  CHECK(warehouse_detail::MulDivTruncI64(vMax, -vMax, vOne) == warehouse_detail::kI64Min);
}

// 10. Peacetime low-demand military EMA + strategic floor prevents empty arsenal on mobilization.
void Test10MilitaryStrategicFloorAndEmaSmoothing() {
  WarehouseConfig cfg;
  cfg.mode = WarehouseMode::ShadowOnly;

  WarehouseStateSnapshot snap;
  // Peacetime: zero local demand (stateBaseBuy == 0), market cheap & plentiful.
  for (uint64_t w = 1; w <= 5; ++w) {
    WarehouseWeekInput in;
    in.weekIndex = w;
    in.states.push_back(MakeState(10, 100000, 50000, 2, 0));
    in.goods.push_back(MakeGood(10, "small_arms", 0, 10000, 20000, 60000, 100000));
    const auto res = EvaluateWarehouseStandaloneWeek(cfg, in, snap);
    CHECK(res.totalConservationErrorMilli == 0);
    CHECK(res.deltas[0].targetStockMilli > 0);
    snap = res.nextState;
  }
  CHECK(snap.slots.at({10, "small_arms"}).stockMilli > 0);

  // One-week demand spike is smoothed by EMA (lambda = 20%) rather than full spike amplification.
  const int64_t emaBefore = snap.slots.at({10, "small_arms"}).emaDemandMilli;
  WarehouseWeekInput spikeIn;
  spikeIn.weekIndex = 6;
  spikeIn.states.push_back(MakeState(10, 100000, 50000, 2, 0));
  auto gSpike = MakeGood(10, "small_arms", 100000, 10000, 200000, 50000, 100000);
  spikeIn.goods.push_back(gSpike);
  // Without emergencyRelease, turnaround cooldown blocks immediate next-week flip.
  const auto resCooldown = EvaluateWarehouseStandaloneWeek(cfg, spikeIn, snap);
  CHECK(resCooldown.deltas[0].sellDeltaMilli == 0);
  // With wartime mobilization emergencyRelease, strategic stockpile releases immediately!
  spikeIn.goods[0].emergencyRelease = true;
  const auto resSpike = EvaluateWarehouseStandaloneWeek(cfg, spikeIn, snap);
  const int64_t emaAfter = resSpike.nextState.slots.at({10, "small_arms"}).emaDemandMilli;
  CHECK(emaAfter == (20000 * 100000LL) / 100000 + (80000 * emaBefore) / 100000);
  CHECK(resSpike.deltas[0].sellDeltaMilli > 0);
}

// 11. Mode B two-phase handshake, dual LA metrics, price suppression mutex, multiplayer fail-closed.
void Test11ModeBHandshakeAndMultiplayerFailClosed() {
  WarehouseConfig cfg;
  cfg.mode = WarehouseMode::CoupledEconomyV2;

  // Multiplayer fail-closed.
  {
    WarehouseWeekInput mpIn;
    mpIn.weekIndex = 1;
    mpIn.isMultiplayer = true;
    mpIn.states.push_back(MakeState(1));
    mpIn.goods.push_back(MakeGood(1, "coal", 10000, 5000, 100000, 100000));
    const auto rA = EvaluateWarehouseStandaloneWeek(cfg, mpIn, WarehouseStateSnapshot{});
    CHECK(rA.multiplayerBlocked && rA.deltas.empty());
    const auto pB = PrepareCoupledWeekIntent(cfg, mpIn, WarehouseStateSnapshot{});
    CHECK(pB.multiplayerBlocked && pB.intents.empty());
  }

  // Consumer state with opening stock releases locally (improves effectiveSupplySecurityFixed,
  // leaves rawTransportLaFixed untouched!) and requests Tier-2 cross-state intake for another good.
  WarehouseStateSnapshot snap;
  snap.slots[{1, "coal"}].stockMilli = 10000;
  snap.slots[{1, "coal"}].emaDemandMilli = 10000;
  snap.slots[{1, "coal"}].emaInitialized = true;
  snap.slots[{1, "steel"}].stockMilli = 0;
  snap.slots[{1, "steel"}].emaDemandMilli = 10000;
  snap.slots[{1, "steel"}].emaInitialized = true;

  WarehouseWeekInput in;
  in.weekIndex = 10;
  in.states.push_back(MakeState(1));
  auto gCoal = MakeGood(1, "coal", 12000, 4000, 100000, 100000);
  gCoal.rawTransportLaFixed = 50000; // 50% raw transport access
  auto gSteel = MakeGood(1, "steel", 10000, 2000, 100000, 150000);
  in.goods.push_back(gCoal);
  in.goods.push_back(gSteel);

  const auto plan = PrepareCoupledWeekIntent(cfg, in, snap);
  CHECK(plan.intents.size() == 2u);
  const WarehouseWeekIntent* coalIntent = nullptr;
  const WarehouseWeekIntent* steelIntent = nullptr;
  for (const auto& it : plan.intents) {
    if (it.goodKey == "coal") coalIntent = &it;
    if (it.goodKey == "steel") steelIntent = &it;
  }
  CHECK(coalIntent && steelIntent);
  CHECK(coalIntent->maxLocalReleaseMilli > 0);
  CHECK(steelIntent->maxLocalSurplusIntakeMilli == 0);
  CHECK(steelIntent->maxCrossStateIntakeMilli > 0);

  WarehouseWeekCommit cCoal;
  cCoal.stateId = 1;
  cCoal.goodKey = "coal";
  cCoal.actualLocalReleaseMilli = coalIntent->maxLocalReleaseMilli;

  WarehouseWeekCommit cSteel;
  cSteel.stateId = 1;
  cSteel.goodKey = "steel";
  cSteel.actualCrossStateShippedIntakeMilli = steelIntent->maxCrossStateIntakeMilli;

  const auto committed = CommitCoupledWeek(cfg, plan, {cCoal, cSteel}, snap);
  CHECK(!committed.priceSuppressionAppliedViaOrders); // Mutually exclusive with Mode A order writes.
  CHECK(committed.totalConservationErrorMilli == 0);
  for (const auto& d : committed.deltas) {
    if (d.goodKey == "coal") {
      CHECK(d.rawTransportLaFixed == 50000);                  // Raw transport LA unchanged!
      CHECK(d.effectiveSupplySecurityFixed > 50000);          // Effective supply security boosted by release!
    }
    if (d.goodKey == "steel") {
      // Shipped cargo enters pendingInbound, NOT closingStock until arrival week.
      CHECK(d.closingStockMilli == 0);
      CHECK(committed.nextState.slots.at({1, "steel"}).pendingInboundMilli ==
            steelIntent->maxCrossStateIntakeMilli);
    }
  }
}

// 12. Full persistence defense suite (SHA-256, .v3 ban, digest16 filename, startWeekIndex,
//     A/B branching, 4-slot active main-chain protection, idempotent mid-week S/L, weeksSinceLastRelease,
//     gap/legacy cold-start, GOOD map mod-reorder immunity, country-switch immunity).
void Test12PersistenceFullDefense() {
  // FIPS 180-4 SHA-256 known vectors.
  CHECK(warehouse_persist_detail::Sha256Hex("abc") ==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(warehouse_persist_detail::Sha256Hex("") ==
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

  ScopedTempDir tmp("persist");
  std::string err;

  // Hard refusal to write .v3 / .V3 save files.
  CHECK(!warehouse_persist_detail::AtomicWriteFile(tmp.path / "save.v3", "x", &err));
  CHECK(!warehouse_persist_detail::AtomicWriteFile(tmp.path / "SAVE.V3", "x", &err));

  // World fingerprint with generic startWeekIndex (works for both 1836 and overhaul start year 1700).
  WarehouseWorldFingerprint fp;
  fp.gameVersion = "1.15.3";
  fp.stateCount = 720;
  fp.goodCount = 50;
  fp.initialOwnerDigest = "init_abc";
  fp.startWeekIndex = 1000; // Arbitrary overhaul campaign opening week.
  const std::string worldKey = ComputeWarehouseWorldKey(fp);
  CHECK(worldKey.size() == 32u);

  WarehouseStateStore store(tmp.path, /*appendFreightSubdir=*/false);

  // Detect LegacyUnmigrated when state/<worldKey>/week_*.chk exists without wh/.
  {
    std::error_code ec;
    std::filesystem::create_directories(store.WorldDir(worldKey), ec);
    std::ofstream(store.WorldDir(worldKey) / "week_00000000000000001001.chk") << "legacy\n";
    const auto leg = store.LoadForWeek(worldKey, 1002, warehouse_persist_detail::Sha256Hex("w1002"),
                                       warehouse_persist_detail::Sha256Hex("w1001"), fp.startWeekIndex);
    CHECK(leg.status == WarehouseLoadStatus::ColdStart);
    CHECK(leg.coldStartReason == WarehouseColdStartReason::LegacyUnmigrated);
    std::filesystem::remove(store.WorldDir(worldKey) / "week_00000000000000001001.chk", ec);
  }

  // Objective digest invariance to row ordering.
  const std::vector<WarehouseObjectiveStateRow> rowsA{
      {10, 1, 1, 15, 50000, 10000, 12000, 500},
      {2, 2, 1, 8, 20000, 4000, 9000, 200},
  };
  const std::vector<WarehouseObjectiveStateRow> rowsB{rowsA[1], rowsA[0]};
  const std::string dig1001 = ComputeObjectiveStateDigest(1001, rowsA);
  CHECK(dig1001 == ComputeObjectiveStateDigest(1001, rowsB));

  // Build snapshot with non-zero weeksSinceLastRelease, overflow state, and multiple goodKeys.
  WarehouseStateSnapshot s1001;
  s1001.weekIndex = 1001;
  s1001.nextTouchSeq = 42;
  s1001.initialized = true;
  s1001.states[10] = WarehouseStateControl{false, 3u, 380000};
  auto& slCoal = s1001.slots[{10, "coal"}];
  slCoal.stockMilli = 12345;
  slCoal.emaDemandMilli = 6789;
  slCoal.cooldownWeeks = 2;
  slCoal.lastDirection = WarehouseDirection::Intake;
  slCoal.weeksSinceLastRelease = 7;
  slCoal.recentReleasedMilli = 0;
  slCoal.pendingInboundMilli = 1500;
  slCoal.lastTouchedSeq = 11;
  slCoal.emaInitialized = true;
  s1001.slots[{10, "workshop_custom_good"}].stockMilli = 5555;
  s1001.slots[{10, "workshop_custom_good"}].weeksSinceLastRelease = 4;
  s1001.slots[{10, "workshop_custom_good"}].emaInitialized = true;

  CHECK(store.SaveCheckpoint(worldKey, s1001, dig1001, "", &err));

  // Verify 64-bit filename format wh_w<20d>_<digest16>.chk.
  const auto chk1001 = store.CheckpointPath(worldKey, 1001, dig1001);
  CHECK(std::filesystem::is_regular_file(chk1001));
  const std::string expectedName = "wh_w00000000000000001001_" + dig1001.substr(0, 16) + ".chk";
  CHECK(chk1001.filename().string() == expectedName);

  // Opening startWeekIndex always returns ColdStart / FreshStart (prevents same-start-date collision).
  const auto freshRes = store.LoadForWeek(worldKey, 1000, dig1001, "", fp.startWeekIndex);
  CHECK(freshRes.status == WarehouseLoadStatus::ColdStart);
  CHECK(freshRes.coldStartReason == WarehouseColdStartReason::FreshStart);

  // Mid-week S/L hit on exact (1001, dig1001): ExactCurrentWeek, advanced==false, exact weeksSinceLastRelease,
  // and immune to mod goodId reorder & player country switches (keyed by (stateId, goodKey)).
  const auto midReload = store.LoadForWeek(worldKey, 1001, dig1001, "", fp.startWeekIndex);
  CHECK(midReload.status == WarehouseLoadStatus::ExactCurrentWeek);
  CHECK(!midReload.advanced);
  CHECK(midReload.snapshot == s1001);
  CHECK(midReload.snapshot.slots.at({10, "coal"}).weeksSinceLastRelease == 7u);
  CHECK(midReload.snapshot.slots.at({10, "workshop_custom_good"}).stockMilli == 5555);

  // Next week (1002) loads ExactPrevWeek from parent dig1001.
  const std::string dig1002 = warehouse_persist_detail::Sha256Hex("week1002_main");
  const auto nextLoad = store.LoadForWeek(worldKey, 1002, dig1002, dig1001, fp.startWeekIndex);
  CHECK(nextLoad.status == WarehouseLoadStatus::ExactPrevWeek);
  CHECK(nextLoad.snapshot == s1001);

  // Save week 1002 referencing dig1001 as parentDigest -> dig1001 becomes protected active main-chain node!
  WarehouseStateSnapshot s1002 = s1001;
  s1002.weekIndex = 1002;
  s1002.slots[{10, "coal"}].stockMilli = 13000;
  CHECK(store.SaveCheckpoint(worldKey, s1002, dig1002, dig1001, &err));

  // Add 4 alternative A/B/C/D branches on week 1001 -> total 5 attempts;
  // kMaxBranchesPerWeek == 4 must evict oldest UNREFERENCED branch while preserving main-chain dig1001!
  const std::string brA = warehouse_persist_detail::Sha256Hex("w1001_branch_A");
  const std::string brB = warehouse_persist_detail::Sha256Hex("w1001_branch_B");
  const std::string brC = warehouse_persist_detail::Sha256Hex("w1001_branch_C");
  const std::string brD = warehouse_persist_detail::Sha256Hex("w1001_branch_D");
  WarehouseStateSnapshot sBr = s1001;
  sBr.slots[{10, "coal"}].stockMilli = 7777;
  CHECK(store.SaveCheckpoint(worldKey, sBr, brA, "", &err));
  sBr.slots[{10, "coal"}].stockMilli = 8888;
  CHECK(store.SaveCheckpoint(worldKey, sBr, brB, "", &err));
  CHECK(store.SaveCheckpoint(worldKey, sBr, brC, "", &err));
  CHECK(store.SaveCheckpoint(worldKey, sBr, brD, "", &err));

  // Active main-chain dig1001 MUST survive while unreferenced oldest brA is evicted!
  CHECK(std::filesystem::is_regular_file(store.CheckpointPath(worldKey, 1001, dig1001)));
  CHECK(!std::filesystem::exists(store.CheckpointPath(worldKey, 1001, brA)));
  CHECK(std::filesystem::is_regular_file(store.CheckpointPath(worldKey, 1001, brB)));
  CHECK(std::filesystem::is_regular_file(store.CheckpointPath(worldKey, 1001, brD)));

  // Gap > 1 week returns ColdStart / GapExceedsOneWeek (never borrows far-future or skipped-week state).
  const auto gapRes = store.LoadForWeek(worldKey, 1010, warehouse_persist_detail::Sha256Hex("w1010"),
                                        warehouse_persist_detail::Sha256Hex("w1009"), fp.startWeekIndex);
  CHECK(gapRes.status == WarehouseLoadStatus::ColdStart);
  CHECK(gapRes.coldStartReason == WarehouseColdStartReason::GapExceedsOneWeek);

  // Tampering a single byte in checkpoint triggers ChecksumCorrupted fail-closed cold start.
  const auto chk1002 = store.CheckpointPath(worldKey, 1002, dig1002);
  auto raw1002 = warehouse_persist_detail::ReadAllText(chk1002);
  CHECK(raw1002.has_value() && !raw1002->empty());
  (*raw1002)[0] = ((*raw1002)[0] == 'V') ? 'X' : 'V';
  CHECK(warehouse_persist_detail::AtomicWriteFile(chk1002, *raw1002, &err));
  const auto corruptRes = store.LoadForWeek(worldKey, 1002, dig1002, dig1001, fp.startWeekIndex);
  CHECK(corruptRes.status == WarehouseLoadStatus::ColdStart);
  CHECK(corruptRes.coldStartReason == WarehouseColdStartReason::ChecksumCorrupted);

  // Negative capacity / negative recentReleasedMilli rejected even with recomputed valid SHA-256 envelope.
  {
    const std::string negDig = warehouse_persist_detail::Sha256Hex("w1003_neg_cap");
    const std::string badCapPayload =
        "V3WHCHK 1 " + worldKey + " 1003 " + negDig + " NONE 1 2\n"
        "STATE 10 0 0 -100\n"
        "END\n";
    CHECK(warehouse_persist_detail::AtomicWriteFile(
        store.CheckpointPath(worldKey, 1003, negDig),
        warehouse_persist_detail::AppendEnvelope(badCapPayload), &err));
    const auto rNegCap = store.LoadForWeek(worldKey, 1003, negDig, "", fp.startWeekIndex);
    CHECK(rNegCap.status == WarehouseLoadStatus::ColdStart);
    CHECK(rNegCap.coldStartReason == WarehouseColdStartReason::ChecksumCorrupted);

    const std::string negRelDig = warehouse_persist_detail::Sha256Hex("w1004_neg_rel");
    const std::string badRelPayload =
        "V3WHCHK 1 " + worldKey + " 1004 " + negRelDig + " NONE 1 2\n"
        "GOOD 0 coal\n"
        "SLOT 10 0 1000 1000 0 0 0 -5 0 1 1\n"
        "END\n";
    CHECK(warehouse_persist_detail::AtomicWriteFile(
        store.CheckpointPath(worldKey, 1004, negRelDig),
        warehouse_persist_detail::AppendEnvelope(badRelPayload), &err));
    const auto rNegRel = store.LoadForWeek(worldKey, 1004, negRelDig, "", fp.startWeekIndex);
    CHECK(rNegRel.status == WarehouseLoadStatus::ColdStart);
    CHECK(rNegRel.coldStartReason == WarehouseColdStartReason::ChecksumCorrupted);
  }

  // Rolling 32-week + quarterly (13-week) sparse anchor pruning verification.
  WarehouseStateStore pruneStore(tmp.path / "prune_root", false);
  const std::string pKey = "0123456789abcdef0123456789abcdef";
  std::string prevDig;
  for (uint64_t w = 1; w <= 60; ++w) {
    WarehouseStateSnapshot sw;
    sw.weekIndex = w;
    sw.initialized = true;
    const std::string curDig = warehouse_persist_detail::Sha256Hex("prune_w_" + std::to_string(w));
    CHECK(pruneStore.SaveCheckpoint(pKey, sw, curDig, prevDig, &err));
    prevDig = curDig;
  }
  const auto entries = pruneStore.ListIndexEntries(pKey);
  // Weeks 29..60 (32 rolling weeks) + quarterly anchors 13 and 26 -> exactly 34 entries!
  CHECK(entries.size() == 34u);
  bool hasW13 = false, hasW26 = false, hasW20 = false;
  for (const auto& e : entries) {
    if (e.weekIndex == 13) hasW13 = true;
    if (e.weekIndex == 26) hasW26 = true;
    if (e.weekIndex == 20) hasW20 = true;
  }
  CHECK(hasW13 && hasW26 && !hasW20);
}

// 13. Config parsing: independent warehouse_* keys, deadband < 15% fail-closed clamp, next-week draft activation.
void Test13ConfigParsingAndDraftBoundary() {
  const std::string ini =
      "\xEF\xBB\xBF"
      "# independent warehouse config\n"
      "economy_beta = 1\n"
      "warehouse_mode = stage2\n"
      "warehouse_upkeep_mode = transport_2a\n"
      "warehouse_buy_ceiling_fixed = 100000\n"
      "warehouse_sell_floor_fixed = 105000\n"  // Only 5% deadband -> MUST clamp >= 15%!
      "warehouse_cooldown_weeks = 0\n"         // MUST clamp >= 1!
      "warehouse_target_weeks = 6\n"
      "warehouse_draft_emergency_release = true\n"
      "warehouse_draft_target_weeks = 8\n"
      "warehouse_good_workshop_alloy_space_milli = 1750\n"
      "warehouse_good_workshop_alloy_loss_fixed = 250\n"
      "warehouse_good_workshop_alloy_base_price_fixed = 4500000\n"
      "warehouse_good_workshop_alloy_local_only = false\n"
      "warehouse_good_local_token_local_only = true\n"
      "warehouse_good_coal_loss_fixed = -99\n"; // Invalid negative -> warning, must not crash

  std::vector<std::string> warnings;
  WarehouseConfig cfg = ParseWarehouseConfig(ini, WarehouseConfig{}, &warnings);
  CHECK(cfg.mode == WarehouseMode::Stage2OrderInjection);
  CHECK(cfg.upkeepMode == WarehouseUpkeepMode::TransportBuy2A);
  CHECK(cfg.defaultPolicy.targetWeeks == 6u);
  CHECK(!cfg.defaultPolicy.emergencyRelease); // Draft must NOT mutate current week policy!
  CHECK(cfg.defaultPolicy.sellPriceFloorRatioFixed - cfg.defaultPolicy.buyPriceCeilingRatioFixed >=
        kWarehouseMinDeadbandRateFixed);
  CHECK(cfg.defaultPolicy.turnaroundCooldownWeeks >= 1u);
  CHECK(warnings.size() >= 3u);

  const auto alloyDef = ResolveWarehouseGoodDef("workshop_alloy", cfg.goodOverrides, cfg.defaultDurableDecayRateFixed);
  CHECK(alloyDef.spaceFactorMilli == 1750);
  CHECK(alloyDef.baseStorageLossRateFixed == 250);
  CHECK(alloyDef.basePriceFixed == 4500000);
  CHECK(alloyDef.Storable());
  const auto localDef = ResolveWarehouseGoodDef("local_token", cfg.goodOverrides, cfg.defaultDurableDecayRateFixed);
  CHECK(!localDef.Storable());
  // Invalid negative loss override leaves coal default intact.
  const auto coalDef = ResolveWarehouseGoodDef("coal", cfg.goodOverrides, cfg.defaultDurableDecayRateFixed);
  CHECK(coalDef.baseStorageLossRateFixed == 100);

  CHECK(cfg.pendingPolicyDraft.has_value());
  CHECK(cfg.ApplyPendingPolicyDraftAtWeekBoundary());
  CHECK(cfg.defaultPolicy.emergencyRelease);
  CHECK(cfg.defaultPolicy.targetWeeks == 8u);
  CHECK(!cfg.pendingPolicyDraft.has_value());
}

// 14. Performance microbenchmark (1,000 states x 50 goods) + bit-exact determinism under shuffled input.
void Test14PerfBenchmarkAndDeterminism() {
  WarehouseConfig cfg;
  cfg.mode = WarehouseMode::ShadowOnly;

  std::vector<std::string> goodKeys;
  goodKeys.reserve(50);
  for (const auto& [k, _] : DefaultWarehouseGoodsTable()) {
    goodKeys.push_back(k);
  }
  CHECK(goodKeys.size() == 50u);

  WarehouseWeekInput in;
  in.weekIndex = 100;
  in.states.reserve(1000);
  in.goods.reserve(50000);
  for (uint32_t s = 1; s <= 1000; ++s) {
    in.states.push_back(MakeState(s, 60000 + int64_t(s % 20) * 2000, 20000, s % 4, 0));
    for (size_t gi = 0; gi < goodKeys.size(); ++gi) {
      const int64_t baseBuy = 5000 + int64_t((s + gi) % 7) * 1000;
      const int64_t baseSell = 7000 + int64_t((s * 3 + gi) % 9) * 1000;
      in.goods.push_back(MakeGood(s, goodKeys[gi], baseBuy, baseSell, 500000, 750000, 85000));
    }
  }

  const auto t0 = std::chrono::steady_clock::now();
  const auto res1 = EvaluateWarehouseStandaloneWeek(cfg, in, WarehouseStateSnapshot{});
  const auto t1 = std::chrono::steady_clock::now();
  const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
  CHECK(res1.totalConservationErrorMilli == 0);
  CHECK(res1.deltas.size() == 50000u);

  // Reverse state & good input ordering and verify bit-identical output & digest.
  WarehouseWeekInput rev = in;
  std::reverse(rev.states.begin(), rev.states.end());
  std::reverse(rev.goods.begin(), rev.goods.end());
  const auto res2 = EvaluateWarehouseStandaloneWeek(cfg, rev, WarehouseStateSnapshot{});
  CHECK(res1.totalRealEntityCashWindfallFixed == res2.totalRealEntityCashWindfallFixed);
  CHECK(res1.totalMarketCashWindfallFixed == res2.totalMarketCashWindfallFixed);
  CHECK(res1.totalUpkeepCostFixed == res2.totalUpkeepCostFixed);
  CHECK(res1.deltas == res2.deltas);
  CHECK(res1.nextState == res2.nextState);

  std::printf("[perf] 1000 states x 50 goods (50,000 slots) single-week pass: %lld ms\n",
              static_cast<long long>(elapsedMs));
}

// 15. P1-C6 & P1-C7 dedicated closure:
//     (a) Multi-week cross-state replenishment with transit loss -> 0 pendingInbound leak;
//     (b) Capacity shrinkage before transit arrival -> unconditional full admission (0 conservation error)
//         and automatic transition to overflowEvacuation + 4-week lock;
//     (c) Blockaded island wAccFixed == 0 (no phantom cross-sea buy) vs land-connected state +
//         exact marketCashWindfallFixed audit.
void Test15P1C6TransitLossShrinkAndP1C7IslandMarketWindfall() {
  // (a) Multi-week cross-state transit loss zero leak.
  WarehouseConfig cfg;
  cfg.mode = WarehouseMode::CoupledEconomyV2;
  WarehouseStateSnapshot snap;
  snap.slots[{1, "steel"}].emaDemandMilli = 50000;
  snap.slots[{1, "steel"}].emaInitialized = true;

  int64_t econInTransit = 0;
  for (uint64_t w = 1; w <= 6; ++w) {
    WarehouseWeekInput in;
    in.weekIndex = w;
    in.states.push_back(MakeState(1, 200000, 100000, 4, 0));
    auto g = MakeGood(1, "steel", 50000, 0, 200000, 400000, 100000);
    g.inTransitInboundIntakeMilli = econInTransit;
    in.goods.push_back(g);

    const auto plan = PrepareCoupledWeekIntent(cfg, in, snap);
    WarehouseWeekCommit commit;
    commit.stateId = 1;
    commit.goodKey = "steel";
    if (w == 1) {
      commit.actualCrossStateShippedIntakeMilli = 100000;
      econInTransit += 100000;
    } else if (w == 3) {
      // 100,000 shipped suffers 5,000 transit loss and 95,000 arrives -> pending MUST reach exact 0!
      commit.actualCrossStateArrivedIntakeMilli = 95000;
      commit.actualCrossStateTransitLossMilli = 5000;
      econInTransit -= 100000;
    }
    const auto res = CommitCoupledWeek(cfg, plan, {commit}, snap);
    CHECK(res.totalConservationErrorMilli == 0);
    CHECK(res.totalPendingReconciliationErrorMilli == 0);
    CHECK(res.nextState.slots.at({1, "steel"}).pendingInboundMilli == econInTransit);
    snap = res.nextState;
  }
  CHECK(econInTransit == 0);
  CHECK(snap.slots.at({1, "steel"}).pendingInboundMilli == 0);

  // (b) Port demolished shrinking capacity to 60,000 milli right before 100,000 milli arrives:
  //     Must unconditionally admit all 100,000 milli (conservationError == 0) and engage overflowEvacuation!
  {
    WarehouseStateSnapshot shSnap;
    shSnap.slots[{9, "iron"}].stockMilli = 0;
    shSnap.slots[{9, "iron"}].emaDemandMilli = 40000;
    shSnap.slots[{9, "iron"}].emaInitialized = true;
    shSnap.slots[{9, "iron"}].pendingInboundMilli = 100000;

    WarehouseWeekInput in;
    in.weekIndex = 10;
    // Shrunk capacity: gross=15000, rail=0 -> 4 * 15000 = 60,000 milli (< 100,000 * 1.8 = 180,000 space).
    in.states.push_back(MakeState(9, 15000, 0, 0, 0));
    auto g = MakeGood(9, "iron", 40000, 0, 100000, 100000);
    g.inTransitInboundIntakeMilli = 100000;
    in.goods.push_back(g);

    const auto plan = PrepareCoupledWeekIntent(cfg, in, shSnap);
    WarehouseWeekCommit commit;
    commit.stateId = 9;
    commit.goodKey = "iron";
    commit.actualCrossStateArrivedIntakeMilli = 100000;
    const auto res = CommitCoupledWeek(cfg, plan, {commit}, shSnap);
    CHECK(res.totalConservationErrorMilli == 0);
    CHECK(res.totalPendingReconciliationErrorMilli == 0);
    CHECK(res.nextState.slots.at({9, "iron"}).stockMilli == 100000); // Unconditionally admitted, zero mass lost!
    CHECK(res.nextState.states.at(9).overflowEvacuation);
    CHECK(res.nextState.states.at(9).overflowCooldownRemaining == kWarehouseOverflowCooldownWeeks);

    // P1-2: Mode B overflow cleared on opening decay must keep FULL 4 cooldown weeks (not 3),
    // unlocking intake only on week 5 after clearing!
    {
      WarehouseStateSnapshot decayClearSnap;
      // 100,000 coal -> space = 160,000; capacity = 155,000 -> opening overflow (+5.1% decay -> 94,900 -> space 151,840 <= 155,000).
      decayClearSnap.slots[{12, "coal"}].stockMilli = 100000;
      decayClearSnap.slots[{12, "coal"}].emaDemandMilli = 100000;
      decayClearSnap.slots[{12, "coal"}].emaInitialized = true;

      WarehouseWeekInput w1In;
      w1In.weekIndex = 20;
      // Capacity = 155,000 milli (gross=38750, rail=0 -> 4*38750 = 155,000).
      w1In.states.push_back(MakeState(12, 38750, 0, 0, 0));
      w1In.goods.push_back(MakeGood(12, "coal", 100000, 150000, 200000, 400000));
      const auto p20 = PrepareCoupledWeekIntent(cfg, w1In, decayClearSnap);
      CHECK(p20.intents[0].maxLocalSurplusIntakeMilli == 0 && p20.intents[0].maxCrossStateIntakeMilli == 0);
      const auto r20 = CommitCoupledWeek(cfg, p20, {}, decayClearSnap);
      CHECK(!r20.nextState.states.at(12).overflowEvacuation);
      CHECK(r20.nextState.states.at(12).overflowCooldownRemaining == 4u);

      // Next 4 weeks (21..24) must stay locked (0 intake intent); week 25 unlocks!
      WarehouseStateSnapshot cur = r20.nextState;
      for (uint64_t step = 1; step <= 4; ++step) {
        WarehouseWeekInput recIn;
        recIn.weekIndex = 20 + step;
        recIn.states.push_back(MakeState(12, 200000, 100000, 4, 0));
        recIn.goods.push_back(MakeGood(12, "coal", 100000, 150000, 200000, 400000));
        const auto p = PrepareCoupledWeekIntent(cfg, recIn, cur);
        CHECK(p.intents[0].maxLocalSurplusIntakeMilli == 0 && p.intents[0].maxCrossStateIntakeMilli == 0);
        const auto r = CommitCoupledWeek(cfg, p, {}, cur);
        CHECK(r.nextState.states.at(12).overflowCooldownRemaining == 4u - static_cast<uint32_t>(step));
        cur = r.nextState;
      }
      {
        WarehouseWeekInput unlockIn;
        unlockIn.weekIndex = 25;
        unlockIn.states.push_back(MakeState(12, 200000, 100000, 4, 0));
        unlockIn.goods.push_back(MakeGood(12, "coal", 100000, 150000, 200000, 400000));
        const auto pUnlock = PrepareCoupledWeekIntent(cfg, unlockIn, cur);
        CHECK(pUnlock.intents[0].maxLocalSurplusIntakeMilli > 0);
      }
    }
  }

  // (c) P1-C7: Blockaded overseas island wAccFixed == 0 vs land-connected state + marketCashWindfallFixed.
  {
    WarehouseConfig mCfg;
    mCfg.mode = WarehouseMode::Stage2OrderInjection;

    // Overseas island blockaded: seaAccessFixed == 0 && !hasLandConnection -> wAccFixed == 0, 0 buy.
    WarehouseWeekInput islIn;
    islIn.weekIndex = 1;
    islIn.states.push_back(MakeState(30));
    auto gIsl = MakeGood(30, "coal", 10000, 0, 50000, 200000, 95000);
    gIsl.seaAccessFixed = 0;
    gIsl.hasLandConnection = false;
    islIn.goods.push_back(gIsl);
    const auto rIsl = EvaluateWarehouseStandaloneWeek(mCfg, islIn, WarehouseStateSnapshot{});
    CHECK(rIsl.deltas[0].isolatedByBlockade);
    CHECK(rIsl.deltas[0].wAccFixed == 0);
    CHECK(rIsl.deltas[0].buyDeltaMilli == 0);

    // Coastal state with land connection: seaAccessFixed == 0 && hasLandConnection == true -> NOT isolated!
    gIsl.hasLandConnection = true;
    islIn.goods[0] = gIsl;
    const auto rLand = EvaluateWarehouseStandaloneWeek(mCfg, islIn, WarehouseStateSnapshot{});
    CHECK(!rLand.deltas[0].isolatedByBlockade);
    CHECK(rLand.deltas[0].wAccFixed == 95000);
    CHECK(rLand.deltas[0].buyDeltaMilli > 0);

    // Market windfall audit exactness:
    // marketSell (200k) > marketBuy (50k), injecting positive buyDelta raises P_mkt -> marketCashWindfallFixed > 0.
    const auto& d = rLand.deltas[0];
    const int64_t expectedMktWf = warehouse_detail::MulDivTruncI64(
        200000 - 50000, d.postMarketPriceFixed - d.baseMarketPriceFixed, 1000);
    CHECK(d.marketCashWindfallFixed == expectedMktWf);
    CHECK(rLand.totalMarketCashWindfallFixed == expectedMktWf);
  }
}

} // namespace

int main() {
  Test01MassConservation();
  Test02DurableDecayAndTinyFloor();
  Test03PerishableDifferentiationAndStage2Block();
  Test04DecayBlackholeAndSalesUpkeepGuards();
  Test05AntiArbitrageOscillation52Weeks();
  Test06ConsumerIslandPreWarAndBlockade4Weeks();
  Test07ProducerStateReleasesToMarket();
  Test08OrthogonalCapacityAndModResilience();
  Test09QingExtremeAndPortable128Bit();
  Test10MilitaryStrategicFloorAndEmaSmoothing();
  Test11ModeBHandshakeAndMultiplayerFailClosed();
  Test12PersistenceFullDefense();
  Test13ConfigParsingAndDraftBoundary();
  Test14PerfBenchmarkAndDeterminism();
  Test15P1C6TransitLossShrinkAndP1C7IslandMarketWindfall();
  std::puts("PASS test_warehouse_model: all 15 suites passed");
  return 0;
}

#include "domestic_shadow_economy.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace v3;

#define CHECK(expr)                                                                 \
  do {                                                                              \
    if (!(expr)) {                                                                  \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr);                  \
      std::exit(1);                                                                 \
    }                                                                               \
  } while (0)

namespace {

constexpr int64_t kPound = kShadowCurrencyScale;
constexpr int64_t kUnit = kQuantityScale;

FreightGood MakeGood(uint32_t id, const char* key, int64_t baseGbp,
                     bool localOnly = false, bool fixedPrice = false) {
  FreightGood g;
  g.id = id;
  g.key = key;
  g.basePriceFixed = baseGbp * kPound;
  g.localOnly = localOnly;
  g.tradeable = !localOnly;
  g.fixedPrice = fixedPrice;
  return g;
}

ShadowStateInput MakeState(uint32_t state, uint32_t market, double vanillaCap = 1.0) {
  ShadowStateInput s;
  s.state = state;
  s.market = market;
  s.vanillaOutputCapRatio = vanillaCap;
  return s;
}

ShadowOrderInput MakeOrder(uint32_t state, uint32_t market, uint32_t good,
                           int64_t prodMilli, int64_t consMilli) {
  ShadowOrderInput o;
  o.state = state;
  o.market = market;
  o.good = good;
  o.localProductionMilli = prodMilli;
  o.localConsumptionMilli = consMilli;
  return o;
}

ShadowRouteLegInput MakeLeg(uint32_t edgeId, uint32_t from, uint32_t to,
                            ShadowTransportMode mode, double dist,
                            std::optional<double> cap, double rate,
                            uint32_t transitWeeks, uint32_t opHandle, bool opKnown) {
  ShadowRouteLegInput l;
  l.edgeId = edgeId;
  l.fromState = from;
  l.toState = to;
  l.mode = mode;
  l.distance = dist;
  l.capacityLimit = cap;
  l.ratePerCapacityPerDistanceOverride = rate;
  l.handlingFeePerCapacityOverride = 0.0;
  l.transitWeeksOverride = transitWeeks;
  l.operatorBuildingHandle = opHandle;
  l.operatorKnownOverride = opKnown;
  return l;
}

ShadowEconomyConfig UnitWeightConfig(uint32_t stockTargetWeeks = 0) {
  ShadowEconomyConfig cfg;
  cfg.stdWeight = 1.0;
  cfg.stdVolume = 1.0;
  cfg.stockTargetWeeks = stockTargetWeeks;
  // Override coal to k=1.0 for exact ECONOMY_PROPOSAL.md §1 numerical fixtures.
  cfg.goodsOverrides["coal"] = GoodsPhysicalProfile{"bulk_heavy", 1.0, 1.0, 0.0, 0.0, true};
  for (auto& m : cfg.modes) m.transitWeeks = 0;
  return cfg;
}

void TestGoodsProfileAndConfig() {
  ShadowEconomyConfig cfg;
  const auto coal = ResolveGoodsProfile("coal", cfg);
  CHECK(coal.known && coal.category == "bulk_heavy");
  CHECK(std::abs(cfg.CapacityFactor(coal) - 1.6) < 1e-12); // weight-bound

  const auto furniture = ResolveGoodsProfile("furniture", cfg);
  CHECK(furniture.known && furniture.category == "light_bulky");
  CHECK(std::abs(cfg.CapacityFactor(furniture) - 2.0) < 1e-12); // volume-bound

  const auto fish = ResolveGoodsProfile("fish", cfg);
  CHECK(fish.known && fish.storageLossRatePerWeek > 0.0 && fish.transitLossRatePerWeek > 0.0);

  // Unknown / workshop new good automatically falls back to k=1.0, loss=0.0.
  const auto modded = ResolveGoodsProfile("workshop_quantum_widget", cfg);
  CHECK(!modded.known && modded.category == "unknown");
  CHECK(std::abs(cfg.CapacityFactor(modded) - 1.0) < 1e-12);
  CHECK(modded.storageLossRatePerWeek == 0.0 && modded.transitLossRatePerWeek == 0.0);

  // Config parser with UTF-8 BOM, whitespace, mode and good overrides.
  std::vector<std::string> warnings;
  const std::string ini =
      "\xEF\xBB\xBF# shadow override\n"
      " shadow_stock_target_weeks = 3 \n"
      "economy_c_trans = 0.75\n"
      "shadow_mode_rail_rate = 0.03\n"
      "shadow_mode_river_transit_weeks = 4\n"
      "shadow_mode_road_operator_known = false\n"
      "shadow_good_coal_weight = 2.0\n"
      "shadow_good_mod_berry_transit_loss = 0.05\n"
      "shadow_good_bad_weight = -1\n";
  const auto parsed = ParseShadowEconomyConfig(ini, cfg, &warnings);
  CHECK(parsed.stockTargetWeeks == 3);
  CHECK(std::abs(parsed.servicePerCapPer100Dist - 0.75) < 1e-12);
  CHECK(std::abs(parsed.Mode(ShadowTransportMode::Rail).ratePerCapacityPerDistance - 0.03) < 1e-12);
  CHECK(parsed.Mode(ShadowTransportMode::River).transitWeeks == 4);
  CHECK(!parsed.Mode(ShadowTransportMode::Road).operatorKnownByDefault);
  CHECK(std::abs(ResolveGoodsProfile("coal", parsed).weight - 2.0) < 1e-12);
  CHECK(std::abs(ResolveGoodsProfile("mod_berry", parsed).transitLossRatePerWeek - 0.05) < 1e-12);
  CHECK(!warnings.empty());
  // Verify k=2.0 doubles required capacity units.
  CHECK(std::abs(ComputeCapacityUnits(100 * kUnit, 2.0) - 200.0) < 1e-12);
}

// ECONOMY_PROPOSAL.md §1: Mine -> Rail (20 -> 60) + Road (80 -> 40) -> Steel Mill.
void TestCoalRailSteelExampleAndExpansion() {
  auto runScenario = [](double railCap) {
    const auto cfg = UnitWeightConfig(0);
    ShadowEconomyInput in;
    in.worldEpoch = 1;
    in.hour = 168 * 1;
    in.goods = {MakeGood(0, "coal", 20)};
    in.states = {MakeState(1, 10), MakeState(2, 10)};
    in.orders = {MakeOrder(1, 10, 0, 100 * kUnit, 0), MakeOrder(2, 10, 0, 0, 150 * kUnit)};
    // Rail (operator handle 101) and Road (operator handle 102).
    in.legs.push_back(MakeLeg(10, 1, 2, ShadowTransportMode::Rail, 1.0, railCap, 2.0, 0, 101, true));
    in.legs.push_back(MakeLeg(11, 1, 2, ShadowTransportMode::Road, 1.0, std::nullopt, 5.0, 0, 102, true));
    return EvaluateDomesticShadowWeek(cfg, in, {});
  };

  const auto before = runScenario(20.0);
  const auto fractional = runScenario(20.0005);
  CHECK(fractional.lots.size() == 2);
  CHECK(fractional.lots[0].carriedMilli == 20 * kUnit && fractional.lots[1].carriedMilli == 80 * kUnit);
  CHECK(before.advanced);
  CHECK(before.marketConservationErrorMilli == 0);
  CHECK(before.valuation.AllAccountingIdentitiesHold());
  CHECK(before.lots.size() == 2); // Rail 20, Road 80

  int64_t railQty = 0, roadQty = 0;
  int64_t cPaid = 0, cRecv = 0, cFee = 0;
  int64_t aPaid = 0, aRecv = 0;
  int64_t f75Paid = 0, f75Recv = 0;
  for (const auto& lot : before.lots) {
    CHECK(lot.originPriceFixed == 2750000); // £27.50
    CHECK(lot.dynamicBuyerShareFixed == 60000); // 150 / (150 + 100) = 60%
    CHECK(lot.schemes.dynamicC.feasible && lot.schemes.buyerPaysAllA.feasible && lot.schemes.fixed75_25.feasible);
    if (lot.legs[0].mode == ShadowTransportMode::Rail) railQty += lot.carriedMilli;
    if (lot.legs[0].mode == ShadowTransportMode::Road) roadQty += lot.carriedMilli;
    cPaid += lot.schemes.dynamicC.buyerPaidFixed;
    cRecv += lot.schemes.dynamicC.sellerReceivedFixed;
    cFee += lot.schemes.dynamicC.feeFixed;
    aPaid += lot.schemes.buyerPaysAllA.buyerPaidFixed;
    aRecv += lot.schemes.buyerPaysAllA.sellerReceivedFixed;
    f75Paid += lot.schemes.fixed75_25.buyerPaidFixed;
    f75Recv += lot.schemes.fixed75_25.sellerReceivedFixed;
  }
  CHECK(railQty == 20 * kUnit && roadQty == 80 * kUnit);
  CHECK(cFee == 440 * kPound);
  CHECK(cPaid == 3014 * kPound && cRecv == 2574 * kPound);
  CHECK(cPaid - cRecv == cFee);
  CHECK(aPaid == 3190 * kPound && aRecv == 2750 * kPound);
  CHECK(f75Paid == 3080 * kPound && f75Recv == 2640 * kPound);
  CHECK(before.valuation.carrierRevenueByBuildingFixed.at(101) == 40 * kPound);
  CHECK(before.valuation.carrierRevenueByBuildingFixed.at(102) == 400 * kPound);

  // Verify 50 units unmet due to upstream source shortage.
  const auto& steelEntry = before.valuation.entries.at({2, 0});
  CHECK(steelEntry.unmetSourceMilli == 50 * kUnit);
  CHECK(steelEntry.unmetTransportMilli == 0);

  // After rail expansion 20 -> 60: dynamic C becomes £2,942 / £2,622 / £320.
  const auto after = runScenario(60.0);
  CHECK(after.marketConservationErrorMilli == 0);
  CHECK(after.valuation.AllAccountingIdentitiesHold());
  int64_t railAfter = 0, roadAfter = 0, cPaidAfter = 0, cRecvAfter = 0, cFeeAfter = 0;
  for (const auto& lot : after.lots) {
    if (lot.legs[0].mode == ShadowTransportMode::Rail) railAfter += lot.carriedMilli;
    if (lot.legs[0].mode == ShadowTransportMode::Road) roadAfter += lot.carriedMilli;
    cPaidAfter += lot.schemes.dynamicC.buyerPaidFixed;
    cRecvAfter += lot.schemes.dynamicC.sellerReceivedFixed;
    cFeeAfter += lot.schemes.dynamicC.feeFixed;
  }
  CHECK(railAfter == 60 * kUnit && roadAfter == 40 * kUnit);
  CHECK(cFeeAfter == 320 * kPound);
  CHECK(cPaidAfter == 2942 * kPound && cRecvAfter == 2622 * kPound);
  CHECK(after.valuation.carrierRevenueByBuildingFixed.at(101) == 120 * kPound);
  CHECK(after.valuation.carrierRevenueByBuildingFixed.at(102) == 200 * kPound);

  // ECONOMY_PROPOSAL.md §6 break-even & operator vs system net gain check.
  const auto cb100 = EvaluateRailExpansionCostBenefit(100, 20, 60, 1.0, 3.0, 1.25, 2.0, 5.0);
  CHECK(std::abs(cb100.shiftedVolume - 40.0) < 1e-9);
  CHECK(std::abs(cb100.resourceSavings - 80.0) < 1e-9);
  CHECK(std::abs(cb100.fixedCostDelta - 50.0) < 1e-9);
  CHECK(std::abs(cb100.netResourceGain - 30.0) < 1e-9);
  CHECK(std::abs(cb100.railOperatorProfitDelta - (-10.0)) < 1e-9);
  CHECK(std::abs(cb100.roadOperatorProfitDelta - (-80.0)) < 1e-9);
  CHECK(std::abs(cb100.shipperSavings - 120.0) < 1e-9);
  const auto cb45 = EvaluateRailExpansionCostBenefit(45, 20, 60, 1.0, 3.0, 1.25, 2.0, 5.0);
  CHECK(std::abs(cb45.netResourceGain) < 1e-9);
  const auto cb30 = EvaluateRailExpansionCostBenefit(30, 20, 60, 1.0, 3.0, 1.25, 2.0, 5.0);
  CHECK(std::abs(cb30.netResourceGain - (-30.0)) < 1e-9);
}

// ECONOMY_PROPOSAL.md §2: Far mine rail (£28.70) -> Near mine (£29.10) -> Far mine road (£30.50).
void TestMultiSourceLandedCostOrdering() {
  const auto cfg = UnitWeightConfig(0);
  ShadowEconomyInput in;
  in.worldEpoch = 1;
  in.hour = 168 * 1;
  in.goods = {MakeGood(0, "coal", 20)};
  // 1=FarMine, 2=NearMine, 3=SteelMill
  in.states = {MakeState(1, 10), MakeState(2, 10), MakeState(3, 10)};
  auto farMine = MakeOrder(1, 10, 0, 100 * kUnit, 0);
  farMine.originPriceOverrideFixed = 2750000; // £27.50
  auto nearMine = MakeOrder(2, 10, 0, 30 * kUnit, 0);
  nearMine.originPriceOverrideFixed = 2850000; // £28.50
  auto steel = MakeOrder(3, 10, 0, 0, 100 * kUnit);
  in.orders = {farMine, nearMine, steel};
  in.legs.push_back(MakeLeg(1, 1, 3, ShadowTransportMode::Rail, 1.0, 20.0, 2.0, 0, 101, true));
  in.legs.push_back(MakeLeg(2, 2, 3, ShadowTransportMode::Rail, 1.0, 100.0, 1.0, 0, 102, true));
  in.legs.push_back(MakeLeg(3, 1, 3, ShadowTransportMode::Road, 1.0, std::nullopt, 5.0, 0, 103, true));

  const auto res = EvaluateDomesticShadowWeek(cfg, in, {});
  CHECK(res.lots.size() == 3);
  CHECK(res.lots[0].source == 1 && res.lots[0].carriedMilli == 20 * kUnit); // Far rail
  CHECK(res.lots[1].source == 2 && res.lots[1].carriedMilli == 30 * kUnit); // Near rail
  CHECK(res.lots[2].source == 1 && res.lots[2].carriedMilli == 50 * kUnit); // Far road
  CHECK(res.valuation.AllAccountingIdentitiesHold());

  // Also test with exact 60% dynamic buyer share via pre-match D=195, S=130.
  in.orders[2].externalDemandMilliOverride = 195 * kUnit;
  const auto res60 = EvaluateDomesticShadowWeek(cfg, in, {});
  CHECK(res60.lots.size() == 3);
  CHECK(res60.lots[0].dynamicBuyerShareFixed == 60000);
  CHECK(res60.lots[0].source == 1 && res60.lots[0].carriedMilli == 20 * kUnit); // £28.70
  CHECK(res60.lots[1].source == 2 && res60.lots[1].carriedMilli == 30 * kUnit); // £29.10
  CHECK(res60.lots[2].source == 1 && res60.lots[2].carriedMilli == 80 * kUnit); // £30.50 (remaining far mine supply)
  CHECK(res60.valuation.AllAccountingIdentitiesHold());
}

// ECONOMY_PROPOSAL.md §1: Budget [L, U] exceptions & A rejection & no treasury bailout.
void TestBudgetExceptionsAndCounterexample() {
  const int64_t goods = 2750 * kPound;
  const int64_t fee = 440 * kPound;

  // Steel max fee £350, Coal max contribution £120 -> [L=320, U=350], C=320/120, A fails.
  const auto cmp1 = CompareFreightSchemes(
      100 * kUnit, 2750000, fee, goods + 350 * kPound, goods - 120 * kPound, 60000);
  CHECK(cmp1.dynamicC.feasible && cmp1.dynamicC.clamped);
  CHECK(cmp1.dynamicC.lowerBoundFixed == 320 * kPound);
  CHECK(cmp1.dynamicC.upperBoundFixed == 350 * kPound);
  CHECK(cmp1.dynamicC.buyerFeeFixed == 320 * kPound);
  CHECK(cmp1.dynamicC.sellerFeeFixed == 120 * kPound);
  CHECK(!cmp1.buyerPaysAllA.feasible);
  CHECK(cmp1.fixed75_25.feasible); // 330 is inside [320, 350]

  // Coal only £80 left -> joint £430 < £440 -> all three fail, zero treasury bailout.
  const auto cmp2 = CompareFreightSchemes(
      100 * kUnit, 2750000, fee, goods + 350 * kPound, goods - 80 * kPound, 60000);
  CHECK(!cmp2.dynamicC.feasible && !cmp2.buyerPaysAllA.feasible && !cmp2.fixed75_25.feasible);
  CHECK(cmp2.dynamicC.reason == "insufficient_joint_budget");

  // £2 freight blocks £1 joint room even with abundant capacity.
  const auto cfg = UnitWeightConfig(0);
  ShadowEconomyInput in;
  in.worldEpoch = 1;
  in.hour = 168 * 1;
  in.goods = {MakeGood(0, "coal", 30)};
  in.states = {MakeState(1, 10), MakeState(2, 10)};
  auto mine = MakeOrder(1, 10, 0, 100 * kUnit, 0);
  mine.originPriceOverrideFixed = 30 * kPound;
  mine.budget.minSellerNetPerUnitFixed = 2950000; // £29.50
  auto steel = MakeOrder(2, 10, 0, 0, 100 * kUnit);
  steel.budget.maxBuyerLandedPerUnitFixed = 3050000; // £30.50
  in.orders = {mine, steel};
  in.legs.push_back(MakeLeg(1, 1, 2, ShadowTransportMode::Rail, 1.0, 1000.0, 2.0, 0, 101, true));
  const auto blocked = EvaluateDomesticShadowWeek(cfg, in, {});
  CHECK(blocked.lots.empty());
  CHECK(blocked.valuation.entries.at({2, 0}).deliveredMilli == 0);
  bool foundBudgetUnmet = false;
  for (const auto& rep : blocked.inventoryReports) {
    if (rep.state == 2 && rep.good == 0) foundBudgetUnmet = (rep.unmetBudgetMilli == 100 * kUnit);
  }
  CHECK(foundBudgetUnmet);
}

// Partial delivery (50 units out of 100 heavy order) + deterministic rounding without wiping origin.
void TestPartialDeliveryAndDeterministicRounding() {
  const auto half = QuoteCarriedFreight(
      {100 * kUnit, 2750000, 440 * kPound, 3200 * kPound, 0, 60000, true}, 200.0, 100.0);
  CHECK(half && half->quantityMilli == 50 * kUnit);
  CHECK(half->goodsFixed == 1375 * kPound);
  CHECK(half->buyerPaidFixed == 1639 * kPound);
  CHECK(half->sellerReceivedFixed == 1199 * kPound);

  // Two fractional requests sharing an origin: never wipes out the whole origin.
  const auto alloc = AllocateCarriedMilliDeterministic({
      {1, 1, 1.0, 0.5},     // fractional 0.5 milli-order -> floored to 0, remainder 0.5 tracked
      {2, 10 * kUnit, 10.0, 10.0}, // exact lossless sibling survives!
  });
  CHECK(alloc.size() == 2);
  CHECK(!alloc[0].skipped && alloc[0].rounded && alloc[0].carriedMilli == 0);
  CHECK(std::abs(alloc[0].fractionalRemainderMilli - 0.5) < 1e-12);
  CHECK(!alloc[1].skipped && alloc[1].exactLossless && alloc[1].carriedMilli == 10 * kUnit);

  // Reversed input order produces identical allocation per lotKey.
  const auto allocRev = AllocateCarriedMilliDeterministic({
      {2, 10 * kUnit, 10.0, 10.0},
      {1, 1, 1.0, 0.5},
  });
  CHECK(allocRev[0].carriedMilli == alloc[1].carriedMilli);
  CHECK(allocRev[1].carriedMilli == alloc[0].carriedMilli);
}

// ECONOMY_PROPOSAL.md §3: 5-period inventory depletion, 60% output cap & recovery table.
void TestFivePeriodInventoryAndOutputCap() {
  const auto cfg = UnitWeightConfig(2);
  ShadowEconomyState state;
  state.schemaVersion = kShadowStateSchemaVersion;
  state.initialized = true;
  state.weekIndex = 0;
  // Seed initial verified opening stock 80 for this controlled §3 fixture (fresh world default is 0).
  state.inventory[{2, 0}].stockMilli = 80 * kUnit;

  struct Period {
    int64_t mineSupply;
    int64_t expectedClosing;
    int64_t expectedUsed;
    double vanillaCap;
    double expectedCap;
  };
  const std::vector<Period> periods{
      {60 * kUnit, 40 * kUnit, 100 * kUnit, 1.00, 1.00}, // 受阻 1
      {60 * kUnit, 0 * kUnit, 100 * kUnit, 1.00, 1.00},  // 受阻 2
      {60 * kUnit, 0 * kUnit, 60 * kUnit, 0.70, 0.60},   // 受阻 3: min(0.70, 0.60)=0.60 (not 0.42!)
      {100 * kUnit, 0 * kUnit, 100 * kUnit, 1.00, 1.00}, // 恢复 1
      {140 * kUnit, 40 * kUnit, 100 * kUnit, 1.00, 1.00},// 恢复 2
  };

  for (size_t i = 0; i < periods.size(); ++i) {
    ShadowEconomyInput in;
    in.worldEpoch = 1;
    in.hour = 168 * (i + 1);
    in.goods = {MakeGood(0, "coal", 20)};
    in.states = {MakeState(1, 10), MakeState(2, 10, periods[i].vanillaCap)};
    auto mine = MakeOrder(1, 10, 0, periods[i].mineSupply, 0);
    auto steel = MakeOrder(2, 10, 0, 0, 100 * kUnit);
    steel.requiredInput = true;
    in.orders = {mine, steel};
    in.legs.push_back(MakeLeg(1, 1, 2, ShadowTransportMode::Rail, 1.0, 200.0, 2.0, 0, 101, true));

    const auto res = EvaluateDomesticShadowWeek(cfg, in, state);
    CHECK(res.advanced && res.marketConservationErrorMilli == 0);
    bool foundSteel = false;
    for (const auto& rep : res.inventoryReports) {
      if (rep.state == 2 && rep.good == 0) {
        foundSteel = true;
        CHECK(rep.actualUsedMilli == periods[i].expectedUsed);
        CHECK(rep.closingStockMilli == periods[i].expectedClosing);
        CHECK(std::abs(rep.effectiveOutputCapRatio - periods[i].expectedCap) < 1e-12);
      }
    }
    CHECK(foundSteel);
    CHECK(std::abs(res.stateOutputCapRatios.at(2) - periods[i].expectedCap) < 1e-12);
    state = res.nextState;
  }

  // Fresh world starts with zero free opening stock.
  ShadowEconomyInput fresh;
  fresh.worldEpoch = 2;
  fresh.hour = 168 * 1;
  fresh.goods = {MakeGood(0, "coal", 20)};
  fresh.states = {MakeState(2, 10)};
  fresh.orders = {MakeOrder(2, 10, 0, 0, 100 * kUnit)};
  const auto freshRes = EvaluateDomesticShadowWeek(cfg, fresh, {});
  CHECK(freshRes.inventoryReports[0].openingStockMilli == 0);
  CHECK(freshRes.inventoryReports[0].actualUsedMilli == 0);
  CHECK(freshRes.inventoryReports[0].closingStockMilli == 0);
}

// International statePairs subtracted in 1e5 precision, preserving remainders, keeping domestic active.
void TestMixedInternationalPairSubtractionAndRemainders() {
  const auto cfg = UnitWeightConfig(0);
  ShadowEconomyState state;
  // Week 1: state 1 exports 100.00040 to state 3 (remainder 40/100 stays carried!),
  // while state 1 still produces 150 -> domestic surplus 49+ still trades to state 2!
  ShadowEconomyInput w1;
  w1.worldEpoch = 1;
  w1.hour = 168 * 1;
  w1.goods = {MakeGood(0, "coal", 20)};
  w1.states = {MakeState(1, 10), MakeState(2, 10), MakeState(3, 20)};
  w1.orders = {MakeOrder(1, 10, 0, 150 * kUnit, 0), MakeOrder(2, 10, 0, 0, 40 * kUnit)};
  w1.statePairs.push_back({1, 3, {{0, 10000040}}, std::nullopt}); // 100.00040 orders -> 100000 milli + 40 rem1e5
  w1.legs.push_back(MakeLeg(1, 1, 2, ShadowTransportMode::Rail, 1.0, 200.0, 2.0, 0, 101, true));

  const auto r1 = EvaluateDomesticShadowWeek(cfg, w1, state);
  CHECK(r1.advanced && r1.marketConservationErrorMilli == 0);
  CHECK(r1.nextState.pairRemainders.at({1, 0}).exportFixed1e5 == 40);
  CHECK(r1.nextState.pairRemainders.at({3, 0}).importFixed1e5 == 40);
  CHECK(!r1.lots.empty());
  CHECK(r1.lots[0].mixedWithInternational && r1.lots[0].estimated);
  CHECK(r1.lots[0].carriedMilli == 40 * kUnit); // NOT erased!

  // Week 2: another 0.00060 (valueFixed=60) combines with carried 40 -> exactly 1 extra milli-order!
  ShadowEconomyInput w2 = w1;
  w2.hour = 168 * 2;
  w2.statePairs = {{1, 3, {{0, 60}}, std::nullopt}};
  const auto r2 = EvaluateDomesticShadowWeek(cfg, w2, r1.nextState);
  CHECK(r2.nextState.pairRemainders.at({1, 0}).exportFixed1e5 == 0);
  CHECK(r2.nextState.pairRemainders.at({3, 0}).importFixed1e5 == 0);
  bool checkedIntl = false;
  for (const auto& rep : r2.inventoryReports) {
    if (rep.state == 1 && rep.good == 0) {
      CHECK(rep.intlExportMilli == 1);
      checkedIntl = true;
    }
  }
  CHECK(checkedIntl);
}

// Perishables in multi-week transit verify loss conservation across weeks.
void TestPerishableTransitAndStorageConservation() {
  ShadowEconomyConfig cfg;
  cfg.stockTargetWeeks = 0;
  cfg.Mode(ShadowTransportMode::Road).transitWeeks = 2;
  cfg.goodsOverrides["fish"] = GoodsPhysicalProfile{"perishable", 1.0, 1.0, 0.05, 0.10, true};

  ShadowEconomyInput w1;
  w1.worldEpoch = 1;
  w1.hour = 168 * 1;
  w1.goods = {MakeGood(0, "fish", 20)};
  w1.states = {MakeState(1, 10), MakeState(2, 10)};
  w1.orders = {MakeOrder(1, 10, 0, 100 * kUnit, 0), MakeOrder(2, 10, 0, 0, 100 * kUnit)};
  // Unknown operator -> simulatedOnly == true.
  w1.legs.push_back(MakeLeg(1, 1, 2, ShadowTransportMode::Road, 1.0, 200.0, 1.0, 2, 0, false));

  const auto r1 = EvaluateDomesticShadowWeek(cfg, w1, {});
  CHECK(r1.marketConservationErrorMilli == 0);
  CHECK(r1.lots.size() == 1 && r1.lots[0].simulatedOnly);
  CHECK(r1.valuation.carrierRevenueByBuildingFixed.empty());
  CHECK(r1.valuation.simulatedRevenueByStateFixed.at(1) == 100 * kPound);
  CHECK(r1.nextState.inTransit.size() == 1 && r1.nextState.inTransit[0].arrivalWeek == 3);

  // Week 2: still in transit.
  ShadowEconomyInput w2 = w1;
  w2.hour = 168 * 2;
  w2.orders = {MakeOrder(1, 10, 0, 0, 0), MakeOrder(2, 10, 0, 0, 0)};
  const auto r2 = EvaluateDomesticShadowWeek(cfg, w2, r1.nextState);
  CHECK(r2.marketConservationErrorMilli == 0);
  CHECK(r2.nextState.inTransit.size() == 1);

  // Week 3: arrives after 2 weeks with compounded 10% transit loss (100 * 0.81 = 81).
  ShadowEconomyInput w3 = w2;
  w3.hour = 168 * 3;
  const auto r3 = EvaluateDomesticShadowWeek(cfg, w3, r2.nextState);
  CHECK(r3.marketConservationErrorMilli == 0);
  CHECK(r3.nextState.inTransit.empty());
  bool foundDst = false;
  for (const auto& rep : r3.inventoryReports) {
    if (rep.state == 2 && rep.good == 0) {
      CHECK(rep.domesticArrivedMilli == 81 * kUnit);
      CHECK(rep.domesticTransitLossMilli == 19 * kUnit);
      CHECK(rep.storageLossMilli == ApplyLossRateMilli(81 * kUnit, 0.05));
      CHECK(rep.closingStockMilli == 81 * kUnit - rep.storageLossMilli);
      foundDst = true;
    }
  }
  CHECK(foundDst);
}

// MAPI / market access changes (0, 0.60, 0.75, 1.0, -0.20, 1.50) produce identical shadow outputs.
void TestMapiInvarianceAndSpeedDeterminism() {
  const auto cfg = UnitWeightConfig(2);
  auto runWithMapi = [&](double mapi, double access, uint32_t hoursStep) {
    ShadowEconomyInput in;
    in.worldEpoch = 9;
    in.hour = 168 * 1;
    in.goods = {MakeGood(0, "coal", 20), MakeGood(1, "transportation", 30, true)};
    in.states = {MakeState(1, 10), MakeState(2, 10)};
    in.orders = {MakeOrder(1, 10, 0, 120 * kUnit, 0), MakeOrder(2, 10, 0, 0, 80 * kUnit)};
    in.legs.push_back(MakeLeg(1, 1, 2, ShadowTransportMode::Rail, 1.0, 50.0, 2.0, 0, 101, true));
    in.legs.push_back(MakeLeg(2, 1, 2, ShadowTransportMode::Road, 1.0, std::nullopt, 5.0, 0, 102, true));
    in.referenceMapiIgnored = {{1, mapi}, {2, mapi}};
    in.referenceMarketAccessIgnored = {{1, access}, {2, access}};

    const auto r1 = EvaluateDomesticShadowWeek(cfg, in, {});
    // Repeat within same week (simulating 1x/3x/5x sub-week command ticks).
    for (uint32_t h = hoursStep; h < 168; h += hoursStep) {
      in.hour = 168 * 1 + h;
      const auto repeat = EvaluateDomesticShadowWeek(cfg, in, r1.nextState);
      CHECK(!repeat.advanced);
      CHECK(repeat.nextState == r1.nextState);
    }
    return r1;
  };

  const auto baseline = runWithMapi(0.75, 1.0, 24);
  for (double mapi : {0.0, 0.60, 0.75, 1.00, -0.20, 1.50}) {
    const auto trial = runWithMapi(mapi, 0.42, 6);
    CHECK(trial.nextState == baseline.nextState);
    CHECK(trial.valuation.planDigest == baseline.valuation.planDigest);
    CHECK(trial.lots.size() == baseline.lots.size());
    for (size_t i = 0; i < trial.lots.size(); ++i) {
      CHECK(trial.lots[i].originPriceFixed == baseline.lots[i].originPriceFixed);
      CHECK(trial.lots[i].schemes.dynamicC.buyerPaidFixed ==
            baseline.lots[i].schemes.dynamicC.buyerPaidFixed);
      CHECK(trial.lots[i].schemes.dynamicC.sellerReceivedFixed ==
            baseline.lots[i].schemes.dynamicC.sellerReceivedFixed);
    }
  }

  // Backward time jump safely resets instead of blending future state.
  ShadowEconomyInput past;
  past.worldEpoch = 9;
  past.hour = 0;
  past.goods = {MakeGood(0, "coal", 20)};
  past.states = {MakeState(1, 10)};
  past.orders = {MakeOrder(1, 10, 0, 10 * kUnit, 0)};
  const auto resetRes = EvaluateDomesticShadowWeek(cfg, past, baseline.nextState);
  CHECK(resetRes.rolledBackReset && resetRes.advanced && resetRes.weekIndex == 0);
}

// Local-only / fixedPrice goods excluded; domestic shadow remains pure read-only snapshot.
void TestLocalOnlyAndFixedPriceExcluded() {
  const auto cfg = UnitWeightConfig(0);
  ShadowEconomyInput in;
  in.worldEpoch = 1;
  in.hour = 168 * 1;
  in.goods = {MakeGood(0, "transportation", 30, true), MakeGood(1, "gold", 100, false, true)};
  in.states = {MakeState(1, 10), MakeState(2, 10)};
  in.orders = {MakeOrder(1, 10, 0, 50 * kUnit, 0), MakeOrder(2, 10, 0, 0, 50 * kUnit),
               MakeOrder(1, 10, 1, 10 * kUnit, 0), MakeOrder(2, 10, 1, 0, 10 * kUnit)};
  in.legs.push_back(MakeLeg(1, 1, 2, ShadowTransportMode::Rail, 1.0, 200.0, 2.0, 0, 101, true));
  const auto res = EvaluateDomesticShadowWeek(cfg, in, {});
  CHECK(res.lots.empty());
  CHECK(res.valuation.readOnly);
}

void TestShipmentAndReceiptRegressions() {
  ShadowEconomyInput base;
  base.worldEpoch = 1;
  base.hour = 168;
  base.goods = {MakeGood(0, "coal", 30)};
  base.states = {MakeState(1, 10), MakeState(2, 10)};
  base.orders = {MakeOrder(1, 10, 0, 100 * kUnit, 0), MakeOrder(2, 10, 0, 0, 100 * kUnit)};
  base.orders[0].originPriceOverrideFixed = 30 * kPound;
  base.legs = {MakeLeg(1, 1, 2, ShadowTransportMode::Rail, 1.0, 1000.0, 2.0, 0, 101, true)};
  {
    auto in = base;
    auto cfg = UnitWeightConfig();
    cfg.goodsOverrides["coal"].transitLossRatePerWeek = 0.10;
    in.orders[1].budget.maxBuyerLandedPerUnitFixed = 34 * kPound;
    in.legs[0].transitWeeksOverride = 1;
    in.legs[0].ratePerCapacityPerDistanceOverride = 4.0;
    const auto sent = EvaluateDomesticShadowWeek(cfg, in, {});
    CHECK(sent.nextState.inTransit.size() == 1 && sent.valuation.AllAccountingIdentitiesHold());
    CHECK(sent.valuation.entries.at({2, 0}).deliveredMilli == 0);
    CHECK(sent.lots[0].schemes.dynamicC.buyerPaidFixed == 90 * 34 * kPound);
    CHECK(!sent.lots[0].schemes.buyerPaysAllA.feasible);
    in.legs.clear();
    in.orders[0].localProductionMilli = 0;
    for (int week : {2, 4}) {
      in.hour = 168 * week;
      const auto received = EvaluateDomesticShadowWeek(cfg, in, sent.nextState);
      const auto& entry = received.valuation.entries.at({2, 0});
      CHECK(received.marketConservationErrorMilli == 0);
      CHECK(entry.deliveredMilli == 90 * kUnit && entry.landedUnitPriceFixed == 34 * kPound);
      CHECK(received.inventoryReports.back().domesticTransitLossMilli == 10 * kUnit);
      CHECK(received.nextState.lockedContracts.empty() && received.valuation.carrierRevenueByBuildingFixed.empty());
    }
    // Expensive fast road beats a slower rail link, with or without a landed price cap.
    in = base;
    in.legs[0].transitWeeksOverride = 2;
    in.legs.push_back(MakeLeg(2, 1, 2, ShadowTransportMode::Road, 1.0, 100.0, 5.0, 0, 102, true));
    for (int cap : {34, 50}) {
      in.orders[1].budget.maxBuyerLandedPerUnitFixed = cap * kPound;
      const auto routed = EvaluateDomesticShadowWeek(cfg, in, {});
      CHECK(routed.lots.size() == 1 && routed.lots[0].legs[0].edgeId == 2);
      CHECK(routed.valuation.entries.at({2, 0}).landedUnitPriceFixed == 3250000);
    }
  }
  {
    auto in = base;
    in.orders[0].budget.maxSellerFeeContributionFixed = 0;
    in.orders[1].budget.extraBuyerFeeBudgetFixed = 100 * kPound;
    const auto partial = EvaluateDomesticShadowWeek(UnitWeightConfig(), in, {});
    CHECK(partial.inventoryReports.back().domesticArrivedMilli == 50 * kUnit);
    CHECK(partial.inventoryReports.back().unmetBudgetMilli == 50 * kUnit);
    CHECK(partial.inventoryReports.back().unmetTransportMilli == 0);
    CHECK(partial.valuation.carrierRevenueByBuildingFixed.at(101) == 100 * kPound);
    CHECK(partial.valuation.AllAccountingIdentitiesHold() && partial.marketConservationErrorMilli == 0);
    for (const auto& lot : partial.lots) CHECK(!lot.blockedByBudget || lot.carriedMilli == 0);
    in.orders[0].localProductionMilli = 80 * kUnit;
    const auto scarce = EvaluateDomesticShadowWeek(UnitWeightConfig(), in, {});
    CHECK(scarce.inventoryReports.back().unmetBudgetMilli == 30 * kUnit);
    CHECK(scarce.inventoryReports.back().unmetSourceMilli == 20 * kUnit);
    const auto reserved = EvaluateDomesticShadowWeek(UnitWeightConfig(2), in, {});
    CHECK(reserved.inventoryReports.back().unmetBudgetMilli == 30 * kUnit);
    CHECK(reserved.inventoryReports.back().unmetSourceMilli == 220 * kUnit);
  }
  {
    auto in = base;
    const auto cfg = UnitWeightConfig(2);
    for (auto& o : in.orders) {
      o.localProductionMilli = 150 * kUnit;
      o.localConsumptionMilli = 100 * kUnit;
    }
    const auto balanced = EvaluateDomesticShadowWeek(cfg, in, {});
    CHECK(balanced.lots.empty());
    for (const auto& r : balanced.inventoryReports) {
      CHECK(r.closingStockMilli == 50 * kUnit && r.unmetSourceMilli == 150 * kUnit);
    }
    // Safety reserves may not prevent a neighbour from meeting operating demand.
    in.orders[1].localProductionMilli = 0;
    const auto priority = EvaluateDomesticShadowWeek(cfg, in, {});
    CHECK(priority.inventoryReports.back().actualUsedMilli == 50 * kUnit);
    CHECK(priority.inventoryReports.front().safetyStockDemandMilli == 200 * kUnit);
    CHECK(priority.lots.size() == 1);
    in = base;
    in.orders[0].localProductionMilli = 1000 * kUnit;
    in.legs[0].transitWeeksOverride = 2;
    ShadowEconomyState prev;
    for (int week = 1; week <= 4; ++week) {
      in.hour = 168 * week;
      const auto r = EvaluateDomesticShadowWeek(cfg, in, prev);
      CHECK(r.marketConservationErrorMilli == 0);
      if (week == 2) CHECK(r.inventoryReports.back().safetyStockDemandMilli == 0);
      if (week == 4) CHECK(r.inventoryReports.back().closingStockMilli == 200 * kUnit);
      prev = r.nextState;
    }
  }
  {
    auto in = base;
    in.states.push_back(MakeState(3, 10));
    in.states.push_back(MakeState(4, 10));
    for (auto& s : in.states) s.seaAccessFactor = 1.0;
    in.states[1].stateCapacityLimit = 100.0;
    in.orders[1] = MakeOrder(3, 10, 0, 0, 60 * kUnit);
    in.orders.push_back(MakeOrder(4, 10, 0, 0, 40 * kUnit));
    in.legs.clear();
    for (uint32_t dst : {2, 3, 4}) {
      auto leg = MakeLeg(dst, dst == 2 ? 1 : 2, dst, ShadowTransportMode::Coastal,
                         1.0, 100.0, 2.0, 0, 101, true);
      leg.usesSeaGate = true;
      in.legs.push_back(leg);
    }
    const auto r = EvaluateDomesticShadowWeek(UnitWeightConfig(), in, {});
    CHECK(r.valuation.entries.at({3, 0}).deliveredMilli == 60 * kUnit);
    CHECK(r.valuation.entries.at({4, 0}).deliveredMilli == 40 * kUnit);
  }
}

// Regression tests for reviewer-1 (#62) P1 #3-#7 and P2 #10.
void TestReviewFixesRegressions() {
  const auto cfg = UnitWeightConfig(0);

  // P1 #3: Unknown state/good in restored pairRemainders and due inTransit never throws.
  {
    ShadowEconomyState st;
    st.schemaVersion = kShadowStateSchemaVersion;
    st.initialized = true;
    st.weekIndex = 1;
    st.pairRemainders[{999, 77}] = {12, 34};
    ShadowInTransitLot orphan;
    orphan.lotId = 1;
    orphan.market = 10;
    orphan.good = 88;
    orphan.source = 1;
    orphan.destination = 999;
    orphan.departWeek = 1;
    orphan.arrivalWeek = 2;
    orphan.quantityMilli = 10 * kUnit;
    orphan.unitPriceFixed = 20 * kPound;
    st.inTransit.push_back(orphan);
    ShadowEconomyInput in;
    in.worldEpoch = 1;
    in.hour = 168 * 2;
    in.goods = {MakeGood(0, "coal", 20)};
    in.states = {MakeState(1, 10)};
    in.orders = {MakeOrder(1, 10, 0, 5 * kUnit, 0)};
    const auto res = EvaluateDomesticShadowWeek(cfg, in, st);
    CHECK(res.advanced && res.marketConservationErrorMilli == 0);
    CHECK(res.nextState.pairRemainders.count({999, 77}) == 1);
    bool sawDiag = false;
    for (const auto& d : res.diagnostics) {
      if (d == "skipped_unknown_in_transit_endpoint") sawDiag = true;
    }
    CHECK(sawDiag);
  }

  // P1 #4: lockedContracts are retired when their corresponding inTransit lot arrives.
  {
    ShadowEconomyConfig tcfg = cfg;
    tcfg.Mode(ShadowTransportMode::Rail).transitWeeks = 2;
    ShadowEconomyInput w1;
    w1.worldEpoch = 1;
    w1.hour = 168 * 1;
    w1.goods = {MakeGood(0, "coal", 20)};
    w1.states = {MakeState(1, 10), MakeState(2, 10)};
    w1.orders = {MakeOrder(1, 10, 0, 50 * kUnit, 0), MakeOrder(2, 10, 0, 0, 50 * kUnit)};
    w1.legs.push_back(MakeLeg(1, 1, 2, ShadowTransportMode::Rail, 1.0, 200.0, 1.0, 2, 101, true));
    const auto r1 = EvaluateDomesticShadowWeek(tcfg, w1, {});
    CHECK(r1.nextState.inTransit.size() == 1);
    CHECK(r1.nextState.lockedContracts.size() == 1);
    ShadowEconomyInput w3 = w1;
    w3.hour = 168 * 3;
    w3.orders = {MakeOrder(1, 10, 0, 0, 0), MakeOrder(2, 10, 0, 0, 0)};
    const auto r3 = EvaluateDomesticShadowWeek(tcfg, w3, r1.nextState);
    CHECK(r3.nextState.inTransit.empty());
    CHECK(r3.nextState.lockedContracts.empty());
  }

  // P1 #5: Inactive share preserved; mixed component isolated and does not overwrite baseline.
  {
    ShadowEconomyState st;
    st.schemaVersion = kShadowStateSchemaVersion;
    st.initialized = true;
    st.weekIndex = 1;
    st.previousShares[{10, {1, 2}}][0] = 61234; // mixed component baseline
    st.previousShares[{10, {4, 5}}][0] = 43210; // pure component baseline
    st.previousShares[{99, {8, 9}}][0] = 77777; // inactive component baseline
    ShadowEconomyInput in;
    in.worldEpoch = 1;
    in.hour = 168 * 2;
    in.goods = {MakeGood(0, "coal", 20)};
    in.states = {MakeState(1, 10), MakeState(2, 10), MakeState(3, 20),
                 MakeState(4, 10), MakeState(5, 10)};
    in.orders = {MakeOrder(1, 10, 0, 120 * kUnit, 0), MakeOrder(2, 10, 0, 0, 20 * kUnit),
                 MakeOrder(4, 10, 0, 100 * kUnit, 0), MakeOrder(5, 10, 0, 0, 100 * kUnit)};
    in.statePairs.push_back({1, 3, {{0, 5000000}}, std::nullopt}); // only {1,2} touches state 1
    in.legs.push_back(MakeLeg(1, 1, 2, ShadowTransportMode::Rail, 1.0, 200.0, 1.0, 0, 101, true));
    in.legs.push_back(MakeLeg(2, 4, 5, ShadowTransportMode::Rail, 1.0, 200.0, 1.0, 0, 102, true));
    const auto res = EvaluateDomesticShadowWeek(cfg, in, st);
    // Inactive share preserved.
    CHECK(res.nextState.previousShares.at({99, {8, 9}}).at(0) == 77777);
    // Mixed component did not pollute baseline.
    CHECK(res.nextState.previousShares.at({10, {1, 2}}).at(0) == 61234);
    // Pure disconnected component updated independently: avg(43210, 50000) = 46605.
    CHECK(res.nextState.previousShares.at({10, {4, 5}}).at(0) == 46605);
    bool sawMixed = false, sawPure = false;
    for (const auto& lot : res.lots) {
      if (lot.source == 1 && lot.destination == 2) { CHECK(lot.mixedWithInternational); sawMixed = true; }
      if (lot.source == 4 && lot.destination == 5) { CHECK(!lot.mixedWithInternational); sawPure = true; }
    }
    CHECK(sawMixed && sawPure);
  }

  // P1 #6a: Buyer max landed cap with NO seller floor still succeeds by shifting freight share.
  {
    ShadowEconomyInput in;
    in.worldEpoch = 1;
    in.hour = 168 * 1;
    in.goods = {MakeGood(0, "coal", 28)};
    in.states = {MakeState(1, 10), MakeState(2, 10)};
    auto src = MakeOrder(1, 10, 0, 100 * kUnit, 0);
    src.originPriceOverrideFixed = 28 * kPound;
    auto dst = MakeOrder(2, 10, 0, 0, 150 * kUnit);
    dst.budget.maxBuyerLandedPerUnitFixed = 30 * kPound; // D=150,S=100 -> target 60% (£30.40 > £30), clamped to £2/£2!
    in.orders = {src, dst};
    in.legs.push_back(MakeLeg(1, 1, 2, ShadowTransportMode::Rail, 1.0, 200.0, 4.0, 0, 101, true));
    const auto res = EvaluateDomesticShadowWeek(cfg, in, {});
    CHECK(res.lots.size() == 1 && res.lots[0].schemes.dynamicC.feasible);
    CHECK(res.lots[0].schemes.dynamicC.clamped);
    CHECK(res.lots[0].schemes.dynamicC.buyerPaidFixed == 3000 * kPound);
    CHECK(res.lots[0].schemes.dynamicC.sellerReceivedFixed == 2600 * kPound);
  }

  // P1 #6b: Seller floor + transit loss divides origin price by survival rate.
  {
    ShadowEconomyConfig tcfg = cfg;
    tcfg.goodsOverrides["coal"] = GoodsPhysicalProfile{"bulk_heavy", 1.0, 1.0, 0.0, 0.20, true};
    ShadowEconomyInput in;
    in.worldEpoch = 1;
    in.hour = 168 * 1;
    in.goods = {MakeGood(0, "coal", 28)};
    in.states = {MakeState(1, 10), MakeState(2, 10)};
    auto src = MakeOrder(1, 10, 0, 100 * kUnit, 0);
    src.originPriceOverrideFixed = 28 * kPound;
    src.budget.minSellerNetPerUnitFixed = 28 * kPound;
    auto dst = MakeOrder(2, 10, 0, 0, 100 * kUnit);
    dst.budget.maxBuyerLandedPerUnitFixed = 30 * kPound; // 28 / 0.8 = 35 > 30!
    in.orders = {src, dst};
    in.legs.push_back(MakeLeg(1, 1, 2, ShadowTransportMode::Rail, 1.0, 200.0, 0.0, 1, 101, true));
    const auto res = EvaluateDomesticShadowWeek(tcfg, in, {});
    CHECK(res.lots.empty());
    bool foundBudget = false;
    for (const auto& rep : res.inventoryReports) {
      if (rep.state == 2 && rep.good == 0) foundBudget = (rep.unmetBudgetMilli == 100 * kUnit);
    }
    CHECK(foundBudget);
  }

  // P1 #6c: Failing first origin due to dynamicC budget does not block second feasible origin.
  {
    ShadowEconomyInput in;
    in.worldEpoch = 1;
    in.hour = 168 * 1;
    in.goods = {MakeGood(0, "coal", 20)};
    in.states = {MakeState(1, 10), MakeState(2, 10), MakeState(3, 10)};
    auto cheapBad = MakeOrder(1, 10, 0, 50 * kUnit, 0);
    cheapBad.originPriceOverrideFixed = 20 * kPound;
    cheapBad.budget.maxSellerFeeContributionFixed = 0; // cannot cover seller share!
    auto okAlt = MakeOrder(2, 10, 0, 50 * kUnit, 0);
    okAlt.originPriceOverrideFixed = 21 * kPound;
    auto dst = MakeOrder(3, 10, 0, 0, 50 * kUnit);
    dst.budget.extraBuyerFeeBudgetFixed = 100 * kPound; // cannot cover £200 fee alone for state 1
    in.orders = {cheapBad, okAlt, dst};
    in.legs.push_back(MakeLeg(1, 1, 3, ShadowTransportMode::Rail, 1.0, 200.0, 4.0, 0, 101, true));
    in.legs.push_back(MakeLeg(2, 2, 3, ShadowTransportMode::Rail, 1.0, 200.0, 2.0, 0, 102, true));
    const auto res = EvaluateDomesticShadowWeek(cfg, in, {});
    // The first mine can offer only 25 units at £24. The other supplies all 50 for less.
    CHECK(res.lots.size() == 1 && res.lots[0].source == 2);
    CHECK(res.lots[0].schemes.dynamicC.feasible && res.lots[0].carriedMilli == 50 * kUnit);
    CHECK(res.inventoryReports.back().unmetBudgetMilli == 0);
  }

  // P1 #7: Multi-origin component prorates external demand instead of duplicating k times.
  {
    ShadowEconomyInput in;
    in.worldEpoch = 1;
    in.hour = 168 * 1;
    in.goods = {MakeGood(0, "coal", 20)};
    in.states = {MakeState(1, 10), MakeState(2, 10), MakeState(3, 10)};
    in.orders = {MakeOrder(1, 10, 0, 50 * kUnit, 0),
                 MakeOrder(2, 10, 0, 50 * kUnit, 0),
                 MakeOrder(3, 10, 0, 0, 100 * kUnit)};
    in.legs.push_back(MakeLeg(1, 1, 3, ShadowTransportMode::Rail, 1.0, 200.0, 1.0, 0, 101, true));
    in.legs.push_back(MakeLeg(2, 2, 3, ShadowTransportMode::Rail, 1.0, 200.0, 1.0, 0, 102, true));
    const auto res = EvaluateDomesticShadowWeek(cfg, in, {});
    // Each mine gets prorated demand 50 == supply 50 -> base price £20.00 (not £27.50!).
    CHECK(res.valuation.entries.at({1, 0}).originPriceFixed == 20 * kPound);
    CHECK(res.valuation.entries.at({2, 0}).originPriceFixed == 20 * kPound);
  }

  // P2 #10: >4 ULP over-carried rejected; seaAccessFactor 0.0 blocks sea & 0.25 caps sea;
  // excessive intlExp stays conserved; BuildShadowInputFromSnapshot uses hasSeaAccess/bit63/real length.
  {
    const auto over = AllocateCarriedMilliDeterministic({{1, 100, 100.0, 100.001}});
    CHECK(over.size() == 1 && over[0].skipped && over[0].reason == "over_carried");
    const double tinyOver = 100.0 * (1.0 + 2.0 * std::numeric_limits<double>::epsilon());
    const auto ulpOk = AllocateCarriedMilliDeterministic({{1, 100, 100.0, tinyOver}});
    CHECK(ulpOk.size() == 1 && !ulpOk[0].skipped && ulpOk[0].carriedMilli == 100);

    // seaAccessFactor = 0.0 blocks sea route.
    ShadowEconomyInput blockedSea;
    blockedSea.worldEpoch = 1;
    blockedSea.hour = 168 * 1;
    blockedSea.goods = {MakeGood(0, "coal", 20)};
    auto s1 = MakeState(1, 10); s1.seaAccessFactor = 0.0; s1.stateCapacityLimit = 100.0;
    auto s2 = MakeState(2, 10); s2.seaAccessFactor = 1.0; s2.stateCapacityLimit = 100.0;
    blockedSea.states = {s1, s2};
    blockedSea.orders = {MakeOrder(1, 10, 0, 50 * kUnit, 0), MakeOrder(2, 10, 0, 0, 50 * kUnit)};
    auto seaLeg = MakeLeg(1, 1, 2, ShadowTransportMode::Coastal, 1.0, 200.0, 1.0, 0, 0, false);
    seaLeg.usesSeaGate = true;
    blockedSea.legs.push_back(seaLeg);
    CHECK(EvaluateDomesticShadowWeek(cfg, blockedSea, {}).lots.empty());

    // seaAccessFactor = 0.25 with cap 80 -> caps sea throughput at 20.
    blockedSea.states[0].seaAccessFactor = 0.25;
    blockedSea.states[0].stateCapacityLimit = 80.0;
    const auto seaCapRes = EvaluateDomesticShadowWeek(cfg, blockedSea, {});
    CHECK(seaCapRes.lots.size() == 1 && seaCapRes.lots[0].carriedMilli == 20 * kUnit);

    // Excessive intlExp stays conserved with diagnostic.
    ShadowEconomyInput overExp;
    overExp.worldEpoch = 1;
    overExp.hour = 168 * 1;
    overExp.goods = {MakeGood(0, "coal", 20)};
    overExp.states = {MakeState(1, 10), MakeState(2, 20)};
    overExp.orders = {MakeOrder(1, 10, 0, 10 * kUnit, 0)};
    overExp.statePairs.push_back({1, 2, {{0, 5000000}}, std::nullopt}); // 50 > 10 available!
    const auto expRes = EvaluateDomesticShadowWeek(cfg, overExp, {});
    CHECK(expRes.marketConservationErrorMilli == 0);
    bool sawExpDiag = false;
    for (const auto& d : expRes.diagnostics) {
      if (d == "intl_export_exceeded_available") sawExpDiag = true;
    }
    CHECK(sawExpDiag);

    // BuildShadowInputFromSnapshot: hasSeaAccess, real spline length, bit-63 lane edgeId.
    EconomySnapshot snap;
    snap.world = 7;
    snap.goods = {MakeGood(0, "coal", 20)};
    auto trade = std::make_shared<NativeWorldTradeSnapshot>();
    trade->states = {{1, UINT32_MAX, 10}, {2, UINT32_MAX, 10}};
    NativeStateCapacitySnapshot c1; c1.state = 1; c1.hasSeaAccess = true; c1.seaAccessFactorFixed = 0;
    c1.grossInfrastructureFixed = 2500000;
    NativeStateCapacitySnapshot c2; c2.state = 2; c2.hasSeaAccess = false; c2.seaAccessFactorFixed = 0;
    trade->stateCapacities = {c1, c2};
    auto geom = std::make_shared<NativeSplineNetwork>();
    geom->width = 100; geom->height = 100;
    geom->points[1] = {0.0f, 0.0f};
    geom->points[2] = {3.0f, 4.0f}; // distance == 5.0
    geom->strips[100] = {1, 2};
    geom->connections[200] = {100};
    trade->geometry = geom;
    auto dom = std::make_shared<NativeDomesticSources>();
    NativeLandConnection lc; lc.id = 9; lc.source = 1; lc.destination = 2; lc.type = 4; lc.spline = 200;
    dom->land.push_back(lc);
    NativeShippingLane lane; lane.id = 0x10000005u; lane.kind = 0; lane.fromState = 1; lane.toState = 2;
    lane.travelDistanceFixed = 1234500;
    lane.provinces = {{1, 2}};
    dom->shipping.lanes.push_back(lane);
    lane.id++;
    lane.provinces.clear();
    dom->shipping.lanes.push_back(lane);
    trade->domestic = dom;
    snap.nativeTrade = trade;
    std::string err;
    const auto adapted = BuildShadowInputFromSnapshot(snap, 168, &err);
    CHECK(adapted.has_value());
    CHECK(adapted->states[0].seaAccessFactor.has_value() && *adapted->states[0].seaAccessFactor == 0.0);
    CHECK(!adapted->states[1].seaAccessFactor.has_value());
    CHECK(adapted->states[0].stateCapacityLimit == 100.0);
    CHECK(adapted->states[1].stateCapacityLimit == 0.0);
    CHECK(adapted->legs.size() == 2);
    CHECK(std::abs(adapted->legs[0].distance - 5.0) < 1e-12);
    CHECK(adapted->legs[1].edgeId == ((uint64_t(1) << 63) | uint64_t(0x10000005u)));
  }
}

} // namespace

int main() {
  TestGoodsProfileAndConfig();
  TestCoalRailSteelExampleAndExpansion();
  TestMultiSourceLandedCostOrdering();
  TestBudgetExceptionsAndCounterexample();
  TestPartialDeliveryAndDeterministicRounding();
  TestFivePeriodInventoryAndOutputCap();
  TestMixedInternationalPairSubtractionAndRemainders();
  TestPerishableTransitAndStorageConservation();
  TestMapiInvarianceAndSpeedDeterminism();
  TestLocalOnlyAndFixedPriceExcluded();
  TestShipmentAndReceiptRegressions();
  TestReviewFixesRegressions();
  std::puts("PASS: R308 domestic shadow economy (all proposal examples, invariants, MAPI invariance, speed determinism, review regressions)");
  return 0;
}

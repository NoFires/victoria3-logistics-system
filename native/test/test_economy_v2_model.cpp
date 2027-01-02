// Standalone offline unit tests for native/src/economy_v2_model.h (Bucket A, pure C++20).
// Covers all 14 mandatory test categories: conservation, double-entry finance, permutation
// invariance, bounded water-fill continuity, multi-threaded BSP bit-exactness, anti-split
// rounding, C_cart_floor + road dynamic floor, three-tier coupling + unverified sea isolation,
// MAPI orthogonality + outputCap dedup, multi-good Cap_outbound_reachable, 52-week cobweb
// damping, Zone C Mode B warehouse handshake, extreme Qing/overflow/blockade/war stress,
// and 520-week stability + 200-state x 20-good benchmark.

#include "../src/economy_v2_model.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace v3::econ_v2;
using namespace v3::econ_v2_detail;

namespace {

int g_failures = 0;

void Expect(bool cond, const char* expr, int line) {
  if (!cond) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [line %d]: %s\n", line, expr);
  }
}

#define EXPECT(cond) Expect((cond), #cond, __LINE__)

EconomyV2GoodDef MakeGood(const char* key, int64_t basePriceFixed, StrategicTier tier,
                          int64_t weightMilli = 1000, int64_t volumeMilli = 1000,
                          int64_t storageLoss = 0, int64_t transitLoss = 0) {
  EconomyV2GoodDef g;
  g.goodKey = key;
  g.basePriceFixed = basePriceFixed;
  g.strategicTier = tier;
  g.weightMilli = weightMilli;
  g.volumeMilli = volumeMilli;
  g.storageLossRateFixed = storageLoss;
  g.transitLossRateFixed = transitLoss;
  return g;
}

EconomyV2StateInput MakeState(uint32_t id, uint32_t marketId, int64_t grossInfra, int64_t railInfra,
                              int64_t usageInfra, int64_t railSupply,
                              std::optional<int64_t> seaAccess = std::nullopt,
                              uint32_t railOp = 100, uint32_t portOp = 200) {
  EconomyV2StateInput s;
  s.stateId = id;
  s.marketId = marketId;
  s.grossInfraMilli = grossInfra;
  s.railInfraMilli = railInfra;
  s.infraUsageMilli = usageInfra;
  s.railTransSupplyMilli = railSupply;
  s.seaAccessFixed = seaAccess;
  s.railOperatorBuildingHandle = railOp;
  s.portOperatorBuildingHandle = portOp;
  return s;
}

const EconomyV2StateMetrics* FindStateMetric(const EconomyV2WeekResult& r, uint32_t stateId) {
  for (const auto& m : r.stateMetrics) {
    if (m.stateId == stateId) return &m;
  }
  return nullptr;
}

const EconomyV2StateGoodMetrics* FindSGMetric(const EconomyV2WeekResult& r, uint32_t stateId,
                                              std::string_view goodKey) {
  for (const auto& m : r.stateGoodMetrics) {
    if (m.stateId == stateId && m.goodKey == goodKey) return &m;
  }
  return nullptr;
}

const WarehouseWeekCommit* FindWhCommit(const EconomyV2WeekResult& r, uint32_t stateId,
                                        std::string_view goodKey) {
  for (const auto& c : r.warehouseCommits) {
    if (c.stateId == stateId && c.goodKey == goodKey) return &c;
  }
  return nullptr;
}

// ---- Test 1: Mass conservation including 1e5 international remainders [0,99] & transit loss ----
void Test1_MassConservationAnd1e5Remainders() {
  EconomyV2Config cfg;
  EconomyV2State st;

  const std::array<int64_t, 3> intl1e5Seq = {37, 45, 88}; // sum = 170 -> 1 milli + rem 70
  int64_t totalConvertedImportMilli = 0;

  for (uint64_t w = 1; w <= 6; ++w) {
    EconomyV2WeekInput in;
    in.weekIndex = w;
    in.goods.push_back(MakeGood("grain", 2000000, StrategicTier::Staple, 1000, 1000, 0, 5000)); // 5% transit loss
    in.goods.push_back(MakeGood("services", 3000000, StrategicTier::General));
    in.goods.back().localOnly = true; // must be ignored cleanly
    in.states.push_back(MakeState(10, 1, 200000, 50000, 50000, 50000, 100000, 101, 201));
    in.states.push_back(MakeState(20, 1, 200000, 50000, 50000, 50000, 100000, 102, 202));
    in.edges.push_back(EconomyV2EdgeInput{1, 10, 20, TransportMode::Rail, 100000, 200000, 2, 101, true, false});
    in.flows.push_back(EconomyV2StateGoodFlowInput{10, "grain", 80000, 20000, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{20, "grain", 10000, 60000, std::nullopt, std::nullopt, std::nullopt});
    if (w <= 3) {
      in.intlPairs.push_back(EconomyV2IntlPair1e5{100 + w, 1, 0, 20, "grain", intl1e5Seq[w - 1], true});
    }

    const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
    EXPECT(res.status == EconomyV2Status::Ok);
    EXPECT(res.conservationErrorMilli == 0);
    EXPECT(res.moneyBalanceErrorFixed == 0);
    totalConvertedImportMilli += res.totalIntlInEffMilli;
  }

  EXPECT(totalConvertedImportMilli == 1);
  const auto itRem = st.pairRemainders.find(StateGoodKey{20, "grain"});
  EXPECT(itRem != st.pairRemainders.end() && itRem->second.importRem1e5 == 70);
  EXPECT(st.inTransitLots.empty() || st.inTransitLots[0].remainingQuantityMilli > 0);
}

// ---- Test 2: Double-entry financial accounting (attributed + unattributed == 0 error) ----
void Test2_DoubleEntryFinancialAccounting() {
  EconomyV2Config cfg;
  EconomyV2State st;
  EconomyV2WeekInput in;
  in.weekIndex = 1;
  in.goods.push_back(MakeGood("iron", 4000000, StrategicTier::Industrial, 1500, 1000));
  in.states.push_back(MakeState(1, 1, 200000, 80000, 40000, 40000, std::nullopt, 401, 0));
  in.states.push_back(MakeState(2, 1, 200000, 80000, 40000, 40000, std::nullopt, 402, 0));
  in.states.push_back(MakeState(3, 1, 200000, 0, 40000, 0, std::nullopt, 0, 0));
  in.states.push_back(MakeState(4, 1, 60000, 0, 60000, 0, std::nullopt, 0, 0)); // C_total==0 -> EmergencyCart
  in.edges.push_back(EconomyV2EdgeInput{10, 1, 2, TransportMode::Rail, 120000, 100000, 1, 401, true, false});
  in.edges.push_back(EconomyV2EdgeInput{11, 2, 3, TransportMode::Road, 80000, 100000, 1, 0, true, false});
  in.edges.push_back(EconomyV2EdgeInput{12, 1, 4, TransportMode::Road, 90000, 100000, 1, 0, true, false});
  in.flows.push_back(EconomyV2StateGoodFlowInput{1, "iron", 120000, 10000, std::nullopt, std::nullopt, std::nullopt});
  in.flows.push_back(EconomyV2StateGoodFlowInput{2, "iron", 0, 30000, std::nullopt, std::nullopt, std::nullopt});
  in.flows.push_back(EconomyV2StateGoodFlowInput{3, "iron", 0, 20000, std::nullopt, std::nullopt, std::nullopt});
  in.flows.push_back(EconomyV2StateGoodFlowInput{4, "iron", 0, 10000, std::nullopt, std::nullopt, std::nullopt});

  const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
  EXPECT(res.status == EconomyV2Status::Ok);
  EXPECT(res.conservationErrorMilli == 0);
  EXPECT(res.moneyBalanceErrorFixed == 0);
  EXPECT(res.attributedCarrierRevenueFixed > 0);
  EXPECT(res.unattributedCarrierFeeFixed > 0);
  EXPECT((res.totalBuyerPaidFixed - res.totalSellerReceivedFixed) == res.totalLegFeesFixed);
  EXPECT((res.totalBuyerFeeFixed + res.totalSellerFeeFixed) == res.totalLegFeesFixed);
  EXPECT((res.attributedCarrierRevenueFixed + res.unattributedCarrierFeeFixed) == res.totalLegFeesFixed);

  for (const auto& lot : res.committedShipments) {
    int64_t sumLeg = 0;
    for (const auto& lg : lot.legs) sumLeg += lg.TotalFeeFixed();
    EXPECT((lot.buyerPaidFixed - lot.sellerReceivedFixed) == sumLeg);
    EXPECT((lot.buyerFeeFixed + lot.sellerFeeFixed) == sumLeg);
    EXPECT((lot.attributedCarrierFeeFixed + lot.unattributedCarrierFeeFixed) == sumLeg);
    if (lot.usedEmergencyCart) {
      EXPECT(lot.attributedCarrierFeeFixed == 0);
      EXPECT(lot.unattributedCarrierFeeFixed == sumLeg);
    }
  }
}

// ---- Test 3: Permutation invariance & elimination of state-ID favoritism ----
void Test3_PermutationInvarianceAndSymmetry() {
  EconomyV2Config cfg;

  auto buildScenario = []() {
    EconomyV2WeekInput in;
    in.weekIndex = 1;
    in.goods.push_back(MakeGood("coal", 3000000, StrategicTier::Industrial, 1400, 1200));
    in.goods.push_back(MakeGood("grain", 2000000, StrategicTier::Staple, 1000, 1000));
    in.goods.push_back(MakeGood("steel", 5000000, StrategicTier::Military, 1600, 1000));

    // Symmetric bottleneck: state 50 supplies two identical consumers 10 and 999.
    in.states.push_back(MakeState(50, 1, 200000, 60000, 40000, 30000, 100000, 501, 601));
    in.states.push_back(MakeState(10, 1, 200000, 60000, 40000, 30000, 100000, 502, 602));
    in.states.push_back(MakeState(999, 1, 200000, 60000, 40000, 30000, 100000, 503, 603));
    in.states.push_back(MakeState(200, 2, 150000, 40000, 40000, 20000, std::nullopt, 504, 0));
    in.states.push_back(MakeState(300, 2, 150000, 40000, 40000, 20000, std::nullopt, 505, 0));

    in.edges.push_back(EconomyV2EdgeInput{1, 50, 10, TransportMode::Rail, 100000, 50000, 1, 501, true, false});
    in.edges.push_back(EconomyV2EdgeInput{2, 50, 999, TransportMode::Rail, 100000, 50000, 1, 501, true, false});
    in.edges.push_back(EconomyV2EdgeInput{3, 10, 999, TransportMode::Road, 150000, 40000, 1, 0, true, false});
    in.edges.push_back(EconomyV2EdgeInput{4, 200, 300, TransportMode::Rail, 100000, 60000, 1, 504, true, false});

    in.flows.push_back(EconomyV2StateGoodFlowInput{50, "coal", 40000, 0, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{10, "coal", 0, 35000, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{999, "coal", 0, 35000, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{50, "grain", 30000, 0, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{10, "grain", 0, 20000, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{999, "grain", 0, 20000, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{200, "steel", 30000, 5000, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{300, "steel", 0, 25000, std::nullopt, std::nullopt, std::nullopt});
    return in;
  };

  EconomyV2State refState;
  const auto refIn = buildScenario();
  const auto refRes = EconomyV2Solver::StepWeek(cfg, refIn, refState);
  EXPECT(refRes.status == EconomyV2Status::Ok);
  EXPECT(refRes.conservationErrorMilli == 0);
  EXPECT(refRes.moneyBalanceErrorFixed == 0);

  // Symmetric states 10 and 999 must receive identical coal & grain allocations (zero ID favoritism).
  const auto* m10Coal = FindSGMetric(refRes, 10, "coal");
  const auto* m999Coal = FindSGMetric(refRes, 999, "coal");
  EXPECT(m10Coal != nullptr && m999Coal != nullptr);
  EXPECT(m10Coal->deliveredViaTransportMilli == m999Coal->deliveredViaTransportMilli);
  EXPECT(m10Coal->deliveredViaTransportMilli == 20000); // exact 50/50 split of 40000 supply!

  // 5 random permutations of all input vectors must produce bit-identical planDigest & state.
  std::mt19937 rng(0x5EED1234U);
  for (int perm = 0; perm < 5; ++perm) {
    auto in = buildScenario();
    if (perm == 0) {
      std::reverse(in.goods.begin(), in.goods.end());
      std::reverse(in.states.begin(), in.states.end());
      std::reverse(in.edges.begin(), in.edges.end());
      std::reverse(in.flows.begin(), in.flows.end());
    } else {
      std::shuffle(in.goods.begin(), in.goods.end(), rng);
      std::shuffle(in.states.begin(), in.states.end(), rng);
      std::shuffle(in.edges.begin(), in.edges.end(), rng);
      std::shuffle(in.flows.begin(), in.flows.end(), rng);
    }
    EconomyV2State st;
    const auto r = EconomyV2Solver::StepWeek(cfg, in, st);
    EXPECT(r.status == EconomyV2Status::Ok);
    EXPECT(r.planDigest == refRes.planDigest);
    EXPECT(r.committedShipments == refRes.committedShipments);
    EXPECT(st == refState);
  }
}

// ---- Test 4: Bounded marginal value (island luxury vs staple) + 1e-5 perturbation continuity ----
void Test4_BoundedMarginalValueAndContinuousWaterFill() {
  EconomyV2Config cfg;

  // 4a: Island with no land alternative, scarce sea capacity: luxury must NOT starve staple grain.
  {
    EconomyV2State st;
    EconomyV2WeekInput in;
    in.weekIndex = 1;
    in.goods.push_back(MakeGood("grain", 2000000, StrategicTier::Staple, 1000, 1000));
    in.goods.push_back(MakeGood("luxury_clothes", 6000000, StrategicTier::Luxury, 1000, 1000));
    // Mainland port (1) -> Island port (2) with C_sea = 50000 milli.
    in.states.push_back(MakeState(1, 1, 100000, 0, 0, 0, 100000, 0, 201));
    in.states.push_back(MakeState(2, 1, 50000, 0, 0, 0, 100000, 0, 202));
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::VerifiedCoastal, 100000, 50000, 1, 201, true, false});
    in.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 80000, 0, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 0, 40000, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{1, "luxury_clothes", 80000, 0, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{2, "luxury_clothes", 0, 40000, std::nullopt, std::nullopt, std::nullopt});

    const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
    EXPECT(res.status == EconomyV2Status::Ok);
    const auto* grainM = FindSGMetric(res, 2, "grain");
    const auto* luxM = FindSGMetric(res, 2, "luxury_clothes");
    EXPECT(grainM != nullptr && luxM != nullptr);
    // Both get strictly positive share and grain is never starved to 0 by luxury.
    EXPECT(grainM->deliveredViaTransportMilli >= 15000);
    EXPECT(luxM->deliveredViaTransportMilli >= 10000);
    EXPECT((grainM->deliveredViaTransportMilli + luxM->deliveredViaTransportMilli) <= 50000);
  }

  // 4b: Perturbing willingness-to-pay by +1 fixed (1e-5) yields smooth continuous change (no cliff).
  {
    auto runPerturbed = [&](int64_t deltaFixed) {
      EconomyV2State st;
      EconomyV2WeekInput in;
      in.weekIndex = 1;
      in.goods.push_back(MakeGood("coal", 3000000, StrategicTier::Industrial, 1000, 1000));
      in.states.push_back(MakeState(1, 1, 200000, 0, 0, 0, std::nullopt, 101, 0));
      in.states.push_back(MakeState(2, 1, 200000, 0, 0, 0, std::nullopt, 102, 0));
      in.states.push_back(MakeState(3, 1, 200000, 0, 0, 0, std::nullopt, 103, 0));
      in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 100000, 100000, 1, 101, true, false});
      in.edges.push_back(EconomyV2EdgeInput{2, 1, 3, TransportMode::Rail, 100000, 100000, 1, 101, true, false});
      in.flows.push_back(EconomyV2StateGoodFlowInput{1, "coal", 40000, 0, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{2, "coal", 0, 35000, std::nullopt, std::nullopt, 7500000 + deltaFixed});
      in.flows.push_back(EconomyV2StateGoodFlowInput{3, "coal", 0, 35000, std::nullopt, std::nullopt, 7500000});
      return EconomyV2Solver::StepWeek(cfg, in, st);
    };

    const auto r0 = runPerturbed(0);
    const auto r1 = runPerturbed(1); // +1e-5 GBP perturbation
    EXPECT(r0.status == EconomyV2Status::Ok && r1.status == EconomyV2Status::Ok);
    const int64_t q2Base = FindSGMetric(r0, 2, "coal")->deliveredViaTransportMilli;
    const int64_t q2Pert = FindSGMetric(r1, 2, "coal")->deliveredViaTransportMilli;
    const int64_t q3Pert = FindSGMetric(r1, 3, "coal")->deliveredViaTransportMilli;
    EXPECT(q2Base == 20000);
    EXPECT(std::abs(q2Pert - q2Base) <= 50); // continuous, no 100%->0% cliff
    EXPECT(q3Pert >= 19950);
  }
}

// ---- Test 5: True std::thread 4-way parallel BSP vs single-thread bit-exactness ----
void Test5_MultiThreadedBspBitExactness() {
  EconomyV2Config cfg;
  auto makeWeek = [](uint64_t w) {
    EconomyV2WeekInput in;
    in.weekIndex = w;
    in.goods.push_back(MakeGood("grain", 2000000, StrategicTier::Staple, 1000, 1000, 0, 2000));
    in.goods.push_back(MakeGood("coal", 3000000, StrategicTier::Industrial, 1300, 1100));
    in.goods.push_back(MakeGood("steel", 5000000, StrategicTier::Military, 1500, 1000));
    in.goods.push_back(MakeGood("clothes", 3500000, StrategicTier::General, 800, 1000));

    for (uint32_t m = 1; m <= 4; ++m) {
      for (uint32_t k = 0; k < 4; ++k) {
        const uint32_t sid = m * 100 + k + 1;
        in.states.push_back(MakeState(sid, m, 180000, 40000, 30000, 25000, 80000, sid + 1000, sid + 2000));
        for (size_t g = 0; g < in.goods.size(); ++g) {
          const int64_t prod = ((k + g + w) % 2 == 0) ? 50000 : 8000;
          const int64_t dem = ((k + g + w) % 2 == 1) ? 45000 : 12000;
          in.flows.push_back(EconomyV2StateGoodFlowInput{sid, in.goods[g].goodKey, prod, dem,
                                                         std::nullopt, std::nullopt, std::nullopt});
        }
      }
      for (uint32_t k = 0; k < 3; ++k) {
        const uint32_t u = m * 100 + k + 1;
        const uint32_t v = m * 100 + k + 2;
        in.edges.push_back(EconomyV2EdgeInput{static_cast<uint64_t>(m * 100 + k), u, v, TransportMode::Rail,
                                              100000, 60000, 1, u + 1000, true, false});
        in.edges.push_back(EconomyV2EdgeInput{static_cast<uint64_t>(m * 100 + 50 + k), u, v, TransportMode::Road,
                                              110000, 40000, 1, 0, true, false});
      }
    }
    return in;
  };

  ParallelForFn fourThreadExec = [](size_t count, const std::function<void(size_t)>& body) {
    if (count == 0) return;
    std::atomic<size_t> next{0};
    const size_t numThreads = (std::min)(size_t{4}, count);
    std::vector<std::thread> workers;
    workers.reserve(numThreads);
    for (size_t t = 0; t < numThreads; ++t) {
      workers.emplace_back([&]() {
        for (;;) {
          const size_t idx = next.fetch_add(1, std::memory_order_relaxed);
          if (idx >= count) break;
          body(idx);
        }
      });
    }
    for (auto& th : workers) th.join();
  };

  EconomyV2State seqState;
  EconomyV2State parState;
  for (uint64_t w = 1; w <= 5; ++w) {
    const auto in = makeWeek(w);
    const auto rSeq = EconomyV2Solver::StepWeek(cfg, in, seqState, nullptr);
    const auto rPar = EconomyV2Solver::StepWeek(cfg, in, parState, fourThreadExec);
    EXPECT(rSeq.status == EconomyV2Status::Ok && rPar.status == EconomyV2Status::Ok);
    EXPECT(rSeq.planDigest == rPar.planDigest);
    EXPECT(rSeq.committedShipments == rPar.committedShipments);
    EXPECT(rSeq.conservationErrorMilli == 0 && rPar.conservationErrorMilli == 0);
    EXPECT(rSeq.moneyBalanceErrorFixed == 0 && rPar.moneyBalanceErrorFixed == 0);
  }
  EXPECT(seqState == parState);
}

// ---- Test 6: Anti-split rounding arbitrage (ceil >= 1) + min lot dust guard ----
void Test6_AntiSplitRoundingAndMinLotThreshold() {
  EconomyV2Config cfg;

  // 6a: Compare 1 lot of 1000 milli vs 100 lots of 10 milli (total fee must not drop on splitting).
  {
    auto runSingleQty = [&](int64_t qty) {
      EconomyV2State st;
      EconomyV2WeekInput in;
      in.weekIndex = 1;
      in.goods.push_back(MakeGood("grain", 2000000, StrategicTier::Staple, 1000, 1000));
      in.states.push_back(MakeState(1, 1, 100000, 0, 0, 0, std::nullopt, 101, 0));
      in.states.push_back(MakeState(2, 1, 100000, 0, 0, 0, std::nullopt, 102, 0));
      in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 7300, 100000, 0, 101, true, false});
      in.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", qty, 0, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 0, qty, std::nullopt, std::nullopt, std::nullopt});
      return EconomyV2Solver::StepWeek(cfg, in, st);
    };

    const auto bigLot = runSingleQty(1000);
    const auto smallLot = runSingleQty(10);
    EXPECT(bigLot.status == EconomyV2Status::Ok && smallLot.status == EconomyV2Status::Ok);
    EXPECT(bigLot.totalLegFeesFixed > 0 && smallLot.totalLegFeesFixed > 0);
    EXPECT(smallLot.totalLegFeesFixed * 100 >= bigLot.totalLegFeesFixed);
  }

  // 6b: Dust quantity (< kMinLotQuantityMilli = 10) produces 0 churn lots and 0 conservation error.
  {
    EconomyV2State st;
    EconomyV2WeekInput in;
    in.weekIndex = 1;
    in.goods.push_back(MakeGood("grain", 2000000, StrategicTier::Staple));
    in.states.push_back(MakeState(1, 1, 100000, 0, 0, 0));
    in.states.push_back(MakeState(2, 1, 100000, 0, 0, 0));
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 100000, 100000, 1, 101, true, false});
    in.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 7, 0, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 0, 7, std::nullopt, std::nullopt, std::nullopt});
    const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
    EXPECT(res.status == EconomyV2Status::Ok);
    EXPECT(res.committedShipments.empty());
    EXPECT(res.conservationErrorMilli == 0);
    EXPECT(res.totalUnsoldSurplusMilli == 7);
    EXPECT(FindSGMetric(res, 2, "grain")->unmetDemandMilli == 7);
  }
}

// ---- Test 7: 0-rail full-infra inland C_cart_floor breakout + +75% rail spike road floor ----
void Test7_CartFloorAndDynamicRoadFloor() {
  // 7a: 0-rail full-infra inland state escapes deadlock via high-cost C_cart_floor.
  {
    EconomyV2Config cfg;
    EconomyV2State st;
    EconomyV2WeekInput in;
    in.weekIndex = 1;
    in.goods.push_back(MakeGood("iron", 4000000, StrategicTier::Industrial));
    in.states.push_back(MakeState(1, 1, 80000, 0, 80000, 0, std::nullopt, 0, 0)); // C_total == 0
    in.states.push_back(MakeState(2, 1, 80000, 0, 80000, 0, std::nullopt, 0, 0)); // C_total == 0
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Road, 100000, 100000, 1, 0, true, false});
    in.flows.push_back(EconomyV2StateGoodFlowInput{1, "iron", 50000, 0, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{2, "iron", 0, 40000, std::nullopt, std::nullopt, std::nullopt});

    const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
    EXPECT(res.status == EconomyV2Status::Ok);
    EXPECT(FindStateMetric(res, 1)->totalCapMilli == 0);
    EXPECT(FindStateMetric(res, 1)->cartFloorCapMilli == 60000); // 20000 + 0.5 * 80000
    EXPECT(res.totalEmergencyCartShippedMilli == 40000);
    EXPECT(res.attributedCarrierRevenueFixed == 0);
    EXPECT(res.unattributedCarrierFeeFixed == res.totalLegFeesFixed);
    EXPECT(res.conservationErrorMilli == 0 && res.moneyBalanceErrorFixed == 0);
  }

  // 7b: Wartime +75% rail transportation price spike keeps road strictly pricier than rail.
  {
    EconomyV2Config cfg;
    EXPECT(ParseEconomyV2ConfigKv("economy_v2_road_premium_ratio_fixed = 100000\n", cfg));
    EXPECT(cfg.roadPremiumRatioFixed == 125000); // hard floor >= 1.25x enforced

    EconomyV2Config defCfg; // default 1.60x
    int64_t railRate = 0;
    int64_t roadRate = 0;
    int64_t cartRate = 0;
    const int64_t spikedTransPrice = 5250000; // +75% over GBP 30
    EXPECT(ComputeEdgeUnitRateFixed(defCfg, TransportMode::Rail, spikedTransPrice, 100000, 100000, railRate));
    EXPECT(ComputeEdgeUnitRateFixed(defCfg, TransportMode::Road, spikedTransPrice, 100000, 100000, roadRate));
    EXPECT(ComputeEdgeUnitRateFixed(defCfg, TransportMode::EmergencyCart, spikedTransPrice, 100000, 100000, cartRate));
    EXPECT(roadRate > railRate);
    EXPECT(roadRate * 100 >= railRate * 160 - 100);
    EXPECT(cartRate >= roadRate * 2);
  }
}

// ---- Test 8: Three-tier coupling (Intl Tier 0 + VerifiedCoastal + Isolated Unverified Sea) ----
void Test8_ThreeTierCouplingAndUnverifiedSeaIsolation() {
  EconomyV2Config cfg;
  auto runWithUnverified = [&](int64_t unverifiedQty) {
    EconomyV2State st;
    EconomyV2WeekInput in;
    in.weekIndex = 1;
    in.goods.push_back(MakeGood("coal", 3000000, StrategicTier::Industrial));
    in.states.push_back(MakeState(1, 1, 100000, 0, 0, 0, 60000, 0, 201)); // C_sea = 60000
    in.states.back().merchantMarineFactorFixed = 100000;
    in.states.push_back(MakeState(2, 1, 100000, 0, 0, 0, 60000, 0, 202));
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::VerifiedCoastal, 100000, 100000, 1, 201, true, false});
    in.flows.push_back(EconomyV2StateGoodFlowInput{1, "coal", 80000, 0, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{2, "coal", 0, 50000, std::nullopt, std::nullopt, std::nullopt});
    // International Tier 0 export consumes 20000 milli of state 1's 60000 C_sea.
    in.intlPairs.push_back(EconomyV2IntlPair1e5{1, 1, 1, 0, "coal", 2000000, true});
    if (unverifiedQty > 0) {
      in.unverifiedSeaFlows.push_back(EconomyV2UnverifiedSeaFlowInput{1, 1, 2, "coal", unverifiedQty});
    }
    return EconomyV2Solver::StepWeek(cfg, in, st);
  };

  const auto r0 = runWithUnverified(0);
  const auto r50 = runWithUnverified(50000);
  EXPECT(r0.status == EconomyV2Status::Ok && r50.status == EconomyV2Status::Ok);
  EXPECT(r0.totalIntlOutEffMilli == 20000);
  EXPECT(FindStateMetric(r0, 1)->intlCapUsedMilli == 20000);
  // Remaining C_sea on state 1 is 40000 -> VerifiedCoastal ships exactly 40000.
  EXPECT(FindSGMetric(r0, 2, "coal")->deliveredViaTransportMilli == 40000);
  EXPECT(r0.attributedCarrierRevenueFixed == r0.totalLegFeesFixed);
  // Unverified sea flow is strictly isolated: 0 fees, 0 capacity impact, 0 dynamic C pollution.
  EXPECT(r50.unverifiedSeaEstimatedMilli == 50000);
  EXPECT(r50.committedShipments == r0.committedShipments);
  EXPECT(r50.totalLegFeesFixed == r0.totalLegFeesFixed);
  EXPECT(r50.updatedBuyerShareFixed == r0.updatedBuyerShareFixed);
  EXPECT(r50.conservationErrorMilli == 0 && r50.moneyBalanceErrorFixed == 0);
}

// ---- Test 9: MAPI 0%-100% orthogonality + deduplicated outputCap = min(vanilla, avail) ----
void Test9_MapiOrthogonalityAndOutputCapDedup() {
  EconomyV2Config cfg;
  auto runMapi = [&](int64_t mapiFixed, int64_t vanillaCap) {
    EconomyV2State st;
    EconomyV2WeekInput in;
    in.weekIndex = 1;
    in.goods.push_back(MakeGood("steel", 5000000, StrategicTier::Industrial));
    auto s1 = MakeState(1, 1, 150000, 50000, 20000, 20000, std::nullopt, 101, 0);
    auto s2 = MakeState(2, 1, 150000, 50000, 20000, 20000, std::nullopt, 102, 0);
    s1.vanillaMapiFixed = mapiFixed;
    s2.vanillaMapiFixed = mapiFixed;
    s2.vanillaOutputCapFixed = vanillaCap;
    in.states.push_back(s1);
    in.states.push_back(s2);
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 100000, 100000, 0, 101, true, false});
    in.flows.push_back(EconomyV2StateGoodFlowInput{1, "steel", 30000, 0, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{2, "steel", 30000, 100000, std::nullopt, std::nullopt, std::nullopt});
    return EconomyV2Solver::StepWeek(cfg, in, st);
  };

  const auto m0 = runMapi(0, 80000);
  const auto m50 = runMapi(50000, 80000);
  const auto m85 = runMapi(85000, 80000);
  const auto m100 = runMapi(100000, 80000);
  EXPECT(m0.planDigest == m50.planDigest);
  EXPECT(m0.planDigest == m85.planDigest);
  EXPECT(m0.planDigest == m100.planDigest);

  // State 2 uses 30000 local + 30000 transported = 60000 / 100000 -> avail = 60000.
  EXPECT(FindStateMetric(m85, 2)->effectiveSupplySecurityFixed == 60000);
  // Deduplicated cap = min(80000, 60000) == 60000 (not 0.8 * 0.6 = 48000).
  EXPECT(FindStateMetric(m85, 2)->effectiveOutputCapFixed == 60000);
  const auto tightVanilla = runMapi(85000, 45000);
  EXPECT(FindStateMetric(tightVanilla, 2)->effectiveOutputCapFixed == 45000);
}

// ---- Test 10: Multi-good shared Cap_outbound_reachable (congestion & blockaded island) ----
void Test10_MultiGoodCapOutboundReachable() {
  EconomyV2Config cfg;

  // 10a: 5 goods sharing a single 50000 milli outbound edge must split tightly without 5x inflation.
  {
    EconomyV2State st;
    EconomyV2WeekInput in;
    in.weekIndex = 1;
    const char* names[5] = {"coal", "iron", "wood", "grain", "fabric"};
    for (int i = 0; i < 5; ++i) in.goods.push_back(MakeGood(names[i], 2000000, StrategicTier::General, 1000, 1000));
    in.states.push_back(MakeState(1, 1, 200000, 0, 0, 0, std::nullopt, 101, 0));
    in.states.push_back(MakeState(2, 1, 200000, 0, 0, 0, std::nullopt, 102, 0));
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 100000, 50000, 1, 101, true, false});
    for (int i = 0; i < 5; ++i) {
      in.flows.push_back(EconomyV2StateGoodFlowInput{1, names[i], 100000, 0, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{2, names[i], 0, 100000, std::nullopt, std::nullopt, std::nullopt});
    }
    const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
    EXPECT(res.status == EconomyV2Status::Ok);
    const int64_t outPool = FindStateMetric(res, 1)->outPoolCapMilli;
    EXPECT(outPool == 50000);
    int64_t capSum = 0;
    for (int i = 0; i < 5; ++i) {
      capSum += FindSGMetric(res, 1, names[i])->capOutboundReachableMilli;
    }
    EXPECT(capSum <= outPool);
  }

  // 10b: Blockaded island (seaAccess == 0, no land edges) -> outPool == 0 -> origin price drops (no phantom spike).
  {
    EconomyV2State st;
    EconomyV2WeekInput in;
    in.weekIndex = 1;
    in.goods.push_back(MakeGood("sugar", 3000000, StrategicTier::General));
    in.states.push_back(MakeState(1, 1, 100000, 0, 0, 0, 0, 0, 201)); // 100% blockaded
    in.states.push_back(MakeState(2, 1, 100000, 0, 0, 0, 100000, 0, 202));
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::VerifiedCoastal, 100000, 100000, 1, 201, true, false});
    in.flows.push_back(EconomyV2StateGoodFlowInput{1, "sugar", 100000, 10000, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{2, "sugar", 0, 500000, std::nullopt, std::nullopt, std::nullopt});
    const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
    EXPECT(res.status == EconomyV2Status::Ok);
    EXPECT(FindStateMetric(res, 1)->outPoolCapMilli == 0);
    EXPECT(FindSGMetric(res, 1, "sugar")->capOutboundReachableMilli == 0);
    EXPECT(FindSGMetric(res, 1, "sugar")->originPriceFixed < 3000000); // depressed by trapped local surplus
  }
}

// ---- Test 11: 52-week cobweb damping with 3-week transit lag, tight budgets & +50% step shock ----
void Test11_CobwebDamping52Weeks() {
  EconomyV2Config cfg;
  EconomyV2State st;

  int64_t earlyMinP = (std::numeric_limits<int64_t>::max)();
  int64_t earlyMaxP = 0;
  int64_t lateMinP = (std::numeric_limits<int64_t>::max)();
  int64_t lateMaxP = 0;
  int64_t prevP = 0;
  int64_t lateMaxWeeklySwing = 0;

  for (uint64_t w = 1; w <= 52; ++w) {
    EconomyV2WeekInput in;
    in.weekIndex = w;
    in.goods.push_back(MakeGood("grain", 2000000, StrategicTier::Staple, 1000, 1000, 0, 1000));
    in.states.push_back(MakeState(1, 1, 200000, 50000, 20000, 30000, std::nullopt, 101, 0));
    in.states.push_back(MakeState(2, 1, 200000, 50000, 20000, 30000, std::nullopt, 102, 0));
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 150000, 80000, 3, 101, true, false});

    // +50% demand step shock at week 5 with tight buyer/seller budgets.
    const int64_t dstDemand = (w >= 5) ? 75000 : 50000;
    in.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 80000, 20000, std::nullopt, 15000000, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 10000, dstDemand, 180000000, std::nullopt, std::nullopt});

    const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
    EXPECT(res.status == EconomyV2Status::Ok);
    EXPECT(res.conservationErrorMilli == 0);
    EXPECT(res.moneyBalanceErrorFixed == 0);
    const int64_t p = FindSGMetric(res, 1, "grain")->originPriceFixed;
    if (w >= 5 && w <= 20) {
      earlyMinP = (std::min)(earlyMinP, p);
      earlyMaxP = (std::max)(earlyMaxP, p);
    }
    if (w >= 36 && w <= 52) {
      lateMinP = (std::min)(lateMinP, p);
      lateMaxP = (std::max)(lateMaxP, p);
      if (w > 36) lateMaxWeeklySwing = (std::max)(lateMaxWeeklySwing, std::abs(p - prevP));
    }
    prevP = p;
  }

  const int64_t earlySpan = earlyMaxP - earlyMinP;
  const int64_t lateSpan = lateMaxP - lateMinP;
  EXPECT(lateSpan <= earlySpan);
  EXPECT(lateMaxWeeklySwing <= 100000); // converged; no 0.25 <-> 1.75 limit cycle
}

// ---- Test 12: Zone C Mode B WarehouseWeekIntent/Commit joint conservation + transit loss 0-leak ----
void Test12_ZoneCModeBWarehouseCoupling() {
  EconomyV2Config cfg;
  EconomyV2State st;

  // Simulated warehouse stocks (Zone C side stub) across 4 weeks.
  int64_t whStock1 = 50000; // Origin state 1 warehouse (export release test)
  int64_t whStock2 = 30000; // Consumer state 2 warehouse (local release + cross-state intake test)
  int64_t whInTransitExpected2 = 0;

  // First verify dynamic C buyer share is unaffected by cross-state warehouse intake.
  int64_t shareWithoutIntake = 0;
  {
    EconomyV2State tmpSt;
    EconomyV2WeekInput in;
    in.weekIndex = 1;
    in.goods.push_back(MakeGood("grain", 2000000, StrategicTier::Staple, 1000, 1000, 0, 10000)); // 10% transit loss
    in.states.push_back(MakeState(1, 1, 200000, 0, 0, 0, std::nullopt, 101, 0));
    in.states.push_back(MakeState(2, 1, 200000, 0, 0, 0, std::nullopt, 102, 0));
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 100000, 100000, 2, 101, true, false});
    in.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 90000, 10000, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 10000, 20000, std::nullopt, std::nullopt, std::nullopt});
    const auto r = EconomyV2Solver::StepWeek(cfg, in, tmpSt);
    shareWithoutIntake = r.updatedBuyerShareFixed.at(MarketGoodKey{1, "grain"});
  }

  for (uint64_t w = 1; w <= 4; ++w) {
    const int64_t prevTotalWh = whStock1 + whStock2;
    int64_t prevEconInTransit = 0;
    for (const auto& lot : st.inTransitLots) prevEconInTransit += lot.remainingQuantityMilli;

    EconomyV2WeekInput in;
    in.weekIndex = w;
    in.goods.push_back(MakeGood("grain", 2000000, StrategicTier::Staple, 1000, 1000, 0, 10000)); // 10% transit loss
    in.states.push_back(MakeState(1, 1, 200000, 0, 0, 0, std::nullopt, 101, 0));
    in.states.push_back(MakeState(2, 1, 200000, 0, 0, 0, std::nullopt, 102, 0));
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 100000, 100000, 2, 101, true, false});

    // Week 1: State 1 surplus + State 2 cross-state warehouse intake (2-week transit with 10% loss/week).
    // Week 2: State 2 deficit satisfied strictly via local warehouse release (0 freight, 0 cash, rawTransportLA==0).
    // Week 3: Week 1 cross-state intake arrives after 2 weeks of transit loss!
    // Week 4: Origin state 1 warehouse exports to cover State 2 deficit (with real freight).
    int64_t decay1 = (w == 1) ? 500 : 0;
    int64_t decay2 = (w == 1) ? 300 : 0;
    whStock1 -= decay1;
    whStock2 -= decay2;

    if (w == 1) {
      in.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 90000, 10000, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 10000, 20000, std::nullopt, std::nullopt, std::nullopt});
      WarehouseWeekIntent i1;
      i1.stateId = 1; i1.goodKey = "grain"; i1.availStockAfterDecayMilli = whStock1; i1.decayMilli = decay1;
      i1.maxLocalSurplusIntakeMilli = 10000;
      WarehouseWeekIntent i2;
      i2.stateId = 2; i2.goodKey = "grain"; i2.availStockAfterDecayMilli = whStock2; i2.decayMilli = decay2;
      i2.maxCrossStateIntakeMilli = 20000; i2.maxIntakeLandedPriceFixed = 5000000; i2.intakeBudgetFixed = 500000000;
      in.warehouseIntents.push_back(i1);
      in.warehouseIntents.push_back(i2);
    } else if (w == 2) {
      // Block edge so only local warehouse release can cover State 2 deficit -> verifies dual LA split!
      in.edges[0].blocked = true;
      in.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 10000, 10000, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 0, 20000, std::nullopt, std::nullopt, std::nullopt});
      WarehouseWeekIntent i2;
      i2.stateId = 2; i2.goodKey = "grain"; i2.availStockAfterDecayMilli = whStock2; i2.decayMilli = decay2;
      i2.maxLocalReleaseMilli = 20000; i2.emergencyRelease = true;
      in.warehouseIntents.push_back(i2);
    } else if (w == 3) {
      in.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 10000, 10000, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 10000, 10000, std::nullopt, std::nullopt, std::nullopt});
    } else {
      // Week 4: Origin production == local demand, only State 1 warehouse export can feed State 2.
      in.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 10000, 10000, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 0, 15000, std::nullopt, std::nullopt, std::nullopt});
      WarehouseWeekIntent i1;
      i1.stateId = 1; i1.goodKey = "grain"; i1.availStockAfterDecayMilli = whStock1; i1.decayMilli = decay1;
      i1.maxExportReleaseMilli = 20000; i1.minReleasePriceFixed = 100000; i1.emergencyRelease = true;
      in.warehouseIntents.push_back(i1);
    }

    const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
    EXPECT(res.status == EconomyV2Status::Ok);
    EXPECT(res.conservationErrorMilli == 0);
    EXPECT(res.moneyBalanceErrorFixed == 0);
    EXPECT(res.warehouseInTransitErrorMilli == 0);

    const auto* c1 = FindWhCommit(res, 1, "grain");
    const auto* c2 = FindWhCommit(res, 2, "grain");
    if (c1) {
      whStock1 = whStock1 - c1->actualLocalReleaseMilli - c1->actualExportReleaseMilli +
                 c1->actualLocalSurplusIntakeMilli + c1->actualCrossStateArrivedIntakeMilli;
    }
    if (c2) {
      whStock2 = whStock2 - c2->actualLocalReleaseMilli - c2->actualExportReleaseMilli +
                 c2->actualLocalSurplusIntakeMilli + c2->actualCrossStateArrivedIntakeMilli;
      whInTransitExpected2 = whInTransitExpected2 + c2->actualCrossStateShippedIntakeMilli -
                             c2->actualCrossStateArrivedIntakeMilli - c2->actualCrossStateTransitLossMilli;
    }

    const int64_t reportedInTransit2 =
        res.inTransitInboundIntakeMilli.count(StateGoodKey{2, "grain"})
            ? res.inTransitInboundIntakeMilli.at(StateGoodKey{2, "grain"})
            : 0;
    EXPECT(reportedInTransit2 == whInTransitExpected2);

    // Joint cross-zone mass conservation:
    // delta(whStock + econInTransit) == produced + intlIn - intlOut - actualUsed - unsoldSurplus - whDecay - transitLoss.
    int64_t nextEconInTransit = 0;
    for (const auto& lot : st.inTransitLots) nextEconInTransit += lot.remainingQuantityMilli;
    const int64_t lhsDelta = (whStock1 + whStock2 + nextEconInTransit) - (prevTotalWh + prevEconInTransit);
    const int64_t rhsBalance = res.totalProducedMilli + res.totalIntlInEffMilli - res.totalIntlOutEffMilli -
                               res.totalActualUsedMilli - res.totalUnsoldSurplusMilli - (decay1 + decay2) -
                               res.totalTransitLossMilli;
    EXPECT(lhsDelta == rhsBalance);

    if (w == 1) {
      // Cross-state intake did not pollute dynamic C buyer share.
      EXPECT(res.updatedBuyerShareFixed.at(MarketGoodKey{1, "grain"}) == shareWithoutIntake);
      EXPECT(c2 != nullptr && c2->actualCrossStateShippedIntakeMilli == 20000);
      EXPECT(c2->actualCrossStateArrivedIntakeMilli == 0); // not credited before arrival
      EXPECT(reportedInTransit2 == 20000);
    } else if (w == 2) {
      // Local warehouse release: 0 freight, 0 cash, effectiveSupplySecurity == 100%, rawTransportLA == 0%!
      EXPECT(c2 != nullptr && c2->actualLocalReleaseMilli == 20000);
      EXPECT(res.totalLegFeesFixed == 0 && res.totalBuyerPaidFixed == 0);
      EXPECT(FindStateMetric(res, 2)->effectiveSupplySecurityFixed == kFixedScale);
      EXPECT(FindStateMetric(res, 2)->rawTransportLaFixed == 0);
      // In-transit loss recorded cleanly on week 2 (10% of 20000 = 2000 -> 18000 remaining).
      EXPECT(c2->actualCrossStateTransitLossMilli == 2000);
      EXPECT(reportedInTransit2 == 18000);
    } else if (w == 3) {
      // Arrival week: another 10% transit loss (1800) -> 16200 arrives, 0 in-transit remaining (0 leak!).
      EXPECT(c2 != nullptr && c2->actualCrossStateTransitLossMilli == 1800);
      EXPECT(c2->actualCrossStateArrivedIntakeMilli == 16200);
      EXPECT(c2->weightedIntakeCostFixed > 0);
      EXPECT(reportedInTransit2 == 0);
    } else if (w == 4) {
      // Origin warehouse export release goes through real freight & double-entry settlement.
      EXPECT(c1 != nullptr && c1->actualExportReleaseMilli == 15000);
      EXPECT(res.totalLegFeesFixed > 0 && res.totalBuyerPaidFixed > 0);
    }
  }
}

// ---- Test 13: Qing-scale 128-bit safety, Overflow fail-closed, full blockade & war halving ----
void Test13_ExtremeStressAndOverflowFailClosed() {
  // 13a: Portable 128-bit arithmetic direct boundary checks.
  {
    int64_t q = 0;
    EXPECT(WideMulDivFloorI64(500000000LL, 50000000LL, 1000LL, q));
    EXPECT(q == 25000000000000LL);
    EXPECT(WideMulDivFloorI64((std::numeric_limits<int64_t>::max)(), 2LL, 2LL, q));
    EXPECT(q == (std::numeric_limits<int64_t>::max)());
    EXPECT(!WideMulDivFloorI64((std::numeric_limits<int64_t>::max)(), 2LL, 1LL, q));
    EXPECT(WideMulDivFloorI64(-7, 1, 2, q) && q == -4);
    EXPECT(WideMulDivCeilI64(-7, 1, 2, q) && q == -3);
  }

  // 13b: Qing-scale 5e8 milli x 5e7 fixed price completes cleanly with 0 wrap & 0 error.
  {
    EconomyV2Config cfg;
    EconomyV2State st;
    EconomyV2WeekInput in;
    in.weekIndex = 1;
    in.goods.push_back(MakeGood("silk", 50000000LL, StrategicTier::Luxury)); // GBP 500
    in.states.push_back(MakeState(1, 1, 1000000000LL, 0, 0, 0, std::nullopt, 101, 0));
    in.states.push_back(MakeState(2, 1, 1000000000LL, 0, 0, 0, std::nullopt, 102, 0));
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 100000, 1000000000LL, 1, 101, true, false});
    in.flows.push_back(EconomyV2StateGoodFlowInput{1, "silk", 500000000LL, 0, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{2, "silk", 0, 500000000LL, std::nullopt, std::nullopt, std::nullopt});

    const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
    EXPECT(res.status == EconomyV2Status::Ok);
    EXPECT(res.conservationErrorMilli == 0);
    EXPECT(res.moneyBalanceErrorFixed == 0);
    EXPECT(res.totalBuyerPaidFixed > 10000000000000LL);
  }

  // 13c: Intentional INT64_MAX overflow triggers EconomyV2Status::Overflow fail-closed & leaves state untouched.
  {
    EconomyV2Config cfg;
    EconomyV2State st;
    st.weekIndex = 99;
    st.nextLotId = 777;
    const EconomyV2State snapshot = st;

    EconomyV2WeekInput in;
    in.weekIndex = 100;
    in.goods.push_back(MakeGood("gold_test", (std::numeric_limits<int64_t>::max)() / 4, StrategicTier::General));
    in.states.push_back(MakeState(1, 1, 1000000, 0, 0, 0, std::nullopt, 101, 0));
    in.states.push_back(MakeState(2, 1, 1000000, 0, 0, 0, std::nullopt, 102, 0));
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 100000, 1000000, 1, 101, true, false});
    in.flows.push_back(EconomyV2StateGoodFlowInput{1, "gold_test", 100000, 0, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{2, "gold_test", 0, 100000, std::nullopt, std::nullopt, std::nullopt});

    const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
    EXPECT(res.status == EconomyV2Status::Overflow);
    EXPECT(st == snapshot); // transactional rollback guarantee
  }

  // 13d: Full naval blockade reroutes to land + wartime 50% capacity halving stays conserved.
  {
    EconomyV2Config cfg;
    EconomyV2State st;
    EconomyV2WeekInput in;
    in.weekIndex = 1;
    in.goods.push_back(MakeGood("arms", 6000000, StrategicTier::Military));
    in.states.push_back(MakeState(1, 1, 100000, 40000, 20000, 10000, 0, 101, 201)); // blockaded sea + halved rail
    in.states.push_back(MakeState(2, 1, 100000, 40000, 20000, 10000, 0, 102, 202));
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::VerifiedCoastal, 100000, 100000, 1, 201, true, false});
    in.edges.push_back(EconomyV2EdgeInput{2, 1, 2, TransportMode::Rail, 150000, 30000, 1, 101, true, false});
    in.flows.push_back(EconomyV2StateGoodFlowInput{1, "arms", 80000, 0, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{2, "arms", 0, 60000, std::nullopt, std::nullopt, std::nullopt});
    WarehouseWeekIntent wh2;
    wh2.stateId = 2; wh2.goodKey = "arms"; wh2.availStockAfterDecayMilli = 25000;
    wh2.maxLocalReleaseMilli = 25000; wh2.emergencyRelease = true;
    in.warehouseIntents.push_back(wh2);

    const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
    EXPECT(res.status == EconomyV2Status::Ok);
    EXPECT(FindStateMetric(res, 1)->seaCapMilli == 0);
    EXPECT(FindWhCommit(res, 2, "arms")->actualLocalReleaseMilli == 25000);
    EXPECT(FindSGMetric(res, 2, "arms")->deliveredViaTransportMilli == 30000); // rerouted to rail
    EXPECT(res.conservationErrorMilli == 0 && res.moneyBalanceErrorFixed == 0);
  }
}

// ---- Test 14: 520-week (10-year) stability + 200 states x 20 goods millisecond benchmark ----
void Test14_TenYearStabilityAnd200x20Benchmark() {
  EconomyV2Config cfg;

  // 14a: 520 weeks (10 years) continuous evolution with seasonal modulation + intl + warehouse.
  {
    EconomyV2State st;
    int64_t whStock = 20000;
    for (uint64_t w = 1; w <= 520; ++w) {
      EconomyV2WeekInput in;
      in.weekIndex = w;
      in.goods.push_back(MakeGood("grain", 2000000, StrategicTier::Staple, 1000, 1000, 0, 1000));
      in.goods.push_back(MakeGood("coal", 3000000, StrategicTier::Industrial, 1200, 1000));
      in.states.push_back(MakeState(1, 1, 200000, 50000, 20000, 30000, 100000, 101, 201));
      in.states.push_back(MakeState(2, 1, 200000, 50000, 20000, 30000, 100000, 102, 202));
      in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 100000, 120000, 1, 101, true, false});
      const int64_t wave = ((w / 13) % 2 == 0) ? 10000 : -10000;
      in.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 80000 + wave, 20000, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 15000, 65000, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{1, "coal", 60000, 10000, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{2, "coal", 10000, 50000, std::nullopt, std::nullopt, std::nullopt});
      in.intlPairs.push_back(EconomyV2IntlPair1e5{1, 1, 0, 2, "grain", 55, true});

      WarehouseWeekIntent wi;
      wi.stateId = 2; wi.goodKey = "grain"; wi.availStockAfterDecayMilli = whStock;
      wi.maxLocalReleaseMilli = 5000; wi.maxCrossStateIntakeMilli = 5000;
      wi.maxIntakeLandedPriceFixed = 4000000; wi.intakeBudgetFixed = 50000000;
      in.warehouseIntents.push_back(wi);

      const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
      EXPECT(res.status == EconomyV2Status::Ok);
      EXPECT(res.conservationErrorMilli == 0);
      EXPECT(res.moneyBalanceErrorFixed == 0);
      EXPECT(res.warehouseInTransitErrorMilli == 0);
      const auto* c2 = FindWhCommit(res, 2, "grain");
      if (c2) {
        whStock = whStock - c2->actualLocalReleaseMilli + c2->actualCrossStateArrivedIntakeMilli;
      }
      const int64_t gp = FindSGMetric(res, 1, "grain")->originPriceFixed;
      EXPECT(gp >= 500000 && gp <= 3500000);
    }
  }

  // 14b: 200 states x 20 goods benchmark + repeatability digest check.
  {
    EconomyV2WeekInput in;
    in.weekIndex = 1;
    for (int g = 0; g < 20; ++g) {
      in.goods.push_back(MakeGood(("good_" + std::to_string(g)).c_str(),
                                  2000000 + g * 100000,
                                  static_cast<StrategicTier>(g % 5),
                                  900 + (g % 4) * 200,
                                  1000));
    }
    // 4 markets x 50 states = 200 states, sparse rail + road network.
    uint64_t nextEid = 1;
    for (uint32_t m = 1; m <= 4; ++m) {
      for (uint32_t k = 0; k < 50; ++k) {
        const uint32_t sid = m * 1000 + k + 1;
        in.states.push_back(MakeState(sid, m, 250000, 80000, 50000, 60000,
                                      (k % 5 == 0) ? std::optional<int64_t>(80000) : std::nullopt,
                                      sid + 10000, sid + 20000));
        for (int g = 0; g < 20; ++g) {
          const bool producer = ((k + static_cast<uint32_t>(g)) % 3 == 0);
          in.flows.push_back(EconomyV2StateGoodFlowInput{
              sid, in.goods[static_cast<size_t>(g)].goodKey,
              producer ? 35000 : 5000,
              producer ? 10000 : 18000,
              std::nullopt, std::nullopt, std::nullopt});
        }
        if (k > 0) {
          in.edges.push_back(EconomyV2EdgeInput{nextEid++, sid - 1, sid, TransportMode::Rail,
                                                100000, 120000, 1, sid + 10000, true, false});
        }
        if (k >= 5) {
          in.edges.push_back(EconomyV2EdgeInput{nextEid++, sid - 5, sid, TransportMode::Road,
                                                140000, 80000, 1, 0, true, false});
        }
      }
    }

    EconomyV2State st1;
    EconomyV2State st2;
    const auto t0 = std::chrono::steady_clock::now();
    const auto r1 = EconomyV2Solver::StepWeek(cfg, in, st1);
    const auto t1 = std::chrono::steady_clock::now();
    const auto r2 = EconomyV2Solver::StepWeek(cfg, in, st2);
    const double elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

    EXPECT(r1.status == EconomyV2Status::Ok && r2.status == EconomyV2Status::Ok);
    EXPECT(r1.conservationErrorMilli == 0 && r1.moneyBalanceErrorFixed == 0);
    EXPECT(r1.planDigest == r2.planDigest);
    EXPECT(st1 == st2);
    std::printf("[bench] 200 states x 20 goods single-thread StepWeek: %.2f ms (shipments=%zu, rounds=%u, digest=0x%016llx)\n",
                elapsedMs, r1.committedShipments.size(), r1.bspRoundsExecuted,
                static_cast<unsigned long long>(r1.planDigest));
  }
}

// ---- Test 15: Gate-2 audit regression guards (P1-1, P1-2, P1-3, emergencyStrategicIntake 15% cap) ----
void Test15_Gate2AuditRegressions() {
  // 15a (P1-1): Warehouse export blocked by minReleasePriceFixed must not depress dynamic C buyer share.
  {
    EconomyV2Config cfg;
    auto buildScenario = [](bool addWh, int64_t minRelPrice) {
      EconomyV2WeekInput in;
      in.weekIndex = 1;
      in.goods.push_back(MakeGood("grain", 2000000, StrategicTier::Staple));
      in.states.push_back(MakeState(1, 1, 300000, 0, 0, 0, std::nullopt, 101, 0));
      in.states.push_back(MakeState(2, 1, 300000, 0, 0, 0, std::nullopt, 102, 0));
      in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 100000, 200000, 1, 101, true, false});
      in.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 50000, 10000, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 0, 40000, std::nullopt, std::nullopt, std::nullopt});
      if (addWh) {
        WarehouseWeekIntent wi;
        wi.stateId = 1;
        wi.goodKey = "grain";
        wi.availStockAfterDecayMilli = 120000;
        wi.maxExportReleaseMilli = 120000;
        wi.minReleasePriceFixed = minRelPrice;
        wi.emergencyRelease = false;
        in.warehouseIntents.push_back(wi);
      }
      return in;
    };

    EconomyV2State stNoWh;
    const auto rNoWh = EconomyV2Solver::StepWeek(cfg, buildScenario(false, 0), stNoWh);
    EconomyV2State stBlockedWh;
    const auto rBlockedWh = EconomyV2Solver::StepWeek(cfg, buildScenario(true, 10000000), stBlockedWh);
    EconomyV2State stAllowedWh;
    const auto rAllowedWh = EconomyV2Solver::StepWeek(cfg, buildScenario(true, 100000), stAllowedWh);

    EXPECT(rNoWh.status == EconomyV2Status::Ok);
    EXPECT(rBlockedWh.status == EconomyV2Status::Ok);
    EXPECT(rAllowedWh.status == EconomyV2Status::Ok);

    const MarketGoodKey mk{1, "grain"};
    const int64_t shareNoWh = rNoWh.updatedBuyerShareFixed.at(mk);
    const int64_t shareBlocked = rBlockedWh.updatedBuyerShareFixed.at(mk);
    const int64_t shareAllowed = rAllowedWh.updatedBuyerShareFixed.at(mk);
    EXPECT(shareBlocked == shareNoWh);
    EXPECT(shareAllowed < shareNoWh);
    const auto* cBlocked = FindWhCommit(rBlockedWh, 1, "grain");
    EXPECT(cBlocked != nullptr && cBlocked->actualExportReleaseMilli == 0);
  }

  // 15b (P1-2): Local surplus intake obeys maxIntakeLandedPriceFixed deadband and intakeBudgetFixed cap.
  {
    EconomyV2Config cfg;
    // High-price deadband rejection: origin price rises above base price due to external demand while
    // limited edge cap leaves local surplus on the table.
    {
      EconomyV2State st;
      EconomyV2WeekInput in;
      in.weekIndex = 1;
      in.goods.push_back(MakeGood("grain", 2000000, StrategicTier::Staple));
      in.states.push_back(MakeState(1, 1, 100000, 0, 0, 0, std::nullopt, 101, 0));
      in.states.push_back(MakeState(2, 1, 100000, 0, 0, 0, std::nullopt, 102, 0));
      in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 100000, 5000, 1, 101, true, false});
      in.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 40000, 30000, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 0, 50000, std::nullopt, std::nullopt, std::nullopt});
      WarehouseWeekIntent wi;
      wi.stateId = 1;
      wi.goodKey = "grain";
      wi.availStockAfterDecayMilli = 5000;
      wi.maxLocalSurplusIntakeMilli = 10000;
      wi.maxIntakeLandedPriceFixed = 1500000; // strictly below originPriceFixed
      wi.intakeBudgetFixed = 500000000;
      in.warehouseIntents.push_back(wi);

      const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
      EXPECT(res.status == EconomyV2Status::Ok);
      EXPECT(res.conservationErrorMilli == 0 && res.moneyBalanceErrorFixed == 0);
      const auto* m1 = FindSGMetric(res, 1, "grain");
      const auto* c1 = FindWhCommit(res, 1, "grain");
      EXPECT(m1 != nullptr && m1->originPriceFixed > wi.maxIntakeLandedPriceFixed);
      EXPECT(c1 != nullptr && c1->actualLocalSurplusIntakeMilli == 0);
    }

    // Low-price intake clamped precisely by intakeBudgetFixed (no overspend, exact weighted cost).
    {
      EconomyV2State stProbe;
      EconomyV2WeekInput probeIn;
      probeIn.weekIndex = 1;
      probeIn.goods.push_back(MakeGood("grain", 2000000, StrategicTier::Staple));
      probeIn.states.push_back(MakeState(1, 1, 100000, 0, 0, 0, std::nullopt, 101, 0));
      probeIn.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 50000, 20000, std::nullopt, std::nullopt, std::nullopt});
      const auto probeRes = EconomyV2Solver::StepWeek(cfg, probeIn, stProbe);
      EXPECT(probeRes.status == EconomyV2Status::Ok);
      const int64_t pOrig = FindSGMetric(probeRes, 1, "grain")->originPriceFixed;
      EXPECT(pOrig > 0 && pOrig < 2000000);

      int64_t exactBudgetFor3500 = 0;
      EXPECT(WideMulDivFloorI64(3500, pOrig, kQuantityScale, exactBudgetFor3500));

      EconomyV2State st;
      EconomyV2WeekInput in = probeIn;
      WarehouseWeekIntent wi;
      wi.stateId = 1;
      wi.goodKey = "grain";
      wi.availStockAfterDecayMilli = 0;
      wi.maxLocalSurplusIntakeMilli = 10000;
      wi.maxIntakeLandedPriceFixed = 2500000; // above originPriceFixed
      wi.intakeBudgetFixed = exactBudgetFor3500;
      in.warehouseIntents.push_back(wi);

      const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
      EXPECT(res.status == EconomyV2Status::Ok);
      EXPECT(res.conservationErrorMilli == 0 && res.moneyBalanceErrorFixed == 0);
      const auto* c1 = FindWhCommit(res, 1, "grain");
      EXPECT(c1 != nullptr && c1->actualLocalSurplusIntakeMilli == 3500);
      EXPECT(c1->weightedIntakeCostFixed == pOrig);
    }
  }

  // 15c (P1-3): Tight buyer & seller budgets on symmetric multi-hop routes stay strictly symmetric
  // even when multi-leg ceil>=1 rounding exceeds single-hop linear estimates.
  {
    EconomyV2Config cfg;
    cfg.enableDynamicC = false; // fixed 50/50 split so both buyer & seller pay freight
    cfg.maxBspRounds = 1;       // inspect single-round Phase B budget water-fill isolation directly

    // Symmetric tight buyer budget: 2 identical 3-hop paths (1->11->12->10 and 2->21->22->10).
    auto runTightBuyer = [&](bool swapOrder) {
      EconomyV2State st;
      EconomyV2WeekInput in;
      in.weekIndex = 1;
      in.goods.push_back(MakeGood("grain", 200000, StrategicTier::Staple)); // GBP 2.00
      const uint32_t sA = swapOrder ? 2 : 1;
      const uint32_t sB = swapOrder ? 1 : 2;
      in.states.push_back(MakeState(sA, 1, 200000, 0, 0, 0, std::nullopt, 101, 0));
      in.states.push_back(MakeState(sB, 1, 200000, 0, 0, 0, std::nullopt, 102, 0));
      in.states.push_back(MakeState(11, 1, 200000, 0, 0, 0, std::nullopt, 111, 0));
      in.states.push_back(MakeState(12, 1, 200000, 0, 0, 0, std::nullopt, 112, 0));
      in.states.push_back(MakeState(21, 1, 200000, 0, 0, 0, std::nullopt, 121, 0));
      in.states.push_back(MakeState(22, 1, 200000, 0, 0, 0, std::nullopt, 122, 0));
      in.states.push_back(MakeState(10, 1, 200000, 0, 0, 0, std::nullopt, 110, 0));
      // 3-hop symmetric routes with non-divisible leg distance (1 milli -> legUnitFee=10001) so each leg ceils up.
      in.edges.push_back(EconomyV2EdgeInput{1, 1, 11, TransportMode::Rail, 1, 100000, 0, 101, true, false});
      in.edges.push_back(EconomyV2EdgeInput{2, 11, 12, TransportMode::Rail, 1, 100000, 0, 111, true, false});
      in.edges.push_back(EconomyV2EdgeInput{3, 12, 10, TransportMode::Rail, 1, 100000, 0, 112, true, false});
      in.edges.push_back(EconomyV2EdgeInput{4, 2, 21, TransportMode::Rail, 1, 100000, 0, 102, true, false});
      in.edges.push_back(EconomyV2EdgeInput{5, 21, 22, TransportMode::Rail, 1, 100000, 0, 121, true, false});
      in.edges.push_back(EconomyV2EdgeInput{6, 22, 10, TransportMode::Rail, 1, 100000, 0, 122, true, false});

      // Tight even buyer budget (buyerBudgetFixed = 200000 -> 100000 exact cap per symmetric source).
      in.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 20000, 0, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 20000, 0, std::nullopt, std::nullopt, std::nullopt});
      in.flows.push_back(EconomyV2StateGoodFlowInput{10, "grain", 0, 20000, 200000, std::nullopt, std::nullopt});
      return EconomyV2Solver::StepWeek(cfg, in, st);
    };

    const auto rb1 = runTightBuyer(false);
    const auto rb2 = runTightBuyer(true);
    EXPECT(rb1.status == EconomyV2Status::Ok && rb2.status == EconomyV2Status::Ok);
    EXPECT(rb1.committedShipments.size() == 2 && rb2.committedShipments.size() == 2);
    EXPECT(rb1.committedShipments[0].initialQuantityMilli == rb1.committedShipments[1].initialQuantityMilli);
    EXPECT(rb1.committedShipments[0].buyerPaidFixed == rb1.committedShipments[1].buyerPaidFixed);
    EXPECT(rb1.committedShipments[0].initialQuantityMilli > 0);
    EXPECT(rb1.totalBuyerPaidFixed <= 200000);
    EXPECT(rb1.planDigest == rb2.planDigest);

    // Symmetric tight seller freight budget: 1 source (10) -> 2 symmetric 3-hop buyers (1 and 2).
    EconomyV2State stSell;
    EconomyV2WeekInput inSell;
    inSell.weekIndex = 1;
    inSell.goods.push_back(MakeGood("grain", 200000, StrategicTier::Staple));
    inSell.states.push_back(MakeState(10, 1, 200000, 0, 0, 0, std::nullopt, 110, 0));
    inSell.states.push_back(MakeState(11, 1, 200000, 0, 0, 0, std::nullopt, 111, 0));
    inSell.states.push_back(MakeState(12, 1, 200000, 0, 0, 0, std::nullopt, 112, 0));
    inSell.states.push_back(MakeState(21, 1, 200000, 0, 0, 0, std::nullopt, 121, 0));
    inSell.states.push_back(MakeState(22, 1, 200000, 0, 0, 0, std::nullopt, 122, 0));
    inSell.states.push_back(MakeState(1, 1, 200000, 0, 0, 0, std::nullopt, 101, 0));
    inSell.states.push_back(MakeState(2, 1, 200000, 0, 0, 0, std::nullopt, 102, 0));
    inSell.edges.push_back(EconomyV2EdgeInput{1, 10, 11, TransportMode::Rail, 1, 100000, 0, 110, true, false});
    inSell.edges.push_back(EconomyV2EdgeInput{2, 11, 12, TransportMode::Rail, 1, 100000, 0, 111, true, false});
    inSell.edges.push_back(EconomyV2EdgeInput{3, 12, 1, TransportMode::Rail, 1, 100000, 0, 112, true, false});
    inSell.edges.push_back(EconomyV2EdgeInput{4, 10, 21, TransportMode::Rail, 1, 100000, 0, 110, true, false});
    inSell.edges.push_back(EconomyV2EdgeInput{5, 21, 22, TransportMode::Rail, 1, 100000, 0, 121, true, false});
    inSell.edges.push_back(EconomyV2EdgeInput{6, 22, 2, TransportMode::Rail, 1, 100000, 0, 122, true, false});
    inSell.flows.push_back(EconomyV2StateGoodFlowInput{10, "grain", 40000, 0, std::nullopt, 4000, std::nullopt});
    inSell.flows.push_back(EconomyV2StateGoodFlowInput{1, "grain", 0, 20000, std::nullopt, std::nullopt, std::nullopt});
    inSell.flows.push_back(EconomyV2StateGoodFlowInput{2, "grain", 0, 20000, std::nullopt, std::nullopt, std::nullopt});

    const auto rs = EconomyV2Solver::StepWeek(cfg, inSell, stSell);
    EXPECT(rs.status == EconomyV2Status::Ok);
    EXPECT(rs.committedShipments.size() == 2);
    EXPECT(rs.committedShipments[0].initialQuantityMilli == rs.committedShipments[1].initialQuantityMilli);
    EXPECT(rs.committedShipments[0].sellerFeeFixed == rs.committedShipments[1].sellerFeeFixed);
    EXPECT(rs.committedShipments[0].initialQuantityMilli > 0);
    EXPECT(rs.totalSellerFeeFixed <= 4000);
    EXPECT(rs.conservationErrorMilli == 0 && rs.moneyBalanceErrorFixed == 0);
  }

  // 15d: emergencyStrategicIntake = true is hard-capped at emergencyStrategicIntakeCapFixed (15%),
  // does not leak into Bucket 2b, and preserves exact mass & double-entry financial conservation.
  {
    EconomyV2Config cfg;
    cfg.emergencyStrategicIntakeCapFixed = 15000; // 15%
    EconomyV2State st;
    EconomyV2WeekInput in;
    in.weekIndex = 1;
    in.goods.push_back(MakeGood("arms", 6000000, StrategicTier::Military));
    in.states.push_back(MakeState(1, 1, 300000, 0, 0, 0, std::nullopt, 101, 0));
    in.states.push_back(MakeState(2, 1, 300000, 0, 0, 0, std::nullopt, 102, 0));
    in.states.push_back(MakeState(3, 1, 300000, 0, 0, 0, std::nullopt, 103, 0));
    in.edges.push_back(EconomyV2EdgeInput{1, 1, 2, TransportMode::Rail, 100000, 200000, 1, 101, true, false});
    in.edges.push_back(EconomyV2EdgeInput{2, 1, 3, TransportMode::Rail, 100000, 200000, 1, 101, true, false});
    in.flows.push_back(EconomyV2StateGoodFlowInput{1, "arms", 100000, 0, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{2, "arms", 0, 0, std::nullopt, std::nullopt, std::nullopt});
    in.flows.push_back(EconomyV2StateGoodFlowInput{3, "arms", 0, 0, std::nullopt, std::nullopt, std::nullopt});

    WarehouseWeekIntent w2;
    w2.stateId = 2;
    w2.goodKey = "arms";
    w2.maxCrossStateIntakeMilli = 80000; // wants 80%, but emergency bucket caps at 15% of 100000 = 15000
    w2.maxIntakeLandedPriceFixed = 12000000;
    w2.intakeBudgetFixed = 1000000000;
    w2.emergencyStrategicIntake = true;
    in.warehouseIntents.push_back(w2);

    WarehouseWeekIntent w3;
    w3.stateId = 3;
    w3.goodKey = "arms";
    w3.maxCrossStateIntakeMilli = 50000; // regular Tier 2 bucket draws only from remaining 85000
    w3.maxIntakeLandedPriceFixed = 12000000;
    w3.intakeBudgetFixed = 1000000000;
    w3.emergencyStrategicIntake = false;
    in.warehouseIntents.push_back(w3);

    const auto res = EconomyV2Solver::StepWeek(cfg, in, st);
    EXPECT(res.status == EconomyV2Status::Ok);
    EXPECT(res.conservationErrorMilli == 0);
    EXPECT(res.moneyBalanceErrorFixed == 0);
    EXPECT(res.warehouseInTransitErrorMilli == 0);
    EXPECT(res.totalLegFeesFixed > 0);
    const auto* c2 = FindWhCommit(res, 2, "arms");
    const auto* c3 = FindWhCommit(res, 3, "arms");
    EXPECT(c2 != nullptr && c2->actualCrossStateShippedIntakeMilli == 15000);
    EXPECT(c3 != nullptr && c3->actualCrossStateShippedIntakeMilli == 50000);
    EXPECT(res.inTransitInboundIntakeMilli.at(StateGoodKey{2, "arms"}) == 15000);
    EXPECT(res.inTransitInboundIntakeMilli.at(StateGoodKey{3, "arms"}) == 50000);
  }
}

} // namespace

int main() {
  Test1_MassConservationAnd1e5Remainders();
  Test2_DoubleEntryFinancialAccounting();
  Test3_PermutationInvarianceAndSymmetry();
  Test4_BoundedMarginalValueAndContinuousWaterFill();
  Test5_MultiThreadedBspBitExactness();
  Test6_AntiSplitRoundingAndMinLotThreshold();
  Test7_CartFloorAndDynamicRoadFloor();
  Test8_ThreeTierCouplingAndUnverifiedSeaIsolation();
  Test9_MapiOrthogonalityAndOutputCapDedup();
  Test10_MultiGoodCapOutboundReachable();
  Test11_CobwebDamping52Weeks();
  Test12_ZoneCModeBWarehouseCoupling();
  Test13_ExtremeStressAndOverflowFailClosed();
  Test14_TenYearStabilityAnd200x20Benchmark();
  Test15_Gate2AuditRegressions();

  if (g_failures > 0) {
    std::fprintf(stderr, "[test_economy_v2_model] FAILED: %d failure(s)\n", g_failures);
    return 1;
  }
  std::puts("[test_economy_v2_model] PASS: all 15 categories passed");
  return 0;
}

#include "dev_snapshot.h"
#include "logistics_capacity.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <random>

namespace {
int g_passed = 0;
int g_failed = 0;

void Check(bool ok, const char* expr, int line) {
  if (ok) {
    ++g_passed;
  } else {
    ++g_failed;
    std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
  }
}

bool Near(double a, double b, double eps = 1e-6) {
  return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
}

#define CHECK(expr) Check((expr), #expr, __LINE__)
#define CHECK_NEAR(a, b, eps) Check(Near((a), (b), (eps)), #a " ~= " #b, __LINE__)

// 1. ECONOMY_DESIGN.md v1.3 §6 4-stage Victoria 3 1.15 PM walkthrough + k1=0 counterfactual.
void TestVanilla115Fixture_BState() {
  struct Case {
    double supply;
    double expectedRailCap;
    double expectedTotalCap;
    double expectedFulfilled;
    double expectedLa;
    double expectedTransDemand;
    double expectedFinalImpact;
    double expectedWeight;
    double expectedK1ZeroCap;
  };
  const Case cases[] = {
      {0.0,   0.0,   80.0,  80.0,  80.0 / 260.0,  0.0,  80.0 / 260.0 - 0.10,  0.90 * (80.0 / 260.0 - 0.10),  0.0},
      {20.0,  40.0,  120.0, 120.0, 120.0 / 260.0, 20.0, 120.0 / 260.0 - 0.10, 0.90 * (120.0 / 260.0 - 0.10), 40.0},
      {60.0,  120.0, 200.0, 200.0, 200.0 / 260.0, 60.0, 200.0 / 260.0 - 0.10, 0.90 * (200.0 / 260.0 - 0.10), 120.0},
      {105.0, 210.0, 290.0, 260.0, 1.0,           90.0, 0.90,                 0.81,                          210.0},
  };
  const double railInfras[] = {0.0, 20.0, 60.0, 90.0}; // 0, 1x early, 3x early, 3x electric (+30 infra/lvl)

  for (size_t i = 0; i < 4; ++i) {
    v3::LogisticsCapacityParams p;
    p.k1 = 4.0;
    p.transportPerFreight = 0.5;
    p.beta = 1.0;
    p.impactMin = 0.15;

    // Supplier state A has abundant capacity; B is the tested inland state.
    v3::StateCapacityInput a{1, 500.0, 0.0, 0.0, false, 500.0, std::nullopt, 0.75, 0.0, 1.0, std::nullopt};
    v3::StateCapacityInput b{2, 20.0 + railInfras[i], railInfras[i], 0.0, false, cases[i].supply,
                             std::nullopt, 0.75, -0.15 + 0.05, 0.90, std::nullopt};
    std::vector<v3::StateEndpointDemand> demands = {
        {1, 1, 0.0, 260.0, 0, 0, 0, 0},
        {2, 1, 260.0, 0.0, 0, 0, 0, 0},
    };
    std::vector<v3::LogisticsCandidateFlow> flows = {
        {1, 1, 2, 260.0, {{1, false}, {2, false}}},
    };
    std::string err;
    auto res = v3::EvaluateLogisticsCapacity(p, {a, b}, demands, flows, &err);
    CHECK(res.has_value() && err.empty());
    if (!res) continue;
    const auto& sb = res->states.at(2);
    CHECK_NEAR(sb.baseCapacity, 80.0, 1e-6);
    CHECK_NEAR(sb.railCapacity, cases[i].expectedRailCap, 1e-6);
    CHECK_NEAR(sb.totalCapacity, cases[i].expectedTotalCap, 1e-6);
    CHECK_NEAR(sb.FulfilledTotal(), cases[i].expectedFulfilled, 1e-6);
    CHECK_NEAR(sb.rawLa, cases[i].expectedLa, 1e-6);
    CHECK_NEAR(sb.estimatedTransportDemand, cases[i].expectedTransDemand, 1e-6);
    CHECK_NEAR(sb.finalPriceImpact, cases[i].expectedFinalImpact, 1e-6);
    CHECK_NEAR(sb.effectivePriceWeight, cases[i].expectedWeight, 1e-6);

    // k1 = 0 counterfactual: zero free base capacity, no hidden floor.
    p.k1 = 0.0;
    auto zeroBase = v3::EvaluateLogisticsCapacity(p, {a, b}, demands, flows, &err);
    CHECK(zeroBase.has_value());
    if (zeroBase) {
      const auto& zb = zeroBase->states.at(2);
      CHECK_NEAR(zb.baseCapacity, 0.0, 1e-9);
      CHECK_NEAR(zb.totalCapacity, cases[i].expectedK1ZeroCap, 1e-6);
      if (i == 0) {
        CHECK_NEAR(zb.rawLa, 0.0, 1e-9);
        CHECK_NEAR(zb.finalPriceImpact, 0.15, 1e-6); // impactMin floor prevents total collapse
      }
    }
  }
}

// 2. Local building infrastructure usage squeezes remaining free road spillover; negative net clamps to 0.
void TestInfrastructureUsageAndNegativeNet() {
  v3::LogisticsCapacityParams p;
  v3::StateCapacityInput s1{1, 30.0, 10.0, 15.0, false, 0.0, std::nullopt}; // net = 30 - 10 - 15 = 5 -> base 20
  v3::StateCapacityInput s2{2, 30.0, 10.0, 25.0, false, 0.0, std::nullopt}; // net = -5 -> clamp 0 -> base 0
  v3::StateCapacityInput s3{3, -8.0, 0.0,  0.0,  false, 0.0, std::nullopt}; // negative gross -> base 0
  auto res = v3::EvaluateLogisticsCapacity(p, {s1, s2, s3}, {}, {});
  CHECK(res.has_value());
  if (!res) return;
  CHECK_NEAR(res->states.at(1).baseCapacity, 20.0, 1e-9);
  CHECK_NEAR(res->states.at(2).baseCapacity, 0.0, 1e-9);
  CHECK_NEAR(res->states.at(3).baseCapacity, 0.0, 1e-9);
}

// 3. Unknown or invalid inputs fail closed instead of fabricating 0 capacity or valid sea access.
void TestUnknownInputsFailClosed() {
  v3::LogisticsCapacityParams p;
  std::string err;
  // Missing gross infrastructure
  v3::StateCapacityInput missingInfra{1, std::nullopt, 0.0, 0.0, false, 10.0, std::nullopt};
  CHECK(!v3::EvaluateLogisticsCapacity(p, {missingInfra}, {}, {}, &err).has_value() && !err.empty());

  // NaN infrastructure
  v3::StateCapacityInput nanInfra{1, std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0, false, 10.0, std::nullopt};
  CHECK(!v3::EvaluateLogisticsCapacity(p, {nanInfra}, {}, {}, &err).has_value());

  // Sea leg touches state without seaAccessFactor -> must reject rather than guessing 1.0 or 0.0
  v3::StateCapacityInput a{1, 50.0, 0.0, 0.0, false, 0.0, std::nullopt};
  v3::StateCapacityInput b{2, 50.0, 0.0, 0.0, false, 0.0, 0.80};
  std::vector<v3::StateEndpointDemand> d = {{1, 1, 0, 10}, {2, 1, 10, 0}};
  std::vector<v3::LogisticsCandidateFlow> seaFlow = {{1, 1, 2, 10.0, {{1, true}, {2, true}}}};
  CHECK(!v3::EvaluateLogisticsCapacity(p, {a, b}, d, seaFlow, &err).has_value());
  seaFlow.front().visits = {{3, false}};
  CHECK(!v3::EvaluateLogisticsCapacity(p, {a, b}, d, seaFlow, &err) && err == "flow visit references unknown state");
  seaFlow.front().quantity = std::numeric_limits<double>::infinity();
  CHECK(!v3::EvaluateLogisticsCapacity(p, {a, b}, d, seaFlow, &err) && err == "invalid flow quantity");

  // Invalid negative k1 or non-positive transportPerFreight
  auto badK1 = p; badK1.k1 = -1.0;
  CHECK(!v3::EvaluateLogisticsCapacity(badK1, {b}, {}, {}, &err).has_value());
  auto badC = p; badC.transportPerFreight = 0.0;
  CHECK(!v3::EvaluateLogisticsCapacity(badC, {b}, {}, {}, &err).has_value());
}

// 4. Zero-target self-sufficient state gets LA = 1.0; bidirectional export bottleneck drops exporter LA.
void TestZeroTargetAndBidirectionalExporterLa() {
  v3::LogisticsCapacityParams p;
  p.beta = 1.0;
  // State 1: self-sufficient (T=0) -> LA must be 1.0, never NaN or 0.0.
  // State 2: pure grain exporter (targetIn=0, targetOut=500, cap=100) -> LA = 100/500 = 0.20!
  // State 3: importer (targetIn=500, cap=1000).
  v3::StateCapacityInput s1{1, 10.0, 0, 0, false, 0, std::nullopt};
  v3::StateCapacityInput s2{2, 25.0, 0, 0, false, 0, std::nullopt}; // C_base = 100
  v3::StateCapacityInput s3{3, 250.0, 0, 0, false, 0, std::nullopt}; // C_base = 1000
  std::vector<v3::StateEndpointDemand> d = {{2, 1, 0.0, 500.0}, {3, 1, 500.0, 0.0}};
  std::vector<v3::LogisticsCandidateFlow> f = {{1, 2, 3, 500.0, {{2, false}, {3, false}}}};
  auto res = v3::EvaluateLogisticsCapacity(p, {s1, s2, s3}, d, f);
  CHECK(res.has_value());
  if (!res) return;
  CHECK_NEAR(res->states.at(1).rawLa, 1.0, 1e-9);
  CHECK_NEAR(res->states.at(2).rawLa, 0.20, 1e-6);
  CHECK_NEAR(res->states.at(2).unmet.landCapacityCap, 400.0, 1e-6);
  CHECK_NEAR(res->states.at(3).rawLa, 0.20, 1e-6);
}

// 5. P1 local民生 priority over P2 pure transit + transit rail revenue + freed P1 reallocation.
void TestEndpointP1PriorityOverTransitP2() {
  v3::LogisticsCapacityParams p;
  // Corridor B (id=2): C_base=40 (infra 10), S_trans=30 -> C_rail=60, C_total=100.
  // Local import D(4)->B(2) = 70 (P1 at B).
  // External transit A(1)->B(2)->C(3) = 200 (P2 at B), plus local flow A(1)->E(5) = 100.
  // Give A C_total=250 so A would have been congested (200+100=300 > 250) IF A->B->C wasn't cut to <=30 at B!
  // Because B only leaves 30 for P2 transit, A->B->C caps at 30, freeing A's P1 capacity so A->E gets full 100!
  v3::StateCapacityInput sA{1, 62.5, 0, 0, false, 0, std::nullopt};  // C_total = 250
  v3::StateCapacityInput sB{2, 10.0, 0, 0, false, 30.0, std::nullopt}; // C_base=40, C_rail=60, C_total=100
  v3::StateCapacityInput sC{3, 200.0, 0, 0, false, 0, std::nullopt}; // C_total = 800
  v3::StateCapacityInput sD{4, 200.0, 0, 0, false, 0, std::nullopt};
  v3::StateCapacityInput sE{5, 200.0, 0, 0, false, 0, std::nullopt};
  std::vector<v3::StateEndpointDemand> d = {
      {4, 1, 0, 70},  {2, 1, 70, 0},
      {1, 1, 0, 300}, {3, 1, 200, 0}, {5, 1, 100, 0},
  };
  std::vector<v3::LogisticsCandidateFlow> flows = {
      {1, 1, 3, 200.0, {{1, false}, {2, false}, {3, false}}}, // listed FIRST to defeat greedy order!
      {1, 4, 2, 70.0,  {{4, false}, {2, false}}},
      {1, 1, 5, 100.0, {{1, false}, {5, false}}},
  };
  auto res = v3::EvaluateLogisticsCapacity(p, {sA, sB, sC, sD, sE}, d, flows);
  CHECK(res.has_value());
  if (!res) return;
  const auto& b = res->states.at(2);
  CHECK_NEAR(b.endpointCarried, 70.0, 1e-6);
  CHECK_NEAR(b.transitCarried, 30.0, 1e-6);
  CHECK_NEAR(b.rawLa, 1.0, 1e-9); // B's own LA is 100% unhurt by external transit!
  CHECK_NEAR(b.baseCarried, 40.0, 1e-6);
  CHECK_NEAR(b.railCarried, 60.0, 1e-6);
  CHECK_NEAR(b.estimatedTransportDemand, 30.0, 1e-6); // B's railway earns full transit demand!
  CHECK_NEAR(res->states.at(5).fulfilledIn, 100.0, 1e-6); // A->E got full 100 after A->B->C was transit-capped!
  // At A(250), after A->E takes 100, A only has 150 left (50 land cap) and B caps 150->30 (120 transit cap); total = 170.
  CHECK_NEAR(res->states.at(3).unmet.landCapacityCap, 50.0, 1e-6);
  CHECK_NEAR(res->states.at(3).unmet.transitCapacityCap, 120.0, 1e-6);

  // When A is uncongested (C_total=400), all 170 loss on A->B->C is pure TransitCapacityCap at B.
  sA.grossInfrastructure = 100.0;
  auto resUncongested = v3::EvaluateLogisticsCapacity(p, {sA, sB, sC, sD, sE}, d, flows);
  CHECK(resUncongested.has_value());
  if (resUncongested) {
    CHECK_NEAR(resUncongested->states.at(3).unmet.landCapacityCap, 0.0, 1e-9);
    CHECK_NEAR(resUncongested->states.at(3).unmet.transitCapacityCap, 170.0, 1e-6);
  }
}

void TestTransitReallocation() {
  v3::LogisticsCapacityParams p;
  p.k1 = 1.0;
  using Flow = v3::LogisticsCandidateFlow;
  auto check = [&](std::vector<v3::StateCapacityInput> states, std::vector<Flow> flows,
                   std::vector<double> expected) {
    std::vector<v3::StateEndpointDemand> demands;
    for (const auto& f : flows) {
      demands.push_back({f.source, f.good, 0, f.quantity});
      demands.push_back({f.destination, f.good, f.quantity, 0});
    }
    for (int order = 0; order < 2; ++order) {
      const auto res = v3::EvaluateLogisticsCapacity(p, states, demands, flows);
      CHECK(res.has_value());
      if (!res) return;
      for (size_t i = 0; i < flows.size(); ++i) {
        const auto& f = res->flows[i];
        CHECK_NEAR(f.allocated, expected[i], 1e-8);
        CHECK_NEAR(f.allocated + f.lostLandCapacity + f.lostSeaAccess + f.lostTransitCapacity, f.requested, 1e-8);
      }
      for (const auto& [id, st] : res->states) {
        CHECK_NEAR(st.FulfilledTotal() + st.unmet.Total(), st.TargetTotal(), 1e-8);
        CHECK(st.endpointCarried + st.transitCarried <= st.totalCapacity + 1e-8);
        if (st.seaCapacity) CHECK(st.seaCarried <= *st.seaCapacity + 1e-8);
      }
      std::reverse(flows.begin(), flows.end());
      std::reverse(expected.begin(), expected.end());
    }
  };
  // Each departure also needs transit at the opposite departure state.
  for (double q : {50., 99., 100.})
    check({{1, 100}, {2, 100}, {3, 800}, {4, 800}},
          {{1, 1, 3, q, {{2}}}, {2, 2, 4, q, {{1}}}}, {50, 50});

  // Three origins form a ring. Each must leave room for its neighbour's transit.
  check({{1, 100}, {2, 100}, {3, 100}, {4, 800}, {5, 800}, {6, 800}},
        {{1, 1, 4, 100, {{2}}}, {2, 2, 5, 100, {{3}}}, {3, 3, 6, 100, {{1}}}}, {50, 50, 50});
  // A small expansion cannot give a whole ring to whichever endpoint is now tightest.
  for (double a : {99.999, 100., 100.001, 101.}) {
    const double split = std::min(a, 100.) / 2;
    const double spare = std::max(a - 100., 0.);
    for (uint32_t start : {1u, 3u}) {
      const uint32_t end = 4 - start;
      check({{start, a}, {2, 100}, {end, 101}, {4, 800}, {5, 800}, {6, 800}},
            {{1, start, 4, 100, {{2}}}, {2, 2, 5, 100, {{end}}}, {3, end, 6, 100, {{start}}}},
            {split, 100. - split, split + spare});
    }
  }
  // Only the neighbouring gates' spare capacity can raise P1 above its
  // proportional 25. An identical sea cap must not consume that spare twice.
  for (double b : {75., 90., 100.}) {
    check({{1, 50, 0, 0, false, 0, 1.}, {2, b}, {3, b}, {4, 800}},
          {{1, 1, 4, 50, {{1, true}, {2}}}, {2, 3, 4, 50, {{1, true}}}, {3, 2, 4, 100, {{3}}}},
          {b - 50., 100. - b, 50});
  }

  check({{1, 70}, {2, 50}, {3, 800}, {4, 800}},
        {{1, 1, 3, 100, {{2}}}, {2, 2, 4, 100, {{1}}}}, {0, 50});
  // A shared source must not give a transit shipment the receiver's own capacity.
  check({{1, 20}, {2, 40}, {3, 60}},
        {{1, 3, 2, 100, {}}, {2, 3, 1, 100, {{2}}}}, {40, 0});
  check({{1, 20}, {2, 40}, {3, 40}, {4, 60}},
        {{1, 2, 3, 100, {{4}}}, {2, 1, 4, 100, {{2}}}}, {40, 0});
  // A caps both shipments through B at 100 combined. Extra capacity at B
  // cannot change A's split or the competing shipment from C to D.
  const Flow ab{1, 1, 2, 100, {}}, ac{1, 1, 3, 100, {{2}}};
  for (double b : {140., 149., 150., 160.}) {
    check({{1, 100}, {2, b}, {3, 200}}, {ab, ac}, {50, 50});
    check({{1, 100}, {2, b}, {3, 100}, {4, 200}},
          {ab, ac, {2, 3, 4, 100, {}}}, {50, 50, 50});
  }
  // D can serve all 200 requested. Its local sale must not block A->D->B.
  check({{1, 100}, {2, 149}, {3, 120}, {4, 200}},
        {{1, 1, 2, 100, {{4}}}, ac, {2, 4, 3, 100, {}}}, {50, 50, 70});
  const Flow first{1, 1, 3, 100, {{2}}}, second{2, 2, 4, 100, {{5}}};
  check({{1, 100}, {2, 100}, {3, 100}, {4, 100}, {5, 20}}, {first, second}, {80, 20});
  // A downstream limit releases capacity twice. State 2 still prioritises its own shipment.
  check({{1, 100}, {2, 100}, {3, 100}, {4, 100}, {5, 100}, {6, 20}, {7, 100}},
        {first, second, {3, 5, 7, 100, {{6}}}}, {20, 80, 20});
  // A transit ceiling is a limit, not a smaller weight in the next P1 split.
  check({{1, 100}, {2, 20}, {3, 100}, {4, 100}},
        {first, {2, 1, 4, 100, {}}}, {20, 80});
  check({{1, 100}, {2, 100, 0, 0, false, 0, .3}, {3, 100}, {4, 100}, {5, 20}},
        {{1, 1, 3, 100, {{2, true}}}, second}, {30, 20});
}

// 6. Multi-good order independence and single shared C_base pool (no per-good free base duplication).
void TestMultiGoodOrderIndependence() {
  v3::LogisticsCapacityParams p;
  v3::StateCapacityInput sA{1, 500.0, 0, 0, false, 0, std::nullopt};
  v3::StateCapacityInput sB{2, 20.0, 0, 0, false, 60.0, std::nullopt}; // C_base=80, C_rail=120, C_total=200
  std::vector<v3::StateEndpointDemand> d = {
      {1, 10, 0, 50}, {1, 20, 0, 150}, {1, 30, 0, 200},
      {2, 10, 50, 0}, {2, 20, 150, 0}, {2, 30, 200, 0},
  };
  std::vector<v3::LogisticsCandidateFlow> baseFlows = {
      {10, 1, 2, 50.0,  {{1, false}, {2, false}}},
      {20, 1, 2, 150.0, {{1, false}, {2, false}}},
      {30, 1, 2, 200.0, {{1, false}, {2, false}}},
  };
  std::vector<int> perm = {0, 1, 2};
  do {
    std::vector<v3::LogisticsCandidateFlow> permuted = {
        baseFlows[perm[0]], baseFlows[perm[1]], baseFlows[perm[2]],
    };
    auto res = v3::EvaluateLogisticsCapacity(p, {sA, sB}, d, permuted);
    CHECK(res.has_value());
    if (!res) break;
    const auto& b = res->states.at(2);
    CHECK_NEAR(b.baseCarried, 80.0, 1e-6);
    CHECK_NEAR(b.railCarried, 120.0, 1e-6);
    CHECK_NEAR(b.estimatedTransportDemand, 60.0, 1e-6);
    std::map<uint32_t, double> byGood;
    for (const auto& fo : res->flows) byGood[fo.good] = fo.allocated;
    CHECK_NEAR(byGood[10], 25.0, 1e-6);
    CHECK_NEAR(byGood[20], 75.0, 1e-6);
    CHECK_NEAR(byGood[30], 100.0, 1e-6);
  } while (std::next_permutation(perm.begin(), perm.end()));
}

// 7. Sea gate C_sea orthogonal to C_total + blockade floor leaves remaining C_total to land routes.
void TestSeaGateAndBlockadeLandSubstitution() {
  v3::LogisticsCapacityParams p;
  p.seaAccessMin = 0.10;
  // Port state P(1): C_total = 200, blockaded seaAccess = 0.0 -> clamped to 0.10 -> C_sea = 20.
  // Sea export P->S(2) wants 100 -> capped at 20 (lostSeaAccess = 80).
  // Land export P->L(3) wants 190 -> remaining C_total is 200 - 20 = 180 -> gets 180 (lostLandCapacity = 10).
  v3::StateCapacityInput sP{1, 50.0, 0, 0, false, 0, 0.0};
  v3::StateCapacityInput sS{2, 200.0, 0, 0, false, 0, 1.0};
  v3::StateCapacityInput sL{3, 200.0, 0, 0, false, 0, std::nullopt};
  std::vector<v3::StateEndpointDemand> d = {{1, 1, 0, 290}, {2, 1, 100, 0}, {3, 1, 190, 0}};
  std::vector<v3::LogisticsCandidateFlow> f = {
      {1, 1, 2, 100.0, {{1, true}, {2, true}}},
      {1, 1, 3, 190.0, {{1, false}, {3, false}}},
  };
  auto res = v3::EvaluateLogisticsCapacity(p, {sP, sS, sL}, d, f);
  CHECK(res.has_value());
  if (!res) return;
  const auto& stP = res->states.at(1);
  CHECK(stP.seaCapacity.has_value() && Near(*stP.seaCapacity, 20.0, 1e-6));
  CHECK_NEAR(stP.seaCarried, 20.0, 1e-6);
  CHECK_NEAR(stP.endpointCarried, 200.0, 1e-6); // 20 sea + 180 land, never 200 + 20!
  CHECK_NEAR(stP.unmet.seaAccessCap, 80.0, 1e-6);
  CHECK_NEAR(stP.unmet.landCapacityCap, 10.0, 1e-6);
}

// 8. Beta=0 byte-exact vanilla invariance, damping cap, and 5-reason conservation with AllocateFreight.
void TestBetaZeroDampingAndSolverIntegration() {
  v3::LogisticsCapacityParams p;
  p.beta = 0.0;
  p.impactMin = 0.15;
  p.maxLaStep = 0.10;
  // Vanilla modifier sum = 0.75 - 0.70 = 0.05 < impactMin(0.15); beta=0 must preserve 0.05 verbatim!
  v3::StateCapacityInput s{1, 0.0, 0, 0, false, 0, std::nullopt, 0.75, -0.70, 0.80, 0.85};
  std::vector<v3::StateEndpointDemand> d = {{1, 1, 100.0, 0.0, 40.0, 0.0, 60.0, 0.0}};
  auto res = v3::EvaluateLogisticsCapacity(p, {s}, d, {});
  CHECK(res.has_value());
  if (res) {
    const auto& st = res->states.at(1);
    CHECK_NEAR(st.rawLa, 0.0, 1e-9);
    CHECK_NEAR(st.dampedLa, 0.75, 1e-9); // 0.85 - 0.10 max step
    CHECK_NEAR(st.priceDelta, 0.0, 1e-12);
    CHECK_NEAR(st.finalPriceImpact, 0.05, 1e-9);
    CHECK_NEAR(st.unmet.Total() + st.FulfilledTotal(), st.TargetTotal(), 1e-9);
  }

  // Real AllocateFreight solver integration: 4 states in market 1:
  // State 1 (exporter 300) --sea(edge 0)--> State 2 (corridor) --rail(edge 1)--> State 3 (importer 200)
  // State 4 (isolated island in market 1, wants 150 -> Disconnected + UpstreamShortage=50 since total demand 350 > supply 300).
  v3::EconomySnapshot snap;
  snap.world = 1; snap.revision = 1;
  snap.goods = {{1, "grain", "staple", 1.0, false, "Grain", 1.0, false, true}};
  snap.orders = {
      {1, UINT32_MAX, 1, 1, 300000, 0},      // +300 export
      {2, UINT32_MAX, 1, 1, 0,      0},      // corridor
      {3, UINT32_MAX, 1, 1, 0,      200000}, // -200 import
      {4, UINT32_MAX, 1, 1, 0,      150000}, // -150 isolated import (total market import 350 vs export 300)
  };
  snap.stateTerminals = {{1, 0}, {2, 1}, {3, 2}, {4, 3}};
  snap.builtRailEdges = {1};
  v3::SplineGraph g;
  g.nodes = {{0, 0, 0}, {1, 10, 0}, {2, 20, 0}, {3, 50, 50}};
  g.edges = {
      {0, 0, 1, 2, 0, 0, 10.0f}, // sea edge 1<->2
      {1, 1, 2, 1, 0, 0, 10.0f}, // rail edge 2<->3
  };
  const auto freight = v3::AllocateFreight(snap, g, v3::FreightPolicy{});
  CHECK(freight.complete);

  std::vector<v3::StateEndpointDemand> solverDemands;
  std::vector<v3::LogisticsCandidateFlow> solverFlows;
  v3::BuildLogisticsCapacityInputsFromFreight(snap, g, {0}, freight, solverDemands, solverFlows);

  v3::LogisticsCapacityParams liveP;
  liveP.beta = 1.0;
  std::vector<v3::StateCapacityInput> stateCaps = {
      {1, 50.0, 0, 0, false, 0,    0.50}, // C_total=200, C_sea=100 -> caps 200 sea flow to 100!
      {2, 10.0, 0, 0, false, 20.0, 1.00}, // Corridor: C_base=40, C_rail=40, C_total=80 -> caps transit 100 to 80!
      {3, 50.0, 0, 0, false, 0,    std::nullopt},
      {4, 50.0, 0, 0, false, 0,    std::nullopt},
  };
  auto capped = v3::EvaluateLogisticsCapacity(liveP, stateCaps, solverDemands, solverFlows);
  CHECK(capped.has_value());
  if (capped) {
    for (const auto& [sid, st] : capped->states) {
      CHECK_NEAR(st.FulfilledTotal() + st.unmet.Total(), st.TargetTotal(), 1e-6);
    }
    CHECK_NEAR(capped->states.at(3).fulfilledIn, 80.0, 1e-6);
    CHECK_NEAR(capped->states.at(3).unmet.seaAccessCap, 100.0, 1e-6);
    CHECK_NEAR(capped->states.at(3).unmet.transitCapacityCap, 20.0, 1e-6);
    CHECK_NEAR(capped->states.at(2).transitCarried, 80.0, 1e-6);
    CHECK_NEAR(capped->states.at(2).estimatedTransportDemand, 20.0, 1e-6);
    CHECK_NEAR(capped->states.at(4).unmet.upstreamShortage + capped->states.at(4).unmet.disconnected, 150.0, 1e-6);
    CHECK(capped->states.at(4).unmet.disconnected > 0.0);
  }
}

// 9. Replay on real Victoria 3 derived map (data/splines.bin + positions.txt, 48 states x 3 goods).
void TestDerivedMap48StateReplay() {
  v3::RouteGeography geo;
  std::string err;
  CHECK(geo.splines.Load(L"data", &err));
  CHECK(v3::LoadRouteData(L"data", &geo.states, &geo.heights, &geo.provinces, &err));
  const auto snap = v3::BuildSyntheticSnapshot(geo, 48);
  const auto freight = v3::AllocateFreight(snap, geo.splines, v3::FreightPolicy{});
  CHECK(freight.complete && !freight.shipments.empty());

  std::vector<v3::StateEndpointDemand> demands;
  std::vector<v3::LogisticsCandidateFlow> flows;
  v3::BuildLogisticsCapacityInputsFromFreight(snap, geo.splines, {}, freight, demands, flows);
  CHECK(!demands.empty() && !flows.empty());

  std::map<uint32_t, v3::StateCapacityInput> byState;
  for (const auto& ord : snap.orders) {
    if (byState.count(ord.state)) continue;
    v3::StateCapacityInput inp;
    inp.state = ord.state;
    inp.grossInfrastructure = 8.0 + static_cast<double>(ord.state % 20);
    inp.railInfrastructure = static_cast<double>((ord.state % 3) * 2);
    inp.infrastructureUsage = static_cast<double>(ord.state % 4);
    inp.availableTransportSupply = static_cast<double>((ord.state % 5) * 4);
    inp.seaAccessFactor = 0.25 + 0.15 * static_cast<double>(ord.state % 6);
    inp.seaAccessFactor = std::min(1.0, *inp.seaAccessFactor);
    inp.vanillaMarketAccess = 0.85;
    byState[ord.state] = inp;
  }
  std::vector<v3::StateCapacityInput> states;
  for (const auto& [id, s] : byState) states.push_back(s);

  v3::LogisticsCapacityParams p;
  p.k1 = 4.0;
  p.transportPerFreight = 0.5;
  p.beta = 1.0;
  auto rep1 = v3::EvaluateLogisticsCapacity(p, states, demands, flows, &err);
  CHECK(rep1.has_value() && err.empty());
  if (!rep1) return;

  for (const auto& [sid, st] : rep1->states) {
    CHECK_NEAR(st.FulfilledTotal() + st.unmet.Total(), st.TargetTotal(), 1e-6);
    CHECK(st.rawLa >= 0.0 && st.rawLa <= 1.0);
    CHECK(st.endpointCarried + st.transitCarried <= st.totalCapacity + 1e-6);
    if (st.seaCapacity) CHECK(st.seaCarried <= *st.seaCapacity + 1e-6);
    const double maxTransSupply = std::max(0.0, byState.at(sid).availableTransportSupply);
    CHECK(st.estimatedTransportDemand <= maxTransSupply + 1e-6);
  }

  // Reversed flow order on 48-state graph produces identical per-state LA & transport demand.
  auto reversedFlows = flows;
  std::reverse(reversedFlows.begin(), reversedFlows.end());
  auto rep2 = v3::EvaluateLogisticsCapacity(p, states, demands, reversedFlows, &err);
  CHECK(rep2.has_value());
  if (rep2) {
    for (const auto& [sid, st] : rep1->states) {
      CHECK_NEAR(st.rawLa, rep2->states.at(sid).rawLa, 1e-9);
      CHECK_NEAR(st.estimatedTransportDemand, rep2->states.at(sid).estimatedTransportDemand, 1e-9);
    }
  }
}

void TestBottleneckRemainingDemand() {
  // Subtracting the first flow from a running sum loses precision in the two small demands.
  std::vector<v3::detail::NormalizedFlow> flows(5);
  flows[0].endpointVisits = {{1, false}, {2, true}};
  flows[1].endpointVisits = flows[2].endpointVisits = {{2, true}};
  flows[3].endpointVisits = flows[4].endpointVisits = {{2, false}};
  v3::detail::GateBudgets budgets{{{1, 0}, {2, 2.25}}, {{2, 0.45}}, {{2, true}}};
  const std::vector<double> demands{1e8, 0.2, 0.7, 2.0, 1e-13};
  for (size_t i = 0; i < flows.size(); ++i) flows[i].requested = demands[i];
  const auto result = v3::detail::RunProgressiveBottleneck(flows, budgets);
  const double ratio = 0.45 / (0.2 + 0.7);
  const double left = 2.25 - 0.2 * ratio - 0.7 * ratio;
  CHECK(result.allocated == std::vector<double>({0, 0.2 * ratio, 0.7 * ratio, left, 1e-13}));
  CHECK(result.cappedBySea == std::vector<bool>({false, true, true, false, false}));
  CHECK(result.cappedByGate == std::vector<bool>({true, true, true, true, false}));
  for (auto& f : flows) f.endpointVisits.clear();
  CHECK(v3::detail::RunProgressiveBottleneck(flows, budgets).allocated == demands);

  flows[3].transitVisits = {{2, true}};
  budgets.totalRem[2] = budgets.seaRem[2] = 1;
  budgets.seaStrictlySmaller[2] = false;
  const auto tie = v3::detail::RunProgressiveBottleneck(flows, budgets);
  CHECK(tie.allocated[3] == 1 && tie.cappedByGate[3] && !tie.cappedBySea[3]);
}

// Synthetic daily updates. Prices and sales are inputs; only prior LA feeds back.
void TestTenYearCapacityShocks() {
  v3::LogisticsCapacityParams p;
  p.k1 = 20.0;
  p.transportPerFreight = 0.05;
  p.beta = 1.0;
  p.maxLaStep = 0.10;
  const v3::StateCapacityInput source{1, 100.0};
  v3::StateCapacityInput dest{2, 15.0, 10.0}; // 100 free freight plus 20 per transport unit.
  dest.previousLa = 1.0;
  struct Year { double freight, supply; int64_t price, sales, expectedOrder; double expectedLa; };
  constexpr Year years[] = {
      {300, 15, 30, 100000, 10, 1},
      {800, 15, 30, 100000, 15, 0.5}, // freight surge
      {300, 15, 51, 100000,  0, 1},   // high price
      {300, 15, 30,      0,  0, 1},
      {300, 15, 30,  15000,  0, 1},   // exactly 2%
      {300,  0, 30, 100000,  0, 1.0 / 3},
      {300,  5, 30, 100000,  5, 2.0 / 3},
      {300, 10, 30, 100000, 10, 1},
      {300, 15, 30, 100000, 10, 1},
      {300, 15, 30, 100000, 10, 1},
  };
  int oversold = 0, invalidShare = 0, wrongOrder = 0, wrongLa = 0;
  for (const auto& y : years) {
    dest.availableTransportSupply = y.supply;
    dest.localTransPriceFixed = y.price * 100000;
    dest.stateOutputValueFixed = y.sales * 100000;
    const double startLa = *dest.previousLa;
    for (int day = 1; day <= 365; ++day) {
      auto result = v3::EvaluateLogisticsCapacity(p, {source, dest},
          {{1, 1, 0, y.freight}, {2, 1, y.freight, 0}}, {{1, 1, 2, y.freight, {{1, false}, {2, false}}}});
      if (!result) { CHECK(result.has_value()); return; }
      const auto& st = result->states.at(2);
      const auto order = st.plannedTransportFixed;
      oversold += order > y.supply * 100000;
      invalidShare += order > 0 && __int128(order) * y.price * 50 >= y.sales * 100000;
      wrongOrder += order != y.expectedOrder * 100000;
      const double reach = day * p.maxLaStep;
      wrongLa += !Near(st.rawLa, y.expectedLa) ||
                 !Near(st.dampedLa, std::clamp(y.expectedLa, startLa - reach, startLa + reach)) ||
                 !Near(st.finalPriceImpact, st.dampedLa);
      dest.previousLa = st.dampedLa;
    }
  }
  CHECK(oversold == 0);
  CHECK(invalidShare == 0);
  CHECK(wrongOrder == 0);
  CHECK(wrongLa == 0);
}

void TestWaveACapacityEdgeCases() {
  // 1. grossInfraFallback zero-out inside EvaluateLogisticsCapacity even with positive inputs.
  {
    v3::LogisticsCapacityParams p;
    p.k1 = 20.0;
    p.transportPerFreight = 0.05;
    v3::StateCapacityInput fallback{1, 100.0, 10.0, 5.0, true, 50.0, 0.80};
    auto res = v3::EvaluateLogisticsCapacity(p, {fallback}, {}, {});
    CHECK(res.has_value());
    if (res) {
      const auto& st = res->states.at(1);
      CHECK(st.grossInfraFallback);
      CHECK_NEAR(st.nonRailNetInfrastructure, 0.0, 1e-12);
      CHECK_NEAR(st.baseCapacity, 0.0, 1e-12);
      CHECK_NEAR(st.railCapacity, 0.0, 1e-12);
      CHECK_NEAR(st.totalCapacity, 0.0, 1e-12);
      CHECK(!st.seaCapacity.has_value());
    }
  }

  // 2. Equal-capacity boundary continuity: A(100) - B(b) - C(200) must stay 50/50 at b == 100.0.
  {
    v3::LogisticsCapacityParams p;
    p.k1 = 1.0;
    for (double b : {100.0, 100.0001, 140.0, 150.0}) {
      std::vector<v3::StateCapacityInput> states{{1, 100}, {2, b}, {3, 200}};
      std::vector<v3::StateEndpointDemand> demands{{1, 1, 0, 200}, {2, 1, 100, 0}, {3, 1, 100, 0}};
      std::vector<v3::LogisticsCandidateFlow> flows{
          {1, 1, 2, 100, {{1, false}, {2, false}}},
          {1, 1, 3, 100, {{1, false}, {2, false}, {3, false}}},
      };
      for (int rev = 0; rev < 2; ++rev) {
        auto res = v3::EvaluateLogisticsCapacity(p, states, demands, flows);
        CHECK(res.has_value());
        if (res) {
          CHECK_NEAR(res->flows[0].allocated, 50.0, 1e-8);
          CHECK_NEAR(res->flows[1].allocated, 50.0, 1e-8);
        }
        std::reverse(flows.begin(), flows.end());
      }
    }
  }

  // 3. Asymmetric cyclic interlock: uniquely tightest gate X(50) must still prefer P1 over P2.
  {
    v3::LogisticsCapacityParams p;
    p.k1 = 1.0;
    std::vector<v3::StateCapacityInput> states{{1, 100}, {2, 100}, {3, 50}, {4, 800}};
    std::vector<v3::LogisticsCandidateFlow> flows{
        {1, 3, 4, 50, {{3, false}, {2, false}, {4, false}}}, // P1 at X(3), P2 at B(2)
        {2, 1, 4, 50, {{1, false}, {3, false}, {4, false}}}, // P1 at A(1), P2 at X(3)
        {3, 2, 4, 100, {{2, false}, {1, false}, {4, false}}}, // P1 at B(2), P2 at A(1)
    };
    std::vector<v3::StateEndpointDemand> demands;
    for (const auto& f : flows) {
      demands.push_back({f.source, f.good, 0, f.quantity});
      demands.push_back({f.destination, f.good, f.quantity, 0});
    }
    for (int rev = 0; rev < 2; ++rev) {
      auto res = v3::EvaluateLogisticsCapacity(p, states, demands, flows);
      CHECK(res.has_value());
      if (res) {
        std::map<uint32_t, double> byGood;
        for (const auto& f : res->flows) {
          byGood[f.good] = f.allocated;
          CHECK_NEAR(f.allocated + f.lostLandCapacity + f.lostSeaAccess + f.lostTransitCapacity, f.requested, 1e-8);
        }
        CHECK_NEAR(byGood[1], 50.0, 1e-8);
        CHECK_NEAR(byGood[2], 0.0, 1e-8);
        CHECK_NEAR(byGood[3], 50.0, 1e-8);
        for (const auto& [id, st] : res->states) {
          CHECK(st.endpointCarried + st.transitCarried <= st.totalCapacity + 1e-8);
          CHECK_NEAR(st.FulfilledTotal() + st.unmet.Total(), st.TargetTotal(), 1e-8);
        }
      }
      std::reverse(flows.begin(), flows.end());
    }
  }

  // 4. Cycle-breaking pass must apply kEps tolerance when demand exceeds remaining by 1e-15.
  {
    std::vector<v3::detail::NormalizedFlow> flows(2);
    flows[0].endpointVisits = {{1, false}};
    flows[0].transitVisits = {{2, false}};
    flows[0].requested = 50.0 + 1e-15;
    flows[1].endpointVisits = {{2, false}};
    flows[1].transitVisits = {{1, false}};
    flows[1].requested = 50.0;
    v3::detail::GateBudgets budgets{{{1, 100.0}, {2, 100.0}}, {}, {}};
    auto r = v3::detail::RunProgressiveBottleneck(flows, budgets);
    CHECK(Near(r.allocated[0], flows[0].requested, 1e-12) && !r.cappedByGate[0]);
    CHECK(Near(r.allocated[1], flows[1].requested, 1e-12) && !r.cappedByGate[1]);
  }

  // 5. Legacy nodeToState fallback must check stateTerminals/stateAccess by state ID, not nodeToState[stateId].
  {
    v3::EconomySnapshot snap;
    snap.world = 1; snap.revision = 1;
    snap.goods = {{1, "grain", "staple", 1.0, false, "Grain", 1.0, false, true}};
    snap.orders = {
        {1, 10, 1, 1, 100000, 0},
        {2, 20, 1, 1, 0, 100000},
    };
    v3::SplineGraph g;
    g.nodes = {{0, 0, 0}, {1, 10, 0}}; // nodeIdx 1 collides with state ID 1
    g.byId = {{1000, 0}, {2000, 1}};
    g.edges = {{5, 0, 1, 0, 0, 0, 10.0f}};
    v3::FreightResult fr;
    fr.complete = true;
    fr.shipments = {{1, 2, 1, 1, 100000, 10.0, 10.0, 10.0, {{5, true}}}};
    std::vector<v3::StateEndpointDemand> demands;
    std::vector<v3::LogisticsCandidateFlow> flows;
    // Give node 1 an unrelated state ID 99 via stateTerminals while state 1 has no explicit terminal.
    snap.stateTerminals = {{99, 1}};
    v3::BuildLogisticsCapacityInputsFromFreight(snap, g, {}, fr, demands, flows);
    CHECK(flows.size() == 1);
    bool sawState1 = false;
    for (const auto& v : flows.front().visits) sawState1 |= (v.state == 1);
    CHECK(sawState1);
  }
}

} // namespace

int main() {
  TestVanilla115Fixture_BState();
  TestInfrastructureUsageAndNegativeNet();
  TestUnknownInputsFailClosed();
  TestBottleneckRemainingDemand();
  TestZeroTargetAndBidirectionalExporterLa();
  TestEndpointP1PriorityOverTransitP2();
  TestTransitReallocation();
  TestMultiGoodOrderIndependence();
  TestSeaGateAndBlockadeLandSubstitution();
  TestBetaZeroDampingAndSolverIntegration();
  TestDerivedMap48StateReplay();
  TestTenYearCapacityShocks();
  TestWaveACapacityEdgeCases();
  std::printf("logistics_capacity_tests: %d passed, %d failed\n", g_passed, g_failed);
  return g_failed == 0 ? 0 : 1;
}

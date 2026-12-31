#pragma once
#include "freight.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace v3 {

struct LogisticsCapacityParams {
  double k1 = 4.0;
  double transportPerFreight = 0.5;
  double seaAccessMin = 0.10;
  double beta = 0.0;
  double impactMin = 0.15;
  double laSmoothTarget = 0.0;
  double maxLaStep = 0.10;
  bool operator==(const LogisticsCapacityParams&) const = default;
  double RailPerTransport() const { return 1.0 / transportPerFreight; }
};

struct StateCapacityInput {
  uint32_t state = 0;
  std::optional<double> grossInfrastructure;
  double railInfrastructure = 0.0;
  double infrastructureUsage = 0.0;
  bool grossInfraFallback = false;
  double availableTransportSupply = 0.0;
  std::optional<double> seaAccessFactor;
  double basePriceImpact = 0.75;
  double scriptPriceModifiers = 0.0;
  double vanillaMarketAccess = 1.0;
  std::optional<double> previousLa;
  int64_t stateOutputValueFixed = 0;
  int64_t localTransPriceFixed = 0;
  bool priceImpactUnreliable = false;
};

// For positive fixed-point integers, 50 * quantity * price < sales * 1e5.
inline int64_t MaxTransportOrderFixed(int64_t sales, int64_t price) {
  if (sales <= 0 || price <= 0) return 0;
  const auto limit = (__int128(sales) * 100000 - 1) / (__int128(price) * 50);
  return int64_t(std::min<__int128>(limit, INT64_MAX));
}

inline int64_t LimitTransportOrderFixed(int64_t requested, int64_t transit, int64_t sales, int64_t price) {
  if (requested <= 0) return 0;
  const int64_t limit = MaxTransportOrderFixed(sales, price);
  // At the vanilla +70% price guard or the sales cap, only P2 may still be injected.
  if (requested > limit || price >= 5100000)
    return std::clamp<int64_t>(transit, 0, std::min(requested, limit));
  return requested;
}

struct StateEndpointDemand {
  uint32_t state = 0, good = 0;
  double targetIn = 0.0, targetOut = 0.0;
  double upstreamShortageIn = 0.0, upstreamShortageOut = 0.0;
  double disconnectedIn = 0.0, disconnectedOut = 0.0;
};

struct LogisticsStateVisit {
  uint32_t state = 0;
  bool usesSeaGate = false;
};

struct LogisticsCandidateFlow {
  uint32_t good = 0, source = 0, destination = 0;
  double quantity = 0.0;
  std::vector<LogisticsStateVisit> visits;
};

struct UnmetBreakdown {
  double upstreamShortage = 0.0;
  double disconnected = 0.0;
  double seaAccessCap = 0.0;
  double landCapacityCap = 0.0;
  double transitCapacityCap = 0.0;
  double Total() const {
    return upstreamShortage + disconnected + seaAccessCap + landCapacityCap + transitCapacityCap;
  }
};

struct StateCapacityOutcome {
  uint32_t state = 0;
  bool grossInfraFallback = false;
  double nonRailNetInfrastructure = 0.0;
  double baseCapacity = 0.0;
  double railCapacity = 0.0;
  double totalCapacity = 0.0;
  std::optional<double> seaCapacity;
  double endpointCarried = 0.0;
  double transitCarried = 0.0;
  double seaCarried = 0.0;
  double baseCarried = 0.0;
  double railCarried = 0.0;
  double estimatedTransportDemand = 0.0;
  int64_t plannedTransportFixed = 0;
  int64_t transitTransportFixed = 0;
  double transportGdpShare = 0.0;
  bool transportLimited = false;
  double targetIn = 0.0, targetOut = 0.0;
  double fulfilledIn = 0.0, fulfilledOut = 0.0;
  double rawLa = 1.0;
  double dampedLa = 1.0;
  double priceDelta = 0.0;
  double finalPriceImpact = 0.75;
  double effectivePriceWeight = 0.75;
  UnmetBreakdown unmet;
  bool priceImpactUnreliable = false;
  double TargetTotal() const { return targetIn + targetOut; }
  double FulfilledTotal() const { return fulfilledIn + fulfilledOut; }
};

// Subtracting a prorated shortage from the target can invent a tiny demand and zero LA.
inline double ShippableTarget(double fulfilled, const UnmetBreakdown& unmet) {
  return fulfilled + unmet.disconnected + unmet.seaAccessCap + unmet.landCapacityCap + unmet.transitCapacityCap;
}

struct FlowCapacityOutcome {
  uint32_t good = 0, source = 0, destination = 0;
  double requested = 0.0;
  double allocated = 0.0;
  double lostSeaAccess = 0.0;
  double lostLandCapacity = 0.0;
  double lostTransitCapacity = 0.0;
};

struct LogisticsCapacityReport {
  std::map<uint32_t, StateCapacityOutcome> states;
  std::vector<FlowCapacityOutcome> flows;
};

namespace detail {

struct NormalizedFlow {
  size_t originalIndex = 0;
  uint32_t good = 0, source = 0, destination = 0;
  double requested = 0.0;
  std::vector<LogisticsStateVisit> endpointVisits; // P1
  std::vector<LogisticsStateVisit> transitVisits;  // P2
};

struct GateBudgets {
  std::map<uint32_t, double> totalRem;
  std::map<uint32_t, double> seaRem;
  std::map<uint32_t, bool> seaStrictlySmaller;
};

struct BottleneckPassResult {
  std::vector<double> allocated;
  std::vector<bool> cappedBySea;
  std::vector<bool> cappedByGate;
};

// Settle a bottleneck only when every route can use its share there. A provisional
// reservation at another state must not permanently reduce this route's demand.
inline BottleneckPassResult RunProgressiveBottleneck(
    const std::vector<NormalizedFlow>& flows, const GateBudgets& budgets) {
  constexpr double kEps = 1e-12;
  const size_t n = flows.size();
  BottleneckPassResult res{std::vector<double>(n), std::vector<bool>(n), std::vector<bool>(n)};
  struct Gate {
    std::vector<std::pair<size_t, bool>> visits; // flow, transit
    double remaining = 0.0;
    double rate[2] = {};
  };
  std::map<std::pair<uint32_t, bool>, Gate> gates; // state, sea (total wins ties)
  for (size_t i = 0; i < n; ++i) {
    res.allocated[i] = flows[i].requested;
    if (flows[i].requested <= kEps) continue;
    for (bool transit : {false, true}) {
      for (const auto& v : transit ? flows[i].transitVisits : flows[i].endpointVisits) {
        gates[{v.state, false}].visits.emplace_back(i, transit);
        if (v.usesSeaGate) gates[{v.state, true}].visits.emplace_back(i, transit);
      }
    }
  }
  for (auto& [key, gate] : gates) {
    gate.remaining = (key.second ? budgets.seaRem : budgets.totalRem).at(key.first);
  }

  std::vector<bool> done(n);
  std::vector<double> share(n);
  while (!gates.empty()) {
    std::fill(share.begin(), share.end(), 1.0);
    auto tightest = gates.end();
    double ratio = 1.0;
    for (auto it = gates.begin(); it != gates.end();) {
      auto& gate = it->second;
      double demand[2] = {};
      // Re-sum pending requests in canonical order to preserve small quantities.
      std::erase_if(gate.visits, [&](const auto& visit) {
        const auto [i, transit] = visit;
        if (done[i]) gate.remaining = std::max(0.0, gate.remaining - res.allocated[i]);
        else demand[transit] += flows[i].requested;
        return bool(done[i]);
      });
      if (gate.visits.empty()) {
        it = gates.erase(it);
        continue;
      }
      double left = gate.remaining;
      for (bool transit : {false, true}) {
        const double need = demand[transit];
        gate.rate[transit] = need <= left + kEps ? 1.0 : left / need;
        left = std::max(0.0, left - need);
      }
      for (const auto& [i, transit] : gate.visits)
        share[i] = std::min(share[i], gate.rate[transit]);
      const double total = demand[0] + demand[1];
      if (total > gate.remaining + kEps && gate.remaining / total < ratio) {
        ratio = gate.remaining / total;
        tightest = it;
      }
      ++it;
    }
    if (tightest == gates.end()) break;

    auto settle = [&] {
      bool progress = false;
      for (const auto& [key, gate] : gates) {
        const bool settled = std::all_of(gate.visits.begin(), gate.visits.end(), [&](const auto& visit) {
          const double r = share[visit.first];
          return r < 0.0 || r == gate.rate[visit.second];
        });
        for (const auto& [i, transit] : gate.visits) {
          if (done[i] || share[i] < 0.0 || (!settled && share[i] < 1.0)) continue;
          done[i] = progress = true;
          res.allocated[i] *= share[i];
          res.cappedByGate[i] = share[i] < 1.0;
          res.cappedBySea[i] = res.cappedByGate[i] && key.second;
        }
      }
      return progress;
    };
    if (settle()) continue;

    // A looser gate covering a subset of the same routes must not reserve
    // capacity for endpoints before the tighter gate splits its demand.
    auto coversGate = [&](const std::pair<uint32_t, bool>& selfKey, const Gate& gate, bool strictOnly) {
      // Any covering gate must occur on the first pending route.
      const auto& first = flows[gate.visits.front().first];
      auto covers = [&](const LogisticsStateVisit& v) {
        for (bool sea : {false, true}) {
          if (sea && !v.usesSeaGate) break;
          const std::pair<uint32_t, bool> key{v.state, sea};
          if (key == selfKey) continue;
          const auto it = gates.find(key);
          if (it == gates.end()) continue;
          const bool equalRem = !strictOnly && it->second.remaining <= gate.remaining + kEps &&
                                gate.rate[1] < 1.0;
          if (!strictOnly && it->second.remaining >= gate.remaining && !equalRem) continue;
          if (strictOnly && it->second.remaining >= gate.remaining) continue;
          const auto& routes = it->second.visits;
          if (routes.size() < gate.visits.size()) continue;
          // Two-pointer check: containment by flow ID plus whether every covered
          // visit is P1 at the covering gate (so even unrelated P2 flows at the
          // covering gate cannot violate equal-capacity symmetry).
          size_t ri = 0;
          bool included = true, allCoveredP1 = true;
          for (const auto& gv : gate.visits) {
            while (ri < routes.size() && routes[ri].first < gv.first) ++ri;
            if (ri == routes.size() || routes[ri].first != gv.first) {
              included = false;
              break;
            }
            if (routes[ri].second) allCoveredP1 = false;
            ++ri;
          }
          if (!included) continue;
          if (it->second.remaining < gate.remaining ||
              (equalRem && (it->second.rate[1] >= 1.0 || allCoveredP1))) {
            return true;
          }
        }
        return false;
      };
      return std::any_of(first.endpointVisits.begin(), first.endpointVisits.end(), covers) ||
             std::any_of(first.transitVisits.begin(), first.transitVisits.end(), covers);
    };
    // In a cycle, first serve routes that can advance without displacing
    // another state's pending endpoint demand.
    std::fill(share.begin(), share.end(), 1.0);
    for (const auto& [key, gate] : gates) {
      if (gate.rate[1] < 1.0 &&
          std::any_of(gate.visits.begin(), gate.visits.end(), [](const auto& v) { return !v.second; }) &&
          !coversGate(key, gate, false))
        for (const auto& [i, transit] : gate.visits) if (transit) share[i] = -1.0;
    }
    for (auto& [key, gate] : gates) {
      double demand = 0.0;
      for (const auto& [i, transit] : gate.visits) if (share[i] >= 0.0) demand += flows[i].requested;
      gate.rate[0] = gate.rate[1] = demand <= gate.remaining + kEps ? 1.0 : gate.remaining / demand;
      for (const auto& [i, transit] : gate.visits) share[i] = std::min(share[i], gate.rate[0]);
    }
    if (settle()) continue;
    if (std::erase_if(gates, [&](const auto& entry) { return coversGate(entry.first, entry.second, true); })) continue;

    // Cyclic reservations: when one physical state is uniquely tightest and its
    // P1-first rates satisfy every other gate, honor P1 priority on that gate.
    // Otherwise grant the safe minimum ratio to all its routes (preserving
    // order-independent fairness on symmetric cyclic ties).
    const bool uniqueTightest = std::none_of(gates.begin(), gates.end(), [&](const auto& entry) {
      if (entry.first.first == tightest->first.first) return false;
      double total = 0.0;
      for (const auto& [i, transit] : entry.second.visits) total += flows[i].requested;
      return total > entry.second.remaining + kEps && entry.second.remaining / total <= ratio + kEps;
    });
    double p1Demand = 0.0, p2Demand = 0.0;
    for (const auto& [i, transit] : tightest->second.visits)
      (transit ? p2Demand : p1Demand) += flows[i].requested;
    const double p1Rate = p1Demand <= tightest->second.remaining + kEps ? 1.0 : tightest->second.remaining / p1Demand;
    const double p2Left = std::max(0.0, tightest->second.remaining - p1Demand);
    const double p2Rate = p2Demand <= p2Left + kEps ? 1.0 : p2Left / p2Demand;
    bool prioritySafe = uniqueTightest;
    if (prioritySafe) {
      std::unordered_map<size_t, double> grant;
      for (const auto& [i, transit] : tightest->second.visits)
        grant[i] = flows[i].requested * (transit ? p2Rate : p1Rate);
      for (const auto& [key, gate] : gates) {
        double used = 0.0;
        for (const auto& [i, transit] : gate.visits) {
          if (auto found = grant.find(i); found != grant.end()) used += found->second;
        }
        if (used > gate.remaining + kEps) {
          prioritySafe = false;
          break;
        }
      }
    }
    for (const auto& [i, transit] : tightest->second.visits) {
      const double rate = prioritySafe ? (transit ? p2Rate : p1Rate) : ratio;
      done[i] = true;
      res.cappedByGate[i] = rate < 1.0;
      res.cappedBySea[i] = res.cappedByGate[i] && tightest->first.second;
      res.allocated[i] *= rate;
    }
  }
  return res;
}

inline void RecordCarried(LogisticsCapacityReport& report, const NormalizedFlow& flow, double amount) {
  report.states.at(flow.source).fulfilledOut += amount;
  report.states.at(flow.destination).fulfilledIn += amount;
  for (const auto& v : flow.endpointVisits) {
    auto& st = report.states.at(v.state);
    st.endpointCarried += amount;
    if (v.usesSeaGate) st.seaCarried += amount;
  }
  for (const auto& v : flow.transitVisits) {
    auto& st = report.states.at(v.state);
    st.transitCarried += amount;
    if (v.usesSeaGate) st.seaCarried += amount;
  }
}

// Attribute the remaining demand only after every sibling's endpoint usage is known.
inline void RecordCapacityLoss(LogisticsCapacityReport& report, FlowCapacityOutcome& f, double seaRoom) {
  auto& src = report.states.at(f.source);
  auto& dst = report.states.at(f.destination);
  const double remaining = std::max(0.0, f.requested - f.allocated);
  const double afterSea = std::clamp(seaRoom, 0.0, remaining);
  const double totalRoom = std::min(src.totalCapacity - src.endpointCarried,
                                    dst.totalCapacity - dst.endpointCarried);
  f.lostSeaAccess = remaining - afterSea;
  f.lostTransitCapacity = std::clamp(totalRoom, 0.0, afterSea);
  f.lostLandCapacity = afterSea - f.lostTransitCapacity;
  for (auto* st : {&src, &dst}) {
    st->unmet.seaAccessCap += f.lostSeaAccess;
    st->unmet.landCapacityCap += f.lostLandCapacity;
    st->unmet.transitCapacityCap += f.lostTransitCapacity;
  }
}

inline void FinalizeLogisticsState(const LogisticsCapacityParams& params,
                                   const StateCapacityInput& inp, StateCapacityOutcome& st) {
  const double totalUsed = st.endpointCarried + st.transitCarried;
  st.baseCarried = std::min(totalUsed, st.baseCapacity);
  st.railCarried = std::max(0.0, totalUsed - st.baseCapacity);
  st.estimatedTransportDemand =
      std::min(std::max(0.0, inp.availableTransportSupply), st.railCarried * params.transportPerFreight);

  const double freeBaseAfterP1 = std::max(0.0, st.baseCapacity - st.endpointCarried);
  const double p2RailCarried = std::max(0.0, st.transitCarried - freeBaseAfterP1);
  auto fixedDemand = [](double amount) -> int64_t {
    const double scaled = amount * 100000.0;
    return scaled > 0 && scaled < double(INT64_MAX) ? int64_t(scaled) : 0;
  };
  const auto requested = fixedDemand(st.estimatedTransportDemand);
  st.transitTransportFixed = std::min(requested, fixedDemand(p2RailCarried * params.transportPerFreight));
  st.plannedTransportFixed = LimitTransportOrderFixed(requested, st.transitTransportFixed,
                                                     inp.stateOutputValueFixed, inp.localTransPriceFixed);
  st.transportLimited = st.plannedTransportFixed < requested;
  st.transportGdpShare = 0.0;
  if (st.plannedTransportFixed > 0) {
    st.transportGdpShare = (double(st.plannedTransportFixed) / 100000.0) *
                           double(inp.localTransPriceFixed) / double(inp.stateOutputValueFixed);
  }

  const double shippableTarget = ShippableTarget(st.FulfilledTotal(), st.unmet);
  st.rawLa = (shippableTarget <= 1e-12)
                 ? 1.0
                 : std::clamp((st.FulfilledTotal() + params.laSmoothTarget) /
                                  (shippableTarget + params.laSmoothTarget),
                              0.0, 1.0);
  st.dampedLa = inp.previousLa.has_value()
                    ? std::clamp(st.rawLa, *inp.previousLa - params.maxLaStep,
                                 *inp.previousLa + params.maxLaStep)
                    : st.rawLa;
  st.priceDelta = params.beta * (st.dampedLa - inp.basePriceImpact);
  const double vanillaImpact = std::clamp(inp.basePriceImpact + inp.scriptPriceModifiers, 0.0, 1.0);
  if (params.beta == 0.0) {
    st.finalPriceImpact = vanillaImpact;
  } else {
    const double floorImpact = params.beta * params.impactMin;
    st.finalPriceImpact =
        std::clamp(inp.basePriceImpact + inp.scriptPriceModifiers + st.priceDelta, floorImpact, 1.0);
  }
  st.effectivePriceWeight = inp.vanillaMarketAccess * st.finalPriceImpact;
}

} // namespace detail

inline std::optional<LogisticsCapacityReport> EvaluateLogisticsCapacity(
    const LogisticsCapacityParams& params,
    const std::vector<StateCapacityInput>& states,
    const std::vector<StateEndpointDemand>& demands,
    const std::vector<LogisticsCandidateFlow>& flows,
    std::string* error = nullptr) {
  auto fail = [&](const char* msg) -> std::optional<LogisticsCapacityReport> {
    if (error) *error = msg;
    return std::nullopt;
  };
  if (!std::isfinite(params.k1) || params.k1 < 0.0) return fail("invalid k1");
  if (!std::isfinite(params.transportPerFreight) || params.transportPerFreight <= 0.0) {
    return fail("invalid transportPerFreight");
  }
  if (!std::isfinite(params.seaAccessMin) || params.seaAccessMin < 0.0 || params.seaAccessMin > 1.0) {
    return fail("invalid seaAccessMin");
  }
  if (!std::isfinite(params.beta) || params.beta < 0.0 || params.beta > 1.0) return fail("invalid beta");
  if (!std::isfinite(params.impactMin) || params.impactMin < 0.0 || params.impactMin > 1.0) {
    return fail("invalid impactMin");
  }
  if (!std::isfinite(params.laSmoothTarget) || params.laSmoothTarget < 0.0) {
    return fail("invalid laSmoothTarget");
  }
  if (!std::isfinite(params.maxLaStep) || params.maxLaStep < 0.0) return fail("invalid maxLaStep");

  LogisticsCapacityReport out;
  std::map<uint32_t, StateCapacityInput> inputByState;
  detail::GateBudgets baseBudgets;

  for (const auto& s : states) {
    if (out.states.count(s.state)) return fail("duplicate state capacity input");
    if (!s.grossInfrastructure.has_value() || !std::isfinite(*s.grossInfrastructure)) {
      return fail("missing or non-finite grossInfrastructure");
    }
    if (!std::isfinite(s.railInfrastructure) || s.railInfrastructure < 0.0) {
      return fail("invalid railInfrastructure");
    }
    if (!std::isfinite(s.infrastructureUsage) || s.infrastructureUsage < 0.0) {
      return fail("invalid infrastructureUsage");
    }
    if (!std::isfinite(s.availableTransportSupply)) return fail("non-finite availableTransportSupply");
    if (!std::isfinite(s.basePriceImpact) || s.basePriceImpact < 0.0 || s.basePriceImpact > 1.0) {
      return fail("invalid basePriceImpact");
    }
    if (!std::isfinite(s.scriptPriceModifiers)) return fail("non-finite scriptPriceModifiers");
    if (!std::isfinite(s.vanillaMarketAccess) || s.vanillaMarketAccess < 0.0 || s.vanillaMarketAccess > 1.0) {
      return fail("invalid vanillaMarketAccess");
    }
    if (s.previousLa.has_value() &&
        (!std::isfinite(*s.previousLa) || *s.previousLa < 0.0 || *s.previousLa > 1.0)) {
      return fail("invalid previousLa");
    }
    if (s.seaAccessFactor.has_value() &&
        (!std::isfinite(*s.seaAccessFactor) || *s.seaAccessFactor < 0.0 || *s.seaAccessFactor > 1.0)) {
      return fail("invalid seaAccessFactor");
    }

    StateCapacityOutcome row;
    row.state = s.state;
    row.grossInfraFallback = s.grossInfraFallback;
    row.priceImpactUnreliable = s.priceImpactUnreliable;
    if (s.grossInfraFallback) {
      row.nonRailNetInfrastructure = 0.0;
      row.baseCapacity = 0.0;
      row.railCapacity = 0.0;
      row.totalCapacity = 0.0;
      baseBudgets.totalRem[s.state] = 0.0;
      row.seaCapacity = std::nullopt;
    } else {
      const double deductions = s.railInfrastructure + s.infrastructureUsage;
      row.nonRailNetInfrastructure = std::max(0.0, *s.grossInfrastructure - deductions);
      row.baseCapacity = row.nonRailNetInfrastructure * params.k1;
      row.railCapacity = std::max(0.0, s.availableTransportSupply) * params.RailPerTransport();
      row.totalCapacity = row.baseCapacity + row.railCapacity;
      baseBudgets.totalRem[s.state] = row.totalCapacity;
      if (s.seaAccessFactor.has_value()) {
        const double fSea = std::clamp(*s.seaAccessFactor, params.seaAccessMin, 1.0);
        row.seaCapacity = row.totalCapacity * fSea;
        baseBudgets.seaRem[s.state] = *row.seaCapacity;
        baseBudgets.seaStrictlySmaller[s.state] = (*row.seaCapacity < row.totalCapacity - 1e-9);
      }
    }
    inputByState[s.state] = s;
    out.states[s.state] = row;
  }

  for (const auto& d : demands) {
    auto it = out.states.find(d.state);
    if (it == out.states.end()) return fail("demand references unknown state");
    const double vals[] = {d.targetIn, d.targetOut, d.upstreamShortageIn, d.upstreamShortageOut,
                           d.disconnectedIn, d.disconnectedOut};
    for (double v : vals) {
      if (!std::isfinite(v) || v < 0.0) return fail("negative or non-finite endpoint demand");
    }
    it->second.targetIn += d.targetIn;
    it->second.targetOut += d.targetOut;
    it->second.unmet.upstreamShortage += d.upstreamShortageIn + d.upstreamShortageOut;
    it->second.unmet.disconnected += d.disconnectedIn + d.disconnectedOut;
  }

  std::vector<detail::NormalizedFlow> work;
  work.reserve(flows.size());
  for (size_t idx = 0; idx < flows.size(); ++idx) {
    const auto& f = flows[idx];
    if (!std::isfinite(f.quantity) || f.quantity < 0.0) return fail("invalid flow quantity");
    if (!out.states.count(f.source) || !out.states.count(f.destination)) {
      return fail("flow endpoint references unknown state");
    }
    std::map<uint32_t, bool> mergedVisits;
    mergedVisits[f.source] = false;
    mergedVisits[f.destination] = false;
    for (const auto& v : f.visits) {
      auto sit = out.states.find(v.state);
      if (sit == out.states.end()) return fail("flow visit references unknown state");
      if (v.usesSeaGate && !sit->second.seaCapacity.has_value()) {
        return fail("sea flow touches state without seaAccessFactor");
      }
      mergedVisits[v.state] = mergedVisits[v.state] || v.usesSeaGate;
    }
    detail::NormalizedFlow nf;
    nf.originalIndex = idx;
    nf.good = f.good;
    nf.source = f.source;
    nf.destination = f.destination;
    nf.requested = f.quantity;
    for (const auto& [st, sea] : mergedVisits) {
      if (st == f.source || st == f.destination) {
        nf.endpointVisits.push_back({st, sea});
      } else {
        nf.transitVisits.push_back({st, sea});
      }
    }
    work.push_back(std::move(nf));
  }

  // Canonical sort guarantees identical FP summation order under any input permutation.
  std::sort(work.begin(), work.end(), [](const detail::NormalizedFlow& a, const detail::NormalizedFlow& b) {
    if (a.good != b.good) return a.good < b.good;
    if (a.source != b.source) return a.source < b.source;
    if (a.destination != b.destination) return a.destination < b.destination;
    return a.requested < b.requested;
  });

  const size_t n = work.size();
  const auto finalAlloc = detail::RunProgressiveBottleneck(work, baseBudgets).allocated;

  // Exact per-flow loss attribution against converged sibling P1 usage + state accounting.
  std::map<uint32_t, double> seaP1Used;
  for (size_t i = 0; i < n; ++i) {
    detail::RecordCarried(out, work[i], finalAlloc[i]);
    for (const auto& v : work[i].endpointVisits) {
      if (v.usesSeaGate) seaP1Used[v.state] += finalAlloc[i];
    }
  }

  out.flows.resize(n);
  for (size_t i = 0; i < n; ++i) {
    const auto& nf = work[i];
    double seaRoom = nf.requested;
    for (const auto& v : nf.endpointVisits) {
      if (v.usesSeaGate && baseBudgets.seaStrictlySmaller[v.state])
        seaRoom = std::min(seaRoom, baseBudgets.seaRem[v.state] - seaP1Used[v.state]);
    }
    auto& fo = out.flows[nf.originalIndex];
    fo = {nf.good, nf.source, nf.destination, nf.requested, finalAlloc[i]};
    detail::RecordCapacityLoss(out, fo, seaRoom);
  }

  for (auto& [sid, st] : out.states) {
    detail::FinalizeLogisticsState(params, inputByState.at(sid), st);
  }

  if (error) error->clear();
  return out;
}

// Converts an AllocateFreight MCMF result into Stage 1 endpoint demands + candidate flows.
inline void BuildLogisticsCapacityInputsFromFreight(
    const EconomySnapshot& snapshot,
    const SplineGraph& graph,
    const std::unordered_set<uint32_t>& seaEdgeIds,
    const FreightResult& result,
    std::vector<StateEndpointDemand>& outDemands,
    std::vector<LogisticsCandidateFlow>& outFlows,
    const std::map<uint32_t, std::vector<uint32_t>>& stateAccess = {}) {
  outDemands.clear();
  outFlows.clear();

  std::unordered_map<uint32_t, double> freightPerOrder;
  std::unordered_set<uint32_t> eligibleGoods;
  for (const auto& g : snapshot.goods) {
    if (!g.freightIntermediary && g.tradeable && g.freightPerOrder > 0.0 &&
        std::isfinite(g.freightPerOrder)) {
      freightPerOrder[g.id] = g.freightPerOrder;
      eligibleGoods.insert(g.id);
    }
  }

  struct MarketGoodKey {
    uint32_t market = 0, good = 0;
    bool operator<(const MarketGoodKey& o) const {
      return market != o.market ? market < o.market : good < o.good;
    }
  };
  std::map<MarketGoodKey, std::vector<const FreightBalance*>> grouped;
  for (const auto& b : result.balances) {
    if (eligibleGoods.count(b.good)) grouped[{b.market, b.good}].push_back(&b);
  }

  for (const auto& [mg, rows] : grouped) {
    const double coeff = freightPerOrder[mg.good] / static_cast<double>(kQuantityScale);
    double unroutedExpSum = 0.0, unroutedImpSum = 0.0;
    for (const auto* b : rows) {
      unroutedExpSum += std::max<int64_t>(0, b->availableExport - b->allocatedExport) * coeff;
      unroutedImpSum += std::max<int64_t>(0, b->targetImport - b->allocatedImport) * coeff;
    }
    const double disconnectedPair = std::min(unroutedExpSum, unroutedImpSum);
    const double upstreamImpPool = std::max(0.0, unroutedImpSum - disconnectedPair);
    const double upstreamExpPool = std::max(0.0, unroutedExpSum - disconnectedPair);

    for (const auto* b : rows) {
      const double targetIn = std::max<int64_t>(0, b->targetImport) * coeff;
      const double targetOut = std::max<int64_t>(0, b->availableExport) * coeff;
      const double gapIn = std::max<int64_t>(0, b->targetImport - b->allocatedImport) * coeff;
      const double gapOut = std::max<int64_t>(0, b->availableExport - b->allocatedExport) * coeff;
      StateEndpointDemand d;
      d.state = b->state;
      d.good = b->good;
      d.targetIn = targetIn;
      d.targetOut = targetOut;
      if (unroutedImpSum > 1e-12 && gapIn > 0.0) {
        const double share = gapIn / unroutedImpSum;
        d.disconnectedIn = disconnectedPair * share;
        d.upstreamShortageIn = upstreamImpPool * share;
      }
      if (unroutedExpSum > 1e-12 && gapOut > 0.0) {
        const double share = gapOut / unroutedExpSum;
        d.disconnectedOut = disconnectedPair * share;
        d.upstreamShortageOut = upstreamExpPool * share;
      }
      outDemands.push_back(d);
    }
  }

  std::unordered_map<uint32_t, uint32_t> nodeToState;
  for (const auto& [st, nodeIdx] : snapshot.stateTerminals) nodeToState[nodeIdx] = st;
  for (const auto& [st, nodes] : stateAccess) {
    for (uint32_t nodeIdx : nodes) nodeToState[nodeIdx] = st;
  }
  for (const auto& ord : snapshot.orders) {
    if (ord.region == UINT32_MAX || snapshot.stateTerminals.count(ord.state) ||
        stateAccess.count(ord.state)) continue;
    auto it = graph.byId.find(ord.region * 100u);
    if (it != graph.byId.end()) nodeToState.emplace(it->second, ord.state);
  }
  std::unordered_map<uint32_t, const SplineEdge*> edgeById;
  for (const auto& e : graph.edges) edgeById[e.id] = &e;

  for (const auto& sh : result.shipments) {
    if (!eligibleGoods.count(sh.good) || sh.quantity <= 0) continue;
    const double qty =
        (static_cast<double>(sh.quantity) / static_cast<double>(kQuantityScale)) * freightPerOrder[sh.good];
    LogisticsCandidateFlow cf;
    cf.good = sh.good;
    cf.source = sh.source;
    cf.destination = sh.destination;
    cf.quantity = qty;
    cf.visits.push_back({sh.source, false});
    for (const auto& step : sh.route) {
      auto eit = edgeById.find(step.id);
      if (eit == edgeById.end()) continue;
      const SplineEdge* e = eit->second;
      const bool isSea = seaEdgeIds.count(e->id) > 0 || e->type == 2 || e->type == 3;
      const uint32_t u = step.forward ? e->from : e->to;
      const uint32_t v = step.forward ? e->to : e->from;
      if (auto uit = nodeToState.find(u); uit != nodeToState.end()) {
        cf.visits.push_back({uit->second, isSea});
      }
      if (auto vit = nodeToState.find(v); vit != nodeToState.end()) {
        cf.visits.push_back({vit->second, isSea});
      }
    }
    cf.visits.push_back({sh.destination, false});
    outFlows.push_back(std::move(cf));
  }
}

} // namespace v3

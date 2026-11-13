#pragma once
#include "logistics_capacity.h"
#include "native_state_capacity.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>

namespace v3 {

struct StateEconomyWriteEntry {
  int64_t priceDeltaFixed = 0;          // 1e5 fixed-point delta added to raw price_impact
  int64_t floorImpactFixed = 0;         // 1e5 fixed-point beta * impactMin floor
  int64_t settledTransportFixed = 0;    // 1e5 fixed-point D_trans buy orders injected into +0x258 & +0x68
  bool scheme3AFallback = false;
};

struct EconomyWritePlan {
  uint64_t world = 0;
  uint64_t nativeWorld = 0;
  uint64_t revision = 0;
  bool priceWriteEnabled = false;       // Stage 2B: beta > 0
  bool settleWriteEnabled = false;      // Stage 3: Scheme 3B controlled buy-order write
  double beta = 0.0;
  uint16_t priceImpactModId = 0xFFFF;
  uint32_t transportationGoodId = UINT32_MAX;
  std::map<uint32_t, StateEconomyWriteEntry> states;
};

inline EconomyWritePlan BuildEconomyWritePlan(
    uint64_t world, uint64_t nativeWorld, uint64_t revision,
    const LogisticsCapacityParams& params,
    const LogisticsCapacityReport& report,
    uint16_t priceImpactModId,
    uint32_t transportationGoodId,
    bool enablePriceWrite,
    bool enableSettleWrite) {
  EconomyWritePlan plan;
  plan.world = world;
  plan.nativeWorld = nativeWorld;
  plan.revision = revision;
  plan.beta = std::clamp(params.beta, 0.0, 1.0);
  plan.priceWriteEnabled = enablePriceWrite && plan.beta > 0.0 && priceImpactModId != 0xFFFF;
  plan.settleWriteEnabled = enableSettleWrite && transportationGoodId != UINT32_MAX;
  plan.priceImpactModId = priceImpactModId;
  plan.transportationGoodId = transportationGoodId;
  if (!plan.priceWriteEnabled && !plan.settleWriteEnabled) return plan;

  const int64_t floorFixed = static_cast<int64_t>(
      std::llround(std::clamp(plan.beta * params.impactMin, 0.0, 1.0) * 100000.0));
  for (const auto& [stateId, st] : report.states) {
    StateEconomyWriteEntry entry;
    entry.priceDeltaFixed = static_cast<int64_t>(std::llround(st.priceDelta * 100000.0));
    entry.floorImpactFixed = floorFixed;
    entry.settledTransportFixed = plan.settleWriteEnabled
        ? std::max<int64_t>(0, static_cast<int64_t>(std::llround(st.settledTransportDemand * 100000.0)))
        : 0;
    entry.scheme3AFallback = st.scheme3AFallback;
    plan.states.emplace(stateId, entry);
  }
  return plan;
}

inline int64_t ApplyControlledPriceImpactFixed(
    int64_t rawModifierSumFixed, const StateEconomyWriteEntry& entry) {
  const int64_t lo = std::clamp<int64_t>(entry.floorImpactFixed, 0, 100000);
  return std::clamp<int64_t>(rawModifierSumFixed + entry.priceDeltaFixed, lo, 100000);
}

// Validates that `stateMarketData` (`CState + 0x18`) belongs to a live `CState` in `expectedNativeWorld`
// and that the session is single-player (`[root + 0x608] + 0x148 == 0`, verified at 0xda7987 in 1.15).
inline bool ValidateLiveStateMarketWriteTarget(
    const GoodsMemoryReader& read, uint64_t module, uint64_t expectedNativeWorld,
    uint64_t stateMarketData, uint32_t* outStateId) {
  if (!read || !module || !expectedNativeWorld || stateMarketData < 0x10018 || !outStateId) return false;
  auto field = [&](uint64_t p, uint64_t off, auto& v) {
    return p && off <= UINT64_MAX - p && sizeof(v) <= UINT64_MAX - (p + off) && read(p + off, &v, sizeof(v));
  };
  uint64_t root = 0, rootVt = 0, machine = 0, world = 0;
  uint32_t phase = 0;
  uint8_t isMultiplayer = 1;
  if (!field(module, 0x05C3EF90ull, root) || !field(root, 0, rootVt) || rootVt != module + 0x04689518ull ||
      !field(root, 0x588, phase) || phase != 4 ||
      !field(root, 0x608, machine) || !field(machine, 0x120, world) || world != expectedNativeWorld ||
      !field(machine, 0x148, isMultiplayer) || isMultiplayer != 0) {
    return false;
  }
  const uint64_t stateObj = stateMarketData - 0x18;
  uint64_t stateVt = 0;
  uint32_t stateId = UINT32_MAX;
  if (!field(stateObj, 0, stateVt) || stateVt != module + 0x046E3868ull ||
      !field(stateObj, 8, stateId) || stateId == UINT32_MAX) {
    return false;
  }
  if (ReadNativeStateObject(read, module, stateId) != stateObj) return false;
  *outStateId = stateId;
  return true;
}

class EconomyWriteRegistry {
 public:
  void SetPlan(std::shared_ptr<const EconomyWritePlan> plan) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_plan = std::move(plan);
  }
  void Clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_plan.reset();
  }
  std::shared_ptr<const EconomyWritePlan> CurrentPlan() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_plan;
  }
 private:
  mutable std::mutex m_mutex;
  std::shared_ptr<const EconomyWritePlan> m_plan;
};

} // namespace v3

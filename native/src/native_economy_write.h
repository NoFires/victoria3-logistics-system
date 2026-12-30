#pragma once
#include "profile.h"
#include "logistics_capacity.h"
#include "native_state_capacity.h"
#include "native_snapshot.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string_view>

namespace v3 {

struct EconomySettings {
  float economyBeta = 1.0f;
  bool economySettle = true;
  float economyK1 = 20.0f;
  float economyTransportPerFreight = 0.05f;
  float economyImpactMin = 0.15f;
  float economyMaxLaStep = 0.10f;

  LogisticsCapacityParams CapacityParams() const {
    LogisticsCapacityParams params;
    params.k1 = std::max(0.0, double(economyK1));
    params.transportPerFreight = std::clamp(double(economyTransportPerFreight), 0.01, 100.0);
    params.beta = std::clamp(double(economyBeta), 0.0, 1.0);
    params.impactMin = std::clamp(double(economyImpactMin), 0.0, 1.0);
    params.maxLaStep = std::clamp(double(economyMaxLaStep), 0.01, 1.0);
    return params;
  }

  void Read(std::string_view key, std::string_view text) {
    auto number = [&](float lo, float hi, float fallback) {
      float value = 0;
      const auto end = text.data() + text.size();
      const auto parsed = std::from_chars(text.data(), end, value);
      return parsed.ec == std::errc{} && parsed.ptr == end && std::isfinite(value) &&
             value >= lo && value <= hi ? value : fallback;
    };
    const EconomySettings defaults;
    if (key == "economy_beta") economyBeta = number(0, 1, defaults.economyBeta);
    else if (key == "economy_settle") {
      if (text == "1") economySettle = true;
      else if (text == "0") economySettle = false;
      else economySettle = defaults.economySettle;
    }
    else if (key == "economy_k1") economyK1 = number(0, std::numeric_limits<float>::max(), defaults.economyK1);
    else if (key == "economy_c_trans") economyTransportPerFreight = number(0.01f, 100, defaults.economyTransportPerFreight);
    else if (key == "economy_impact_min") economyImpactMin = number(0, 1, defaults.economyImpactMin);
    else if (key == "economy_max_la_step") economyMaxLaStep = number(0.01f, 1, defaults.economyMaxLaStep);
  }
};

struct StateEconomyWriteEntry {
  int64_t priceDeltaFixed = 0;          // 1e5 fixed-point delta added to raw price_impact
  int64_t floorImpactFixed = 0;         // 1e5 fixed-point beta * impactMin floor
  int64_t settledTransportFixed = 0;    // 1e5 fixed-point D_trans buy orders injected into +0x258 & +0x68
  bool transportLimited = false;
  int64_t transitTransportFixed = 0;
};

inline int64_t LiveTransportOrderFixed(const GoodsMemoryReader& read, uint64_t state, uint32_t count,
                                       uint32_t good, const StateEconomyWriteEntry& order) {
  if (!read || !state || state > UINT64_MAX - (kStateOffLocalPrices + 0x30) || good >= count ||
      count > 128 || order.settledTransportFixed <= 0) return 0;
  // After native rebuild, +0x80 includes +0x170 plus modifier and other buy orders.
  detail::GoodsValues sell, buy, totalBuy, buildingSell, prices;
  if (!detail::ReadGoodsCounterValues(read, state + 0xD0, count, sell) ||
      !detail::ReadGoodsCounterValues(read, state + 0x170, count, buy) ||
      !detail::ReadGoodsCounterValues(read, state + 0x80, count, totalBuy)) return 0;
  const auto reserved = std::max(buy[good], totalBuy[good]);
  if (sell[good] <= reserved ||
      !detail::ReadGoodsCounterValues(read, state + 0x1D0, count, buildingSell) ||
      !detail::ReadGoodsCounterValues(read, state + kStateOffLocalPrices, count, prices)) return 0;
  const auto sales = detail::BuildingSalesFixed(buildingSell, prices, count);
  return std::min(sell[good] - reserved, LimitTransportOrderFixed(
      order.settledTransportFixed, order.transitTransportFixed, sales, prices[good]));
}

struct EconomyWritePlan {
  uint64_t world = 0;
  uint64_t nativeWorld = 0;
  uint64_t revision = 0;
  bool priceWriteEnabled = false;       // Stage 2B: beta > 0
  bool settleWriteEnabled = false;      // Stage 3: Scheme 3B controlled buy-order write
  double beta = 0.0;
  uint16_t priceImpactModId = 0xFFFF;
  uint32_t transportationGoodId = UINT32_MAX;
  uint32_t goodCount = 0;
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
    if (plan.settleWriteEnabled) {
      entry.settledTransportFixed = st.plannedTransportFixed;
      entry.transitTransportFixed = st.transitTransportFixed;
      entry.transportLimited = st.transportLimited;
    }
    plan.states.emplace(stateId, entry);
  }
  return plan;
}

inline int64_t ApplyControlledPriceImpactFixed(
    int64_t rawModifierSumFixed, const StateEconomyWriteEntry& entry) {
  const int64_t lo = std::clamp<int64_t>(entry.floorImpactFixed, 0, 100000);
  return int64_t(std::clamp<__int128>(__int128(rawModifierSumFixed) + entry.priceDeltaFixed, lo, 100000));
}

// Validate the live CState, world and session before either controlled write.
inline bool ValidateLiveStateMarketWriteTarget(
    const GoodsMemoryReader& read, uint64_t module, uint64_t expectedNativeWorld,
    uint64_t stateMarketData, uint32_t* outStateId) {
  if (!read || !module || !expectedNativeWorld || stateMarketData < 0x10018 || !outStateId) return false;
  auto field = [&](uint64_t p, uint64_t off, auto& v) {
    return p && off <= UINT64_MAX - p && sizeof(v) <= UINT64_MAX - (p + off) && read(p + off, &v, sizeof(v));
  };
  uint64_t root = 0, rootVt = 0, machine = 0, world = 0;
  uint32_t phase = 0;
  uint8_t machineFlag = 1;
  if (!field(module, ProfileValue(0x05C3EF90, 0x05C70D70), root) || !field(root, 0, rootVt) ||
      rootVt != module + ProfileValue(0x04689518, 0x046B16E8) ||
      !field(root, 0x588, phase) || phase != 4 ||
      !field(root, 0x608, machine) || !field(machine, 0x120, world) || world != expectedNativeWorld ||
      !field(machine, 0x148, machineFlag) || machineFlag != 0) {
    return false;
  }
#if defined(FREIGHT_PROFILE_1153)
  // GameIsMultiplayer (RVA 0x2038B70) tests the entire DWORD in 1.15.3.
  uint32_t multiplayer = 1;
  if (!field(module, 0x05C9D6D0, multiplayer) || multiplayer != 0) return false;
#endif
  const uint64_t stateObj = stateMarketData - 0x18;
  uint64_t stateVt = 0;
  uint32_t stateId = UINT32_MAX;
  if (!field(stateObj, 0, stateVt) || stateVt != module + kRvaStateVtable ||
      !field(stateObj, 8, stateId) || stateId == UINT32_MAX) {
    return false;
  }
  if (ReadNativeStateObject(read, module, stateId) != stateObj) return false;
  *outStateId = stateId;
  return true;
}

class EconomyWriteRegistry {
 public:
  // Settings are edited on the render thread, plans are published by the UI thread.
  void Configure(const EconomySettings& settings) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_settings = settings;
    ++m_generation;
    m_plan.reset();
  }
  EconomySettings Configuration(uint64_t& generation) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    generation = m_generation;
    return m_settings;
  }
  bool SetPlan(std::shared_ptr<const EconomyWritePlan> plan, uint64_t generation) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (generation != m_generation || !plan || !plan->world || !plan->revision ||
        (plan->priceWriteEnabled && (m_settings.economyBeta <= 0 || plan->beta != m_settings.economyBeta)) ||
        (plan->settleWriteEnabled && !m_settings.economySettle) ||
        (m_plan && m_plan->world == plan->world && m_plan->revision >= plan->revision)) return false;
    m_plan = std::move(plan);
    return true;
  }
  void Clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    ++m_generation;
    m_plan.reset();
  }
  std::shared_ptr<const EconomyWritePlan> CurrentPlan(
      const std::atomic<uint64_t>& world, const NativeSnapshotMailbox& mailbox) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    // A newer copy or failure can precede UI consumption and plan replacement.
    if (!m_plan || m_plan->world != world.load() || m_plan->revision != mailbox.LatestRevision()) return {};
    return m_plan;
  }
 private:
  mutable std::mutex m_mutex;
  EconomySettings m_settings;
  uint64_t m_generation = 0;
  std::shared_ptr<const EconomyWritePlan> m_plan;
};

} // namespace v3

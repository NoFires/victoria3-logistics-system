#pragma once
#include "profile.h"
#include "offsets.h"
#include "logistics_capacity.h"
#include "native_state_capacity.h"
#include "native_snapshot.h"
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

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

  void Read(std::string_view key, std::string_view text, bool* outInvalid = nullptr) {
    if (outInvalid) *outInvalid = false;
    auto isSpace = [](unsigned char c) {
      return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    auto trim = [&](std::string_view s) {
      while (!s.empty() && isSpace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
      while (!s.empty() && isSpace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
      return s;
    };
    if (key.starts_with("\xEF\xBB\xBF")) key.remove_prefix(3);
    key = trim(key);
    text = trim(text);
    auto asciiEqIgnoreCase = [](std::string_view a, std::string_view b) {
      if (a.size() != b.size()) return false;
      for (size_t i = 0; i < a.size(); ++i) {
        auto lower = [](unsigned char c) { return (c >= 'A' && c <= 'Z') ? char(c + ('a' - 'A')) : char(c); };
        if (lower(static_cast<unsigned char>(a[i])) != lower(static_cast<unsigned char>(b[i]))) return false;
      }
      return true;
    };
    auto number = [&](float lo, float hi, float fallback) {
      float value = 0;
      const auto end = text.data() + text.size();
      const auto parsed = std::from_chars(text.data(), end, value);
      if (parsed.ec == std::errc{} && parsed.ptr == end && std::isfinite(value) &&
          value >= lo && value <= hi) {
        return value;
      }
      if (outInvalid) *outInvalid = true;
      return fallback;
    };
    const EconomySettings defaults;
    // Write-enable switches fail closed on unrecognized values instead of enabling writes.
    if (key == "economy_beta") economyBeta = number(0, 1, 0.0f);
    else if (key == "economy_settle") {
      if (text == "1" || asciiEqIgnoreCase(text, "true") ||
          asciiEqIgnoreCase(text, "yes") || asciiEqIgnoreCase(text, "on")) {
        economySettle = true;
      } else if (text == "0" || asciiEqIgnoreCase(text, "false") ||
                 asciiEqIgnoreCase(text, "no") || asciiEqIgnoreCase(text, "off")) {
        economySettle = false;
      } else {
        economySettle = false;
        if (outInvalid) *outInvalid = true;
      }
    }
    else if (key == "economy_k1") economyK1 = number(0, std::numeric_limits<float>::max(), defaults.economyK1);
    else if (key == "economy_c_trans") economyTransportPerFreight = number(0.01f, 100, defaults.economyTransportPerFreight);
    else if (key == "economy_impact_min") economyImpactMin = number(0, 1, defaults.economyImpactMin);
    else if (key == "economy_max_la_step") economyMaxLaStep = number(0.01f, 1, defaults.economyMaxLaStep);
    else if (key.starts_with("economy_") && outInvalid) *outInvalid = true;
  }
};

struct StateEconomyWriteEntry {
  int64_t priceDeltaFixed = 0;          // 1e5 fixed-point delta added to raw price_impact
  int64_t floorImpactFixed = 0;         // 1e5 fixed-point beta * impactMin floor
  int64_t settledTransportFixed = 0;    // 1e5 fixed-point D_trans buy orders injected into +0x258 & +0x68
  bool transportLimited = false;
  int64_t transitTransportFixed = 0;
  bool priceImpactUnreliable = false;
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
    if (st.grossInfraFallback || (st.priceImpactUnreliable && !plan.settleWriteEnabled)) continue;
    StateEconomyWriteEntry entry;
    entry.priceImpactUnreliable = st.priceImpactUnreliable;
    if (!st.priceImpactUnreliable) {
      entry.priceDeltaFixed = static_cast<int64_t>(std::llround(st.priceDelta * 100000.0));
      entry.floorImpactFixed = floorFixed;
    }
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

inline bool ValidateEconomySession(const GoodsMemoryReader& read, uint64_t module, uint64_t expectedNativeWorld,
                                   const char** outReason = nullptr) {
  auto fail = [&](const char* reason) {
    if (outReason) *outReason = reason;
    return false;
  };
  if (outReason) *outReason = nullptr;
  if (!read || !module || !expectedNativeWorld) return fail("missing_session_input");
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
    return fail("invalid_session_state");
  }
  if constexpr (kRvaMpRole == 0) {
    // Fail closed when this profile lacks a verified multiplayer role byte offset.
    return fail("mp_role_rva_unverified");
  } else {
    uint8_t mpRole = 0xFFu;
    if (!field(module, kRvaMpRole, mpRole)) return fail("mp_role_unreadable");
    if (mpRole != 0u) return fail("mp_role_nonzero");
  }
  if constexpr (kRvaGameIsMultiplayer == 0) {
    // Fail closed when this profile lacks a verified multiplayer flag offset.
    return fail("game_is_multiplayer_rva_unverified");
  } else {
    uint32_t multiplayer = 1;
    if (!field(module, kRvaGameIsMultiplayer, multiplayer)) return fail("game_is_multiplayer_unreadable");
    if (multiplayer != 0u) return fail("game_is_multiplayer_nonzero");
  }
  return true;
}

// Validate the live CState, world and session before either controlled write.
inline bool ValidateLiveStateMarketWriteTarget(
    const GoodsMemoryReader& read, uint64_t module, uint64_t expectedNativeWorld,
    uint64_t stateMarketData, uint32_t* outStateId, bool* sessionValid = nullptr,
    const char** outReason = nullptr) {
  const bool valid = ValidateEconomySession(read, module, expectedNativeWorld, outReason);
  if (sessionValid) *sessionValid = valid;
  if (stateMarketData < 0x10018 || !outStateId || !valid) return false;
  const uint64_t stateObj = stateMarketData - 0x18;
  uint64_t stateVt = 0;
  uint32_t stateId = UINT32_MAX;
  if (!read(stateObj, &stateVt, sizeof(stateVt)) || stateVt != module + kRvaStateVtable ||
      !read(stateObj + 8, &stateId, sizeof(stateId)) || stateId == UINT32_MAX) {
    return false;
  }
  if (ReadNativeStateObject(read, module, stateId) != stateObj) return false;
  *outStateId = stateId;
  return true;
}

inline std::optional<int64_t> ReadLivePriceImpact(const GoodsMemoryReader& read, uint64_t state, uint16_t modId) {
  uint64_t node = 0;
  if (!read(state + kStateOffModifierNode, &node, sizeof(node)) || !node || node > UINT64_MAX - 0x10)
    return std::nullopt;
  int64_t raw = 0;
  bool found = false;
  if (!detail::LookupNativeModifier(read, node + 0x10, modId, &raw, &found) || !found) return std::nullopt;
  return raw;
}

struct PriceRestoreStats {
  size_t restored = 0;
  size_t skippedUnreliable = 0;
  size_t missingState = 0;
  size_t casFailed = 0;
  size_t refusedSession = 0;
  std::vector<uint32_t> sampleCasFailedStates;
  std::vector<uint32_t> sampleSkippedStates;
};

class EconomyWriteRegistry {
 public:
  // Settings are edited on the render thread, plans are published at command completion.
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
  void RevokeSession(NativeEconomyClock& clock, const std::shared_ptr<const EconomyWritePlan>& expected = {}) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (expected && expected != m_plan) return;
    ++m_generation;
    m_plan.reset();
    clock.Disable();
  }
  bool ValidateWriteTarget(const std::shared_ptr<const EconomyWritePlan>& plan, NativeEconomyClock& clock,
                           const GoodsMemoryReader& read, uint64_t module, uint64_t data, uint32_t* id) {
    bool sessionValid = false;
    if (!plan) return false;
    if (ValidateLiveStateMarketWriteTarget(read, module, plan->nativeWorld, data, id, &sessionValid)) return true;
    if (!sessionValid) RevokeSession(clock, plan);
    return false;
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
  // Keep only full state handles and the values actually written in this world.
  bool CommitPrice(const std::shared_ptr<const EconomyWritePlan>& plan,
                   const std::atomic<uint64_t>& world, const NativeSnapshotMailbox& mailbox,
                   uint32_t id, int64_t raw, int64_t& cache) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!plan || plan != m_plan || !plan->priceWriteEnabled || plan->world != world.load() ||
        plan->revision != mailbox.LatestRevision()) return false;
    const auto it = plan->states.find(id);
    if (it == plan->states.end() || it->second.priceImpactUnreliable || plan->priceImpactModId == 0xFFFF) return false;
    if (m_priceWorld != plan->world || m_nativeWorld != plan->nativeWorld || m_priceModId != plan->priceImpactModId) {
      m_written.clear();
      m_priceWorld = plan->world;
      m_nativeWorld = plan->nativeWorld;
    }
    const auto value = ApplyControlledPriceImpactFixed(raw, it->second);
    if (value == std::clamp<int64_t>(raw, 0, 100000)) m_written.erase(id);
    else m_written[id] = value;
    m_priceModId = plan->priceImpactModId;
    std::atomic_ref<int64_t>(cache).store(value);
    return true;
  }

  template <class AddOrders>
  bool CommitTransport(const std::shared_ptr<const EconomyWritePlan>& plan,
                       const std::atomic<uint64_t>& world, const NativeSnapshotMailbox& mailbox,
                       AddOrders addOrders) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!plan || plan != m_plan || !plan->settleWriteEnabled || plan->world != world.load() ||
        plan->revision != mailbox.LatestRevision()) return false;
    addOrders();
    return true;
  }

  // Only at a verified completed-command boundary, after a successful snapshot.
  size_t RestorePrices(const GoodsMemoryReader& read, uint64_t module,
                       const std::atomic<uint64_t>& world, uint64_t nativeWorld,
                       const std::vector<NativeStateCapacitySnapshot>& capacities,
                       PriceRestoreStats* outStats = nullptr) {
    PriceRestoreStats stats;
    auto finish = [&] {
      if (outStats) *outStats = stats;
      return stats.restored;
    };
    auto recordSample = [](std::vector<uint32_t>& samples, uint32_t stateId) {
      if (samples.size() < 16) samples.push_back(stateId);
    };
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_written.empty()) return finish();
    if (m_priceWorld != world.load() || m_nativeWorld != nativeWorld) {
      m_written.clear();
      return finish();
    }
    if (m_settings.economyBeta > 0) return finish();
    if (!ValidateEconomySession(read, module, nativeWorld)) {
      stats.refusedSession = 1;
      return finish();
    }
    std::map<uint32_t, const NativeStateCapacitySnapshot*> byState;
    for (const auto& row : capacities) byState.emplace(row.state, &row);
    for (auto entry = m_written.begin(); entry != m_written.end();) {
      const uint32_t stateId = entry->first;
      const auto found = byState.find(stateId);
      if (found == byState.end()) {
        ++stats.missingState;
        recordSample(stats.sampleSkippedStates, stateId);
        ++entry;
        continue;
      }
      const auto& row = *found->second;
      if (row.world != nativeWorld || row.priceImpactUnreliable || row.priceImpactModId != m_priceModId) {
        ++stats.skippedUnreliable;
        recordSample(stats.sampleSkippedStates, stateId);
        ++entry;
        continue;
      }
      const auto state = ReadNativeStateObject(read, module, stateId);
      if (!state || state > UINT64_MAX - kStateOffModifierNode || (state & 7)) {
        ++stats.skippedUnreliable;
        recordSample(stats.sampleSkippedStates, stateId);
        ++entry;
        continue;
      }
      const auto raw = ReadLivePriceImpact(read, state, m_priceModId);
      uint32_t id = UINT32_MAX;
      if (!raw || !ValidateLiveStateMarketWriteTarget(read, module, nativeWorld, state + 0x18, &id) ||
          id != stateId || m_priceWorld != world.load()) {
        ++stats.skippedUnreliable;
        recordSample(stats.sampleSkippedStates, stateId);
        ++entry;
        continue;
      }
      // A vanilla refresh or another mod may already have replaced our value.
      auto expected = entry->second;
      std::atomic_ref<int64_t> cache(*reinterpret_cast<int64_t*>(state + 0x60));
      if (cache.compare_exchange_strong(expected, std::clamp<int64_t>(*raw, 0, 100000))) {
        ++stats.restored;
      } else {
        ++stats.casFailed;
        recordSample(stats.sampleCasFailedStates, stateId);
      }
      entry = m_written.erase(entry);
    }
    return finish();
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
  uint64_t m_priceWorld = 0, m_nativeWorld = 0;
  uint16_t m_priceModId = 0xFFFF;
  std::map<uint32_t, int64_t> m_written;
  EconomySettings m_settings;
  uint64_t m_generation = 0;
  std::shared_ptr<const EconomyWritePlan> m_plan;
};

} // namespace v3

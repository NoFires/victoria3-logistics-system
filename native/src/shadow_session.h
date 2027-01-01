#pragma once
#include "shadow_state_store.h"
#include "offsets.h"

namespace v3 {

// A roster or load date cannot identify a campaign. Only an explicit campaign
// binding enables disk recovery. Goods IDs must still mean the same thing.
inline std::string ShadowCampaignKey(const EconomySnapshot& snapshot, const std::string& campaign) {
  if (campaign.empty()) return {};
  std::map<uint32_t, std::string> keys;
  for (const auto& g : snapshot.goods) {
    if (g.key.empty() || !keys.emplace(g.id, g.key).second) return {};
  }
  std::string catalog;
  for (const auto& [id, name] : keys)
    catalog += std::to_string(id) + ":" + std::to_string(name.size()) + ":" + name;
  return ComputeShadowWorldKey({std::string(kGameVersion) + "/" + campaign, 0, 0,
      uint32_t(keys.size()), shadow_store_detail::Sha256Hex(catalog)});
}

// Owned by the single sidecar consumer. Never imported by NativeEconomyClock.
struct ShadowSession {
  ShadowEconomyState state;
  uint64_t world = 0;
  uint64_t lastHour = 0;
  std::string key;

  bool Advance(const EconomySnapshot& snapshot, uint64_t hour, const ShadowStateStore* store,
               const std::string& campaignKey, std::string& error) {
    error.clear();
    const auto week = hour / 168;
    const bool bind = snapshot.world != world || campaignKey != key || hour < lastHour;
    if (!bind && state.initialized && week == state.weekIndex) {
      lastHour = hour;
      return false;
    }
    auto input = BuildShadowInputFromSnapshot(snapshot, hour, &error);
    if (!input) return false;
    ShadowEconomyState restored;
    if (bind && store && !campaignKey.empty() && week) {
      bool exact = false;
      auto saved = store->LoadForWeek(campaignKey, week - 1, &exact, &error);
      if (saved && exact) restored = std::move(*saved);
    }
    auto result = EvaluateDomesticShadowWeek({}, *input, bind ? restored : state);
    if (!result.advanced || result.marketConservationErrorMilli != 0) {
      error = "shadow week rejected";
      return false;
    }
    world = snapshot.world;
    key = campaignKey;
    lastHour = hour;
    state = std::move(result.nextState);
    return true;
  }
};

} // namespace v3

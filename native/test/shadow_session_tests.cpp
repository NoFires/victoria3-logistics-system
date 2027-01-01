#include "shadow_session.h"
#include <cassert>
#include <chrono>
#include <cstdio>

using namespace v3;

int main() {
  auto trade = std::make_shared<NativeWorldTradeSnapshot>();
  trade->states = {{1, UINT32_MAX, 10}, {2, UINT32_MAX, 11}};
  NativeStateCapacitySnapshot cap;
  cap.state = 1;
  cap.grossInfrastructureFixed = 2500000;
  trade->stateCapacities.push_back(cap);
  auto domestic = std::make_shared<NativeDomesticSources>();
  domestic->orders = {{1, 0, 10, 0, 1000, 0}};
  trade->statePairs = {{1, 2, {{0, 75}}, std::nullopt}};
  trade->domestic = domestic;
  EconomySnapshot snapshot;
  snapshot.world = 5;
  snapshot.goods = {{0, "test_goods", "raw"}};
  snapshot.goods[0].basePriceFixed = 2000000;
  snapshot.nativeTrade = trade;
  const auto root = std::filesystem::temp_directory_path() /
      ("freight-week-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  assert(std::filesystem::create_directory(root));
  ShadowStateStore store(root, 3);
  const auto key = ShadowCampaignKey(snapshot, "example");
  assert(!key.empty() && key != ShadowCampaignKey(snapshot, "other"));
  assert(ShadowCampaignKey(snapshot, "").empty());
  ShadowSession session;
  std::string error;
  assert(session.Advance(snapshot, 100 * 168, &store, key, error));
  assert(store.SaveCheckpoint(key, session.state));
  const auto first = session.state;
  assert(first.inventory.at({1, 0}).stockMilli == 1000);
  assert(first.pairRemainders.at({1, 0}).exportFixed1e5 == 75);
  assert(!session.Advance(snapshot, 100 * 168 + 1, &store, key, error));
  assert(session.state == first);
  assert(session.Advance(snapshot, 101 * 168, &store, key, error));
  assert(store.SaveCheckpoint(key, session.state));
  assert(session.state.inventory.at({1, 0}).stockMilli == 1999);
  assert(session.state.pairRemainders.at({1, 0}).exportFixed1e5 == 50);
  assert(session.Advance(snapshot, 102 * 168, &store, key, error));
  assert(store.SaveCheckpoint(key, session.state));
  snapshot.world = 9;
  assert(ShadowCampaignKey(snapshot, "example") == key);
  ShadowSession reopened;
  assert(reopened.Advance(snapshot, 102 * 168, &store, key, error));
  assert(reopened.state == session.state);
  assert(reopened.Advance(snapshot, 101 * 168, &store, key, error));
  assert(reopened.state.inventory.at({1, 0}).stockMilli == 1999);
  assert(store.LoadForWeek(key, 102)->weekIndex == 102);
  // An unidentified new world must never inherit inventory from a matching map.
  ++snapshot.world;
  assert(reopened.Advance(snapshot, 103 * 168, &store, "", error));
  assert(reopened.state.inventory.at({1, 0}).stockMilli == 1000);
  assert(reopened.Advance(snapshot, 104 * 168, nullptr, "", error));
  assert(reopened.state.inventory.at({1, 0}).stockMilli == 1999);
  ShadowSession timed;
  for (unsigned step : {1u, 3u, 5u}) {
    ShadowSession run;
    for (unsigned hour = 0; hour < 8 * 168; hour += step) {
      const bool advanced = !hour || hour / 168 != (hour - step) / 168;
      assert(run.Advance(snapshot, hour, nullptr, "", error) == advanced);
    }
    if (step == 1) timed = run;
    else assert(run.state == timed.state);
  }
  // A land connection alone provides no proof of a paying railway operator.
  NativeLandConnection rail;
  rail.source = 1; rail.destination = 2; rail.type = 4;
  rail.direct.emplace(); rail.direct->distanceFixed = 1000000;
  domestic->land.push_back(rail);
  const auto input = BuildShadowInputFromSnapshot(snapshot, 0);
  assert(input && input->legs.size() == 1 && input->legs.front().operatorKnownOverride == false);
  std::filesystem::remove_all(root);
  std::puts("PASS: shadow weekly advance, same-week retry, restart, rewind, unbound session");
}

#include "native_economy_write.h"
#include <cassert>
#include <cstdio>

using namespace v3;

int main() {
  EconomyWriteRegistry registry;
  std::atomic<uint64_t> world{1};
  NativeSnapshotMailbox mailbox;
  auto currentPlan = [&] { return registry.CurrentPlan(world, mailbox); };
  auto request = std::make_shared<NativeCaptureRequest>();
  request->world = world.load();
  request->revision = 3;
  mailbox.Request(request);
  auto copy = std::make_shared<NativeCaptureResult>();
  auto snapshot = std::make_shared<EconomySnapshot>();
  snapshot->world = request->world;
  snapshot->revision = request->revision;
  copy->snapshot = snapshot;
  assert(mailbox.Publish(request, copy));
  EconomySettings cfg;
  assert(cfg.economyBeta == 1.0f && cfg.economySettle);
  bool invalid = false;
  for (const auto bad : {"-1", "1.1", "1junk", "NaN", "inf", "1e20", ""}) {
    cfg.Read("economy_settle", bad, &invalid);
    assert(invalid && !cfg.economySettle);
    cfg.Read("economy_beta", bad, &invalid);
    assert(invalid && cfg.economyBeta == 0.0f);
  }
  cfg.Read("economy_settle", "true", &invalid);
  assert(!invalid && cfg.economySettle);
  cfg.Read(" economy_settle ", " FALSE ", &invalid);
  assert(!invalid && !cfg.economySettle);
  cfg.Read("economy_settle", "Yes", &invalid);
  assert(!invalid && cfg.economySettle);
  cfg.Read("economy_settle", "off", &invalid);
  assert(!invalid && !cfg.economySettle);
  cfg.Read("\xEF\xBB\xBF" "economy_beta", " 0.25 ", &invalid);
  assert(!invalid && cfg.economyBeta == 0.25f);
  cfg.Read("economy_settle", "0", &invalid);
  cfg.Read("economy_beta", "0", &invalid);
  assert(!invalid && !cfg.economySettle && cfg.economyBeta == 0.0f);
  for (const auto bad : {"-1", "1.1", "1junk", "NaN", "inf", "1e20", ""}) {
    cfg.Read("economy_settle", bad, &invalid);
    assert(invalid && !cfg.economySettle);
    cfg.Read("economy_beta", bad, &invalid);
    assert(invalid && cfg.economyBeta == 0.0f);
  }
  cfg.Read("economy_bata", "0", &invalid);
  assert(invalid);
  cfg.Read("other_key", "1", &invalid);
  assert(!invalid);
  cfg.Read("economy_k1", "NaN");
  cfg.Read("economy_c_trans", "0");
  assert(cfg.economyK1 == 20 && cfg.economyTransportPerFreight == 0.05f);
  cfg.Read("economy_k1", "0");
  assert(cfg.economyK1 == 0);
  cfg.Read("economy_settle", "1");
  cfg.Read("economy_beta", "0.5");
  assert(cfg.economySettle && cfg.economyBeta == 0.5f);
  const auto inputs = cfg.CapacityParams();
  assert(inputs.beta == 0.5 && inputs.k1 == 0 &&
         inputs.transportPerFreight == cfg.economyTransportPerFreight &&
         inputs.impactMin == cfg.economyImpactMin && inputs.maxLaStep == cfg.economyMaxLaStep);
  auto plan = std::make_shared<EconomyWritePlan>();
  plan->world = 1;
  plan->revision = 1;
  plan->beta = cfg.economyBeta;
  plan->priceWriteEnabled = plan->settleWriteEnabled = true;
  uint64_t initial = 0, changed = 0;
  // Default registry has economyBeta=1.0, so a 0.5 plan must be rejected until configured.
  assert(!registry.SetPlan(plan, initial));
  registry.Configure(cfg);
  registry.Configuration(initial);
  assert(registry.SetPlan(plan, initial));
  for (const bool settle : {false, true}) {
    cfg.economySettle = settle;
    cfg.economyBeta = settle ? 0.0f : 0.5f;
    registry.Configure(cfg);
    assert(!currentPlan());
    registry.Configuration(changed);
    assert((inputs == cfg.CapacityParams()) == !settle);
    assert(!registry.SetPlan(plan, initial) && !registry.SetPlan(plan, changed));
    auto one = std::make_shared<EconomyWritePlan>(*plan);
    one->priceWriteEnabled = !settle;
    one->settleWriteEnabled = settle;
    one->revision = 3;
    assert(registry.SetPlan(one, changed));
    auto late = std::make_shared<EconomyWritePlan>(*one);
    late->revision = 2;
    assert(!registry.SetPlan(late, changed) && currentPlan() == one);
    registry.Clear();
    assert(!currentPlan() && !registry.SetPlan(one, changed));
  }
  registry.Configuration(changed);
  plan->priceWriteEnabled = false;
  plan->revision = request->revision;
  assert(registry.SetPlan(plan, changed) && currentPlan() == plan);
  ++world;
  assert(!currentPlan());
  registry.Configure(EconomySettings{});
  assert(!currentPlan());
  // A disabled price plan must release its own cache even if vanilla skips this state.
  const uint64_t module = 0x140000000, root = 0x30000, machine = 0x40000, nativeWorld = 0x50000;
  const uint64_t db = 0x60000, table = 0x70000, node = 0x80000, bucket = 0x90000;
  alignas(8) int64_t object[13]{};
  const auto address = reinterpret_cast<uint64_t>(object);
  auto& cache = object[12];
  const uint32_t id = 0x2000005;
  std::map<uint64_t, uint8_t> memory;
  auto put = [&](uint64_t offset, auto value) {
    const auto* p = reinterpret_cast<const uint8_t*>(&value);
    for (size_t i = 0; i < sizeof(value); ++i) memory[offset + i] = p[i];
  };
  GoodsMemoryReader read = [&](uint64_t offset, void* value, size_t length) {
    for (size_t i = 0; i < length; ++i) {
      if (!memory.count(offset + i)) return false;
      static_cast<uint8_t*>(value)[i] = memory.at(offset + i);
    }
    return true;
  };
  put(module + ProfileValue(0x05C3EF90, 0x05C70D70), root);
  put(root, module + ProfileValue(0x04689518, 0x046B16E8));
  put(root + 0x588, uint32_t(4));
  put(root + 0x608, machine);
  put(machine + 0x120, nativeWorld);
  put(machine + 0x148, uint8_t(0));
  put(module + 0x05C9D578, uint8_t(0));
  put(module + 0x05C9D6D0, uint32_t(0));
  put(module + kRvaStateDb, db);
  put(db + 0x20, table);
  put(db + 0x2C, uint32_t(6));
  put(table + 8 + 5 * 16, address);
  put(address, module + kRvaStateVtable);
  put(address + 8, id);
  put(address + kStateOffModifierNode, node);
  put(node + 0x10, std::array<uint8_t, 32>{});
  put(node + 0x18, bucket);
  put(bucket, std::array<uint8_t, 24>{});
  put(bucket + 4, uint8_t(1));
  put(bucket + 8, uint16_t(153));
  put(bucket + 16, int64_t(95000));

  world = request->world;
  auto priced = std::make_shared<EconomyWritePlan>();
  priced->world = world.load();
  priced->nativeWorld = nativeWorld;
  priced->revision = request->revision;
  priced->priceImpactModId = 153;
  priced->priceWriteEnabled = true;
  priced->beta = 1.0;
  priced->states[id].priceDeltaFixed = -43901;
  if constexpr (kRvaMpRole != 0 && kRvaGameIsMultiplayer != 0) {
    NativeEconomyClock clock;
    assert(clock.Begin(1, 3, 500));
    clock.Commit({{id, 0.5}});
    assert(!NativeCaptureDue(false, false, 1, 1, 3, 3, 1001, 1000));
    registry.Configuration(changed);
    assert(registry.SetPlan(priced, changed));
    uint32_t stateId = 0;
    assert(!registry.ValidateWriteTarget(priced, clock, read, module, 0, &stateId) && currentPlan() == priced);
    put(machine + 0x148, uint8_t(1));
    assert(!registry.ValidateWriteTarget(priced, clock, read, module, address + 0x18, &stateId));
    put(machine + 0x148, uint8_t(0));
    assert(!currentPlan() && !registry.SetPlan(priced, changed));
    assert(clock.Begin(1, 3, 500) && clock.Previous().empty());
    registry.Configuration(changed);
    auto renewed = std::make_shared<EconomyWritePlan>(*priced);
    assert(registry.SetPlan(renewed, changed));
    registry.RevokeSession(clock, priced);
    assert(currentPlan() == renewed && clock.Active());
    assert(registry.ValidateWriteTarget(renewed, clock, read, module, address + 0x18, &stateId) && stateId == id);
    put(module + kRvaMpRole, uint8_t(1));
    assert(!registry.ValidateWriteTarget(renewed, clock, read, module, address + 0x18, &stateId));
    assert(!currentPlan() && !clock.Active());
    put(module + kRvaMpRole, uint8_t(2));
    assert(!ValidateEconomySession(read, module, nativeWorld));
    put(module + kRvaMpRole, uint8_t(0));
    registry.RevokeSession(clock);
    assert(!currentPlan() && !clock.Active());
  }
  EconomySettings disabled;
  disabled.economyBeta = 0;
  std::vector<NativeStateCapacitySnapshot> capacities{{.state=id, .world=nativeWorld, .priceImpactModId=153}};
  PriceRestoreStats stats;
  auto restore = [&] {
    stats = {};
    return registry.RestorePrices(read, module, world, nativeWorld, capacities, &stats);
  };
  auto unpriced = std::make_shared<EconomyWritePlan>(*priced);
  unpriced->states[id].priceImpactUnreliable = true;
  registry.Configuration(changed);
  assert(registry.SetPlan(unpriced, changed));
  cache = 95000;
  assert(!registry.CommitPrice(unpriced, world, mailbox, id, 95000, cache) && cache == 95000);
  auto writeThenDisable = [&](bool keepSettle = false) {
    registry.Configure(EconomySettings{});
    registry.Configuration(changed);
    assert(registry.SetPlan(priced, changed));
    cache = 95000;
    assert(registry.CommitPrice(priced, world, mailbox, id, 95000, cache));
    assert(cache == 51099 && restore() == 0);
    EconomySettings next = disabled;
    next.economySettle = keepSettle;
    registry.Configure(next);
    assert(!registry.CommitPrice(priced, world, mailbox, id, 95000, cache));
  };
  if constexpr (kRvaMpRole != 0 && kRvaGameIsMultiplayer != 0) {
    writeThenDisable(true);
    std::vector<NativeStateCapacitySnapshot> emptyCaps;
    assert(registry.RestorePrices(read, module, world, nativeWorld, emptyCaps, &stats) == 0);
    assert(stats.missingState == 1 && stats.sampleSkippedStates.size() == 1 && stats.sampleSkippedStates[0] == id);
    capacities.front().priceImpactModId = 0xFFFF;
    assert(restore() == 0 && stats.skippedUnreliable == 1 && cache == 51099);
    capacities.front().priceImpactModId = 153;
    capacities.front().priceImpactUnreliable = true;
    assert(restore() == 0 && stats.skippedUnreliable == 1 && cache == 51099);
    capacities.front().priceImpactUnreliable = false;
    put(bucket + 4, uint8_t(0));
    assert(restore() == 0 && stats.skippedUnreliable == 1 && cache == 51099);
    put(bucket + 4, uint8_t(1));
    put(machine + 0x148, uint8_t(1));
    assert(restore() == 0 && stats.refusedSession == 1 && cache == 51099);
    put(machine + 0x148, uint8_t(0));
    put(module + kRvaMpRole, uint8_t(1));
    assert(restore() == 0 && stats.refusedSession == 1 && cache == 51099);
    put(module + kRvaMpRole, uint8_t(2));
    assert(restore() == 0 && stats.refusedSession == 1 && cache == 51099);
    put(module + kRvaMpRole, uint8_t(0));
    assert(restore() == 1 && stats.restored == 1 && !stats.casFailed && cache == 95000 && restore() == 0);
    // beta=0 with settle=1 keeps the 3B plan usable after restoring prices.
    auto settleOnly = std::make_shared<EconomyWritePlan>();
    settleOnly->world = world.load();
    settleOnly->nativeWorld = nativeWorld;
    settleOnly->revision = request->revision;
    settleOnly->settleWriteEnabled = true;
    registry.Configuration(changed);
    assert(registry.SetPlan(settleOnly, changed) && currentPlan() == settleOnly);
    writeThenDisable();
    cache = 65000;
    assert(restore() == 0 && stats.casFailed == 1 && stats.sampleCasFailedStates.size() == 1 &&
           stats.sampleCasFailedStates[0] == id && cache == 65000);
    assert(restore() == 0 && !stats.casFailed);
    writeThenDisable();
    put(bucket + 16, int64_t(85000));
    assert(restore() == 1 && cache == 85000);
    writeThenDisable();
    ++world;
    assert(restore() == 0 && cache == 51099);
  } else {
    writeThenDisable();
    assert(!ValidateEconomySession(read, module, nativeWorld));
    assert(restore() == 0 && stats.refusedSession == 1 && cache == 51099);
  }

  std::puts("PASS: default-on economy settings, explicit disable, independent toggles and stale plan rejection");
}

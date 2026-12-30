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
  for (const auto bad : {"-1", "1.1", "1junk", "NaN", "inf", "1e20", ""}) {
    cfg.Read("economy_settle", bad);
    cfg.Read("economy_beta", bad);
    assert(cfg.economySettle && cfg.economyBeta == 1.0f);
  }
  cfg.Read("economy_settle", "0");
  cfg.Read("economy_beta", "0");
  assert(!cfg.economySettle && cfg.economyBeta == 0.0f);
  for (const auto bad : {"-1", "1.1", "1junk", "NaN", "inf", "1e20", ""}) {
    cfg.Read("economy_settle", bad);
    cfg.Read("economy_beta", bad);
    assert(cfg.economySettle && cfg.economyBeta == 1.0f);
  }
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
  std::puts("PASS: default-on economy settings, explicit disable, independent toggles and stale plan rejection");
}

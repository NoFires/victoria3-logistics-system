#include "native_economy_write.h"
#include <cstdio>
#include <cstdlib>
#include <map>

using namespace v3;

namespace {
void Check(bool ok, const char* msg, int line) {
  if (!ok) {
    std::fprintf(stderr, "FAIL line %d: %s\n", line, msg);
    std::exit(1);
  }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)
} // namespace

int main() {
  // 1. Default off (beta=0, settle=false) produces completely disabled write plan.
  LogisticsCapacityParams params;
  params.beta = 0.0;
  std::vector<StateCapacityInput> states = {
      {4, 1000.0, 0.0, 0.0, false, 500.0, 1.0, 0.75, 0.0, 1.0, std::nullopt, 50000.0, 30.0},
      {5, 80.0, 40.0, 20.0, false, 25.0, 1.0, 0.75, 0.15, 1.0, std::nullopt, 50000.0, 30.0},
  };
  std::vector<StateEndpointDemand> demands = {{4, 1, 0.0, 200.0}, {5, 1, 200.0, 0.0}};
  std::vector<LogisticsCandidateFlow> flows = {{1, 4, 5, 200.0, {{4, false}, {5, false}}}};
  const auto rep0 = EvaluateLogisticsCapacity(params, states, demands, flows);
  CHECK(rep0.has_value());
  const auto plan0 = BuildEconomyWritePlan(1, 0x50000, 1, params, *rep0, 153, 16, false, false);
  CHECK(!plan0.priceWriteEnabled && !plan0.settleWriteEnabled && plan0.states.empty());

  // 2. Stage 2B beta=1 price delta & floor clamping: raw=90000 (0.75 + 0.15), LA=130/200=0.65 -> delta=-0.10 -> 80000.
  params.beta = 1.0;
  params.impactMin = 0.15;
  const auto rep1 = EvaluateLogisticsCapacity(params, states, demands, flows);
  CHECK(rep1.has_value());
  const auto plan1 = BuildEconomyWritePlan(1, 0x50000, 2, params, *rep1, 153, 16, true, true);
  CHECK(plan1.priceWriteEnabled && plan1.settleWriteEnabled);
  const auto& e5 = plan1.states.at(5);
  CHECK(ApplyControlledPriceImpactFixed(90000, e5) == 80000);
  // Floor enforcement when raw + delta drops below 0.15 (15000):
  StateEconomyWriteEntry low{-75000, 15000, 0, false};
  CHECK(ApplyControlledPriceImpactFixed(75000, low) == 15000);

  // 3. Stage 3 Scheme 3B -> 3A automatic fallback when D_trans * P_trans >= 2% state GDP or price >= +70%.
  // State 5: endpoint carried = 130 (base 160? wait: net non-rail = 100 - 40 - 20 = 40 -> base=160? Let's test small base!)
  std::vector<StateCapacityInput> smallGdp = {
      {4, 1000.0, 0.0, 0.0, false, 500.0, 1.0, 0.75, 0.0, 1.0, std::nullopt, 100000.0, 30.0},
      // net non-rail = 10 -> C_base=40; S_trans=50 -> C_rail=100; P1 carried=90 -> D_trans_3B = 25 * 30 = 750.
      // Give stateOutputValue = 10000 -> 750 / 10000 = 7.5% >= 2% -> must fallback to 3A (0 settled since P2 transit=0)!
      {7, 10.0, 0.0, 0.0, false, 50.0, 1.0, 0.75, 0.0, 1.0, std::nullopt, 10000.0, 30.0},
      // Same state with huge GDP (100000 -> 0.825% < 2%) and normal price (33.0 = 1.1x < 1.7x) -> stays 3B (settled = 25)!
      {8, 10.0, 0.0, 0.0, false, 50.0, 1.0, 0.75, 0.0, 1.0, std::nullopt, 100000.0, 33.0},
      // Same state with price spike (52.5 = 1.75x >= 1.70x) -> falls back to 3A!
      {9, 10.0, 0.0, 0.0, false, 50.0, 1.0, 0.75, 0.0, 1.0, std::nullopt, 100000.0, 52.5},
  };
  std::vector<StateEndpointDemand> d3 = {
      {4, 1, 0.0, 270.0}, {7, 1, 90.0, 0.0}, {8, 1, 90.0, 0.0}, {9, 1, 90.0, 0.0}};
  std::vector<LogisticsCandidateFlow> f3 = {
      {1, 4, 7, 90.0, {{4, false}, {7, false}}},
      {1, 4, 8, 90.0, {{4, false}, {8, false}}},
      {1, 4, 9, 90.0, {{4, false}, {9, false}}},
  };
  const auto rep3 = EvaluateLogisticsCapacity(params, smallGdp, d3, f3);
  CHECK(rep3.has_value());
  CHECK(rep3->states.at(7).scheme3AFallback && rep3->states.at(7).settledTransportDemand == 0.0);
  CHECK(!rep3->states.at(8).scheme3AFallback && rep3->states.at(8).settledTransportDemand == 25.0);
  CHECK(rep3->states.at(9).scheme3AFallback && rep3->states.at(9).settledTransportDemand == 0.0);

  // 4. ValidateLiveStateMarketWriteTarget rejects multiplayer, wrong world, loading phase, and stale handles.
  constexpr uint64_t module = 0x140000000ull, root = 0x30000ull, machine = 0x40000ull,
                     world = 0x50000ull, stateDb = 0x60000ull, table = 0x70000ull, stateObj = 0x80000ull;
  std::map<uint64_t, uint8_t> mem;
  auto put = [&](uint64_t at, auto v) {
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    for (size_t i = 0; i < sizeof(v); ++i) mem[at + i] = p[i];
  };
  GoodsMemoryReader read = [&](uint64_t at, void* out, size_t n) {
    auto* dst = static_cast<uint8_t*>(out);
    for (size_t i = 0; i < n; ++i) {
      auto it = mem.find(at + i);
      if (it == mem.end()) return false;
      dst[i] = it->second;
    }
    return true;
  };
  put(module + 0x05C3EF90ull, root);
  put(root, module + 0x04689518ull);
  put(root + 0x588, uint32_t(4));
  put(root + 0x608, machine);
  put(machine + 0x120, world);
  put(machine + 0x148, uint8_t(0)); // singleplayer
  put(module + 0x05C0DCB8ull, stateDb);
  put(stateDb + 0x20, table);
  put(stateDb + 0x2C, uint32_t(16));
  const uint32_t fullHandle = (2u << 24) | 5u;
  put(table + 8 + 5ull * 16ull, stateObj);
  put(stateObj, module + 0x046E3868ull);
  put(stateObj + 8, fullHandle);

  uint32_t outId = 0;
  CHECK(ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId) && outId == fullHandle);

  // Multiplayer session -> strictly refused!
  put(machine + 0x148, uint8_t(1));
  CHECK(!ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId));
  put(machine + 0x148, uint8_t(0));

  // Wrong world -> refused!
  CHECK(!ValidateLiveStateMarketWriteTarget(read, module, world + 1, stateObj + 0x18, &outId));

  // Non-ingame phase -> refused!
  put(root + 0x588, uint32_t(2));
  CHECK(!ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId));
  put(root + 0x588, uint32_t(4));

  // Stale handle generation -> plan lookup by full 32-bit handle misses recycled slot; replaced DB slot rejected!
  const uint32_t planHandle = (2u << 24) | 5u;
  EconomyWritePlan keyedPlan = plan1;
  keyedPlan.states.clear();
  keyedPlan.states.emplace(planHandle, e5);
  CHECK(keyedPlan.states.count(outId) == 1);
  put(stateObj + 8, (3u << 24) | 5u);
  CHECK(ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId) &&
        keyedPlan.states.count(outId) == 0);
  put(table + 8 + 5ull * 16ull, uint64_t(0x90000));
  CHECK(!ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId));

  EconomyWriteRegistry reg;
  reg.SetPlan(std::make_shared<EconomyWritePlan>(plan1));
  CHECK(reg.CurrentPlan() != nullptr);
  reg.Clear();
  CHECK(reg.CurrentPlan() == nullptr);

  std::puts("PASS: controlled economy write plan, 3B->3A guardrails, multiplayer/world/handle gates");
  return 0;
}

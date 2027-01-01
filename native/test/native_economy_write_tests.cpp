#include "profile.h"
#include "native_economy_write.h"
#include "native_snapshot.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
      {4, 1000.0, 0.0, 0.0, false, 500.0, 1.0, 0.75, 0.0, 1.0, std::nullopt, 5000000000LL, 3000000},
      {5, 80.0, 40.0, 20.0, false, 25.0, 1.0, 0.75, 0.15, 1.0, std::nullopt, 5000000000LL, 3000000},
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

  // Exceeding the sales cap or meeting the high price guard suppresses P1.
  std::vector<StateCapacityInput> smallGdp = {
      {4, 1000.0, 0.0, 0.0, false, 500.0, 1.0, 0.75, 0.0, 1.0, std::nullopt, 10000000000LL, 3000000},
      // net non-rail = 10 -> C_base=40; S_trans=50 -> C_rail=100; P1 carried=90 -> D_trans_3B = 25 * 30 = 750.
      // Give stateOutputValue = 10000 -> 750 / 10000 = 7.5% >= 2% -> suppress P1 (0 settled since P2 transit=0)!
      {7, 10.0, 0.0, 0.0, false, 50.0, 1.0, 0.75, 0.0, 1.0, std::nullopt, 1000000000LL, 3000000},
      // Same state with huge GDP (100000 -> 0.825% < 2%) and normal price (33.0 = 1.1x < 1.7x) -> stays 3B (settled = 25)!
      {8, 10.0, 0.0, 0.0, false, 50.0, 1.0, 0.75, 0.0, 1.0, std::nullopt, 10000000000LL, 3300000},
      // Same state with price spike (52.5 = 1.75x >= 1.70x) -> suppress P1.
      {9, 10.0, 0.0, 0.0, false, 50.0, 1.0, 0.75, 0.0, 1.0, std::nullopt, 10000000000LL, 5250000},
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
  CHECK(rep3->states.at(7).transportLimited && rep3->states.at(7).plannedTransportFixed == 0);
  CHECK(!rep3->states.at(8).transportLimited && rep3->states.at(8).plannedTransportFixed == 2500000);
  CHECK(rep3->states.at(9).transportLimited && rep3->states.at(9).plannedTransportFixed == 0);

  auto boundary = smallGdp;
  boundary[1].stateOutputValueFixed = 3750000000LL;
  boundary[2].stateOutputValueFixed = 0;
  boundary[3].localTransPriceFixed = 0;
  const auto guarded = EvaluateLogisticsCapacity(params, boundary, d3, f3);
  CHECK(guarded.has_value());
  for (auto sid : {7, 8, 9}) {
    CHECK(guarded->states.at(sid).estimatedTransportDemand == 25.0);
    CHECK(guarded->states.at(sid).plannedTransportFixed == 0);
  }

  CHECK(MaxTransportOrderFixed(3750000000LL, 3000000) == 2499999);
  CHECK(MaxTransportOrderFixed(3750000001LL, 3000000) == 2500000);
  CHECK(MaxTransportOrderFixed(INT64_MAX, 1) == INT64_MAX);
  CHECK(MaxTransportOrderFixed(INT64_MAX, INT64_MAX) == 1999);
  CHECK(MaxTransportOrderFixed(0, 3000000) == 0);
  CHECK(MaxTransportOrderFixed(100000, -1) == 0);
  CHECK(LimitTransportOrderFixed(2500000, 2500000, 3750000000LL, 3000000) == 2499999);
  CHECK(LimitTransportOrderFixed(2500000, 200, 3750000000LL, 3000000) == 200);
  CHECK(LimitTransportOrderFixed(2500000, 200, 10000000000LL, 5100000) == 200);
  CHECK(LimitTransportOrderFixed(2500000, 200, 10000000000LL, 5099999) == 2500000);
  // Dual clamp: price >= 51 AND transit exceeds the strict <2% sales cap.
  CHECK(MaxTransportOrderFixed(3750000000LL, 5100000) == 1470588);
  CHECK(LimitTransportOrderFixed(3000000, 2500000, 3750000000LL, 5100000) == 1470588);
  for (int64_t price : {1, 2999999, 3000000, 5100000, 5250000}) {
    for (int64_t sales = 1; sales < 5000000000LL; sales += 817871) {
      auto limit = MaxTransportOrderFixed(sales, price);
      CHECK(limit * price * 50 < sales * 100000);
      CHECK((limit + 1) * price * 50 >= sales * 100000);
    }
  }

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
  const auto counter = [&](uint64_t offset, int64_t first, int64_t second) {
    const auto header = stateObj + offset;
    const auto data = header + 0x10000;
    put(header, std::array<uint8_t, 0x30>{});
    put(header + 8, data);
    put(header + 0x10, uint32_t(2));
    put(header + 0x14, uint32_t(2));
    put(header + 0x20, uint64_t(3));
    put(data, first);
    put(data + 8, second);
  };
  StateEconomyWriteEntry order{};
  order.settledTransportFixed = 2500000;
  constexpr uint32_t localPrices = ProfileValue(0xA10, 0x9E8);
  counter(0xD0, 0, 5000000);
  counter(0x80, 0, 1000000);
  counter(0x170, 0, 1000000);
  counter(0x1D0, 100000000, 0);
  counter(localPrices, 4000000, 3000000);
  auto live = [&] { return LiveTransportOrderFixed(read, stateObj, 2, 1, order); };
  CHECK(live() == 2500000);
  // Native modifiers and other orders already occupy part or all of the 50 offered.
  counter(0x80, 0, 4500000);
  CHECK(live() == 500000);
  counter(0x80, 0, 5000000);
  CHECK(live() == 0);
  counter(0x80, 0, 5000001);
  CHECK(live() == 0);
  mem.erase(stateObj + 0x80);
  CHECK(live() == 0);
  put(stateObj + 0x80, std::array<uint8_t, 0x30>{});
  put(stateObj + 0x170, std::array<uint8_t, 0x30>{});
  CHECK(live() == 2500000);
  counter(0x80, 0, 1000000);
  counter(0x170, 0, 4999999);
  CHECK(live() == 1);
  counter(0x170, 0, 1000000);
  counter(localPrices, 3750000, 3000000);
  CHECK(live() == 0);
  order.transitTransportFixed = 2500000;
  CHECK(live() == 2499999);
  counter(localPrices, 3750000, 3000001);
  CHECK(live() == 2499999);
  counter(localPrices, 3750000, 3000002);
  CHECK(live() == 2499998);
  counter(localPrices, 0, 3000000);
  CHECK(live() == 0);
  counter(localPrices, 4000000, 3000000);
  CHECK(!LiveTransportOrderFixed(read, stateObj, 2, 2, order));
  CHECK(!LiveTransportOrderFixed(read, stateObj, 129, 1, order));
  for (auto field : {0x10, 0x14, 0x20}) {
    counter(0x170, 0, 1000000);
    put(stateObj + 0x170 + field, uint32_t(field == 0x20 ? 4 : 1));
    CHECK(live() == 0);
  }
  counter(0x170, 0, -1);
  CHECK(live() == 0);
  counter(0x170, 0, 1000000);
  mem.erase(stateObj + 0x170 + 0x10000);
  CHECK(live() == 0);
  detail::GoodsValues values{INT64_MAX, INT64_MAX};
  CHECK(detail::BuildingSalesFixed(values, values, 2) == 0);
  CHECK(detail::BuildingSalesFixed({50000, 50000}, {1, 1}, 2) == 1);

  put(module + ProfileValue(0x05C3EF90, 0x05C70D70), root);
  put(root, module + ProfileValue(0x04689518, 0x046B16E8));
  put(root + 0x588, uint32_t(4));
  put(root + 0x608, machine);
  put(machine + 0x120, world);
  put(machine + 0x148, uint8_t(0)); // singleplayer
  put(module + ProfileValue(0x05C0DCB8, 0x05C3FA90), stateDb);
  put(stateDb + 0x20, table);
  put(stateDb + 0x2C, uint32_t(16));
  const uint32_t fullHandle = (2u << 24) | 5u;
  put(table + 8 + 5ull * 16ull, stateObj);
  put(stateObj, module + ProfileValue(0x046E3868, 0x0470D468));
  put(stateObj + 8, fullHandle);

  // One railway with 17 orders for sale, less than the state's 40 spare orders.
  // A missing database or a misread presence bit would instead yield 0 or 40.
  constexpr uint64_t node = 0xA0000, bucket = 0xB0000, buildings = 0xC0000, railway = 0xD0000,
                     type = 0xE0000, econ = 0xF0000, chunk = 0x100000;
  put(module + ProfileValue(0x0540B430, 0x0543A3C4), uint16_t(153));
  put(module + ProfileValue(0x0540B38C, 0x0543A388), uint16_t(154));
  put(module + ProfileValue(0x0540B3C4, 0x0543A404), uint16_t(155));
  put(stateObj + 0x58, int64_t(81000));
  put(stateObj + 0x60, int64_t(75000));
  put(stateObj + 0x68, int64_t(62000));
  put(stateObj + ProfileValue(0x1DC0, 0x1D98), int64_t(6400000));
  put(stateObj + ProfileValue(0x1DF0, 0x1DC8), int64_t(2100000));
  put(stateObj + ProfileValue(0x1950, 0x1928), node);
  put(node + 0x10, std::array<uint8_t, 0x20>{});
  counter(0x170, 0, 1000000);
  put(world + 0x2DB8 + 0x30, bucket);
  put(world + 0x2DB8 + 0x3C, int32_t(0));
  put(bucket, std::array<uint8_t, 0x28>{});
  put(bucket + 4, uint8_t(1));
  put(bucket + 8, fullHandle);
  put(bucket + 0x10, bucket + 0x40);
  put(bucket + 0x18, uint32_t(1));
  put(bucket + 0x1C, uint32_t(1));
  put(bucket + 0x40, uint32_t(33));
  put(module + ProfileValue(0x05C7A4E8, 0x05CAC5B8), buildings);
  put(buildings + 0x20, buildings + 0x100);
  put(buildings + 0x2C, uint32_t(34));
  put(buildings + 0x100 + 33 * 16 + 4, uint32_t(0));
  put(buildings + 0x100 + 33 * 16 + 8, railway);
  put(railway + 0xE8, int32_t(1));
  put(railway + 0xF0, type);
  put(type + 0x18, type + 0x40);
  put(type + 0x20, uint64_t(0));
  put(type + 0x28, uint64_t(16));
  put(type + 0x30, uint64_t(31));
  for (size_t i = 0; i < 16; ++i) mem[type + 0x40 + i] = "building_railway"[i];
  put(module + ProfileValue(0x05C7AEC0, 0x05CACD38), econ);
  put(econ, econ + 0x100);
  put(econ + 0x104, uint32_t(2));
  put(econ + 0x18, uint64_t(34));
  put(econ + 0x80, econ + 0x200);
  put(econ + 0x200, chunk);
  constexpr uint64_t railSales = chunk + 33 * 0xB0 + 0x50;
  counter(railSales - stateObj, 0, 1700000);
  constexpr uint64_t holder = 0x200000, child = 0x210000, list = 0x220000, infra = 0x230000;
  put(railway + 0x260, holder);
  put(holder + 0x40, std::array<uint64_t, 8>{child});
  put(node + 0x1B8, list);
  put(node + 0x1C0, uint32_t(1));
  put(node + 0x1C4, uint32_t(1));
  put(list, int64_t(100000));
  put(list + 0x20, child);
  put(child + 0x10, std::array<uint8_t, 0x20>{});
  put(child + 0x18, infra);
  put(infra, std::array<uint8_t, 24>{});
  put(infra + 4, uint8_t(1));
  put(infra + 8, uint16_t(154));
  put(infra + 16, int64_t(2000000));
  const std::vector<GoodsMetadata> goods{{0, "grain"}, {1, "transportation"}};
  auto decode = [&] {
    return DecodeNativeStateCapacities(read, module, world, {{fullHandle}}, goods, [] { return true; });
  };
  // The railway remains usable even when the direct price modifier list is absent.
  const auto capacities = decode();
  CHECK(capacities && capacities->size() == 1);
  const auto& capacity = capacities->front();
  CHECK(capacity.grossInfrastructureFixed == 6400000 && capacity.infrastructureUsageFixed == 2100000);
  CHECK(capacity.localTransPriceFixed == 3000000 && capacity.stateOutputValueFixed == 4000000000LL);
  CHECK(capacity.availableTransportSupplyFixed == 1700000);
  CHECK(capacity.hasSeaAccess && ToStateCapacityInput(capacity).seaAccessFactor == 0.62);
  CHECK(capacity.localPricesFixed.size() == 2 && capacity.localPricesFixed[0] == 4000000 &&
        capacity.localPricesFixed[1] == 3000000);
  CHECK(capacity.railInfrastructureFixed == 2000000 && !ToStateCapacityInput(capacity).grossInfraFallback);
  CHECK(capacity.priceImpactUnreliable);
  // Distinguish inland (no sea access -> nullopt) from 100% blockaded coastal (port/eligible -> 0.0).
  put(stateObj + 0x68, int64_t(0));
  const auto inlandZero = decode();
  CHECK(inlandZero && !inlandZero->front().hasSeaAccess && !ToStateCapacityInput(inlandZero->front()).seaAccessFactor.has_value());
  const std::set<uint32_t> eligible{fullHandle};
  const auto eligibleZero = DecodeNativeStateCapacities(read, module, world, {{fullHandle}}, goods, [] { return true; }, nullptr, &eligible);
  CHECK(eligibleZero && eligibleZero->front().hasSeaAccess && ToStateCapacityInput(eligibleZero->front()).seaAccessFactor == 0.0);
  for (size_t i = 0; i < 13; ++i) mem[type + 0x40 + i] = "building_port"[i];
  mem[type + 0x28] = uint64_t(13);
  const auto portBlockaded = decode();
  CHECK(portBlockaded && portBlockaded->front().hasSeaAccess && portBlockaded->front().availableTransportSupplyFixed == 0 &&
        ToStateCapacityInput(portBlockaded->front()).seaAccessFactor == 0.0);
  for (size_t i = 0; i < 16; ++i) mem[type + 0x40 + i] = "building_railway"[i];
  mem[type + 0x28] = uint64_t(16);
  put(stateObj + 0x68, int64_t(62000));
  // Two entries sharing one type. Still resolve each full handle and count rail sales once.
  put(bucket + 0x18, uint32_t(2));
  put(bucket + 0x1C, uint32_t(2));
  put(bucket + 0x44, uint32_t(33));
  unsigned names = 0, entriesRead = 0;
  auto measured = [&](uint64_t at, void* dst, size_t n) {
    if (at == type + 0x18) ++names;
    if (at >= buildings + 0x100 + 33 * 16 && at < buildings + 0x100 + 34 * 16) ++entriesRead;
    return read(at, dst, n);
  };
  auto observed = DecodeNativeStateCapacities(measured, module, world, {{fullHandle}}, goods, [] { return true; });
  CHECK(observed && observed->front().availableTransportSupplyFixed == 1700000);
  CHECK(names == 2 && entriesRead == 3);
  EconomyReadWindow batch(read);
  auto joined = DecodeNativeStateCapacities(EconomyReadWindow::Section{batch}, module, world,
                                             {{fullHandle}}, goods, [] { return true; });
  CHECK(joined && joined->front().availableTransportSupplyFixed == 1700000 && batch.Unchanged());
  mem[type + 0x40 + 15] ^= 1;
  CHECK(!batch.Unchanged());
  mem[type + 0x40 + 15] ^= 1;
  put(bucket + 0x44, uint32_t(0x01000021));
  CHECK(decode()->front().capacityUnreliable);
  put(bucket + 0x1C, uint32_t(1));

  // An unreadable MAPI aggregate must not erase 92 free + 34 rail freight or suppress railway orders.
  constexpr uint64_t direct = 0x250000, baseMod = 0x260000;
  put(node + 0x50, direct);
  put(node + 0x58, uint32_t(1));
  put(node + 0x5C, uint32_t(1));
  put(direct, int64_t(100000));
  put(direct + 0x20, baseMod);
  auto checkPriceFailure = [&] {
    const auto copied = decode();
    CHECK(copied && !copied->front().capacityUnreliable);
    const auto input = ToStateCapacityInput(copied->front());
    const auto report = EvaluateLogisticsCapacity(params, {states[0], input},
        {{4, 1, 0, 118}, {fullHandle, 1, 118, 0}}, {{1, 4, fullHandle, 118, {{4}, {fullHandle}}}});
    CHECK(report && report->states.at(fullHandle).totalCapacity == 126);
    const auto plan = BuildEconomyWritePlan(1, world, 3, params, *report, copied->front().priceImpactModId, 1, true, true);
    CHECK(plan.states.at(fullHandle).settledTransportFixed == 1300000);
    CHECK(plan.states.at(fullHandle).priceImpactUnreliable);
    const auto prices = BuildEconomyWritePlan(1, world, 3, params, *report, copied->front().priceImpactModId, 1, true, false);
    CHECK(!prices.states.contains(fullHandle));
    CHECK(prices.states.contains(4) == (copied->front().priceImpactModId != 0xFFFF));
  };
  checkPriceFailure();
  put(baseMod, std::array<uint8_t, 0x20>{});
  // A live 1.15.3 state has a valid aggregate but no MAPI key on the first direct item.
  put(node + 0x18, node + 0x400);
  put(node + 0x400, std::array<uint8_t, 24>{});
  put(node + 0x404, uint8_t(1));
  put(node + 0x408, uint16_t(153));
  put(node + 0x410, int64_t(90000));
  const auto indirect = decode();
  CHECK(indirect && !indirect->front().priceImpactUnreliable);
  CHECK(indirect->front().basePriceImpactFixed + indirect->front().scriptPriceModifiersFixed == 90000);
  put(baseMod + 8, baseMod + 0x100);
  put(baseMod + 0x100, std::array<uint8_t, 24>{});
  put(baseMod + 0x104, uint8_t(1));
  put(baseMod + 0x108, uint16_t(153));
  // A live 1.15.3 state can start with a -10% additive modifier.
  for (int64_t first : {-10000, 0, 5000, 80000, 100001}) {
    put(baseMod + 0x110, first);
    const auto valid = decode();
    CHECK(valid && !valid->front().priceImpactUnreliable);
    CHECK(valid->front().basePriceImpactFixed == 75000 && valid->front().scriptPriceModifiersFixed == 15000);
  }
  for (uint64_t at : {module + ProfileValue(0x0540B430, 0x0543A3C4), stateObj + 0x58, stateObj + 0x60}) {
    auto missing = mem.extract(at);
    checkPriceFailure();
    mem.insert(std::move(missing));
  }

  put(node + 0x410, int64_t(0));
  const auto explicitZero = decode();
  CHECK(explicitZero && !explicitZero->front().priceImpactUnreliable);
  CHECK(explicitZero->front().scriptPriceModifiersFixed == -75000 && ReadLivePriceImpact(read, stateObj, 153) == 0);
  put(node + 0x18, uint64_t(0));
  CHECK(!ReadLivePriceImpact(read, stateObj, 153));
  checkPriceFailure(); // Without the aggregate, even a valid direct item is insufficient.
  // Other buildings still sell transportation when the railway sells none.
  counter(railSales - stateObj, 0, 0);
  const auto zero = decode();
  CHECK(zero && zero->front().availableTransportSupplyFixed == 0);
  CHECK(zero->front().railInfrastructureFixed == 2000000 && !ToStateCapacityInput(zero->front()).grossInfraFallback);
  counter(railSales - stateObj, 0, 1700000);
  put(infra + 16, int64_t(0));
  const auto freeRail = decode();
  CHECK(freeRail && freeRail->front().railInfrastructureFixed == 0);
  CHECK(freeRail->front().availableTransportSupplyFixed == 1700000 && !ToStateCapacityInput(freeRail->front()).grossInfraFallback);
  put(infra + 16, int64_t(2000000));

  // Unreadable railway data must not turn all infrastructure and all spare sales into capacity.
  for (uint64_t at : {world + 0x2DB8 + 0x30, bucket + 0x40, railway + 0x260, list + 0x20,
                      infra + 16, econ + 0x104, railSales + 0x10000}) {
    auto missing = mem.extract(at);
    const auto degraded = decode();
    CHECK(degraded && degraded->front().availableTransportSupplyFixed == 0);
    const auto input = ToStateCapacityInput(degraded->front());
    CHECK(input.grossInfraFallback && input.grossInfrastructure == 0 && input.availableTransportSupply == 0 &&
        !input.seaAccessFactor.has_value());
    mem.insert(std::move(missing));
  }
#if defined(FREIGHT_PROFILE_1153)
  // In the live 1.15.3 state tree, a building's contribution is under the aggregate node.
  constexpr uint64_t nested = 0x240000;
  put(holder + 0x40, std::array<uint64_t, 8>{0, 0, child - 0x320});
  put(list + 0x20, node + 0x320);
  put(list, int64_t(50000));
  put(node + 0x320 + 0x1B8, nested);
  put(node + 0x320 + 0x1C0, uint32_t(2));
  put(node + 0x320 + 0x1C4, uint32_t(2));
  put(nested + 0x20, child + 0x800);
  put(nested + 0x28, int64_t(75000));
  put(nested + 0x48, child);
  const auto liveRail = decode();
  CHECK(liveRail && !liveRail->front().capacityUnreliable);
  CHECK(liveRail->front().railInfrastructureFixed == 750000);
  CHECK(liveRail->front().availableTransportSupplyFixed == 1700000);
  put(nested + 0x48, child + 0x400);
  CHECK(decode()->front().capacityUnreliable);
#endif
  put(bucket + 4, uint8_t(0));
  const auto noBuildings = decode();
  CHECK(noBuildings && !ToStateCapacityInput(noBuildings->front()).grossInfraFallback);
  CHECK(noBuildings->front().availableTransportSupplyFixed == 0 && noBuildings->front().railInfrastructureFixed == 0);
  put(bucket + 4, uint8_t(1));

  CHECK(ReadNativeModifierValue(read, node + 0x10, 153) == 0);
  put(node + 0x10 + 0x14, int32_t(1 << 21));
  const auto badModifiers = decode();
  CHECK(badModifiers && ToStateCapacityInput(badModifiers->front()).grossInfraFallback);
  const auto partial = EvaluateLogisticsCapacity(params, {states[0], ToStateCapacityInput(badModifiers->front())}, {}, {});
  CHECK(partial.has_value());
  const auto safe = BuildEconomyWritePlan(1, world, 3, params, *partial, 153, 1, true, true);
  CHECK(safe.states.contains(4) && !safe.states.contains(fullHandle));
  put(node + 0x10 + 0x14, int32_t(0));
  for (int32_t mask : {-1, 1 << 21}) {
    put(child + 0x10 + 0x14, mask);
    CHECK(!ReadNativeModifierValue(read, child + 0x10, 154));
  }
  put(child + 0x10 + 0x14, int32_t(0));
  mem.erase(stateObj + ProfileValue(0x1DF0, 0x1DC8));
  CHECK(!decode());

  uint32_t outId = 0;
  const char* reason = nullptr;
  if constexpr (kRvaMpRole != 0 && kRvaGameIsMultiplayer != 0) {
    constexpr uint64_t mpRoleAddr = module + kRvaMpRole;
    constexpr uint64_t multiplayer = module + kRvaGameIsMultiplayer;
    // Both flags missing -> refused (mp_role checked first).
    CHECK(!ValidateEconomySession(read, module, world, &reason) && reason &&
          std::strcmp(reason, "mp_role_unreadable") == 0);
    // Only 0x05C9D6D0 == 0 while 0x05C9D578 unreadable -> refused.
    put(multiplayer, uint32_t(0));
    CHECK(!ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId, nullptr, &reason) &&
          reason && std::strcmp(reason, "mp_role_unreadable") == 0);
    // Only 0x05C9D578 != 0 (Client=1 / Host=2) while 0x05C9D6D0 == 0 -> refused.
    put(mpRoleAddr, uint8_t(1));
    CHECK(!ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId, nullptr, &reason) &&
          reason && std::strcmp(reason, "mp_role_nonzero") == 0);
    put(mpRoleAddr, uint8_t(2));
    CHECK(!ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId, nullptr, &reason) &&
          reason && std::strcmp(reason, "mp_role_nonzero") == 0);
    // Only 0x05C9D578 == 0 while 0x05C9D6D0 unreadable -> refused.
    put(mpRoleAddr, uint8_t(0));
    mem.erase(multiplayer);
    mem.erase(multiplayer + 1);
    mem.erase(multiplayer + 2);
    mem.erase(multiplayer + 3);
    CHECK(!ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId, nullptr, &reason) &&
          reason && std::strcmp(reason, "game_is_multiplayer_unreadable") == 0);
    // Only 0x05C9D6D0 != 0 while 0x05C9D578 == 0 -> refused.
    put(multiplayer, uint32_t(0x100));
    CHECK(!ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId, nullptr, &reason) &&
          reason && std::strcmp(reason, "game_is_multiplayer_nonzero") == 0);
    put(multiplayer, uint32_t(1));
    CHECK(!ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId, nullptr, &reason) &&
          reason && std::strcmp(reason, "game_is_multiplayer_nonzero") == 0);
    // Both flags == 0 -> allowed.
    put(multiplayer, uint32_t(0));
    CHECK(ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId, nullptr, &reason) &&
          outId == fullHandle && reason == nullptr);

    // The additional machine flag must also be clear.
    put(machine + 0x148, uint8_t(1));
    CHECK(!ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId, nullptr, &reason) &&
          reason && std::strcmp(reason, "invalid_session_state") == 0);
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
  } else {
    // Profiles without both verified multiplayer flag RVAs fail closed even when memory bytes are zero.
    put(module + 0x05C9D578, uint8_t(0));
    put(module + 0x05C9D6D0, uint32_t(0));
    CHECK(!ValidateLiveStateMarketWriteTarget(read, module, world, stateObj + 0x18, &outId, nullptr, &reason) &&
          reason != nullptr);
    CHECK(std::strcmp(reason, kRvaMpRole == 0 ? "mp_role_rva_unverified"
                                              : "game_is_multiplayer_rva_unverified") == 0);
  }

  EconomyWriteRegistry reg;
  EconomySettings cfg;
  cfg.economyBeta = 1.0f;
  cfg.economySettle = true;
  reg.Configure(cfg);
  uint64_t gen;
  reg.Configuration(gen);
  NativeSnapshotMailbox mailbox;
  std::atomic<uint64_t> epoch{plan1.world};
  auto request = std::make_shared<NativeCaptureRequest>();
  request->world = plan1.world;
  request->revision = plan1.revision;
  mailbox.Request(request);
  auto publish = [&](uint64_t revision) {
    auto copy = std::make_shared<NativeCaptureResult>();
    auto snapshot = std::make_shared<EconomySnapshot>();
    snapshot->world = epoch.load();
    snapshot->revision = revision;
    copy->snapshot = snapshot;
    CHECK(mailbox.Publish(request, copy));
  };
  auto currentPlan = [&] { return reg.CurrentPlan(epoch, mailbox); };
  publish(plan1.revision);
  CHECK(reg.SetPlan(std::make_shared<EconomyWritePlan>(plan1), gen));
  const auto held = currentPlan();
  CHECK(held && mailbox.Take() && currentPlan() == held);
  int orders = 0;
  auto add = [&] { ++orders; };
  CHECK(reg.CommitTransport(held, epoch, mailbox, add) && orders == 1);
  // Another copy arrived while a hook still owns the old plan. No UI poll yet.
  publish(plan1.revision + 1);
  CHECK(!currentPlan());
  CHECK(!reg.CommitTransport(held, epoch, mailbox, add) && orders == 1);
  auto next = std::make_shared<EconomyWritePlan>(plan1);
  ++next->revision;
  CHECK(reg.SetPlan(next, gen) && currentPlan() == next && currentPlan() != held);
  mailbox.Fail(request, next->revision + 1, "capture failed");
  CHECK(!currentPlan());
  auto retry = std::make_shared<EconomyWritePlan>(*next);
  retry->revision += 2;
  publish(retry->revision);
  CHECK(reg.SetPlan(retry, gen) && currentPlan() == retry);
  reg.Configure(cfg);
  CHECK(!reg.CommitTransport(retry, epoch, mailbox, add) && orders == 1);
  reg.Configuration(gen);
  CHECK(reg.SetPlan(retry, gen));
  auto refresh = std::make_shared<NativeCaptureRequest>(*request);
  refresh->revision = retry->revision + 1;
  mailbox.Ensure(refresh, true);
  CHECK(!currentPlan());
  reg.Clear();
  CHECK(!currentPlan());

  std::puts("PASS: controlled economy write plan, strict 3B guardrails, multiplayer/world/handle gates");
  return 0;
}

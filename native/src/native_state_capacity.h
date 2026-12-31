#pragma once
#include "profile.h"
#include "goods_catalog.h"
#include "logistics_capacity.h"
#include "native_economy.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace v3 {

inline constexpr uint64_t kStateOffModifierNode = ProfileValue(0x1950, 0x1928);
inline constexpr uint64_t kStateOffLocalPrices = ProfileValue(0xA10, 0x9E8);

struct NativeStateCapacitySnapshot {
  uint32_t state = 0;
  uint64_t world = 0;
  uint16_t priceImpactModId = 0xFFFF;
  bool capacityUnreliable = false;
  int64_t grossInfrastructureFixed = 0;
  int64_t railInfrastructureFixed = 0;
  int64_t infrastructureUsageFixed = 0;
  int64_t availableTransportSupplyFixed = 0;
  int64_t seaAccessFactorFixed = 0;
  bool hasSeaAccess = false; // Distinguishes coastal (incl. 100% blockaded 0.0) from inland states.
  int64_t basePriceImpactFixed = 75000;
  int64_t scriptPriceModifiersFixed = 0;
  int64_t vanillaMarketAccessFixed = 100000;
  int64_t stateOutputValueFixed = 0;
  int64_t localTransPriceFixed = 0;
  std::vector<int64_t> localPricesFixed; // Optional read-only CState local prices (1e5 fixed).
  bool priceImpactUnreliable = false;
  bool operator==(const NativeStateCapacitySnapshot&) const = default;
};

namespace detail {

// Exact Robin-Hood lookup matching CModifier::GetValue (1.15.1 RVA 0x0084C930).
template <class ReadFn>
inline bool LookupNativeModifier(const ReadFn& read, uint64_t cmodifierAddr, uint16_t modId,
                                 int64_t* outValue, bool* found = nullptr) {
  if (found) *found = false;
  if (!cmodifierAddr || modId == 0xFFFF || !outValue) return false;
  std::array<uint8_t, 0x20> hdr{};
  if (!read(cmodifierAddr, hdr.data(), hdr.size())) return false;
  uint64_t buckets = 0;
  int32_t mask = 0;
  std::memcpy(&buckets, hdr.data() + 0x08, 8);
  std::memcpy(&mask, hdr.data() + 0x14, 4);
  const uint8_t maxProbe = hdr[0x18];
  *outValue = 0;
  if (!buckets) return (mask == 0 || mask == -1) && maxProbe == 0;
  if (mask < 0 || mask > (1 << 20)) return false;

  uint32_t h = ((uint32_t(modId & 0xFFu) ^ 0x811C9DC5u) * 0x01000193u);
  h = ((h ^ uint32_t((modId >> 8) & 0xFFu)) * 0x01000193u);
  uint64_t idx = uint64_t(int64_t(int32_t(h)) & int64_t(mask));
  for (uint32_t dist = 1; dist <= uint32_t(maxProbe) + 1 && dist <= 256; ++dist, ++idx) {
    std::array<uint8_t, 24> entry{};
    if (idx > (UINT64_MAX - buckets) / 24 || !read(buckets + idx * 24ull, entry.data(), entry.size())) return false;
    if (entry[4] < dist) break;
    uint16_t key = 0;
    std::memcpy(&key, entry.data() + 8, 2);
    if (key == modId) {
      std::memcpy(outValue, entry.data() + 0x10, 8);
      if (found) *found = true;
      return true;
    }
  }
  return true;
}

template <class ReadFn>
inline bool ReadPdxShortString(const ReadFn& read, uint64_t addr, std::string* out) {
  std::array<uint8_t, 32> buf{};
  if (!addr || !out || !read(addr, buf.data(), buf.size())) return false;
  uint64_t len = 0, cap = 0;
  std::memcpy(&len, buf.data() + 16, 8);
  std::memcpy(&cap, buf.data() + 24, 8);
  if (len > 256 || len > cap) return false;
  if (cap <= 15) {
    out->assign(reinterpret_cast<const char*>(buf.data()), static_cast<size_t>(len));
    return true;
  }
  uint64_t ptr = 0;
  std::memcpy(&ptr, buf.data(), 8);
  if (!ptr) return false;
  out->resize(static_cast<size_t>(len));
  return len == 0 || read(ptr, out->data(), static_cast<size_t>(len));
}

using GoodsValues = std::array<int64_t, 128>;

inline int64_t BuildingSalesFixed(const GoodsValues& sell, const GoodsValues& prices, uint32_t count) {
  if (count > sell.size()) return 0;
  __int128 total = 0;
  for (uint32_t i = 0; i < count; ++i) {
    if (!sell[i]) continue;
    if (sell[i] < 0 || prices[i] <= 0) return 0;
    total += __int128(sell[i]) * prices[i];
    if (total > __int128(INT64_MAX) * 100000) return 0;
  }
  return int64_t(total / 100000);
}

template <class ReadFn>
inline bool ReadGoodsCounterValues(const ReadFn& read, uint64_t counterAddr, uint32_t goodCount,
                                   GoodsValues& values) {
  std::array<uint8_t, 0x30> hdr{};
  if (!counterAddr || !read(counterAddr, hdr.data(), hdr.size())) return false;
  uint64_t data = 0;
  uint32_t cap = 0, count = 0;
  uint64_t m0 = 0, m1 = 0;
  std::memcpy(&data, hdr.data() + 0x08, 8);
  std::memcpy(&cap, hdr.data() + 0x10, 4);
  std::memcpy(&count, hdr.data() + 0x14, 4);
  std::memcpy(&m0, hdr.data() + 0x20, 8);
  std::memcpy(&m1, hdr.data() + 0x28, 8);
  if (!goodCount || goodCount > 128 || count > cap || cap > 128 || (count && count != goodCount)) return false;
  if ((count < 64 && (m0 >> count)) || (count <= 64 && m1) ||
      (count > 64 && count < 128 && (m1 >> (count - 64)))) return false;
  std::fill_n(values.begin(), goodCount, 0);
  if (!count) return m0 == 0 && m1 == 0;
  if (data < 0x10000 || !read(data, values.data(), goodCount * 8)) return false;
  const std::array<uint64_t, 2> masks{{m0, m1}};
  for (uint32_t g = 0; g < goodCount; ++g) {
    if (!(masks[g / 64] & (uint64_t(1) << (g % 64)))) values[g] = 0;
    else if (values[g] < 0) return false;
  }
  return true;
}

} // namespace detail

template <class ReadFn>
inline std::optional<int64_t> ReadNativeModifierValue(const ReadFn& read, uint64_t cmodifierAddr,
                                                      uint16_t modId) {
  int64_t out = 0;
  if (!detail::LookupNativeModifier(read, cmodifierAddr, modId, &out)) return std::nullopt;
  return out;
}

inline StateCapacityInput ToStateCapacityInput(const NativeStateCapacitySnapshot& raw,
                                               std::optional<double> previousLa = std::nullopt) {
  StateCapacityInput in;
  in.state = raw.state;
  in.grossInfraFallback = raw.capacityUnreliable;
  in.priceImpactUnreliable = raw.priceImpactUnreliable;
  in.grossInfrastructure = raw.capacityUnreliable ? 0.0 : double(raw.grossInfrastructureFixed) / 100000.0;
  in.railInfrastructure = std::max(0.0, double(raw.railInfrastructureFixed) / 100000.0);
  in.infrastructureUsage = std::max(0.0, double(raw.infrastructureUsageFixed) / 100000.0);
  in.availableTransportSupply = raw.capacityUnreliable ? 0.0 : std::max(0.0, double(raw.availableTransportSupplyFixed) / 100000.0);
  if (!raw.capacityUnreliable && (raw.hasSeaAccess || raw.seaAccessFactorFixed > 0)) {
    in.seaAccessFactor = std::clamp(double(raw.seaAccessFactorFixed) / 100000.0, 0.0, 1.0);
  } else {
    in.seaAccessFactor = std::nullopt;
  }
  in.basePriceImpact = double(raw.basePriceImpactFixed) / 100000.0;
  in.scriptPriceModifiers = double(raw.scriptPriceModifiersFixed) / 100000.0;
  in.vanillaMarketAccess = std::clamp(double(raw.vanillaMarketAccessFixed) / 100000.0, 0.0, 1.0);
  in.stateOutputValueFixed = raw.stateOutputValueFixed;
  in.localTransPriceFixed = raw.localTransPriceFixed;
  in.previousLa = previousLa;
  return in;
}

// Read-only adapter for Stage 2A/2B/3 state capacity inputs.
template <class Reader, class GoodsVec, class Current>
inline std::optional<std::vector<NativeStateCapacitySnapshot>> DecodeNativeStateCapacities(
    const Reader& reader, uint64_t module, uint64_t world,
    const std::vector<NativeStateEconomy>& states,
    const GoodsVec& catalogGoods,
    const Current& current, std::string* error = nullptr,
    const std::set<uint32_t>* seaEligibleStates = nullptr) {
  auto fail = [&](const char* why) -> std::optional<std::vector<NativeStateCapacitySnapshot>> {
    if (error) *error = why;
    return std::nullopt;
  };
  const uint32_t goodCount = static_cast<uint32_t>(catalogGoods.size());
  if (!module || module > UINT64_MAX - ProfileValue(0x05C80000, 0x05CB0000) || !world || states.empty() ||
      states.size() > 65536 || !goodCount || goodCount > 128 || !current()) {
    return fail("missing state capacity identity");
  }
  EconomyReadWindow window(reader);
  auto read = [&](uint64_t a, void* p, size_t n) { return window.Read(a, p, n); };
  auto field = [&](uint64_t p, uint64_t off, auto& v) {
    return p && off <= UINT64_MAX - p && sizeof(v) <= UINT64_MAX - (p + off) && read(p + off, &v, sizeof(v));
  };

  uint16_t modPriceImpact = 0xFFFF, modInfraAdd = 0xFFFF, modInfraMult = 0xFFFF;
  if (!field(module, ProfileValue(0x0540B430, 0x0543A3C4), modPriceImpact)) modPriceImpact = 0xFFFF;
  if (!field(module, ProfileValue(0x0540B38C, 0x0543A388), modInfraAdd) ||
      !field(module, ProfileValue(0x0540B3C4, 0x0543A404), modInfraMult) ||
      modInfraAdd == 0xFFFF || modInfraMult == 0xFFFF) {
    return fail("unreadable modifier type handles");
  }

  uint32_t transGoodId = UINT32_MAX;
  for (const auto& g : catalogGoods) {
    if (g.key == "transportation") transGoodId = g.id;
  }

  uint64_t bldgDb = 0, bldgEntries = 0;
  uint32_t bldgSlots = 0;
  if (field(module, ProfileValue(0x05C7A4E8, 0x05CAC5B8), bldgDb) && bldgDb) {
    field(bldgDb, 0x20, bldgEntries);
    field(bldgDb, 0x2C, bldgSlots);
  }

  uint64_t bldgEconDb = 0, bldgEconMasks = 0, bldgEconChunks = 0;
  uint32_t bldgEconCount = 0;
  if (field(module, ProfileValue(0x05C7AEC0, 0x05CACD38), bldgEconDb) && bldgEconDb) {
    field(bldgEconDb, 0x00, bldgEconMasks);
    field(bldgEconDb, 0x18, bldgEconCount);
    field(bldgEconDb, 0x80, bldgEconChunks);
  }

  uint64_t stateBldgsBuckets = 0;
  int32_t stateBldgsMask = -1;
  const bool haveBuildingIndex = field(world, 0x2DB8 + 0x30, stateBldgsBuckets) &&
      field(world, 0x2DB8 + 0x3C, stateBldgsMask);

  auto lookupStateBuildings = [&](uint32_t stateId, std::vector<uint32_t>& handles) {
    handles.clear();
    if (!haveBuildingIndex || !stateBldgsBuckets || stateBldgsMask < 0 || stateBldgsMask > (1 << 20)) return false;
    uint32_t h = ((uint32_t(stateId & 0xFFu) ^ 0x811C9DC5u) * 0x01000193u);
    h = ((h ^ uint32_t((stateId >> 8) & 0xFFu)) * 0x01000193u);
    h = ((h ^ uint32_t((stateId >> 16) & 0xFFu)) * 0x01000193u);
    h = ((h ^ uint32_t((stateId >> 24) & 0xFFu)) * 0x01000193u);
    uint64_t idx = uint64_t(int64_t(int32_t(h)) & int64_t(stateBldgsMask));
    for (uint32_t dist = 1; dist <= 256; ++dist, ++idx) {
      std::array<uint8_t, 0x28> entry{};
      if (!field(stateBldgsBuckets, idx * 0x28ull, entry)) return false;
      if (entry[4] < dist) return true;
      uint32_t key = 0;
      std::memcpy(&key, entry.data() + 8, 4);
      if (key == stateId) {
        uint64_t arrPtr = 0;
        uint32_t arrCap = 0, arrCnt = 0;
        std::memcpy(&arrPtr, entry.data() + 0x10, 8);
        std::memcpy(&arrCap, entry.data() + 0x18, 4);
        std::memcpy(&arrCnt, entry.data() + 0x1C, 4);
        if (arrCnt > arrCap || arrCnt > 4096) return false;
        handles.resize(arrCnt);
        return !arrCnt || (arrPtr && read(arrPtr, handles.data(), arrCnt * 4ull));
      }
    }
    return false;
  };

  auto readBldgObj = [&](uint32_t handle) -> uint64_t {
    const uint32_t slot = handle & 0xFFFFFFu;
    if (!bldgEntries || slot >= bldgSlots) return 0;
    std::array<uint8_t, 12> entry{};
    if (!field(bldgEntries, uint64_t(slot) * 16 + 4, entry)) return 0;
    uint32_t genWord = 0;
    uint64_t obj = 0;
    std::memcpy(&genWord, entry.data(), 4);
    if ((genWord & 0xFF000000u) != (handle & 0xFF000000u)) return 0;
    std::memcpy(&obj, entry.data() + 4, 8);
    return obj;
  };

  auto readBldgSellGood = [&](uint32_t handle, uint32_t goodIdx) -> std::optional<int64_t> {
    const uint32_t slot = handle & 0xFFFFFFu;
    if (!bldgEconChunks || !bldgEconMasks || slot >= bldgEconCount || goodIdx >= goodCount) return std::nullopt;
    uint32_t maskWord = 0;
    if (!field(bldgEconMasks, uint64_t(slot >> 5) * 4ull, maskWord) ||
        !(maskWord & (uint32_t(1) << (slot & 0x1Fu)))) return std::nullopt;
    uint64_t chunkPtr = 0;
    if (!field(bldgEconChunks, uint64_t(slot >> 10) * 8ull, chunkPtr) || !chunkPtr) return std::nullopt;
    detail::GoodsValues sell;
    if (!detail::ReadGoodsCounterValues(
            read, chunkPtr + uint64_t(slot & 0x3FFu) * 0xB0ull + 0x50ull, goodCount, sell)) {
      return std::nullopt;
    }
    return sell[goodIdx];
  };

  std::vector<NativeStateCapacitySnapshot> out;
  out.reserve(states.size());
  detail::GoodsValues bldgSell, totalSell, vanillaBuy, localPrices;
  std::vector<uint32_t> stateBldgs;
  enum class BuildingKind : uint8_t { Other, Railway, Port };
  std::unordered_map<uint64_t, BuildingKind> buildingKinds;

  for (const auto& s : states) {
    const uint64_t obj = ReadNativeStateObject(read, module, s.id);
    if (!obj) return fail("invalid state handle during capacity copy");

    NativeStateCapacitySnapshot row;
    row.state = s.id;
    row.world = world;
    row.priceImpactModId = modPriceImpact;
    if (!field(obj, 0x68, row.seaAccessFactorFixed) ||
        !field(obj, ProfileValue(0x1DC0, 0x1D98), row.grossInfrastructureFixed) ||
        !field(obj, ProfileValue(0x1DF0, 0x1DC8), row.infrastructureUsageFixed)) {
      return fail("unreadable CState capacity scalars");
    }

    uint64_t modNode = 0;
    int64_t rawInfraMultFixed = 0;
    if (!field(obj, kStateOffModifierNode, modNode) || !modNode || modNode > UINT64_MAX - 0x10 ||
        !detail::LookupNativeModifier(read, modNode + 0x10, modInfraMult, &rawInfraMultFixed)) {
      row.capacityUnreliable = true;
      row.priceImpactUnreliable = true;
      out.push_back(row);
      continue;
    }

    // Validate the legacy price signal independently of physical rail capacity.
    auto readPriceImpact = [&]() {
      int64_t cached = 0, raw = 0;
      bool hasRaw = false;
      if (modPriceImpact == 0xFFFF || !field(obj, 0x58, row.vanillaMarketAccessFixed) ||
          !field(obj, 0x60, cached) || cached < 0 || cached > 100000 ||
          !detail::LookupNativeModifier(read, modNode + 0x10, modPriceImpact, &raw, &hasRaw) || !hasRaw ||
          raw < INT64_MIN + row.basePriceImpactFixed) return false;
      // The first direct item may be additive. Keep the v1 LA reference separate from the live sum.
      row.scriptPriceModifiersFixed = raw - row.basePriceImpactFixed;
      return true;
    };
    row.priceImpactUnreliable = !readPriceImpact();

    const bool haveBldgSell = detail::ReadGoodsCounterValues(read, obj + 0x1D0, goodCount, bldgSell);
    const bool haveTotalSell = detail::ReadGoodsCounterValues(read, obj + 0xD0, goodCount, totalSell);
    // CState + 0x170 (smd + 0x158) = vanilla building + pop buy orders, unaffected by smd + 0x258 modifier buy orders.
    const bool haveVanillaBuy = detail::ReadGoodsCounterValues(read, obj + 0x170, goodCount, vanillaBuy);
    const bool havePrices = detail::ReadGoodsCounterValues(read, obj + kStateOffLocalPrices, goodCount, localPrices);
    if (!haveBldgSell || !haveTotalSell || !haveVanillaBuy) return fail("unreadable CState building goods counters");

    if (havePrices) {
      row.localPricesFixed.assign(localPrices.begin(), localPrices.begin() + goodCount);
      if (transGoodId < goodCount) {
        row.localTransPriceFixed = localPrices[transGoodId];
        row.stateOutputValueFixed = detail::BuildingSalesFixed(bldgSell, localPrices, goodCount);
      }
    }

    // A state's spare transportation is only a ceiling, never a substitute for railway sales.
    bool hasPortBuilding = false;
    auto readRailCapacity = [&]() {
      if (!lookupStateBuildings(s.id, stateBldgs)) return false;
      std::set<uint32_t> railways;
      int64_t railTransSell = 0, railInfraRawAdd = 0;
      for (uint32_t bh : stateBldgs) {
        const uint64_t bObj = readBldgObj(bh);
        int32_t level = 0;
        if (!bObj || !field(bObj, 0xE8, level)) return false;
        if (level <= 0) continue;
        uint64_t bType = 0;
        if (!field(bObj, 0xF0, bType) || !bType || bType > UINT64_MAX - 0x18) return false;
        auto kind = buildingKinds.find(bType);
        if (kind == buildingKinds.end()) {
          std::string key;
          if (!detail::ReadPdxShortString(read, bType + 0x18, &key)) return false;
          BuildingKind parsed = BuildingKind::Other;
          if (key == "building_railway") parsed = BuildingKind::Railway;
          else if (key == "building_port") parsed = BuildingKind::Port;
          kind = buildingKinds.emplace(bType, parsed).first;
        }
        if (kind->second == BuildingKind::Port) {
          hasPortBuilding = true;
          continue;
        }
        if (kind->second != BuildingKind::Railway || !railways.insert(bh).second) continue;
        if (transGoodId < goodCount) {
          const auto sales = readBldgSellGood(bh, transGoodId);
          if (!sales || *sales > INT64_MAX - railTransSell) return false;
          railTransSell += *sales;
        }

        uint64_t holder = 0;
        std::array<uint64_t, 8> nodes{};
        if (!field(bObj, 0x260, holder) || !field(holder, 0x40, nodes)) return false;
        auto findChild = [&](uint64_t parent, auto matches, uint64_t& child, int64_t& scale) {
          uint64_t data = 0;
          uint32_t cap = 0, count = 0;
          if (!field(parent, 0x1B8, data) || !field(parent, 0x1C0, cap) ||
              !field(parent, 0x1C4, count) || count > cap || count > 4096) return false;
          for (uint32_t i = 0; i < count; ++i) {
            const uint64_t offset = uint64_t(i) * 0x28;
            uint64_t candidate = 0;
            if (!field(data, offset + 0x20, candidate)) return false;
            if (candidate <= 0x10000 || !matches(candidate)) continue;
            if (child || !field(data, offset, scale)) return false;
            child = candidate;
          }
          return child != 0;
        };
        uint64_t child = 0;
        int64_t scale = 0, parentScale = 100000, infra = 0;
        if (!findChild(modNode, [&](uint64_t n) {
#if defined(FREIGHT_PROFILE_1153)
              if (n == modNode + 0x320) return true;
#endif
              return std::find(nodes.begin(), nodes.end(), n) != nodes.end();
            }, child, scale)) return false;
#if defined(FREIGHT_PROFILE_1153)
        // 1.15.3 groups building contributions under the state's aggregate modifier.
        if (child == modNode + 0x320) {
          const auto parent = child;
          parentScale = scale;
          child = 0;
          if (!nodes[2] || !findChild(parent, [&](uint64_t n) { return n == nodes[2] + 0x320; },
                                     child, scale)) return false;
        }
#endif
        if (child > UINT64_MAX - 0x10 ||
            !detail::LookupNativeModifier(read, child + 0x10, modInfraAdd, &infra)) return false;
        if (infra <= 0 || scale <= 0 || parentScale <= 0) continue;
        const auto base = __int128(infra) * scale / 100000;
        if (base > INT64_MAX) return false;
        const auto add = base * parentScale / 100000;
        if (add > INT64_MAX - railInfraRawAdd) return false;
        railInfraRawAdd += int64_t(add);
      }
      const auto mult = std::max<__int128>(0, __int128(100000) + rawInfraMultFixed);
      const auto railInfra = (railInfraRawAdd * mult + 50000) / 100000;
      if (railInfra > INT64_MAX) return false;
      row.railInfrastructureFixed = int64_t(railInfra);
      if (transGoodId < goodCount) {
        const auto spare = std::max<int64_t>(0, totalSell[transGoodId] - vanillaBuy[transGoodId]);
        row.availableTransportSupplyFixed = std::min(railTransSell, spare);
      }
      return true;
    };
    row.capacityUnreliable = !readRailCapacity();
    row.hasSeaAccess = !row.capacityUnreliable &&
        (row.seaAccessFactorFixed > 0 || hasPortBuilding ||
         (seaEligibleStates && seaEligibleStates->count(s.id) != 0));
    out.push_back(row);
  }

  if (!window.FinishSection() || !current()) return fail("state capacity inputs mutated during copy");
  if (error) error->clear();
  return out;
}

} // namespace v3

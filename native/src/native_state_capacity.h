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
#include <vector>

namespace v3 {

inline constexpr uint64_t kStateOffModifierNode = ProfileValue(0x1950, 0x1928);
inline constexpr uint64_t kStateOffLocalPrices = ProfileValue(0xA10, 0x9E8);

struct NativeStateCapacitySnapshot {
  uint32_t state = 0;
  uint64_t world = 0;
  uint16_t priceImpactModId = 0xFFFF;
  int64_t grossInfrastructureFixed = 0;
  int64_t railInfrastructureFixed = 0;
  int64_t infrastructureUsageFixed = 0;
  int64_t availableTransportSupplyFixed = 0;
  int64_t seaAccessFactorFixed = 0;
  int64_t basePriceImpactFixed = 75000;
  int64_t scriptPriceModifiersFixed = 0;
  int64_t vanillaMarketAccessFixed = 100000;
  int64_t stateOutputValueFixed = 0;
  int64_t localTransPriceFixed = 0;
  bool operator==(const NativeStateCapacitySnapshot&) const = default;
};

namespace detail {

// Exact Robin-Hood lookup matching CModifier::GetValue (1.15.1 RVA 0x0084C930).
template <class ReadFn>
inline bool LookupNativeModifier(const ReadFn& read, uint64_t cmodifierAddr, uint16_t modId,
                                 int64_t* outValue) {
  if (!cmodifierAddr || modId == 0xFFFF || !outValue) return false;
  std::array<uint8_t, 0x20> hdr{};
  if (!read(cmodifierAddr, hdr.data(), hdr.size())) return false;
  uint64_t buckets = 0;
  int32_t mask = 0;
  std::memcpy(&buckets, hdr.data() + 0x08, 8);
  std::memcpy(&mask, hdr.data() + 0x14, 4);
  const uint8_t maxProbe = hdr[0x18];
  *outValue = 0;
  if (!buckets || mask < 0 || mask > (1 << 20)) return true;

  uint32_t h = ((uint32_t(modId & 0xFFu) ^ 0x811C9DC5u) * 0x01000193u);
  h = ((h ^ uint32_t((modId >> 8) & 0xFFu)) * 0x01000193u);
  uint64_t idx = uint64_t(int64_t(int32_t(h)) & int64_t(mask));
  for (uint32_t dist = 1; dist <= uint32_t(maxProbe) + 1 && dist <= 256; ++dist, ++idx) {
    std::array<uint8_t, 24> entry{};
    if (!read(buckets + idx * 24ull, entry.data(), entry.size())) return false;
    if (entry[4] < dist) break;
    uint16_t key = 0;
    std::memcpy(&key, entry.data() + 8, 2);
    if (key == modId) {
      std::memcpy(outValue, entry.data() + 0x10, 8);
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
  in.grossInfrastructure = double(raw.grossInfrastructureFixed) / 100000.0;
  in.railInfrastructure = std::max(0.0, double(raw.railInfrastructureFixed) / 100000.0);
  in.infrastructureUsage = std::max(0.0, double(raw.infrastructureUsageFixed) / 100000.0);
  in.availableTransportSupply = std::max(0.0, double(raw.availableTransportSupplyFixed) / 100000.0);
  in.seaAccessFactor = std::clamp(double(raw.seaAccessFactorFixed) / 100000.0, 0.0, 1.0);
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
    const Current& current, std::string* error = nullptr) {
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
  if (!field(module, ProfileValue(0x0540B430, 0x0543A3C4), modPriceImpact) ||
      !field(module, ProfileValue(0x0540B38C, 0x0543A388), modInfraAdd) ||
      !field(module, ProfileValue(0x0540B3C4, 0x0543A404), modInfraMult) ||
      modPriceImpact == 0xFFFF || modInfraAdd == 0xFFFF || modInfraMult == 0xFFFF) {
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
  field(world + 0x2DB8ull, 0x30, stateBldgsBuckets);
  field(world + 0x2DB8ull, 0x3C, stateBldgsMask);

  auto lookupStateBuildings = [&](uint32_t stateId, std::vector<uint32_t>& handles) {
    handles.clear();
    if (!stateBldgsBuckets || stateBldgsMask < 0 || stateBldgsMask > (1 << 20)) return;
    uint32_t h = ((uint32_t(stateId & 0xFFu) ^ 0x811C9DC5u) * 0x01000193u);
    h = ((h ^ uint32_t((stateId >> 8) & 0xFFu)) * 0x01000193u);
    h = ((h ^ uint32_t((stateId >> 16) & 0xFFu)) * 0x01000193u);
    h = ((h ^ uint32_t((stateId >> 24) & 0xFFu)) * 0x01000193u);
    uint64_t idx = uint64_t(int64_t(int32_t(h)) & int64_t(stateBldgsMask));
    for (uint32_t dist = 1; dist <= 256; ++dist, ++idx) {
      std::array<uint8_t, 0x28> entry{};
      if (!read(stateBldgsBuckets + idx * 0x28ull, entry.data(), entry.size())) return;
      if (entry[4] < dist) return;
      uint32_t key = 0;
      std::memcpy(&key, entry.data() + 8, 4);
      if (key == stateId) {
        uint64_t arrPtr = 0;
        uint32_t arrCap = 0, arrCnt = 0;
        std::memcpy(&arrPtr, entry.data() + 0x10, 8);
        std::memcpy(&arrCap, entry.data() + 0x18, 4);
        std::memcpy(&arrCnt, entry.data() + 0x1C, 4);
        if (arrPtr && arrCnt <= arrCap && arrCnt <= 4096) {
          handles.resize(arrCnt);
          if (arrCnt > 0 && !read(arrPtr, handles.data(), arrCnt * 4ull)) handles.clear();
        }
        return;
      }
    }
  };

  auto readBldgObj = [&](uint32_t handle) -> uint64_t {
    const uint32_t slot = handle & 0xFFFFFFu;
    if (!bldgEntries || slot >= bldgSlots) return 0;
    const uint64_t entAddr = bldgEntries + uint64_t(slot) * 16ull;
    uint32_t genWord = 0;
    uint64_t obj = 0;
    if (!field(entAddr, 4, genWord) || (genWord & 0xFF000000u) != (handle & 0xFF000000u) ||
        !field(entAddr, 8, obj) || !obj) {
      return 0;
    }
    return obj;
  };

  auto readBldgSellGood = [&](uint32_t handle, uint32_t goodIdx) -> int64_t {
    const uint32_t slot = handle & 0xFFFFFFu;
    if (!bldgEconChunks || !bldgEconMasks || slot >= bldgEconCount || goodIdx >= goodCount) return 0;
    uint32_t maskWord = 0;
    if (!field(bldgEconMasks, uint64_t(slot >> 5) * 4ull, maskWord)) return 0;
    if (!(maskWord & (uint32_t(1) << (slot & 0x1Fu)))) return 0;
    uint64_t chunkPtr = 0;
    if (!field(bldgEconChunks, uint64_t(slot >> 10) * 8ull, chunkPtr) || !chunkPtr) return 0;
    detail::GoodsValues sell;
    if (!detail::ReadGoodsCounterValues(
            read, chunkPtr + uint64_t(slot & 0x3FFu) * 0xB0ull + 0x50ull, goodCount, sell)) {
      return 0;
    }
    return sell[goodIdx];
  };

  std::vector<NativeStateCapacitySnapshot> out;
  out.reserve(states.size());
  detail::GoodsValues bldgSell, totalSell, vanillaBuy, localPrices;
  std::vector<uint32_t> stateBldgs;

  for (const auto& s : states) {
    const uint64_t obj = ReadNativeStateObject(read, module, s.id);
    if (!obj) return fail("invalid state handle during capacity copy");

    NativeStateCapacitySnapshot row;
    row.state = s.id;
    row.world = world;
    row.priceImpactModId = modPriceImpact;
    int64_t cachedPriceImpactFixed = 75000;
    if (!field(obj, 0x58, row.vanillaMarketAccessFixed) ||
        !field(obj, 0x60, cachedPriceImpactFixed) ||
        !field(obj, 0x68, row.seaAccessFactorFixed) ||
        !field(obj, ProfileValue(0x1DC0, 0x1D98), row.grossInfrastructureFixed) ||
        !field(obj, ProfileValue(0x1DF0, 0x1DC8), row.infrastructureUsageFixed)) {
      return fail("unreadable CState capacity scalars");
    }

    uint64_t modNode = 0;
    int64_t rawPriceImpactFixed = 75000, rawInfraMultFixed = 0;
    if (!field(obj, kStateOffModifierNode, modNode) || !modNode ||
        !detail::LookupNativeModifier(read, modNode + 0x10, modPriceImpact, &rawPriceImpactFixed) ||
        !detail::LookupNativeModifier(read, modNode + 0x10, modInfraMult, &rawInfraMultFixed)) {
      return fail("unreadable CState modifier node");
    }

    // Read runtime base_values price_impact from direct static modifier list [modNode + 0x50].
    uint64_t directData = 0;
    uint32_t directCap = 0, directCnt = 0;
    if (field(modNode, 0x50, directData) && field(modNode, 0x58, directCap) &&
        field(modNode, 0x5C, directCnt) && directData && directCnt > 0 &&
        directCnt <= directCap && directCnt <= 256) {
      int64_t scale0 = 0;
      uint64_t mod0 = 0;
      if (field(directData, 0x00, scale0) && field(directData, 0x20, mod0) && mod0 && scale0 > 0) {
        int64_t val0 = 0;
        if (detail::LookupNativeModifier(read, mod0, modPriceImpact, &val0) && val0 > 0) {
          row.basePriceImpactFixed = (val0 * scale0) / 100000;
        }
      }
    }
    row.scriptPriceModifiersFixed = rawPriceImpactFixed - row.basePriceImpactFixed;

    const bool haveBldgSell = detail::ReadGoodsCounterValues(read, obj + 0x1D0, goodCount, bldgSell);
    const bool haveTotalSell = detail::ReadGoodsCounterValues(read, obj + 0xD0, goodCount, totalSell);
    // CState + 0x170 (smd + 0x158) = vanilla building + pop buy orders, unaffected by smd + 0x258 modifier buy orders.
    const bool haveVanillaBuy = detail::ReadGoodsCounterValues(read, obj + 0x170, goodCount, vanillaBuy);
    const bool havePrices = detail::ReadGoodsCounterValues(read, obj + kStateOffLocalPrices, goodCount, localPrices);
    if (!haveBldgSell || !haveTotalSell || !haveVanillaBuy) return fail("unreadable CState building goods counters");

    if (havePrices && transGoodId < goodCount) {
      row.localTransPriceFixed = localPrices[transGoodId];
      row.stateOutputValueFixed = detail::BuildingSalesFixed(bldgSell, localPrices, goodCount);
    }

    std::set<uint64_t> railModNodes;
    int64_t railTransSell = 0;
    bool hasRailwayBuilding = false;
    lookupStateBuildings(s.id, stateBldgs);
    for (uint32_t bh : stateBldgs) {
      const uint64_t bObj = readBldgObj(bh);
      if (!bObj) continue;
      uint64_t bType = 0;
      int32_t level = 0;
      if (!field(bObj, 0xF0, bType) || !bType || !field(bObj, 0xE8, level) || level <= 0) continue;
      std::string bKey;
      if (!detail::ReadPdxShortString(read, bType + 0x18, &bKey) || bKey != "building_railway") continue;
      hasRailwayBuilding = true;
      if (transGoodId < goodCount) {
        railTransSell += readBldgSellGood(bh, transGoodId);
      }
      uint64_t holder = 0;
      if (field(bObj, 0x260, holder) && holder) {
        for (uint64_t off = 0x40; off <= 0x78; off += 8) {
          uint64_t ptr = 0;
          if (field(holder, off, ptr) && ptr > 0x10000) railModNodes.insert(ptr);
        }
      }
    }

    int64_t railInfraRawAdd = 0;
    if (!railModNodes.empty()) {
      uint64_t childData = 0;
      uint32_t childCap = 0, childCnt = 0;
      if (field(modNode, 0x1B8, childData) && field(modNode, 0x1C0, childCap) &&
          field(modNode, 0x1C4, childCnt) && childData && childCnt <= childCap && childCnt <= 4096) {
        for (uint32_t i = 0; i < childCnt; ++i) {
          int64_t cScale = 0;
          uint64_t cNode = 0;
          if (!field(childData + uint64_t(i) * 0x28ull, 0x00, cScale) ||
              !field(childData + uint64_t(i) * 0x28ull, 0x20, cNode) || !cNode) {
            continue;
          }
          if (railModNodes.count(cNode)) {
            int64_t cInfra = 0;
            if (detail::LookupNativeModifier(read, cNode + 0x10, modInfraAdd, &cInfra) && cInfra > 0 && cScale > 0) {
              railInfraRawAdd += (cInfra * cScale) / 100000;
            }
          }
        }
      }
    }
    const int64_t netStateBldgTrans =
        (transGoodId < goodCount) ? std::max<int64_t>(0, totalSell[transGoodId] - vanillaBuy[transGoodId]) : 0;
    if (railInfraRawAdd == 0 && hasRailwayBuilding) {
      railInfraRawAdd = railTransSell > 0 ? railTransSell : netStateBldgTrans;
    }
    const double multFactor = std::max(0.0, 1.0 + double(rawInfraMultFixed) / 100000.0);
    row.railInfrastructureFixed = static_cast<int64_t>(std::llround(double(railInfraRawAdd) * multFactor));

    if (transGoodId < goodCount) {
      if (!stateBldgsBuckets) {
        row.availableTransportSupplyFixed = netStateBldgTrans;
      } else if (hasRailwayBuilding) {
        row.availableTransportSupplyFixed =
            railTransSell > 0 ? std::min(railTransSell, netStateBldgTrans) : netStateBldgTrans;
      } else {
        row.availableTransportSupplyFixed = 0;
      }
    }
    out.push_back(row);
  }

  if (!window.Unchanged() || !current()) return fail("state capacity inputs mutated during copy");
  if (error) error->clear();
  return out;
}

} // namespace v3

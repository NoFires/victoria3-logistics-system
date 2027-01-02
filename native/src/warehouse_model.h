#pragma once
// Offline deterministic fixed-point warehousing / stockpiling model (C++20).
// Self-contained: zero Win32, zero V3MF, zero floating-point in core math,
// zero raw __int128, zero dependency on freight.h / freight_goods_profile.h.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace v3 {

// Global fixed-point scales locked across Theater B and Theater C.
inline constexpr int64_t kWarehouseQuantityScale = 1000;            // *Milli = 1e3
inline constexpr int64_t kWarehouseRateScale = 100000;              // *Fixed = 1e5 (100% = 100000)
inline constexpr int64_t kWarehouseSpaceScale = 1000;               // spaceFactorMilli = 1e3
inline constexpr int64_t kWarehouseMaxCapacityMilli = 100000000LL;  // 100,000 standard units
inline constexpr int64_t kWarehouseDefaultDurableDecayFixed = 100;  // 0.10% / week
inline constexpr int64_t kWarehouseHighDecayThresholdFixed = 1500;  // >= 1.50% / week blocked in Stage 2
inline constexpr int64_t kWarehouseOverflowExtraDecayFixed = 5000;  // +5.00% / week open-air penalty
inline constexpr int64_t kWarehouseMinDeadbandRateFixed = 15000;    // >= 15.0% of base price
inline constexpr uint32_t kWarehouseOverflowCooldownWeeks = 4u;
inline constexpr uint32_t kWarehouseDecayOnlyBlockWeeks = 4u;
inline constexpr int64_t kWarehouseHysteresisRatioFixed = 80000;    // 80% of target stock
inline constexpr int64_t kWarehouseStage2SalesCapRateFixed = 1000;  // < 1.0% state building sales
inline constexpr int64_t kWarehouse3bSalesCapRateFixed = 2000;      // 2.0% shared transport ceiling

namespace warehouse_detail {

inline constexpr int64_t kI64Max = std::numeric_limits<int64_t>::max();
inline constexpr int64_t kI64Min = std::numeric_limits<int64_t>::min();

inline constexpr uint64_t AbsToU64(int64_t v) noexcept {
  if (v >= 0) return static_cast<uint64_t>(v);
  if (v == kI64Min) return static_cast<uint64_t>(kI64Max) + 1ULL;
  return static_cast<uint64_t>(-v);
}

inline constexpr int64_t AddSatI64(int64_t a, int64_t b) noexcept {
  if (b > 0 && a > kI64Max - b) return kI64Max;
  if (b < 0 && a < kI64Min - b) return kI64Min;
  return a + b;
}

inline constexpr int64_t SubSatI64(int64_t a, int64_t b) noexcept {
  if (b < 0 && a > kI64Max + b) return kI64Max;
  if (b > 0 && a < kI64Min + b) return kI64Min;
  return a - b;
}

struct UInt128 {
  uint64_t hi = 0;
  uint64_t lo = 0;
};

inline constexpr UInt128 MulU64(uint64_t a, uint64_t b) noexcept {
#if defined(__SIZEOF_INT128__)
  __extension__ const unsigned __int128 prod =
      static_cast<unsigned __int128>(a) * static_cast<unsigned __int128>(b);
  return UInt128{static_cast<uint64_t>(prod >> 64), static_cast<uint64_t>(prod)};
#else
  const uint64_t aLo = a & 0xFFFFFFFFULL;
  const uint64_t aHi = a >> 32;
  const uint64_t bLo = b & 0xFFFFFFFFULL;
  const uint64_t bHi = b >> 32;

  const uint64_t p0 = aLo * bLo;
  const uint64_t p1 = aLo * bHi;
  const uint64_t p2 = aHi * bLo;
  const uint64_t p3 = aHi * bHi;

  const uint64_t mid1 = (p0 >> 32) + (p1 & 0xFFFFFFFFULL) + (p2 & 0xFFFFFFFFULL);
  const uint64_t lo = (p0 & 0xFFFFFFFFULL) | (mid1 << 32);
  const uint64_t hi = p3 + (p1 >> 32) + (p2 >> 32) + (mid1 >> 32);
  return UInt128{hi, lo};
#endif
}

struct DivModResultU64 {
  uint64_t quot = 0;
  uint64_t rem = 0;
  bool overflow = false;
};

inline constexpr DivModResultU64 DivModU128ByU64(UInt128 num, uint64_t denom) noexcept {
  if (denom == 0) return DivModResultU64{0, 0, true};
  if (num.hi >= denom) return DivModResultU64{std::numeric_limits<uint64_t>::max(), 0, true};
#if defined(__SIZEOF_INT128__)
  __extension__ const unsigned __int128 full =
      (static_cast<unsigned __int128>(num.hi) << 64) | static_cast<unsigned __int128>(num.lo);
  return DivModResultU64{static_cast<uint64_t>(full / denom), static_cast<uint64_t>(full % denom), false};
#else
  uint64_t rem = num.hi;
  uint64_t quot = 0;
  for (int bit = 63; bit >= 0; --bit) {
    const uint64_t carry = rem >> 63;
    rem = (rem << 1) | ((num.lo >> bit) & 1ULL);
    quot <<= 1;
    if (carry || rem >= denom) {
      rem -= denom;
      quot |= 1ULL;
    }
  }
  return DivModResultU64{quot, rem, false};
#endif
}

inline constexpr int64_t MulSatI64(int64_t a, int64_t b) noexcept {
  if (a == 0 || b == 0) return 0;
  const bool neg = (a < 0) != (b < 0);
  const UInt128 prod = MulU64(AbsToU64(a), AbsToU64(b));
  if (prod.hi != 0) return neg ? kI64Min : kI64Max;
  if (!neg) {
    return (prod.lo >= static_cast<uint64_t>(kI64Max)) ? kI64Max : static_cast<int64_t>(prod.lo);
  }
  const uint64_t absMin = static_cast<uint64_t>(kI64Max) + 1ULL;
  if (prod.lo >= absMin) return kI64Min;
  return -static_cast<int64_t>(prod.lo);
}

inline constexpr int64_t ClampSignedMagnitude(uint64_t mag, bool neg) noexcept {
  if (!neg) {
    return (mag >= static_cast<uint64_t>(kI64Max)) ? kI64Max : static_cast<int64_t>(mag);
  }
  const uint64_t absMin = static_cast<uint64_t>(kI64Max) + 1ULL;
  if (mag >= absMin) return kI64Min;
  return -static_cast<int64_t>(mag);
}

inline constexpr int64_t MulDivTruncI64(int64_t a, int64_t b, int64_t denom) noexcept {
  if (denom == 0 || a == 0 || b == 0) return 0;
  const bool neg = ((a < 0) != (b < 0)) != (denom < 0);
  const DivModResultU64 dm = DivModU128ByU64(MulU64(AbsToU64(a), AbsToU64(b)), AbsToU64(denom));
  if (dm.overflow) return neg ? kI64Min : kI64Max;
  return ClampSignedMagnitude(dm.quot, neg);
}

inline constexpr int64_t MulDivFloorI64(int64_t a, int64_t b, int64_t denom) noexcept {
  if (denom == 0 || a == 0 || b == 0) return 0;
  const bool neg = ((a < 0) != (b < 0)) != (denom < 0);
  const DivModResultU64 dm = DivModU128ByU64(MulU64(AbsToU64(a), AbsToU64(b)), AbsToU64(denom));
  if (dm.overflow) return neg ? kI64Min : kI64Max;
  uint64_t mag = dm.quot;
  if (neg && dm.rem != 0) {
    if (mag == std::numeric_limits<uint64_t>::max()) return kI64Min;
    ++mag;
  }
  return ClampSignedMagnitude(mag, neg);
}

inline constexpr int64_t MulDivCeilI64(int64_t a, int64_t b, int64_t denom) noexcept {
  if (denom == 0 || a == 0 || b == 0) return 0;
  const bool neg = ((a < 0) != (b < 0)) != (denom < 0);
  const DivModResultU64 dm = DivModU128ByU64(MulU64(AbsToU64(a), AbsToU64(b)), AbsToU64(denom));
  if (dm.overflow) return neg ? kI64Min : kI64Max;
  uint64_t mag = dm.quot;
  if (!neg && dm.rem != 0) {
    if (mag == std::numeric_limits<uint64_t>::max()) return kI64Max;
    ++mag;
  }
  return ClampSignedMagnitude(mag, neg);
}

inline std::string TrimAscii(std::string_view s) {
  size_t a = 0;
  size_t b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
  return std::string(s.substr(a, b - a));
}

inline std::string LowerAscii(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

inline std::optional<int64_t> ParseI64(const std::string& s) {
  if (s.empty()) return std::nullopt;
  char* end = nullptr;
  const long long v = std::strtoll(s.c_str(), &end, 10);
  if (!end || end != s.c_str() + s.size()) return std::nullopt;
  return static_cast<int64_t>(v);
}

inline std::optional<uint32_t> ParseU32(const std::string& s) {
  if (s.empty() || s[0] == '-') return std::nullopt;
  char* end = nullptr;
  const unsigned long long v = std::strtoull(s.c_str(), &end, 10);
  if (!end || end != s.c_str() + s.size() || v > std::numeric_limits<uint32_t>::max()) return std::nullopt;
  return static_cast<uint32_t>(v);
}

inline std::optional<bool> ParseBool(const std::string& s) {
  const std::string low = LowerAscii(s);
  if (low == "1" || low == "true" || low == "yes" || low == "on") return true;
  if (low == "0" || low == "false" || low == "no" || low == "off") return false;
  return std::nullopt;
}

} // namespace warehouse_detail

enum class WarehouseGoodCategory : uint8_t {
  Unknown = 0,
  Military = 1,
  Staple = 2,
  Industrial = 3,
  Luxury = 4,
  Perishable = 5,
  Service = 6
};

enum class WarehouseMode : uint8_t {
  ShadowOnly = 0,
  Stage2OrderInjection = 1,
  CoupledEconomyV2 = 2
};

enum class WarehouseUpkeepMode : uint8_t {
  TransportBuy2A = 0,
  BuildingContentPack2B = 1
};

enum class WarehouseDirection : uint8_t {
  None = 0,
  Intake = 1,
  Release = 2
};

struct WarehouseGoodDef {
  std::string goodKey;
  WarehouseGoodCategory category = WarehouseGoodCategory::Unknown;
  int64_t basePriceFixed = 2000000;                                      // GBP 20.00 default
  int64_t spaceFactorMilli = 1000;                                       // max(weight, volume) in 1e3
  int64_t baseStorageLossRateFixed = kWarehouseDefaultDurableDecayFixed; // 0.10% / week default
  bool localOnly = false;
  bool tradeable = true;
  bool fixedPrice = false;

  bool Storable() const noexcept {
    return !localOnly && tradeable && !fixedPrice && category != WarehouseGoodCategory::Service;
  }

  bool operator==(const WarehouseGoodDef&) const = default;
};

// Self-contained pure int64_t default table covering 50 vanilla Victoria 3 goods.
// Durable goods default to 100 (0.10%/week); unknown workshop goods fall back to k=1000, loss=100.
inline const std::map<std::string, WarehouseGoodDef>& DefaultWarehouseGoodsTable() {
  static const std::map<std::string, WarehouseGoodDef> kTable{
      // Military / strategic munitions & materiel
      {"small_arms", {"small_arms", WarehouseGoodCategory::Military, 6000000, 1100, 100, false, true, false}},
      {"artillery", {"artillery", WarehouseGoodCategory::Military, 7000000, 2200, 100, false, true, false}},
      {"ammunition", {"ammunition", WarehouseGoodCategory::Military, 5000000, 1400, 100, false, true, false}},
      {"tanks", {"tanks", WarehouseGoodCategory::Military, 8000000, 2800, 100, false, true, false}},
      {"manowars", {"manowars", WarehouseGoodCategory::Military, 7000000, 2500, 100, false, true, false}},
      {"ironclads", {"ironclads", WarehouseGoodCategory::Military, 8000000, 3000, 100, false, true, false}},
      {"aeroplanes", {"aeroplanes", WarehouseGoodCategory::Military, 8000000, 2400, 100, false, true, false}},
      {"explosives", {"explosives", WarehouseGoodCategory::Military, 5000000, 1200, 100, false, true, false}},

      // Heavy industrial & raw bulk goods
      {"coal", {"coal", WarehouseGoodCategory::Industrial, 3000000, 1600, 100, false, true, false}},
      {"iron", {"iron", WarehouseGoodCategory::Industrial, 4000000, 1800, 100, false, true, false}},
      {"lead", {"lead", WarehouseGoodCategory::Industrial, 4000000, 1900, 100, false, true, false}},
      {"sulfur", {"sulfur", WarehouseGoodCategory::Industrial, 5000000, 1500, 100, false, true, false}},
      {"steel", {"steel", WarehouseGoodCategory::Industrial, 5000000, 1700, 100, false, true, false}},
      {"tools", {"tools", WarehouseGoodCategory::Industrial, 4000000, 1300, 100, false, true, false}},
      {"engines", {"engines", WarehouseGoodCategory::Industrial, 6000000, 2000, 100, false, true, false}},
      {"oil", {"oil", WarehouseGoodCategory::Industrial, 4000000, 1300, 100, false, true, false}},
      {"rubber", {"rubber", WarehouseGoodCategory::Industrial, 4000000, 1100, 100, false, true, false}},
      {"wood", {"wood", WarehouseGoodCategory::Industrial, 2000000, 1400, 100, false, true, false}},
      {"hardwood", {"hardwood", WarehouseGoodCategory::Industrial, 4000000, 1500, 100, false, true, false}},
      {"fertilizer", {"fertilizer", WarehouseGoodCategory::Industrial, 3000000, 1300, 200, false, true, false}},
      {"glass", {"glass", WarehouseGoodCategory::Industrial, 4000000, 1400, 100, false, true, false}},
      {"automobiles", {"automobiles", WarehouseGoodCategory::Luxury, 10000000, 2000, 100, false, true, false}},
      {"telephones", {"telephones", WarehouseGoodCategory::Luxury, 7000000, 1000, 100, false, true, false}},
      {"radios", {"radios", WarehouseGoodCategory::Luxury, 8000000, 1000, 100, false, true, false}},
      {"dye", {"dye", WarehouseGoodCategory::Industrial, 4000000, 900, 100, false, true, false}},
      {"gold", {"gold", WarehouseGoodCategory::Luxury, 10000000, 1500, 100, false, true, true}},
      {"paper", {"paper", WarehouseGoodCategory::Industrial, 3000000, 1300, 100, false, true, false}},
      {"fabric", {"fabric", WarehouseGoodCategory::Staple, 2000000, 1200, 100, false, true, false}},
      {"silk", {"silk", WarehouseGoodCategory::Luxury, 4000000, 1000, 100, false, true, false}},

      // Dry staples & consumer manufactures
      {"grain", {"grain", WarehouseGoodCategory::Staple, 2000000, 1200, 500, false, true, false}},
      {"sugar", {"sugar", WarehouseGoodCategory::Staple, 3000000, 1100, 300, false, true, false}},
      {"tobacco", {"tobacco", WarehouseGoodCategory::Staple, 4000000, 1200, 300, false, true, false}},
      {"coffee", {"coffee", WarehouseGoodCategory::Luxury, 5000000, 1000, 200, false, true, false}},
      {"tea", {"tea", WarehouseGoodCategory::Luxury, 5000000, 1200, 200, false, true, false}},
      {"opium", {"opium", WarehouseGoodCategory::Luxury, 5000000, 600, 200, false, true, false}},
      {"clothes", {"clothes", WarehouseGoodCategory::Staple, 3000000, 1500, 100, false, true, false}},
      {"luxury_clothes", {"luxury_clothes", WarehouseGoodCategory::Luxury, 6000000, 1600, 100, false, true, false}},
      {"furniture", {"furniture", WarehouseGoodCategory::Staple, 3000000, 2000, 100, false, true, false}},
      {"luxury_furniture", {"luxury_furniture", WarehouseGoodCategory::Luxury, 6000000, 2200, 100, false, true, false}},
      {"porcelain", {"porcelain", WarehouseGoodCategory::Luxury, 7000000, 1500, 100, false, true, false}},
      {"liquor", {"liquor", WarehouseGoodCategory::Staple, 3000000, 1300, 200, false, true, false}},
      {"wine", {"wine", WarehouseGoodCategory::Luxury, 5000000, 1300, 200, false, true, false}},

      // Perishables (high storage loss; >= 1500 blocked from automatic Stage 2 buy orders)
      {"fish", {"fish", WarehouseGoodCategory::Perishable, 2000000, 1100, 5000, false, true, false}},
      {"meat", {"meat", WarehouseGoodCategory::Perishable, 3000000, 1100, 4000, false, true, false}},
      {"fruit", {"fruit", WarehouseGoodCategory::Perishable, 3000000, 1200, 4000, false, true, false}},
      {"groceries", {"groceries", WarehouseGoodCategory::Perishable, 3000000, 1200, 1500, false, true, false}},

      // Local-only / non-storable service goods
      {"transportation", {"transportation", WarehouseGoodCategory::Service, 3000000, 1000, 0, true, false, false}},
      {"electricity", {"electricity", WarehouseGoodCategory::Service, 3000000, 1000, 0, true, false, false}},
      {"services", {"services", WarehouseGoodCategory::Service, 3000000, 1000, 0, true, false, false}},
      {"merchant_marine", {"merchant_marine", WarehouseGoodCategory::Service, 5000000, 1000, 0, true, false, false}},
  };
  return kTable;
}

inline WarehouseGoodDef SanitizeWarehouseGoodDef(WarehouseGoodDef def, int64_t defaultDurableDecayFixed) {
  if (def.basePriceFixed <= 0) def.basePriceFixed = 2000000;
  if (def.spaceFactorMilli <= 0) def.spaceFactorMilli = 1000;
  if (def.baseStorageLossRateFixed < 0) {
    def.baseStorageLossRateFixed = std::clamp<int64_t>(defaultDurableDecayFixed, 0, kWarehouseRateScale - 1);
  } else if (def.baseStorageLossRateFixed >= kWarehouseRateScale) {
    def.baseStorageLossRateFixed = kWarehouseRateScale - 1;
  }
  return def;
}

inline WarehouseGoodDef ResolveWarehouseGoodDef(
    const std::string& goodKey,
    const std::map<std::string, WarehouseGoodDef>& overrides = {},
    int64_t defaultDurableDecayFixed = kWarehouseDefaultDurableDecayFixed) {
  if (auto it = overrides.find(goodKey); it != overrides.end()) {
    WarehouseGoodDef d = it->second;
    if (d.goodKey.empty()) d.goodKey = goodKey;
    return SanitizeWarehouseGoodDef(std::move(d), defaultDurableDecayFixed);
  }
  const auto& table = DefaultWarehouseGoodsTable();
  if (auto it = table.find(goodKey); it != table.end()) {
    WarehouseGoodDef d = it->second;
    if (d.category != WarehouseGoodCategory::Perishable &&
        d.category != WarehouseGoodCategory::Service &&
        d.baseStorageLossRateFixed == kWarehouseDefaultDurableDecayFixed) {
      d.baseStorageLossRateFixed = std::clamp<int64_t>(defaultDurableDecayFixed, 0, kWarehouseRateScale - 1);
    }
    return SanitizeWarehouseGoodDef(std::move(d), defaultDurableDecayFixed);
  }
  WarehouseGoodDef fallback;
  fallback.goodKey = goodKey;
  fallback.category = WarehouseGoodCategory::Unknown;
  fallback.basePriceFixed = 2000000;
  fallback.spaceFactorMilli = 1000;
  fallback.baseStorageLossRateFixed = std::clamp<int64_t>(defaultDurableDecayFixed, 0, kWarehouseRateScale - 1);
  fallback.localOnly = false;
  fallback.tradeable = true;
  fallback.fixedPrice = false;
  return fallback;
}

inline int64_t ComputeOccupiedSpaceMilli(int64_t quantityMilli, int64_t spaceFactorMilli) noexcept {
  if (quantityMilli <= 0) return 0;
  const int64_t factor = (spaceFactorMilli > 0) ? spaceFactorMilli : kWarehouseSpaceScale;
  return warehouse_detail::MulDivCeilI64(quantityMilli, factor, kWarehouseSpaceScale);
}

inline int64_t ComputeWeeklyDecayMilli(int64_t stockMilli, int64_t effectiveDecayRateFixed) noexcept {
  if (stockMilli <= 0 || effectiveDecayRateFixed <= 0) return 0;
  const int64_t rate = std::clamp<int64_t>(effectiveDecayRateFixed, 0, kWarehouseRateScale - 1);
  if (rate <= 0) return 0;
  const int64_t raw = warehouse_detail::MulDivCeilI64(stockMilli, rate, kWarehouseRateScale);
  return std::clamp<int64_t>(std::max<int64_t>(1, raw), 1, stockMilli);
}

struct WarehousePolicy {
  bool enabled = true;
  bool emergencyRelease = false;
  bool emergencyStrategicIntake = false;
  bool wartimeMilitaryBoost = false;
  uint32_t targetWeeks = 4u;
  uint32_t turnaroundCooldownWeeks = 2u;
  int64_t strategicFloorShareFixed = 15000;        // 15% of single-good quota for military goods
  int64_t buyPriceCeilingRatioFixed = 90000;       // 0.90 * P0
  int64_t sellPriceFloorRatioFixed = 115000;       // 1.15 * P0 (25% deadband >= 15% minimum)
  int64_t weeklyIntakeCapRatioFixed = 25000;       // 25% of target per week
  int64_t weeklyReleaseCapRatioFixed = 35000;      // 35% of available stock per week
  int64_t emergencyReleaseCapRatioFixed = 50000;   // 50% of available stock per week on emergency

  bool operator==(const WarehousePolicy&) const = default;
};

inline WarehousePolicy SanitizeWarehousePolicy(WarehousePolicy p, std::vector<std::string>* warnings = nullptr) {
  auto warn = [&](const std::string& msg) {
    if (warnings) warnings->push_back(msg);
  };
  p.targetWeeks = std::clamp<uint32_t>(p.targetWeeks, 1u, 52u);
  if (p.turnaroundCooldownWeeks < 1u) {
    warn("warehouse turnaroundCooldownWeeks clamped to >= 1");
    p.turnaroundCooldownWeeks = 1u;
  } else if (p.turnaroundCooldownWeeks > 52u) {
    p.turnaroundCooldownWeeks = 52u;
  }
  p.strategicFloorShareFixed = std::clamp<int64_t>(p.strategicFloorShareFixed, 0, kWarehouseRateScale);
  p.weeklyIntakeCapRatioFixed = std::clamp<int64_t>(p.weeklyIntakeCapRatioFixed, 1000, kWarehouseRateScale);
  p.weeklyReleaseCapRatioFixed = std::clamp<int64_t>(p.weeklyReleaseCapRatioFixed, 1000, kWarehouseRateScale);
  p.emergencyReleaseCapRatioFixed = std::clamp<int64_t>(p.emergencyReleaseCapRatioFixed, 1000, kWarehouseRateScale);

  // Enforce strictly counter-cyclical bounds around P0 and minimum 15% deadband fail-closed.
  p.buyPriceCeilingRatioFixed = std::clamp<int64_t>(p.buyPriceCeilingRatioFixed, 25000, kWarehouseRateScale);
  p.sellPriceFloorRatioFixed = std::clamp<int64_t>(p.sellPriceFloorRatioFixed, kWarehouseRateScale, 175000);
  if (p.sellPriceFloorRatioFixed - p.buyPriceCeilingRatioFixed < kWarehouseMinDeadbandRateFixed) {
    warn("warehouse deadband < 15% clamped fail-closed");
    const int64_t deficit = kWarehouseMinDeadbandRateFixed - (p.sellPriceFloorRatioFixed - p.buyPriceCeilingRatioFixed);
    const int64_t raiseSell = std::min<int64_t>(deficit, 175000 - p.sellPriceFloorRatioFixed);
    p.sellPriceFloorRatioFixed += raiseSell;
    const int64_t rem = deficit - raiseSell;
    if (rem > 0) {
      p.buyPriceCeilingRatioFixed = std::max<int64_t>(25000, p.buyPriceCeilingRatioFixed - rem);
    }
  }
  return p;
}

struct WarehouseConfig {
  WarehouseMode mode = WarehouseMode::ShadowOnly;
  WarehouseUpkeepMode upkeepMode = WarehouseUpkeepMode::TransportBuy2A;
  bool multiplayerFailClosed = true;
  bool blockHighDecayAutoOrdersInStage2 = true;
  int64_t nonRailInfraCoeff = 4;
  int64_t railInfraCoeff = 10;
  int64_t portCapacityMilli = 80000;
  int64_t depotCapacityMilli = 250000;
  int64_t maxStateCapacityMilli = kWarehouseMaxCapacityMilli;
  int64_t normalSingleGoodShareFixed = 35000;
  int64_t wartimeMilitaryShareFixed = 50000;
  int64_t emaAlphaFixed = 20000; // lambda = 20%
  int64_t storageUpkeepRateFixed = 200;  // 0.20% of stored base value per week
  int64_t handlingFeeRateFixed = 2000;   // 2.00% of moved base value
  int64_t stage2BuyValueSalesCapFixed = kWarehouseStage2SalesCapRateFixed;
  int64_t shared3bTransportSalesCapFixed = kWarehouse3bSalesCapRateFixed;
  int64_t transportBasePriceFixed = 3000000; // GBP 30 per transportation unit
  int64_t defaultDurableDecayRateFixed = kWarehouseDefaultDurableDecayFixed;
  WarehousePolicy defaultPolicy{};
  std::optional<WarehousePolicy> pendingPolicyDraft;
  std::map<std::string, WarehouseGoodDef> goodOverrides;

  void StagePolicyDraft(const WarehousePolicy& draft, std::vector<std::string>* warnings = nullptr) {
    pendingPolicyDraft = SanitizeWarehousePolicy(draft, warnings);
  }

  // Policy edits take effect atomically only at the next week boundary.
  bool ApplyPendingPolicyDraftAtWeekBoundary() {
    if (!pendingPolicyDraft.has_value()) return false;
    defaultPolicy = SanitizeWarehousePolicy(*pendingPolicyDraft);
    pendingPolicyDraft.reset();
    return true;
  }

  bool operator==(const WarehouseConfig&) const = default;
};

// Pure key=value parser for independent warehouse_* config keys.
// Never mutates existing economy_* keys; clamps deadband < 15% fail-closed.
inline WarehouseConfig ParseWarehouseConfig(
    std::string_view text,
    WarehouseConfig base = {},
    std::vector<std::string>* warnings = nullptr) {
  if (text.size() >= 3 &&
      static_cast<uint8_t>(text[0]) == 0xEF &&
      static_cast<uint8_t>(text[1]) == 0xBB &&
      static_cast<uint8_t>(text[2]) == 0xBF) {
    text.remove_prefix(3);
  }
  auto warn = [&](const std::string& msg) {
    if (warnings) warnings->push_back(msg);
  };

  WarehousePolicy activePolicy = base.defaultPolicy;
  WarehousePolicy draftPolicy = base.pendingPolicyDraft.value_or(base.defaultPolicy);
  bool hasDraft = base.pendingPolicyDraft.has_value();

  size_t pos = 0;
  size_t lineNo = 0;
  while (pos <= text.size()) {
    const size_t nl = text.find('\n', pos);
    const std::string_view rawLine =
        (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
    ++lineNo;
    const std::string line = warehouse_detail::TrimAscii(rawLine);
    if (!line.empty() && line[0] != '#' && line[0] != ';' && line[0] != '[') {
      const size_t eq = line.find('=');
      if (eq == std::string::npos) {
        warn("line " + std::to_string(lineNo) + ": missing '='");
      } else {
        const std::string key = warehouse_detail::LowerAscii(warehouse_detail::TrimAscii(line.substr(0, eq)));
        const std::string val = warehouse_detail::TrimAscii(line.substr(eq + 1));

        auto applyPolicyField = [&](WarehousePolicy& pol, std::string_view field) -> bool {
          if (field == "enabled") {
            if (auto b = warehouse_detail::ParseBool(val)) pol.enabled = *b;
            else warn("invalid " + key + ": " + val);
            return true;
          }
          if (field == "emergency_release") {
            if (auto b = warehouse_detail::ParseBool(val)) pol.emergencyRelease = *b;
            else warn("invalid " + key + ": " + val);
            return true;
          }
          if (field == "emergency_strategic_intake") {
            if (auto b = warehouse_detail::ParseBool(val)) pol.emergencyStrategicIntake = *b;
            else warn("invalid " + key + ": " + val);
            return true;
          }
          if (field == "wartime_military_boost") {
            if (auto b = warehouse_detail::ParseBool(val)) pol.wartimeMilitaryBoost = *b;
            else warn("invalid " + key + ": " + val);
            return true;
          }
          if (field == "target_weeks") {
            if (auto u = warehouse_detail::ParseU32(val)) pol.targetWeeks = *u;
            else warn("invalid " + key + ": " + val);
            return true;
          }
          if (field == "cooldown_weeks") {
            if (auto u = warehouse_detail::ParseU32(val)) pol.turnaroundCooldownWeeks = *u;
            else warn("invalid " + key + ": " + val);
            return true;
          }
          if (field == "strategic_floor_fixed") {
            if (auto v = warehouse_detail::ParseI64(val)) pol.strategicFloorShareFixed = *v;
            else warn("invalid " + key + ": " + val);
            return true;
          }
          if (field == "buy_ceiling_fixed") {
            if (auto v = warehouse_detail::ParseI64(val)) pol.buyPriceCeilingRatioFixed = *v;
            else warn("invalid " + key + ": " + val);
            return true;
          }
          if (field == "sell_floor_fixed") {
            if (auto v = warehouse_detail::ParseI64(val)) pol.sellPriceFloorRatioFixed = *v;
            else warn("invalid " + key + ": " + val);
            return true;
          }
          if (field == "intake_cap_fixed") {
            if (auto v = warehouse_detail::ParseI64(val)) pol.weeklyIntakeCapRatioFixed = *v;
            else warn("invalid " + key + ": " + val);
            return true;
          }
          if (field == "release_cap_fixed") {
            if (auto v = warehouse_detail::ParseI64(val)) pol.weeklyReleaseCapRatioFixed = *v;
            else warn("invalid " + key + ": " + val);
            return true;
          }
          if (field == "emergency_release_cap_fixed") {
            if (auto v = warehouse_detail::ParseI64(val)) pol.emergencyReleaseCapRatioFixed = *v;
            else warn("invalid " + key + ": " + val);
            return true;
          }
          return false;
        };

        if (key == "warehouse_mode") {
          const std::string lowVal = warehouse_detail::LowerAscii(val);
          if (lowVal == "shadow" || lowVal == "0") base.mode = WarehouseMode::ShadowOnly;
          else if (lowVal == "stage2" || lowVal == "order_injection" || lowVal == "1")
            base.mode = WarehouseMode::Stage2OrderInjection;
          else if (lowVal == "coupled" || lowVal == "economy_v2" || lowVal == "2")
            base.mode = WarehouseMode::CoupledEconomyV2;
          else warn("invalid warehouse_mode: " + val);
        } else if (key == "warehouse_upkeep_mode") {
          const std::string lowVal = warehouse_detail::LowerAscii(val);
          if (lowVal == "transport_2a" || lowVal == "2a" || lowVal == "0")
            base.upkeepMode = WarehouseUpkeepMode::TransportBuy2A;
          else if (lowVal == "building_2b" || lowVal == "2b" || lowVal == "1")
            base.upkeepMode = WarehouseUpkeepMode::BuildingContentPack2B;
          else warn("invalid warehouse_upkeep_mode: " + val);
        } else if (key == "warehouse_block_high_decay_stage2") {
          if (auto b = warehouse_detail::ParseBool(val)) base.blockHighDecayAutoOrdersInStage2 = *b;
          else warn("invalid warehouse_block_high_decay_stage2: " + val);
        } else if (key == "warehouse_max_state_cap_milli") {
          if (auto v = warehouse_detail::ParseI64(val); v && *v >= 0 && *v <= kWarehouseMaxCapacityMilli)
            base.maxStateCapacityMilli = *v;
          else warn("invalid warehouse_max_state_cap_milli: " + val);
        } else if (key == "warehouse_durable_decay_fixed") {
          if (auto v = warehouse_detail::ParseI64(val); v && *v >= 0 && *v < kWarehouseRateScale)
            base.defaultDurableDecayRateFixed = *v;
          else warn("invalid warehouse_durable_decay_fixed: " + val);
        } else if (key == "warehouse_storage_upkeep_fixed") {
          if (auto v = warehouse_detail::ParseI64(val); v && *v >= 0 && *v < kWarehouseRateScale)
            base.storageUpkeepRateFixed = *v;
          else warn("invalid warehouse_storage_upkeep_fixed: " + val);
        } else if (key == "warehouse_handling_fee_fixed") {
          if (auto v = warehouse_detail::ParseI64(val); v && *v >= 0 && *v < kWarehouseRateScale)
            base.handlingFeeRateFixed = *v;
          else warn("invalid warehouse_handling_fee_fixed: " + val);
        } else if (key.rfind("warehouse_good_", 0) == 0) {
          const std::string rest = key.substr(15);
          static constexpr std::array<std::string_view, 4> kGoodSuffixes{
              "_space_milli", "_loss_fixed", "_base_price_fixed", "_local_only"};
          bool matched = false;
          for (const auto suf : kGoodSuffixes) {
            if (rest.size() > suf.size() &&
                rest.compare(rest.size() - suf.size(), suf.size(), suf) == 0) {
              matched = true;
              const std::string goodKey = rest.substr(0, rest.size() - suf.size());
              auto it = base.goodOverrides.find(goodKey);
              if (it == base.goodOverrides.end()) {
                it = base.goodOverrides.emplace(
                    goodKey, ResolveWarehouseGoodDef(goodKey, base.goodOverrides, base.defaultDurableDecayRateFixed)).first;
              }
              auto& def = it->second;
              if (suf == "_space_milli") {
                if (auto v = warehouse_detail::ParseI64(val); v && *v > 0 && *v <= 1000000) {
                  def.spaceFactorMilli = *v;
                } else {
                  warn("invalid " + key + ": " + val);
                }
              } else if (suf == "_loss_fixed") {
                if (auto v = warehouse_detail::ParseI64(val); v && *v >= 0 && *v < kWarehouseRateScale) {
                  def.baseStorageLossRateFixed = *v;
                } else {
                  warn("invalid " + key + ": " + val);
                }
              } else if (suf == "_base_price_fixed") {
                if (auto v = warehouse_detail::ParseI64(val); v && *v > 0) {
                  def.basePriceFixed = *v;
                } else {
                  warn("invalid " + key + ": " + val);
                }
              } else if (suf == "_local_only") {
                if (auto b = warehouse_detail::ParseBool(val)) {
                  def.localOnly = *b;
                } else {
                  warn("invalid " + key + ": " + val);
                }
              }
              break;
            }
          }
          if (!matched) {
            warn("unknown warehouse_good key: " + key);
          }
        } else if (key.rfind("warehouse_draft_", 0) == 0) {
          if (applyPolicyField(draftPolicy, std::string_view(key).substr(16))) {
            hasDraft = true;
          }
        } else if (key.rfind("warehouse_", 0) == 0) {
          applyPolicyField(activePolicy, std::string_view(key).substr(10));
        }
      }
    }
    if (nl == std::string_view::npos) break;
    pos = nl + 1;
  }

  base.defaultPolicy = SanitizeWarehousePolicy(activePolicy, warnings);
  if (hasDraft) {
    base.pendingPolicyDraft = SanitizeWarehousePolicy(draftPolicy, warnings);
  }
  return base;
}

// Persistent per-(stateId, goodKey) slot state.
struct WarehouseSlotState {
  int64_t stockMilli = 0;
  int64_t emaDemandMilli = 0;
  uint32_t cooldownWeeks = 0;
  WarehouseDirection lastDirection = WarehouseDirection::None;
  uint32_t weeksSinceLastRelease = 0; // Reset to 0 on release; saturating +1 each non-release week.
  int64_t recentReleasedMilli = 0;
  int64_t pendingInboundMilli = 0;
  uint64_t lastTouchedSeq = 0;
  bool emaInitialized = false;

  bool operator==(const WarehouseSlotState&) const = default;
};

// Persistent per-state overflow evacuation and cooldown lock.
struct WarehouseStateControl {
  bool overflowEvacuation = false;
  uint32_t overflowCooldownRemaining = 0;
  int64_t lastCapacityMilli = 0;

  bool operator==(const WarehouseStateControl&) const = default;
};

// World-scoped warehouse state keyed by (stateId, goodKey) so country switches and mod load order
// changes never drop or corrupt inventory.
struct WarehouseStateSnapshot {
  uint32_t schemaVersion = 1u;
  uint64_t weekIndex = 0;
  uint64_t nextTouchSeq = 1;
  bool initialized = false;
  std::map<uint32_t, WarehouseStateControl> states;
  std::map<std::pair<uint32_t, std::string>, WarehouseSlotState> slots;

  bool operator==(const WarehouseStateSnapshot&) const = default;
};

struct WarehouseStateInput {
  uint32_t stateId = 0;
  int64_t grossInfraMilli = 0;
  int64_t railInfraMilli = 0;
  int64_t portLevel = 0;
  int64_t depotLevel = 0;
  int64_t stateBuildingSalesFixed = 0;     // Weekly state building sales in GBP * 1e5
  int64_t existing3bTransportBuyFixed = 0; // Already committed v1 3B rail buy value in GBP * 1e5
  bool grossInfraFallback = false;
  std::optional<WarehousePolicy> policyOverride;
};

struct WarehouseStateGoodInput {
  uint32_t stateId = 0;
  std::string goodKey;
  int64_t stateBaseBuyMilli = 0;              // Clean uninjected CState+0x170
  int64_t stateBaseSellMilli = 0;             // Clean uninjected CState+0x1D0
  int64_t marketBaseBuyMilli = 0;             // Clean market baseline buy
  int64_t marketBaseSellMilli = 0;            // Clean market baseline sell
  int64_t priceWeightFixed = 100000;          // Vanilla MAPI blend weight w in [0, 100000]
  std::optional<int64_t> seaAccessFixed;      // [0, 100000], nullopt if non-coastal / unknown
  bool hasLandConnection = true;              // false for overseas island without land route
  int64_t inTransitInboundIntakeMilli = 0;    // Authoritative economy v2 in-transit replenishment
  int64_t rawTransportLaFixed = 100000;       // Input transport local-access ratio (excludes release)
  bool emergencyRelease = false;
  bool emergencyStrategicIntake = false;
  bool localOnly = false;
  bool tradeable = true;
  bool fixedPrice = false;
  std::optional<int64_t> basePriceFixedOverride;
};

struct WarehouseWeekInput {
  uint64_t weekIndex = 0;
  bool isMultiplayer = false;
  std::vector<WarehouseStateInput> states;
  std::vector<WarehouseStateGoodInput> goods;
};

// Orthogonal state capacity without double-counting railways.
inline int64_t ComputeStateWarehouseCapacityMilli(const WarehouseConfig& config,
                                                  const WarehouseStateInput& st) noexcept {
  const int64_t grossNonNeg = std::max<int64_t>(0, st.grossInfraMilli);
  const int64_t railClamped = std::clamp<int64_t>(st.railInfraMilli, 0, grossNonNeg);
  const int64_t nonRailGross = grossNonNeg - railClamped;
  const int64_t portClamped = std::max<int64_t>(0, st.portLevel);
  const int64_t depotClamped = std::max<int64_t>(0, st.depotLevel);

  const int64_t nonRailCap = warehouse_detail::MulSatI64(std::max<int64_t>(0, config.nonRailInfraCoeff), nonRailGross);
  const int64_t railCap = warehouse_detail::MulSatI64(std::max<int64_t>(0, config.railInfraCoeff), railClamped);
  const int64_t portCap = warehouse_detail::MulSatI64(std::max<int64_t>(0, config.portCapacityMilli), portClamped);
  const int64_t depotCap = warehouse_detail::MulSatI64(std::max<int64_t>(0, config.depotCapacityMilli), depotClamped);

  const int64_t infraTotal = warehouse_detail::AddSatI64(nonRailCap, railCap);
  const int64_t hubTotal = warehouse_detail::AddSatI64(portCap, depotCap);
  const int64_t raw = warehouse_detail::AddSatI64(infraTotal, hubTotal);
  const int64_t hardCap = std::clamp<int64_t>(config.maxStateCapacityMilli, 0, kWarehouseMaxCapacityMilli);
  return std::clamp<int64_t>(raw, 0, hardCap);
}

// Pure integer Victoria 3 75% bounded price curve: P in [0.25*P0, 1.75*P0].
inline int64_t ComputeVanillaPriceFixed(int64_t sellMilli, int64_t buyMilli, int64_t basePriceFixed) noexcept {
  const int64_t p0 = std::max<int64_t>(1, basePriceFixed);
  const int64_t s = std::max<int64_t>(0, sellMilli);
  const int64_t d = std::max<int64_t>(0, buyMilli);
  if (s == d) return p0;
  if (d > s) {
    const int64_t ratioFixed = (s == 0)
        ? kWarehouseRateScale
        : std::clamp<int64_t>(warehouse_detail::MulDivFloorI64(d - s, kWarehouseRateScale, s),
                              0, kWarehouseRateScale);
    const int64_t deltaRateFixed = warehouse_detail::MulDivFloorI64(75000, ratioFixed, kWarehouseRateScale);
    return warehouse_detail::AddSatI64(p0, warehouse_detail::MulDivFloorI64(p0, deltaRateFixed, kWarehouseRateScale));
  }
  const int64_t ratioFixed = (d == 0)
      ? kWarehouseRateScale
      : std::clamp<int64_t>(warehouse_detail::MulDivFloorI64(s - d, kWarehouseRateScale, d),
                            0, kWarehouseRateScale);
  const int64_t deltaRateFixed = warehouse_detail::MulDivFloorI64(75000, ratioFixed, kWarehouseRateScale);
  const int64_t drop = warehouse_detail::MulDivFloorI64(p0, deltaRateFixed, kWarehouseRateScale);
  return std::max<int64_t>(1, warehouse_detail::SubSatI64(p0, drop));
}

// Weighted local price blending market price (w) and state price (1 - w).
inline int64_t ComputePriceLocalFixed(int64_t stateSellMilli,
                                      int64_t stateBuyMilli,
                                      int64_t marketSellMilli,
                                      int64_t marketBuyMilli,
                                      int64_t priceWeightFixed,
                                      int64_t basePriceFixed) noexcept {
  const int64_t w = std::clamp<int64_t>(priceWeightFixed, 0, kWarehouseRateScale);
  const int64_t pMkt = ComputeVanillaPriceFixed(marketSellMilli, marketBuyMilli, basePriceFixed);
  const int64_t pState = ComputeVanillaPriceFixed(stateSellMilli, stateBuyMilli, basePriceFixed);
  const int64_t mktPart = warehouse_detail::MulDivFloorI64(w, pMkt, kWarehouseRateScale);
  const int64_t statePart = warehouse_detail::MulDivFloorI64(kWarehouseRateScale - w, pState, kWarehouseRateScale);
  return warehouse_detail::AddSatI64(mktPart, statePart);
}

// Deterministic integer binary search for maximum buy delta keeping local price <= maxPriceFixed.
inline int64_t SolvePriceBoundedBuyDeltaMilli(int64_t stateSellMilli,
                                              int64_t stateBuyMilli,
                                              int64_t marketSellMilli,
                                              int64_t marketBuyMilli,
                                              int64_t priceWeightFixed,
                                              int64_t basePriceFixed,
                                              int64_t maxPriceFixed,
                                              int64_t maxDeltaMilli) noexcept {
  if (maxDeltaMilli <= 0) return 0;
  if (ComputePriceLocalFixed(stateSellMilli, stateBuyMilli, marketSellMilli, marketBuyMilli,
                             priceWeightFixed, basePriceFixed) > maxPriceFixed) {
    return 0;
  }
  if (ComputePriceLocalFixed(stateSellMilli, warehouse_detail::AddSatI64(stateBuyMilli, maxDeltaMilli),
                             marketSellMilli, warehouse_detail::AddSatI64(marketBuyMilli, maxDeltaMilli),
                             priceWeightFixed, basePriceFixed) <= maxPriceFixed) {
    return maxDeltaMilli;
  }
  int64_t lo = 0;
  int64_t hi = maxDeltaMilli;
  for (int step = 0; step < 62 && lo < hi; ++step) {
    const int64_t mid = lo + (hi - lo + 1) / 2;
    const int64_t p = ComputePriceLocalFixed(
        stateSellMilli, warehouse_detail::AddSatI64(stateBuyMilli, mid),
        marketSellMilli, warehouse_detail::AddSatI64(marketBuyMilli, mid),
        priceWeightFixed, basePriceFixed);
    if (p <= maxPriceFixed) lo = mid;
    else hi = mid - 1;
  }
  return lo;
}

// Deterministic integer binary search for maximum sell delta keeping local price >= minPriceFixed.
inline int64_t SolvePriceBoundedSellDeltaMilli(int64_t stateSellMilli,
                                               int64_t stateBuyMilli,
                                               int64_t marketSellMilli,
                                               int64_t marketBuyMilli,
                                               int64_t priceWeightFixed,
                                               int64_t basePriceFixed,
                                               int64_t minPriceFixed,
                                               int64_t maxDeltaMilli) noexcept {
  if (maxDeltaMilli <= 0) return 0;
  if (ComputePriceLocalFixed(stateSellMilli, stateBuyMilli, marketSellMilli, marketBuyMilli,
                             priceWeightFixed, basePriceFixed) < minPriceFixed) {
    return 0;
  }
  if (ComputePriceLocalFixed(warehouse_detail::AddSatI64(stateSellMilli, maxDeltaMilli), stateBuyMilli,
                             warehouse_detail::AddSatI64(marketSellMilli, maxDeltaMilli), marketBuyMilli,
                             priceWeightFixed, basePriceFixed) >= minPriceFixed) {
    return maxDeltaMilli;
  }
  int64_t lo = 0;
  int64_t hi = maxDeltaMilli;
  for (int step = 0; step < 62 && lo < hi; ++step) {
    const int64_t mid = lo + (hi - lo + 1) / 2;
    const int64_t p = ComputePriceLocalFixed(
        warehouse_detail::AddSatI64(stateSellMilli, mid), stateBuyMilli,
        warehouse_detail::AddSatI64(marketSellMilli, mid), marketBuyMilli,
        priceWeightFixed, basePriceFixed);
    if (p >= minPriceFixed) lo = mid;
    else hi = mid - 1;
  }
  return lo;
}

inline int64_t SolvePriceBoundedDeltaMilli(bool isBuy,
                                           int64_t stateSellMilli,
                                           int64_t stateBuyMilli,
                                           int64_t marketSellMilli,
                                           int64_t marketBuyMilli,
                                           int64_t priceWeightFixed,
                                           int64_t basePriceFixed,
                                           int64_t boundPriceFixed,
                                           int64_t maxDeltaMilli) noexcept {
  return isBuy
      ? SolvePriceBoundedBuyDeltaMilli(stateSellMilli, stateBuyMilli, marketSellMilli, marketBuyMilli,
                                       priceWeightFixed, basePriceFixed, boundPriceFixed, maxDeltaMilli)
      : SolvePriceBoundedSellDeltaMilli(stateSellMilli, stateBuyMilli, marketSellMilli, marketBuyMilli,
                                        priceWeightFixed, basePriceFixed, boundPriceFixed, maxDeltaMilli);
}

// Per-(stateId, goodKey) output record for Mode A and Mode B settlement.
struct WarehouseOrderDelta {
  uint32_t stateId = 0;
  std::string goodKey;
  int64_t openingStockMilli = 0;
  int64_t decayMilli = 0;
  int64_t buyDeltaMilli = 0;                 // Mode A buy order or Mode B total arrived+local intake
  int64_t sellDeltaMilli = 0;                // Mode A sell order or Mode B total local+export release
  int64_t netReleaseMilli = 0;               // sellDeltaMilli - buyDeltaMilli
  int64_t closingStockMilli = 0;
  int64_t occupiedSpaceMilli = 0;
  int64_t targetStockMilli = 0;
  int64_t upkeepCostFixed = 0;
  int64_t upkeepTransportBuyMilli = 0;
  int64_t baseLocalPriceFixed = 0;
  int64_t postLocalPriceFixed = 0;
  int64_t baseMarketPriceFixed = 0;
  int64_t postMarketPriceFixed = 0;
  int64_t realEntityCashWindfallFixed = 0;   // MulDiv(stateSell - stateBuy, P_local_post - P_local_base, 1000)
  int64_t marketCashWindfallFixed = 0;       // MulDiv(mktSell - mktBuy, P_mkt_post - P_mkt_base, 1000)
  int64_t netMacroInjectionFixed = 0;        // realEntityCashWindfallFixed - upkeepCostFixed
  int64_t coverageWeeksFixed = 0;            // stock / emaDemand in 1e5
  int64_t rawTransportLaFixed = 100000;      // Never inflated by warehouse release
  int64_t effectiveSupplySecurityFixed = 100000;
  int64_t wAccFixed = 0;
  int64_t conservationErrorMilli = 0;        // Always 0
  bool isolatedByBlockade = false;
  bool blockedHighDecayStage2 = false;
  bool blockedDecayOnlyLoop = false;
  bool blockedOverflowLock = false;
  bool overflowEvacuation = false;

  bool operator==(const WarehouseOrderDelta&) const = default;
};

struct WarehouseStateSummary {
  uint32_t stateId = 0;
  int64_t maxCapacityMilli = 0;
  int64_t occupiedSpaceMilli = 0;
  int64_t totalBuyValueFixed = 0;
  int64_t totalUpkeepCostFixed = 0;
  int64_t upkeepTransportBuyMilli = 0;
  int64_t remaining3bBudgetFixed = 0;
  bool overflowEvacuation = false;
  uint32_t overflowCooldownRemaining = 0;
  bool intakeCompressedForUpkeep = false;
  bool buyValueCappedBySales = false;

  bool operator==(const WarehouseStateSummary&) const = default;
};

struct WarehouseWeekResult {
  uint64_t weekIndex = 0;
  bool multiplayerBlocked = false;
  bool priceSuppressionAppliedViaOrders = false;
  bool invalidCommitClamped = false;
  int64_t totalConservationErrorMilli = 0;
  int64_t totalPendingReconciliationErrorMilli = 0;
  int64_t totalRealEntityCashWindfallFixed = 0;
  int64_t totalMarketCashWindfallFixed = 0;
  int64_t totalUpkeepCostFixed = 0;
  int64_t totalNetMacroInjectionFixed = 0;
  std::vector<WarehouseStateSummary> stateSummaries;
  std::vector<WarehouseOrderDelta> deltas;
  WarehouseStateSnapshot nextState;
};

// Cross-theater Mode B POD contract (field-for-field locked with Theater B #150/#155/#158/#164).
struct WarehouseWeekIntent {
  uint32_t stateId = 0;
  std::string goodKey;
  int64_t availStockAfterDecayMilli = 0;
  int64_t decayMilli = 0;
  int64_t maxLocalReleaseMilli = 0;
  int64_t maxExportReleaseMilli = 0;
  int64_t maxLocalSurplusIntakeMilli = 0;
  int64_t maxCrossStateIntakeMilli = 0;
  int64_t maxIntakeLandedPriceFixed = 0;
  int64_t minReleasePriceFixed = 0;
  int64_t intakeBudgetFixed = 0;
  bool emergencyRelease = false;
  bool emergencyStrategicIntake = false;

  bool operator==(const WarehouseWeekIntent&) const = default;
};

struct WarehouseWeekCommit {
  uint32_t stateId = 0;
  std::string goodKey;
  int64_t actualLocalReleaseMilli = 0;
  int64_t actualExportReleaseMilli = 0;
  int64_t actualLocalSurplusIntakeMilli = 0;
  int64_t actualCrossStateArrivedIntakeMilli = 0;
  int64_t actualCrossStateShippedIntakeMilli = 0;
  int64_t actualCrossStateTransitLossMilli = 0;
  int64_t weightedIntakeCostFixed = 0;

  bool operator==(const WarehouseWeekCommit&) const = default;
};

struct WarehouseCoupledPlan {
  uint64_t weekIndex = 0;
  bool multiplayerBlocked = false;
  std::vector<WarehouseWeekIntent> intents;
  std::map<uint32_t, int64_t> stateCapacityMilli;
  std::map<uint32_t, bool> stateOpenedOverflow;
  std::map<uint32_t, WarehouseStateInput> stateInputs;
  std::map<std::pair<uint32_t, std::string>, WarehouseStateGoodInput> goodInputs;
  std::map<std::pair<uint32_t, std::string>, int64_t> openingStocksMilli;
  std::map<std::pair<uint32_t, std::string>, int64_t> targetStocksMilli;
  WarehouseStateSnapshot postDecayState;
};

namespace warehouse_detail {

inline int64_t ComputeEffectiveSupplySecurityFixed(int64_t stateSellMilli,
                                                   int64_t stateBuyMilli,
                                                   int64_t localReleaseMilli,
                                                   int64_t rawTransportLaFixed) noexcept {
  const int64_t rawLa = std::clamp<int64_t>(rawTransportLaFixed, 0, kWarehouseRateScale);
  if (stateBuyMilli <= 0 || localReleaseMilli <= 0) return rawLa;
  const int64_t deficit = std::max<int64_t>(0, stateBuyMilli - std::max<int64_t>(0, stateSellMilli));
  if (deficit <= 0) return kWarehouseRateScale;
  const int64_t coveredRatio = std::clamp<int64_t>(
      MulDivFloorI64(std::min<int64_t>(localReleaseMilli, deficit), kWarehouseRateScale, deficit),
      0, kWarehouseRateScale);
  const int64_t shortfallLa = kWarehouseRateScale - rawLa;
  const int64_t lift = MulDivFloorI64(shortfallLa, coveredRatio, kWarehouseRateScale);
  return std::clamp<int64_t>(AddSatI64(rawLa, lift), rawLa, kWarehouseRateScale);
}

inline int64_t ComputeTargetStockMilli(const WarehouseGoodDef& def,
                                       const WarehousePolicy& policy,
                                       int64_t emaDemandMilli,
                                       int64_t goodCapQtyMilli) noexcept {
  const int64_t targetFromEma = MulSatI64(static_cast<int64_t>(policy.targetWeeks), std::max<int64_t>(0, emaDemandMilli));
  if (def.category == WarehouseGoodCategory::Military) {
    const int64_t strategicFloor = MulDivFloorI64(goodCapQtyMilli, policy.strategicFloorShareFixed, kWarehouseRateScale);
    return std::min<int64_t>(goodCapQtyMilli, std::max<int64_t>(targetFromEma, strategicFloor));
  }
  return std::min<int64_t>(goodCapQtyMilli, targetFromEma);
}

inline WarehouseGoodDef EffectiveGoodDef(const WarehouseConfig& config, const WarehouseStateGoodInput& in) {
  WarehouseGoodDef def = ResolveWarehouseGoodDef(in.goodKey, config.goodOverrides, config.defaultDurableDecayRateFixed);
  if (in.basePriceFixedOverride.has_value() && *in.basePriceFixedOverride > 0) {
    def.basePriceFixed = *in.basePriceFixedOverride;
  }
  if (in.localOnly) def.localOnly = true;
  if (!in.tradeable) def.tradeable = false;
  if (in.fixedPrice) def.fixedPrice = true;
  return def;
}

inline bool IsIsolatedByBlockade(const WarehouseStateGoodInput& in) noexcept {
  return in.seaAccessFixed.has_value() && *in.seaAccessFixed == 0 && !in.hasLandConnection;
}

inline int64_t ComputeWAccFixed(const WarehouseStateGoodInput& in) noexcept {
  if (IsIsolatedByBlockade(in)) return 0;
  return std::clamp<int64_t>(in.priceWeightFixed, 0, kWarehouseRateScale);
}

inline WarehouseStateInput MakeEmptyStateInput(uint32_t sid) {
  WarehouseStateInput s{};
  s.stateId = sid;
  return s;
}

} // namespace warehouse_detail

// Mode A: Standalone / Vanilla-market bidirectional order evaluation.
inline WarehouseWeekResult EvaluateWarehouseStandaloneWeek(const WarehouseConfig& config,
                                                           const WarehouseWeekInput& input,
                                                           const WarehouseStateSnapshot& prevState) {
  WarehouseWeekResult result;
  result.weekIndex = input.weekIndex;
  result.nextState = prevState;
  result.nextState.weekIndex = input.weekIndex;
  result.nextState.initialized = true;
  if (result.nextState.nextTouchSeq == 0) result.nextState.nextTouchSeq = 1;

  if (input.isMultiplayer && config.multiplayerFailClosed) {
    result.multiplayerBlocked = true;
    result.priceSuppressionAppliedViaOrders = false;
    return result;
  }

  result.priceSuppressionAppliedViaOrders = (config.mode == WarehouseMode::Stage2OrderInjection);

  // Build deterministic sorted state and good maps.
  std::map<uint32_t, WarehouseStateInput> stateMap;
  for (const auto& s : input.states) {
    stateMap[s.stateId] = s;
  }
  for (const auto& [sid, _] : prevState.states) {
    stateMap.try_emplace(sid, warehouse_detail::MakeEmptyStateInput(sid));
  }
  for (const auto& g : input.goods) {
    stateMap.try_emplace(g.stateId, warehouse_detail::MakeEmptyStateInput(g.stateId));
  }
  for (const auto& [key, _] : prevState.slots) {
    stateMap.try_emplace(key.first, warehouse_detail::MakeEmptyStateInput(key.first));
  }

  std::map<std::pair<uint32_t, std::string>, WarehouseStateGoodInput> goodInputMap;
  for (const auto& g : input.goods) {
    goodInputMap[{g.stateId, g.goodKey}] = g;
  }

  std::map<uint32_t, std::vector<std::string>> stateGoodKeys;
  for (const auto& [k, _] : goodInputMap) {
    stateGoodKeys[k.first].push_back(k.second);
  }
  for (const auto& [k, slot] : prevState.slots) {
    if (slot.stockMilli > 0 || slot.emaInitialized || slot.cooldownWeeks > 0 ||
        slot.weeksSinceLastRelease > 0 || slot.pendingInboundMilli > 0) {
      if (goodInputMap.find(k) == goodInputMap.end()) {
        stateGoodKeys[k.first].push_back(k.second);
      }
    }
  }
  for (auto& [_, keys] : stateGoodKeys) {
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
  }

  for (const auto& [stateId, stateIn] : stateMap) {
    const WarehousePolicy policy = SanitizeWarehousePolicy(
        stateIn.policyOverride.value_or(config.defaultPolicy));
    const int64_t maxCapMilli = ComputeStateWarehouseCapacityMilli(config, stateIn);

    WarehouseStateControl& stateCtrl = result.nextState.states[stateId];
    stateCtrl.lastCapacityMilli = maxCapMilli;

    const auto& keys = stateGoodKeys[stateId];

    // Step 1: Check opening overflow against current orthogonal capacity.
    int64_t openingOccupiedMilli = 0;
    for (const auto& gk : keys) {
      const auto slotIt = result.nextState.slots.find({stateId, gk});
      if (slotIt == result.nextState.slots.end() || slotIt->second.stockMilli <= 0) continue;
      WarehouseGoodDef def = (goodInputMap.count({stateId, gk}) > 0)
          ? warehouse_detail::EffectiveGoodDef(config, goodInputMap[{stateId, gk}])
          : ResolveWarehouseGoodDef(gk, config.goodOverrides, config.defaultDurableDecayRateFixed);
      openingOccupiedMilli = warehouse_detail::AddSatI64(
          openingOccupiedMilli, ComputeOccupiedSpaceMilli(slotIt->second.stockMilli, def.spaceFactorMilli));
    }
    const bool openedOverflow = (openingOccupiedMilli > maxCapMilli);
    if (openedOverflow) {
      stateCtrl.overflowEvacuation = true;
      stateCtrl.overflowCooldownRemaining = kWarehouseOverflowCooldownWeeks;
    }

    struct WorkingGood {
      std::string goodKey;
      WarehouseGoodDef def;
      WarehouseStateGoodInput in;
      bool hasInput = false;
      int64_t openingStock = 0;
      int64_t decayMilli = 0;
      int64_t availStock = 0;
      int64_t targetStock = 0;
      int64_t goodCapQty = 0;
      int64_t wAccFixed = 0;
      int64_t sElig = 0;
      int64_t dElig = 0;
      int64_t baseLocalPrice = 0;
      int64_t baseMarketPrice = 0;
      int64_t buyDelta = 0;
      int64_t sellDelta = 0;
      bool isolatedByBlockade = false;
      bool emergencyBuy = false;
      bool blockedHighDecayStage2 = false;
      bool blockedDecayOnlyLoop = false;
      bool blockedOverflowLock = false;
    };

    std::vector<WorkingGood> items;
    items.reserve(keys.size());

    // Step 2: Apply opening decay (guaranteed >= 1 milli when stock > 0 and rate > 0) + update EMA.
    int64_t occupiedAfterDecayMilli = 0;
    for (const auto& gk : keys) {
      WorkingGood wg;
      wg.goodKey = gk;
      auto inIt = goodInputMap.find({stateId, gk});
      if (inIt != goodInputMap.end()) {
        wg.hasInput = true;
        wg.in = inIt->second;
        wg.def = warehouse_detail::EffectiveGoodDef(config, wg.in);
      } else {
        wg.in.stateId = stateId;
        wg.in.goodKey = gk;
        wg.def = ResolveWarehouseGoodDef(gk, config.goodOverrides, config.defaultDurableDecayRateFixed);
      }

      WarehouseSlotState& slot = result.nextState.slots[{stateId, gk}];
      wg.openingStock = std::max<int64_t>(0, slot.stockMilli);
      const int64_t effDecayRate = std::min<int64_t>(
          kWarehouseRateScale - 1,
          warehouse_detail::AddSatI64(
              wg.def.baseStorageLossRateFixed,
              stateCtrl.overflowEvacuation ? kWarehouseOverflowExtraDecayFixed : 0));
      wg.decayMilli = ComputeWeeklyDecayMilli(wg.openingStock, effDecayRate);
      wg.availStock = wg.openingStock - wg.decayMilli;

      if (wg.hasInput) {
        const int64_t buyBase = std::max<int64_t>(0, wg.in.stateBaseBuyMilli);
        if (!slot.emaInitialized) {
          slot.emaDemandMilli = buyBase;
          slot.emaInitialized = true;
        } else {
          const int64_t alpha = std::clamp<int64_t>(config.emaAlphaFixed, 0, kWarehouseRateScale);
          slot.emaDemandMilli = warehouse_detail::AddSatI64(
              warehouse_detail::MulDivFloorI64(alpha, buyBase, kWarehouseRateScale),
              warehouse_detail::MulDivFloorI64(kWarehouseRateScale - alpha, slot.emaDemandMilli, kWarehouseRateScale));
        }
      }

      const int64_t shareFixed = (policy.wartimeMilitaryBoost && wg.def.category == WarehouseGoodCategory::Military)
          ? std::clamp<int64_t>(config.wartimeMilitaryShareFixed, 0, kWarehouseRateScale)
          : std::clamp<int64_t>(config.normalSingleGoodShareFixed, 0, kWarehouseRateScale);
      const int64_t goodCapSpace = warehouse_detail::MulDivFloorI64(maxCapMilli, shareFixed, kWarehouseRateScale);
      wg.goodCapQty = warehouse_detail::MulDivFloorI64(
          goodCapSpace, kWarehouseSpaceScale, std::max<int64_t>(1, wg.def.spaceFactorMilli));
      wg.targetStock = warehouse_detail::ComputeTargetStockMilli(wg.def, policy, slot.emaDemandMilli, wg.goodCapQty);

      occupiedAfterDecayMilli = warehouse_detail::AddSatI64(
          occupiedAfterDecayMilli, ComputeOccupiedSpaceMilli(wg.availStock, wg.def.spaceFactorMilli));

      wg.isolatedByBlockade = wg.hasInput && warehouse_detail::IsIsolatedByBlockade(wg.in);
      wg.wAccFixed = wg.hasInput ? warehouse_detail::ComputeWAccFixed(wg.in) : 0;
      if (wg.hasInput) {
        const int64_t sState = std::max<int64_t>(0, wg.in.stateBaseSellMilli);
        const int64_t dState = std::max<int64_t>(0, wg.in.stateBaseBuyMilli);
        const int64_t sMkt = std::max<int64_t>(0, wg.in.marketBaseSellMilli);
        const int64_t dMkt = std::max<int64_t>(0, wg.in.marketBaseBuyMilli);
        wg.sElig = warehouse_detail::AddSatI64(
            sState, warehouse_detail::MulDivFloorI64(wg.wAccFixed, std::max<int64_t>(0, sMkt - sState), kWarehouseRateScale));
        wg.dElig = warehouse_detail::AddSatI64(
            dState, warehouse_detail::MulDivFloorI64(wg.wAccFixed, std::max<int64_t>(0, dMkt - dState), kWarehouseRateScale));
        wg.baseLocalPrice = ComputePriceLocalFixed(sState, dState, sMkt, dMkt, wg.wAccFixed, wg.def.basePriceFixed);
        wg.baseMarketPrice = ComputeVanillaPriceFixed(sMkt, dMkt, wg.def.basePriceFixed);
      } else {
        wg.baseLocalPrice = wg.def.basePriceFixed;
        wg.baseMarketPrice = wg.def.basePriceFixed;
      }

      items.push_back(std::move(wg));
    }

    if (occupiedAfterDecayMilli > maxCapMilli) {
      stateCtrl.overflowEvacuation = true;
      stateCtrl.overflowCooldownRemaining = kWarehouseOverflowCooldownWeeks;
    } else if (stateCtrl.overflowEvacuation) {
      stateCtrl.overflowEvacuation = false;
      if (stateCtrl.overflowCooldownRemaining < kWarehouseOverflowCooldownWeeks) {
        stateCtrl.overflowCooldownRemaining = kWarehouseOverflowCooldownWeeks;
      }
    }
    const bool stateLockedByOverflow = stateCtrl.overflowEvacuation || stateCtrl.overflowCooldownRemaining > 0;

    // Step 3: Release pass first (frees space and honors blockade/high-price/overflow evacuation).
    int64_t occupiedRunningMilli = occupiedAfterDecayMilli;
    for (auto& wg : items) {
      if (!wg.hasInput || !policy.enabled || stateIn.grossInfraFallback || !wg.def.Storable()) continue;
      if (wg.availStock <= 0) continue;

      const WarehouseSlotState& slot = result.nextState.slots[{stateId, wg.goodKey}];
      const bool emergency = policy.emergencyRelease || wg.in.emergencyRelease || wg.isolatedByBlockade;
      const bool cooldownBlocked = (slot.lastDirection == WarehouseDirection::Intake && slot.cooldownWeeks > 0);
      if (cooldownBlocked && !emergency && !stateCtrl.overflowEvacuation) continue;

      const int64_t sState = std::max<int64_t>(0, wg.in.stateBaseSellMilli);
      const int64_t dState = std::max<int64_t>(0, wg.in.stateBaseBuyMilli);
      const int64_t sMkt = std::max<int64_t>(0, wg.in.marketBaseSellMilli);
      const int64_t dMkt = std::max<int64_t>(0, wg.in.marketBaseBuyMilli);

      const int64_t sellFloorPrice = warehouse_detail::MulDivFloorI64(
          wg.def.basePriceFixed, policy.sellPriceFloorRatioFixed, kWarehouseRateScale);

      int64_t desiredSell = 0;
      int64_t boundMinPrice = sellFloorPrice;

      if (stateCtrl.overflowEvacuation && occupiedRunningMilli > maxCapMilli) {
        const int64_t excessSpace = occupiedRunningMilli - maxCapMilli;
        const int64_t neededEvacQty = warehouse_detail::MulDivCeilI64(
            excessSpace, kWarehouseSpaceScale, std::max<int64_t>(1, wg.def.spaceFactorMilli));
        const int64_t demandCap = std::max<int64_t>(wg.dElig, dState);
        desiredSell = std::min<int64_t>({wg.availStock, neededEvacQty, demandCap});
        boundMinPrice = warehouse_detail::MulDivFloorI64(wg.def.basePriceFixed, 25000, kWarehouseRateScale);
      } else if (emergency) {
        const int64_t localShortfall = std::max<int64_t>(0, wg.dElig - sState);
        const int64_t emergDemand = (localShortfall > 0) ? localShortfall : wg.dElig;
        if (wg.isolatedByBlockade) {
          // Under full blockade, meter release to cover weekly local shortfall so 4-week stock lasts ~4 weeks.
          desiredSell = std::min<int64_t>(wg.availStock, emergDemand);
          boundMinPrice = wg.def.basePriceFixed;
        } else {
          const int64_t capByRate = std::max<int64_t>(
              1, warehouse_detail::MulDivCeilI64(wg.availStock, policy.emergencyReleaseCapRatioFixed, kWarehouseRateScale));
          desiredSell = std::min<int64_t>({wg.availStock, emergDemand, capByRate});
          boundMinPrice = wg.def.basePriceFixed;
        }
      } else if (wg.baseLocalPrice >= sellFloorPrice && wg.dElig > 0) {
        const int64_t baseRef = std::max<int64_t>(wg.availStock, wg.targetStock);
        const int64_t capByRate = std::max<int64_t>(
            1, warehouse_detail::MulDivCeilI64(baseRef, policy.weeklyReleaseCapRatioFixed, kWarehouseRateScale));
        desiredSell = std::min<int64_t>({wg.availStock, wg.dElig, capByRate});
        boundMinPrice = sellFloorPrice;
      }

      if (desiredSell > 0) {
        wg.sellDelta = SolvePriceBoundedSellDeltaMilli(
            sState, dState, sMkt, dMkt, wg.wAccFixed, wg.def.basePriceFixed, boundMinPrice, desiredSell);
        if (wg.sellDelta > 0) {
          const int64_t beforeSpace = ComputeOccupiedSpaceMilli(wg.availStock, wg.def.spaceFactorMilli);
          const int64_t afterSpace = ComputeOccupiedSpaceMilli(wg.availStock - wg.sellDelta, wg.def.spaceFactorMilli);
          occupiedRunningMilli = std::max<int64_t>(0, occupiedRunningMilli - (beforeSpace - afterSpace));
        }
      }
    }

    // Step 4: Intake pass (mutually exclusive with release, guarded by overflow lock, decay-loop blocker,
    // high-decay Stage 2 blocker, blockade isolation, and weighted-w price binary search).
    for (auto& wg : items) {
      if (!wg.hasInput || !policy.enabled || stateIn.grossInfraFallback || !wg.def.Storable()) continue;
      if (wg.sellDelta > 0) continue;

      if (stateLockedByOverflow) {
        wg.blockedOverflowLock = true;
        continue;
      }
      if (wg.isolatedByBlockade || policy.emergencyRelease || wg.in.emergencyRelease) continue;

      if (config.mode == WarehouseMode::Stage2OrderInjection &&
          config.blockHighDecayAutoOrdersInStage2 &&
          wg.def.baseStorageLossRateFixed >= kWarehouseHighDecayThresholdFixed) {
        wg.blockedHighDecayStage2 = true;
        continue;
      }

      const WarehouseSlotState& slot = result.nextState.slots[{stateId, wg.goodKey}];
      const bool emergencyIntake = policy.emergencyStrategicIntake || wg.in.emergencyStrategicIntake;
      if (slot.lastDirection == WarehouseDirection::Release && slot.cooldownWeeks > 0 && !emergencyIntake) {
        continue;
      }

      const int64_t inTransit = std::max<int64_t>(0, wg.in.inTransitInboundIntakeMilli);
      const int64_t effectiveStock = warehouse_detail::AddSatI64(wg.availStock, inTransit);
      if (effectiveStock >= wg.targetStock) continue;

      // Decay-blackhole blocker #3: >= 80% target with no release for >= 4 weeks -> forbid pure decay refill.
      const int64_t hysteresisThreshold = warehouse_detail::MulDivFloorI64(
          wg.targetStock, kWarehouseHysteresisRatioFixed, kWarehouseRateScale);
      if (wg.availStock >= hysteresisThreshold &&
          slot.weeksSinceLastRelease >= kWarehouseDecayOnlyBlockWeeks &&
          !emergencyIntake) {
        wg.blockedDecayOnlyLoop = true;
        continue;
      }

      // Freeze low-priority goods when remaining capacity is zero (never delete existing stock).
      const int64_t freeStateSpace = std::max<int64_t>(0, maxCapMilli - occupiedRunningMilli);
      if (freeStateSpace <= 0) continue;

      const int64_t strategicFloor = (wg.def.category == WarehouseGoodCategory::Military)
          ? warehouse_detail::MulDivFloorI64(wg.goodCapQty, policy.strategicFloorShareFixed, kWarehouseRateScale)
          : 0;
      const bool belowStrategicFloor = (wg.def.category == WarehouseGoodCategory::Military &&
                                        effectiveStock < strategicFloor);
      wg.emergencyBuy = emergencyIntake || belowStrategicFloor;

      const int64_t buyCeilingPrice = warehouse_detail::MulDivFloorI64(
          wg.def.basePriceFixed, policy.buyPriceCeilingRatioFixed, kWarehouseRateScale);
      const int64_t maxBuyPrice = wg.emergencyBuy
          ? std::max<int64_t>(buyCeilingPrice, wg.def.basePriceFixed)
          : buyCeilingPrice;
      if (wg.baseLocalPrice > maxBuyPrice) continue;

      const int64_t needQty = std::max<int64_t>(0, wg.targetStock - effectiveStock);
      const int64_t quotaRemQty = std::max<int64_t>(0, wg.goodCapQty - effectiveStock);
      const int64_t freeSpaceQty = warehouse_detail::MulDivFloorI64(
          freeStateSpace, kWarehouseSpaceScale, std::max<int64_t>(1, wg.def.spaceFactorMilli));
      const int64_t throughputCap = std::max<int64_t>(
          1, warehouse_detail::MulDivCeilI64(wg.targetStock, policy.weeklyIntakeCapRatioFixed, kWarehouseRateScale));
      const int64_t eligibleSupplyCap = std::max<int64_t>(0, wg.sElig);

      const int64_t candBuy = std::min<int64_t>({needQty, quotaRemQty, freeSpaceQty, throughputCap, eligibleSupplyCap});
      if (candBuy <= 0) continue;

      const int64_t sState = std::max<int64_t>(0, wg.in.stateBaseSellMilli);
      const int64_t dState = std::max<int64_t>(0, wg.in.stateBaseBuyMilli);
      const int64_t sMkt = std::max<int64_t>(0, wg.in.marketBaseSellMilli);
      const int64_t dMkt = std::max<int64_t>(0, wg.in.marketBaseBuyMilli);

      wg.buyDelta = SolvePriceBoundedBuyDeltaMilli(
          sState, dState, sMkt, dMkt, wg.wAccFixed, wg.def.basePriceFixed, maxBuyPrice, candBuy);
      if (wg.buyDelta > 0) {
        const int64_t beforeSpace = ComputeOccupiedSpaceMilli(wg.availStock, wg.def.spaceFactorMilli);
        const int64_t afterSpace = ComputeOccupiedSpaceMilli(wg.availStock + wg.buyDelta, wg.def.spaceFactorMilli);
        occupiedRunningMilli = warehouse_detail::AddSatI64(occupiedRunningMilli, afterSpace - beforeSpace);
      }
    }

    // Step 5: Enforce independent < 1.0% state building sales hard cap on Stage 2 warehouse buys.
    bool buyValueCappedBySales = false;
    if (config.mode == WarehouseMode::Stage2OrderInjection && stateIn.stateBuildingSalesFixed > 0) {
      const int64_t maxBuyVal = warehouse_detail::MulDivFloorI64(
          stateIn.stateBuildingSalesFixed, config.stage2BuyValueSalesCapFixed, kWarehouseRateScale);
      int64_t totalBuyVal = 0;
      for (const auto& wg : items) {
        if (wg.buyDelta > 0) {
          totalBuyVal = warehouse_detail::AddSatI64(
              totalBuyVal,
              warehouse_detail::MulDivCeilI64(wg.buyDelta, wg.def.basePriceFixed, kWarehouseQuantityScale));
        }
      }
      if (totalBuyVal > maxBuyVal) {
        buyValueCappedBySales = true;
        if (maxBuyVal <= 0) {
          for (auto& wg : items) wg.buyDelta = 0;
        } else {
          int64_t runningVal = 0;
          for (auto& wg : items) {
            if (wg.buyDelta <= 0) continue;
            int64_t scaled = warehouse_detail::MulDivFloorI64(wg.buyDelta, maxBuyVal, totalBuyVal);
            int64_t val = warehouse_detail::MulDivCeilI64(scaled, wg.def.basePriceFixed, kWarehouseQuantityScale);
            if (warehouse_detail::AddSatI64(runningVal, val) > maxBuyVal) {
              const int64_t remVal = std::max<int64_t>(0, maxBuyVal - runningVal);
              scaled = warehouse_detail::MulDivFloorI64(remVal, kWarehouseQuantityScale, std::max<int64_t>(1, wg.def.basePriceFixed));
              val = warehouse_detail::MulDivCeilI64(scaled, wg.def.basePriceFixed, kWarehouseQuantityScale);
            }
            wg.buyDelta = std::max<int64_t>(0, scaled);
            runningVal = warehouse_detail::AddSatI64(runningVal, val);
          }
        }
      }
    }

    // Step 6: Mandatory Stage 2 upkeep cost closure (Path 2A strictly subordinate to v1 3B budget).
    auto computeRawItemUpkeep = [&](const WorkingGood& wg) -> int64_t {
      const int64_t closing = wg.availStock + wg.buyDelta - wg.sellDelta;
      const int64_t unitStorageFee = warehouse_detail::MulDivFloorI64(
          wg.def.basePriceFixed, config.storageUpkeepRateFixed, kWarehouseRateScale);
      const int64_t unitHandlingFee = warehouse_detail::MulDivFloorI64(
          wg.def.basePriceFixed, config.handlingFeeRateFixed, kWarehouseRateScale);
      const int64_t storageFee = (closing > 0 && unitStorageFee > 0)
          ? warehouse_detail::MulDivCeilI64(closing, unitStorageFee, kWarehouseQuantityScale)
          : 0;
      const int64_t moved = warehouse_detail::AddSatI64(wg.buyDelta, wg.sellDelta);
      const int64_t handlingFee = (moved > 0 && unitHandlingFee > 0)
          ? warehouse_detail::MulDivCeilI64(moved, unitHandlingFee, kWarehouseQuantityScale)
          : 0;
      return warehouse_detail::AddSatI64(storageFee, handlingFee);
    };

    auto computeStateUpkeep = [&]() -> int64_t {
      int64_t sum = 0;
      for (const auto& wg : items) {
        sum = warehouse_detail::AddSatI64(sum, computeRawItemUpkeep(wg));
      }
      return sum;
    };

    const int64_t total3bCapFixed = (stateIn.stateBuildingSalesFixed > 0)
        ? warehouse_detail::MulDivFloorI64(
              stateIn.stateBuildingSalesFixed, config.shared3bTransportSalesCapFixed, kWarehouseRateScale)
        : 0;
    const int64_t rem3bBudgetFixed = std::max<int64_t>(
        0, total3bCapFixed - std::max<int64_t>(0, stateIn.existing3bTransportBuyFixed));
    const bool enforce2aCap = (config.mode == WarehouseMode::Stage2OrderInjection &&
                               config.upkeepMode == WarehouseUpkeepMode::TransportBuy2A &&
                               stateIn.stateBuildingSalesFixed > 0);
    bool intakeCompressedForUpkeep = false;
    int64_t stateUpkeepFixed = computeStateUpkeep();

    if (enforce2aCap && stateUpkeepFixed > rem3bBudgetFixed) {
      intakeCompressedForUpkeep = true;
      if (rem3bBudgetFixed <= 0) {
        for (auto& wg : items) {
          if (!wg.emergencyBuy) wg.buyDelta = 0;
        }
      } else {
        for (auto& wg : items) {
          if (wg.buyDelta > 0 && !wg.emergencyBuy) {
            wg.buyDelta = warehouse_detail::MulDivFloorI64(wg.buyDelta, rem3bBudgetFixed, stateUpkeepFixed);
          }
        }
      }
      stateUpkeepFixed = computeStateUpkeep();
    }

    // Deterministically allocate per-item paid upkeep strictly bounded by rem3bBudgetFixed under Path 2A.
    std::vector<int64_t> appliedItemUpkeep(items.size(), 0);
    int64_t totalAppliedUpkeepFixed = 0;
    if (enforce2aCap) {
      const int64_t budgetCap = std::min<int64_t>(stateUpkeepFixed, rem3bBudgetFixed);
      if (budgetCap > 0 && stateUpkeepFixed > 0) {
        for (size_t idx = 0; idx < items.size(); ++idx) {
          const int64_t rawFee = computeRawItemUpkeep(items[idx]);
          int64_t paid = (stateUpkeepFixed <= rem3bBudgetFixed)
              ? rawFee
              : warehouse_detail::MulDivFloorI64(rawFee, budgetCap, stateUpkeepFixed);
          const int64_t remBudget = std::max<int64_t>(0, budgetCap - totalAppliedUpkeepFixed);
          paid = std::clamp<int64_t>(paid, 0, remBudget);
          appliedItemUpkeep[idx] = paid;
          totalAppliedUpkeepFixed = warehouse_detail::AddSatI64(totalAppliedUpkeepFixed, paid);
        }
      }
    } else {
      for (size_t idx = 0; idx < items.size(); ++idx) {
        const int64_t rawFee = computeRawItemUpkeep(items[idx]);
        appliedItemUpkeep[idx] = rawFee;
        totalAppliedUpkeepFixed = warehouse_detail::AddSatI64(totalAppliedUpkeepFixed, rawFee);
      }
    }

    const int64_t stateUpkeepTransportMilli = (config.upkeepMode == WarehouseUpkeepMode::TransportBuy2A &&
                                               totalAppliedUpkeepFixed > 0)
        ? warehouse_detail::MulDivFloorI64(
              totalAppliedUpkeepFixed, kWarehouseQuantityScale, std::max<int64_t>(1, config.transportBasePriceFixed))
        : 0;
    int64_t allocatedTransportMilli = 0;

    // Step 7: Finalize state, windfall audits, conservation assertions, and cooldown tick.
    WarehouseStateSummary summary;
    summary.stateId = stateId;
    summary.maxCapacityMilli = maxCapMilli;
    summary.remaining3bBudgetFixed = rem3bBudgetFixed;
    summary.upkeepTransportBuyMilli = stateUpkeepTransportMilli;
    summary.intakeCompressedForUpkeep = intakeCompressedForUpkeep;
    summary.buyValueCappedBySales = buyValueCappedBySales;

    int64_t finalOccupiedMilli = 0;
    for (size_t idx = 0; idx < items.size(); ++idx) {
      const auto& wg = items[idx];
      WarehouseSlotState& slot = result.nextState.slots[{stateId, wg.goodKey}];
      const int64_t closingStock = wg.availStock + wg.buyDelta - wg.sellDelta;
      const int64_t occSpace = ComputeOccupiedSpaceMilli(closingStock, wg.def.spaceFactorMilli);
      finalOccupiedMilli = warehouse_detail::AddSatI64(finalOccupiedMilli, occSpace);

      const int64_t itemUpkeep = appliedItemUpkeep[idx];
      int64_t itemTransportMilli = 0;
      if (config.upkeepMode == WarehouseUpkeepMode::TransportBuy2A && itemUpkeep > 0) {
        const int64_t rawTrans = warehouse_detail::MulDivFloorI64(
            itemUpkeep, kWarehouseQuantityScale, std::max<int64_t>(1, config.transportBasePriceFixed));
        const int64_t remTrans = std::max<int64_t>(0, stateUpkeepTransportMilli - allocatedTransportMilli);
        itemTransportMilli = std::min<int64_t>(rawTrans, remTrans);
        allocatedTransportMilli = warehouse_detail::AddSatI64(allocatedTransportMilli, itemTransportMilli);
      }

      const int64_t sState = wg.hasInput ? std::max<int64_t>(0, wg.in.stateBaseSellMilli) : 0;
      const int64_t dState = wg.hasInput ? std::max<int64_t>(0, wg.in.stateBaseBuyMilli) : 0;
      const int64_t sMkt = wg.hasInput ? std::max<int64_t>(0, wg.in.marketBaseSellMilli) : 0;
      const int64_t dMkt = wg.hasInput ? std::max<int64_t>(0, wg.in.marketBaseBuyMilli) : 0;

      const int64_t postLocalPrice = wg.hasInput
          ? ComputePriceLocalFixed(warehouse_detail::AddSatI64(sState, wg.sellDelta),
                                   warehouse_detail::AddSatI64(dState, wg.buyDelta),
                                   warehouse_detail::AddSatI64(sMkt, wg.sellDelta),
                                   warehouse_detail::AddSatI64(dMkt, wg.buyDelta),
                                   wg.wAccFixed, wg.def.basePriceFixed)
          : wg.baseLocalPrice;
      const int64_t postMarketPrice = wg.hasInput
          ? ComputeVanillaPriceFixed(warehouse_detail::AddSatI64(sMkt, wg.sellDelta),
                                     warehouse_detail::AddSatI64(dMkt, wg.buyDelta),
                                     wg.def.basePriceFixed)
          : wg.baseMarketPrice;

      const int64_t stateWindfall = warehouse_detail::MulDivTruncI64(
          sState - dState, postLocalPrice - wg.baseLocalPrice, kWarehouseQuantityScale);
      const int64_t marketWindfall = warehouse_detail::MulDivTruncI64(
          sMkt - dMkt, postMarketPrice - wg.baseMarketPrice, kWarehouseQuantityScale);

      const int64_t expectedClosing = wg.openingStock + wg.buyDelta - wg.sellDelta - wg.decayMilli;
      const int64_t consErr = closingStock - expectedClosing;

      slot.stockMilli = closingStock;
      slot.pendingInboundMilli = wg.hasInput ? std::max<int64_t>(0, wg.in.inTransitInboundIntakeMilli) : 0;
      if (wg.sellDelta > 0) {
        slot.weeksSinceLastRelease = 0;
        slot.recentReleasedMilli = wg.sellDelta;
        slot.lastDirection = WarehouseDirection::Release;
        slot.cooldownWeeks = policy.turnaroundCooldownWeeks;
      } else {
        if (slot.weeksSinceLastRelease < std::numeric_limits<uint32_t>::max()) {
          ++slot.weeksSinceLastRelease;
        }
        slot.recentReleasedMilli = 0;
        if (wg.buyDelta > 0) {
          slot.lastDirection = WarehouseDirection::Intake;
          slot.cooldownWeeks = policy.turnaroundCooldownWeeks;
        } else if (slot.cooldownWeeks > 0) {
          --slot.cooldownWeeks;
        }
      }
      slot.lastTouchedSeq = result.nextState.nextTouchSeq++;

      WarehouseOrderDelta delta;
      delta.stateId = stateId;
      delta.goodKey = wg.goodKey;
      delta.openingStockMilli = wg.openingStock;
      delta.decayMilli = wg.decayMilli;
      delta.buyDeltaMilli = wg.buyDelta;
      delta.sellDeltaMilli = wg.sellDelta;
      delta.netReleaseMilli = wg.sellDelta - wg.buyDelta;
      delta.closingStockMilli = closingStock;
      delta.occupiedSpaceMilli = occSpace;
      delta.targetStockMilli = wg.targetStock;
      delta.upkeepCostFixed = itemUpkeep;
      delta.upkeepTransportBuyMilli = itemTransportMilli;
      delta.baseLocalPriceFixed = wg.baseLocalPrice;
      delta.postLocalPriceFixed = postLocalPrice;
      delta.baseMarketPriceFixed = wg.baseMarketPrice;
      delta.postMarketPriceFixed = postMarketPrice;
      delta.realEntityCashWindfallFixed = stateWindfall;
      delta.marketCashWindfallFixed = marketWindfall;
      delta.netMacroInjectionFixed = warehouse_detail::SubSatI64(stateWindfall, itemUpkeep);
      delta.coverageWeeksFixed = (slot.emaDemandMilli > 0)
          ? warehouse_detail::MulDivFloorI64(closingStock, kWarehouseRateScale, slot.emaDemandMilli)
          : 0;
      delta.rawTransportLaFixed = wg.hasInput
          ? std::clamp<int64_t>(wg.in.rawTransportLaFixed, 0, kWarehouseRateScale)
          : kWarehouseRateScale;
      delta.effectiveSupplySecurityFixed = warehouse_detail::ComputeEffectiveSupplySecurityFixed(
          sState, dState, wg.sellDelta, delta.rawTransportLaFixed);
      delta.wAccFixed = wg.wAccFixed;
      delta.conservationErrorMilli = consErr;
      delta.isolatedByBlockade = wg.isolatedByBlockade;
      delta.blockedHighDecayStage2 = wg.blockedHighDecayStage2;
      delta.blockedDecayOnlyLoop = wg.blockedDecayOnlyLoop;
      delta.blockedOverflowLock = wg.blockedOverflowLock;
      delta.overflowEvacuation = stateCtrl.overflowEvacuation;

      if (wg.buyDelta > 0) {
        summary.totalBuyValueFixed = warehouse_detail::AddSatI64(
            summary.totalBuyValueFixed,
            warehouse_detail::MulDivCeilI64(wg.buyDelta, wg.def.basePriceFixed, kWarehouseQuantityScale));
      }
      summary.totalUpkeepCostFixed = warehouse_detail::AddSatI64(summary.totalUpkeepCostFixed, itemUpkeep);

      result.totalConservationErrorMilli = warehouse_detail::AddSatI64(result.totalConservationErrorMilli, consErr);
      result.totalRealEntityCashWindfallFixed =
          warehouse_detail::AddSatI64(result.totalRealEntityCashWindfallFixed, stateWindfall);
      result.totalMarketCashWindfallFixed =
          warehouse_detail::AddSatI64(result.totalMarketCashWindfallFixed, marketWindfall);
      result.totalUpkeepCostFixed = warehouse_detail::AddSatI64(result.totalUpkeepCostFixed, itemUpkeep);
      result.deltas.push_back(std::move(delta));
    }

    // Update post-week overflow state & decrement cooldown only during full non-overflow cooldown weeks.
    if (finalOccupiedMilli > maxCapMilli) {
      stateCtrl.overflowEvacuation = true;
      stateCtrl.overflowCooldownRemaining = kWarehouseOverflowCooldownWeeks;
    } else if (openedOverflow) {
      stateCtrl.overflowEvacuation = false;
      stateCtrl.overflowCooldownRemaining = kWarehouseOverflowCooldownWeeks;
    } else {
      stateCtrl.overflowEvacuation = false;
      if (stateCtrl.overflowCooldownRemaining > 0) {
        --stateCtrl.overflowCooldownRemaining;
      }
    }

    summary.occupiedSpaceMilli = finalOccupiedMilli;
    summary.overflowEvacuation = stateCtrl.overflowEvacuation;
    summary.overflowCooldownRemaining = stateCtrl.overflowCooldownRemaining;
    result.stateSummaries.push_back(std::move(summary));
  }

  result.totalNetMacroInjectionFixed = warehouse_detail::SubSatI64(
      result.totalRealEntityCashWindfallFixed, result.totalUpkeepCostFixed);
  return result;
}

// Mode B Phase 1: Deduct opening decay and emit declarative WarehouseWeekIntent to Economy v2.
inline WarehouseCoupledPlan PrepareCoupledWeekIntent(const WarehouseConfig& config,
                                                     const WarehouseWeekInput& input,
                                                     const WarehouseStateSnapshot& prevState) {
  WarehouseCoupledPlan plan;
  plan.weekIndex = input.weekIndex;
  plan.postDecayState = prevState;
  plan.postDecayState.weekIndex = input.weekIndex;
  plan.postDecayState.initialized = true;
  if (plan.postDecayState.nextTouchSeq == 0) plan.postDecayState.nextTouchSeq = 1;

  if (input.isMultiplayer && config.multiplayerFailClosed) {
    plan.multiplayerBlocked = true;
    return plan;
  }

  for (const auto& s : input.states) plan.stateInputs[s.stateId] = s;
  for (const auto& [sid, _] : prevState.states) {
    plan.stateInputs.try_emplace(sid, warehouse_detail::MakeEmptyStateInput(sid));
  }
  for (const auto& g : input.goods) {
    plan.stateInputs.try_emplace(g.stateId, warehouse_detail::MakeEmptyStateInput(g.stateId));
    plan.goodInputs[{g.stateId, g.goodKey}] = g;
  }
  for (const auto& [k, _] : prevState.slots) {
    plan.stateInputs.try_emplace(k.first, warehouse_detail::MakeEmptyStateInput(k.first));
  }

  std::map<uint32_t, std::vector<std::string>> stateGoodKeys;
  for (const auto& [k, _] : plan.goodInputs) stateGoodKeys[k.first].push_back(k.second);
  for (const auto& [k, slot] : prevState.slots) {
    if (slot.stockMilli > 0 || slot.pendingInboundMilli > 0) {
      if (plan.goodInputs.find(k) == plan.goodInputs.end()) {
        stateGoodKeys[k.first].push_back(k.second);
      }
    }
  }
  for (auto& [_, keys] : stateGoodKeys) {
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
  }

  for (const auto& [stateId, stateIn] : plan.stateInputs) {
    const WarehousePolicy policy = SanitizeWarehousePolicy(
        stateIn.policyOverride.value_or(config.defaultPolicy));
    const int64_t maxCapMilli = ComputeStateWarehouseCapacityMilli(config, stateIn);
    plan.stateCapacityMilli[stateId] = maxCapMilli;

    WarehouseStateControl& stateCtrl = plan.postDecayState.states[stateId];
    stateCtrl.lastCapacityMilli = maxCapMilli;
    const auto& keys = stateGoodKeys[stateId];

    // Check opening overflow.
    int64_t openingOcc = 0;
    for (const auto& gk : keys) {
      auto it = plan.postDecayState.slots.find({stateId, gk});
      if (it == plan.postDecayState.slots.end() || it->second.stockMilli <= 0) continue;
      WarehouseGoodDef def = (plan.goodInputs.count({stateId, gk}) > 0)
          ? warehouse_detail::EffectiveGoodDef(config, plan.goodInputs[{stateId, gk}])
          : ResolveWarehouseGoodDef(gk, config.goodOverrides, config.defaultDurableDecayRateFixed);
      openingOcc = warehouse_detail::AddSatI64(
          openingOcc, ComputeOccupiedSpaceMilli(it->second.stockMilli, def.spaceFactorMilli));
    }
    const bool openedOverflow = (openingOcc > maxCapMilli);
    plan.stateOpenedOverflow[stateId] = openedOverflow;
    if (openedOverflow) {
      stateCtrl.overflowEvacuation = true;
      stateCtrl.overflowCooldownRemaining = kWarehouseOverflowCooldownWeeks;
    }

    // Deduct opening decay and reserve space for existing stock + authoritative in-transit inbound.
    int64_t occupiedAfterDecay = 0;
    int64_t reservedInTransitSpace = 0;
    struct DecayRecord {
      std::string goodKey;
      WarehouseGoodDef def;
      bool hasInput = false;
      WarehouseStateGoodInput in;
      int64_t openingStock = 0;
      int64_t decayMilli = 0;
      int64_t availStock = 0;
      int64_t goodCapQty = 0;
      int64_t targetStock = 0;
    };
    std::vector<DecayRecord> recs;
    recs.reserve(keys.size());

    for (const auto& gk : keys) {
      DecayRecord rec;
      rec.goodKey = gk;
      if (auto it = plan.goodInputs.find({stateId, gk}); it != plan.goodInputs.end()) {
        rec.hasInput = true;
        rec.in = it->second;
        rec.def = warehouse_detail::EffectiveGoodDef(config, rec.in);
      } else {
        rec.in.stateId = stateId;
        rec.in.goodKey = gk;
        rec.def = ResolveWarehouseGoodDef(gk, config.goodOverrides, config.defaultDurableDecayRateFixed);
      }

      WarehouseSlotState& slot = plan.postDecayState.slots[{stateId, gk}];
      rec.openingStock = std::max<int64_t>(0, slot.stockMilli);
      plan.openingStocksMilli[{stateId, gk}] = rec.openingStock;

      const int64_t effDecayRate = std::min<int64_t>(
          kWarehouseRateScale - 1,
          warehouse_detail::AddSatI64(
              rec.def.baseStorageLossRateFixed,
              stateCtrl.overflowEvacuation ? kWarehouseOverflowExtraDecayFixed : 0));
      rec.decayMilli = ComputeWeeklyDecayMilli(rec.openingStock, effDecayRate);
      rec.availStock = rec.openingStock - rec.decayMilli;
      slot.stockMilli = rec.availStock;

      if (rec.hasInput) {
        const int64_t buyBase = std::max<int64_t>(0, rec.in.stateBaseBuyMilli);
        if (!slot.emaInitialized) {
          slot.emaDemandMilli = buyBase;
          slot.emaInitialized = true;
        } else {
          const int64_t alpha = std::clamp<int64_t>(config.emaAlphaFixed, 0, kWarehouseRateScale);
          slot.emaDemandMilli = warehouse_detail::AddSatI64(
              warehouse_detail::MulDivFloorI64(alpha, buyBase, kWarehouseRateScale),
              warehouse_detail::MulDivFloorI64(kWarehouseRateScale - alpha, slot.emaDemandMilli, kWarehouseRateScale));
        }
      }

      const int64_t shareFixed = (policy.wartimeMilitaryBoost && rec.def.category == WarehouseGoodCategory::Military)
          ? std::clamp<int64_t>(config.wartimeMilitaryShareFixed, 0, kWarehouseRateScale)
          : std::clamp<int64_t>(config.normalSingleGoodShareFixed, 0, kWarehouseRateScale);
      const int64_t goodCapSpace = warehouse_detail::MulDivFloorI64(maxCapMilli, shareFixed, kWarehouseRateScale);
      rec.goodCapQty = warehouse_detail::MulDivFloorI64(
          goodCapSpace, kWarehouseSpaceScale, std::max<int64_t>(1, rec.def.spaceFactorMilli));
      rec.targetStock = warehouse_detail::ComputeTargetStockMilli(rec.def, policy, slot.emaDemandMilli, rec.goodCapQty);
      plan.targetStocksMilli[{stateId, gk}] = rec.targetStock;

      occupiedAfterDecay = warehouse_detail::AddSatI64(
          occupiedAfterDecay, ComputeOccupiedSpaceMilli(rec.availStock, rec.def.spaceFactorMilli));
      if (rec.hasInput && rec.in.inTransitInboundIntakeMilli > 0) {
        reservedInTransitSpace = warehouse_detail::AddSatI64(
            reservedInTransitSpace,
            ComputeOccupiedSpaceMilli(rec.in.inTransitInboundIntakeMilli, rec.def.spaceFactorMilli));
      }
      recs.push_back(std::move(rec));
    }

    if (occupiedAfterDecay > maxCapMilli) {
      stateCtrl.overflowEvacuation = true;
      stateCtrl.overflowCooldownRemaining = kWarehouseOverflowCooldownWeeks;
    } else if (stateCtrl.overflowEvacuation) {
      stateCtrl.overflowEvacuation = false;
      if (stateCtrl.overflowCooldownRemaining < kWarehouseOverflowCooldownWeeks) {
        stateCtrl.overflowCooldownRemaining = kWarehouseOverflowCooldownWeeks;
      }
    }
    const bool stateLockedByOverflow = stateCtrl.overflowEvacuation || stateCtrl.overflowCooldownRemaining > 0;
    int64_t remainingFreeSpace = std::max<int64_t>(
        0, maxCapMilli - warehouse_detail::AddSatI64(occupiedAfterDecay, reservedInTransitSpace));

    for (const auto& rec : recs) {
      WarehouseWeekIntent intent;
      intent.stateId = stateId;
      intent.goodKey = rec.goodKey;
      intent.availStockAfterDecayMilli = rec.availStock;
      intent.decayMilli = rec.decayMilli;
      intent.emergencyRelease = policy.emergencyRelease || (rec.hasInput && rec.in.emergencyRelease) ||
                                (rec.hasInput && warehouse_detail::IsIsolatedByBlockade(rec.in));
      intent.emergencyStrategicIntake =
          policy.emergencyStrategicIntake || (rec.hasInput && rec.in.emergencyStrategicIntake);
      intent.minReleasePriceFixed = warehouse_detail::MulDivFloorI64(
          rec.def.basePriceFixed,
          intent.emergencyRelease ? kWarehouseRateScale : policy.sellPriceFloorRatioFixed,
          kWarehouseRateScale);

      const int64_t buyCeilingPrice = warehouse_detail::MulDivFloorI64(
          rec.def.basePriceFixed, policy.buyPriceCeilingRatioFixed, kWarehouseRateScale);
      intent.maxIntakeLandedPriceFixed = intent.emergencyStrategicIntake
          ? std::max<int64_t>(buyCeilingPrice, rec.def.basePriceFixed)
          : buyCeilingPrice;

      if (!policy.enabled || stateIn.grossInfraFallback || !rec.def.Storable()) {
        plan.intents.push_back(std::move(intent));
        continue;
      }

      const WarehouseSlotState& slot = plan.postDecayState.slots[{stateId, rec.goodKey}];
      const int64_t sState = rec.hasInput ? std::max<int64_t>(0, rec.in.stateBaseSellMilli) : 0;
      const int64_t dState = rec.hasInput ? std::max<int64_t>(0, rec.in.stateBaseBuyMilli) : 0;
      const int64_t opDeficit = std::max<int64_t>(0, dState - sState);
      const int64_t opSurplus = std::max<int64_t>(0, sState - dState);

      // Release allowances: local release first (zero freight, zero inter-state capacity),
      // then optional export release to market deficit states.
      const bool releaseCooldown = (slot.lastDirection == WarehouseDirection::Intake && slot.cooldownWeeks > 0);
      if (rec.availStock > 0 && (!releaseCooldown || intent.emergencyRelease || stateCtrl.overflowEvacuation)) {
        const int64_t relCap = intent.emergencyRelease
            ? std::max<int64_t>(opDeficit,
                                warehouse_detail::MulDivCeilI64(
                                    rec.availStock, policy.emergencyReleaseCapRatioFixed, kWarehouseRateScale))
            : std::max<int64_t>(1, warehouse_detail::MulDivCeilI64(
                                       std::max<int64_t>(rec.availStock, rec.targetStock),
                                       policy.weeklyReleaseCapRatioFixed, kWarehouseRateScale));
        const int64_t totalRelCap = std::min<int64_t>(rec.availStock, relCap);
        intent.maxLocalReleaseMilli = std::min<int64_t>(totalRelCap, opDeficit);
        const int64_t remForExport = std::max<int64_t>(0, totalRelCap - intent.maxLocalReleaseMilli);
        const bool isolated = rec.hasInput && warehouse_detail::IsIsolatedByBlockade(rec.in);
        if (!isolated && remForExport > 0) {
          intent.maxExportReleaseMilli = remForExport;
        }
      }

      // Intake allowances (local surplus first, then Tier-2 cross-state replenishment).
      const bool intakeCooldown = (slot.lastDirection == WarehouseDirection::Release && slot.cooldownWeeks > 0);
      const int64_t inTransit = rec.hasInput ? std::max<int64_t>(0, rec.in.inTransitInboundIntakeMilli) : 0;
      const int64_t effectiveStock = warehouse_detail::AddSatI64(rec.availStock, inTransit);
      const int64_t hysteresisThreshold = warehouse_detail::MulDivFloorI64(
          rec.targetStock, kWarehouseHysteresisRatioFixed, kWarehouseRateScale);
      const bool decayLoopBlocked = (rec.availStock >= hysteresisThreshold &&
                                     slot.weeksSinceLastRelease >= kWarehouseDecayOnlyBlockWeeks &&
                                     !intent.emergencyStrategicIntake);

      if (!stateLockedByOverflow &&
          !intent.emergencyRelease &&
          (!intakeCooldown || intent.emergencyStrategicIntake) &&
          !decayLoopBlocked &&
          effectiveStock < rec.targetStock &&
          remainingFreeSpace > 0) {
        const int64_t needQty = rec.targetStock - effectiveStock;
        const int64_t quotaRem = std::max<int64_t>(0, rec.goodCapQty - effectiveStock);
        const int64_t spaceQty = warehouse_detail::MulDivFloorI64(
            remainingFreeSpace, kWarehouseSpaceScale, std::max<int64_t>(1, rec.def.spaceFactorMilli));
        const int64_t throughputCap = std::max<int64_t>(
            1, warehouse_detail::MulDivCeilI64(rec.targetStock, policy.weeklyIntakeCapRatioFixed, kWarehouseRateScale));
        const int64_t totalIntakeCap = std::min<int64_t>({needQty, quotaRem, spaceQty, throughputCap});
        if (totalIntakeCap > 0) {
          intent.maxLocalSurplusIntakeMilli = std::min<int64_t>(totalIntakeCap, opSurplus);
          const int64_t remCross = std::max<int64_t>(0, totalIntakeCap - intent.maxLocalSurplusIntakeMilli);
          const bool isolated = rec.hasInput && warehouse_detail::IsIsolatedByBlockade(rec.in);
          if (!isolated && remCross > 0) {
            intent.maxCrossStateIntakeMilli = remCross;
          }
          const int64_t reservedNow = ComputeOccupiedSpaceMilli(
              intent.maxLocalSurplusIntakeMilli + intent.maxCrossStateIntakeMilli, rec.def.spaceFactorMilli);
          remainingFreeSpace = std::max<int64_t>(0, remainingFreeSpace - reservedNow);
          intent.intakeBudgetFixed = warehouse_detail::MulDivCeilI64(
              intent.maxLocalSurplusIntakeMilli + intent.maxCrossStateIntakeMilli,
              intent.maxIntakeLandedPriceFixed, kWarehouseQuantityScale);
        }
      }

      plan.intents.push_back(std::move(intent));
    }
  }

  return plan;
}

// Mode B Phase 2: Commit authoritative Economy v2 settlement back into warehouse state.
// Arrived cross-state replenishment is ALWAYS admitted in full (conservationError == 0);
// if shrinking state capacity causes overflow, overflowEvacuation + 4-week lock engages automatically.
inline WarehouseWeekResult CommitCoupledWeek(const WarehouseConfig& config,
                                             const WarehouseCoupledPlan& plan,
                                             const std::vector<WarehouseWeekCommit>& commits,
                                             const WarehouseStateSnapshot& prevState) {
  WarehouseWeekResult result;
  result.weekIndex = plan.weekIndex;
  result.multiplayerBlocked = plan.multiplayerBlocked;
  result.priceSuppressionAppliedViaOrders = false; // Strictly mutually exclusive with Mode A order injection.

  if (plan.multiplayerBlocked) {
    result.nextState = prevState;
    result.nextState.weekIndex = plan.weekIndex;
    return result;
  }

  result.nextState = plan.postDecayState;

  std::map<std::pair<uint32_t, std::string>, WarehouseWeekCommit> commitMap;
  for (const auto& c : commits) {
    commitMap[{c.stateId, c.goodKey}] = c;
  }

  std::map<uint32_t, WarehouseStateSummary> summaryMap;
  for (const auto& [sid, cap] : plan.stateCapacityMilli) {
    WarehouseStateSummary s;
    s.stateId = sid;
    s.maxCapacityMilli = cap;
    summaryMap[sid] = s;
  }

  for (const auto& intent : plan.intents) {
    const auto key = std::make_pair(intent.stateId, intent.goodKey);
    const auto stateIt = plan.stateInputs.find(intent.stateId);
    const WarehousePolicy policy = SanitizeWarehousePolicy(
        (stateIt != plan.stateInputs.end() && stateIt->second.policyOverride.has_value())
            ? *stateIt->second.policyOverride
            : config.defaultPolicy);
    const auto goodInIt = plan.goodInputs.find(key);
    const bool hasInput = (goodInIt != plan.goodInputs.end());
    const WarehouseGoodDef def = hasInput
        ? warehouse_detail::EffectiveGoodDef(config, goodInIt->second)
        : ResolveWarehouseGoodDef(intent.goodKey, config.goodOverrides, config.defaultDurableDecayRateFixed);

    WarehouseWeekCommit c{};
    if (auto cit = commitMap.find(key); cit != commitMap.end()) c = cit->second;

    int64_t actLocalRel = std::max<int64_t>(0, c.actualLocalReleaseMilli);
    int64_t actExportRel = std::max<int64_t>(0, c.actualExportReleaseMilli);
    if (warehouse_detail::AddSatI64(actLocalRel, actExportRel) > intent.availStockAfterDecayMilli) {
      result.invalidCommitClamped = true;
      actLocalRel = std::min<int64_t>(actLocalRel, intent.availStockAfterDecayMilli);
      actExportRel = std::min<int64_t>(actExportRel, intent.availStockAfterDecayMilli - actLocalRel);
    }

    const int64_t actLocalIn = std::max<int64_t>(0, c.actualLocalSurplusIntakeMilli);
    // P1-C6: Unconditionally admit arrived cross-state replenishment so mass conservation == 0.
    const int64_t actArrived = std::max<int64_t>(0, c.actualCrossStateArrivedIntakeMilli);
    const int64_t actShipped = std::max<int64_t>(0, c.actualCrossStateShippedIntakeMilli);
    const int64_t actTransitLoss = std::max<int64_t>(0, c.actualCrossStateTransitLossMilli);

    const int64_t openingStock = plan.openingStocksMilli.count(key) ? plan.openingStocksMilli.at(key) : 0;
    const int64_t totalIn = warehouse_detail::AddSatI64(actLocalIn, actArrived);
    const int64_t totalOut = warehouse_detail::AddSatI64(actLocalRel, actExportRel);
    const int64_t closingStock = intent.availStockAfterDecayMilli + totalIn - totalOut;
    const int64_t consErr = closingStock - (openingStock + totalIn - totalOut - intent.decayMilli);

    WarehouseSlotState& slot = result.nextState.slots[key];
    const int64_t prevPending = hasInput ? std::max<int64_t>(0, goodInIt->second.inTransitInboundIntakeMilli)
                                         : std::max<int64_t>(0, slot.pendingInboundMilli);
    // P1-C6 zero-leak transit reconciliation: pending_next = prevPending + shipped - arrived - transitLoss.
    const int64_t rawNextPending = warehouse_detail::SubSatI64(
        warehouse_detail::AddSatI64(prevPending, actShipped),
        warehouse_detail::AddSatI64(actArrived, actTransitLoss));
    const int64_t clampedNextPending = std::max<int64_t>(0, rawNextPending);
    const int64_t pendingErr = rawNextPending - clampedNextPending;
    slot.pendingInboundMilli = clampedNextPending;
    slot.stockMilli = closingStock;

    if (totalOut > 0) {
      slot.weeksSinceLastRelease = 0;
      slot.recentReleasedMilli = totalOut;
      slot.lastDirection = WarehouseDirection::Release;
      slot.cooldownWeeks = policy.turnaroundCooldownWeeks;
    } else {
      if (slot.weeksSinceLastRelease < std::numeric_limits<uint32_t>::max()) {
        ++slot.weeksSinceLastRelease;
      }
      slot.recentReleasedMilli = 0;
      if (totalIn > 0 || actShipped > 0) {
        slot.lastDirection = WarehouseDirection::Intake;
        slot.cooldownWeeks = policy.turnaroundCooldownWeeks;
      } else if (slot.cooldownWeeks > 0) {
        --slot.cooldownWeeks;
      }
    }
    slot.lastTouchedSeq = result.nextState.nextTouchSeq++;

    const int64_t occSpace = ComputeOccupiedSpaceMilli(closingStock, def.spaceFactorMilli);
    summaryMap[intent.stateId].occupiedSpaceMilli =
        warehouse_detail::AddSatI64(summaryMap[intent.stateId].occupiedSpaceMilli, occSpace);

    const int64_t unitStorageFee = warehouse_detail::MulDivFloorI64(
        def.basePriceFixed, config.storageUpkeepRateFixed, kWarehouseRateScale);
    const int64_t unitHandlingFee = warehouse_detail::MulDivFloorI64(
        def.basePriceFixed, config.handlingFeeRateFixed, kWarehouseRateScale);
    const int64_t itemStorageFee = (closingStock > 0 && unitStorageFee > 0)
        ? warehouse_detail::MulDivCeilI64(closingStock, unitStorageFee, kWarehouseQuantityScale)
        : 0;
    const int64_t itemHandlingFee = ((totalIn + totalOut) > 0 && unitHandlingFee > 0)
        ? warehouse_detail::MulDivCeilI64(totalIn + totalOut, unitHandlingFee, kWarehouseQuantityScale)
        : 0;
    const int64_t itemUpkeep = warehouse_detail::AddSatI64(itemStorageFee, itemHandlingFee);
    summaryMap[intent.stateId].totalUpkeepCostFixed =
        warehouse_detail::AddSatI64(summaryMap[intent.stateId].totalUpkeepCostFixed, itemUpkeep);

    const int64_t sState = hasInput ? std::max<int64_t>(0, goodInIt->second.stateBaseSellMilli) : 0;
    const int64_t dState = hasInput ? std::max<int64_t>(0, goodInIt->second.stateBaseBuyMilli) : 0;

    WarehouseOrderDelta delta;
    delta.stateId = intent.stateId;
    delta.goodKey = intent.goodKey;
    delta.openingStockMilli = openingStock;
    delta.decayMilli = intent.decayMilli;
    delta.buyDeltaMilli = totalIn;
    delta.sellDeltaMilli = totalOut;
    delta.netReleaseMilli = totalOut - totalIn;
    delta.closingStockMilli = closingStock;
    delta.occupiedSpaceMilli = occSpace;
    delta.targetStockMilli = plan.targetStocksMilli.count(key) ? plan.targetStocksMilli.at(key) : 0;
    delta.upkeepCostFixed = itemUpkeep;
    delta.coverageWeeksFixed = (slot.emaDemandMilli > 0)
        ? warehouse_detail::MulDivFloorI64(closingStock, kWarehouseRateScale, slot.emaDemandMilli)
        : 0;
    delta.rawTransportLaFixed = hasInput
        ? std::clamp<int64_t>(goodInIt->second.rawTransportLaFixed, 0, kWarehouseRateScale)
        : kWarehouseRateScale;
    // Dual-metric separation: local release improves effectiveSupplySecurityFixed without inflating rawTransportLaFixed.
    delta.effectiveSupplySecurityFixed = warehouse_detail::ComputeEffectiveSupplySecurityFixed(
        sState, dState, actLocalRel, delta.rawTransportLaFixed);
    delta.conservationErrorMilli = consErr;

    result.totalConservationErrorMilli = warehouse_detail::AddSatI64(result.totalConservationErrorMilli, consErr);
    result.totalPendingReconciliationErrorMilli =
        warehouse_detail::AddSatI64(result.totalPendingReconciliationErrorMilli, pendingErr);
    result.totalUpkeepCostFixed = warehouse_detail::AddSatI64(result.totalUpkeepCostFixed, itemUpkeep);
    result.deltas.push_back(std::move(delta));
  }

  // Re-evaluate post-commit overflow (unconditional arrived cargo over shrunk capacity triggers overflowEvacuation).
  for (auto& [sid, summary] : summaryMap) {
    WarehouseStateControl& ctrl = result.nextState.states[sid];
    const bool openedOverflow = (plan.stateOpenedOverflow.count(sid) > 0 && plan.stateOpenedOverflow.at(sid));
    const bool wasOverflow = ctrl.overflowEvacuation;
    if (summary.occupiedSpaceMilli > summary.maxCapacityMilli) {
      ctrl.overflowEvacuation = true;
      ctrl.overflowCooldownRemaining = kWarehouseOverflowCooldownWeeks;
    } else if (openedOverflow || wasOverflow) {
      ctrl.overflowEvacuation = false;
      ctrl.overflowCooldownRemaining = kWarehouseOverflowCooldownWeeks;
    } else {
      ctrl.overflowEvacuation = false;
      if (ctrl.overflowCooldownRemaining > 0) {
        --ctrl.overflowCooldownRemaining;
      }
    }
    summary.overflowEvacuation = ctrl.overflowEvacuation;
    summary.overflowCooldownRemaining = ctrl.overflowCooldownRemaining;
    for (auto& d : result.deltas) {
      if (d.stateId == sid) d.overflowEvacuation = ctrl.overflowEvacuation;
    }
    result.stateSummaries.push_back(std::move(summary));
  }

  return result;
}

} // namespace v3

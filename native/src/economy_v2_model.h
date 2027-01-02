#pragma once

// Standalone offline C++20 economic evolution model (v2).
// Pure fixed-point integer arithmetic (quantity scale = 1000 milli,
// currency/rate/share scale = 100000 fixed), zero Win32/V3MF dependencies,
// zero floating-point core calculations, deterministic across permutations
// and multi-threaded BSP execution.

#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <queue>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace v3::econ_v2 {

inline constexpr int64_t kQuantityScale = 1000;          // 1.0 unit = 1000 milli
inline constexpr int64_t kFixedScale = 100000;           // 1.0 currency/ratio = 100000 fixed
inline constexpr int64_t kIntl1e5ToMilliRatio = 100;     // 1e5 / 1e3 = 100
inline constexpr int64_t kMinLotQuantityMilli = 10;      // 0.01 unit minimum standalone lot
inline constexpr uint32_t kDefaultMaxBspRounds = 6;
inline constexpr size_t kMaxPerishableLabels = 8;
inline constexpr uint32_t kEconomyV2SchemaVersion = 2;

enum class EconomyV2Status : uint8_t {
  Ok = 0,
  InvalidConfig = 1,
  InvalidInput = 2,
  Overflow = 3,
};

enum class StrategicTier : uint8_t {
  Military = 0,
  Staple = 1,
  Industrial = 2,
  General = 3,
  Luxury = 4,
};

enum class TransportMode : uint8_t {
  Rail = 0,
  Road = 1,
  River = 2,
  VerifiedCoastal = 3,
  EmergencyCart = 4,
};

enum class FlowTier : uint8_t {
  International = 0,
  DomesticOp = 1,
  WarehouseIntake = 2,
};

inline constexpr size_t ModeIndex(TransportMode mode) noexcept {
  return static_cast<size_t>(mode);
}

inline constexpr int64_t StrategicTierMultiplierFixed(StrategicTier tier) noexcept {
  switch (tier) {
    case StrategicTier::Military: return 125000;
    case StrategicTier::Staple: return 125000;
    case StrategicTier::Industrial: return 110000;
    case StrategicTier::General: return 100000;
    case StrategicTier::Luxury: return 85000;
  }
  return 100000;
}

} // namespace v3::econ_v2

namespace v3::econ_v2_detail {

struct Uint128 {
  uint64_t hi = 0;
  uint64_t lo = 0;
};

[[nodiscard]] inline constexpr uint64_t AbsI64ToU64(int64_t v) noexcept {
  return v >= 0 ? static_cast<uint64_t>(v) : (uint64_t{0} - static_cast<uint64_t>(v));
}

[[nodiscard]] inline constexpr Uint128 AddU128(Uint128 a, Uint128 b) noexcept {
  const uint64_t lo = a.lo + b.lo;
  const uint64_t carry = (lo < a.lo) ? uint64_t{1} : uint64_t{0};
  return Uint128{a.hi + b.hi + carry, lo};
}

[[nodiscard]] inline constexpr Uint128 SubU128(Uint128 a, Uint128 b) noexcept {
  const uint64_t borrow = (a.lo < b.lo) ? uint64_t{1} : uint64_t{0};
  return Uint128{a.hi - b.hi - borrow, a.lo - b.lo};
}

[[nodiscard]] inline constexpr int CmpU128(Uint128 a, Uint128 b) noexcept {
  if (a.hi != b.hi) return a.hi < b.hi ? -1 : 1;
  if (a.lo != b.lo) return a.lo < b.lo ? -1 : 1;
  return 0;
}

#if defined(__SIZEOF_INT128__)
__extension__ using NativeU128 = unsigned __int128;
__extension__ using NativeI128 = __int128;
#endif

[[nodiscard]] inline constexpr Uint128 MulU64ToU128(uint64_t a, uint64_t b) noexcept {
#if defined(__SIZEOF_INT128__)
  const NativeU128 prod = static_cast<NativeU128>(a) * static_cast<NativeU128>(b);
  return Uint128{static_cast<uint64_t>(prod >> 64), static_cast<uint64_t>(prod)};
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
  return Uint128{hi, lo};
#endif
}

inline void DivModU128ByU64(Uint128 num, uint64_t den, Uint128& qOut, uint64_t& rOut) noexcept {
  // Precondition: den > 0.
#if defined(__SIZEOF_INT128__)
  const NativeU128 n = (static_cast<NativeU128>(num.hi) << 64) | static_cast<NativeU128>(num.lo);
  const NativeU128 q = n / den;
  const NativeU128 r = n % den;
  qOut = Uint128{static_cast<uint64_t>(q >> 64), static_cast<uint64_t>(q)};
  rOut = static_cast<uint64_t>(r);
#else
  const uint64_t qHi = num.hi / den;
  uint64_t rem = num.hi % den;
  uint64_t qLo = 0;
  if (rem == 0) {
    qLo = num.lo / den;
    rem = num.lo % den;
  } else {
    for (int bit = 63; bit >= 0; --bit) {
      const bool topBit = (rem & (uint64_t{1} << 63)) != 0;
      rem = (rem << 1) | ((num.lo >> bit) & uint64_t{1});
      if (topBit || rem >= den) {
        rem -= den;
        qLo |= (uint64_t{1} << bit);
      }
    }
  }
  qOut = Uint128{qHi, qLo};
  rOut = rem;
#endif
}

// Signed 128-bit magnitude/sign representation for overflow-safe sums and comparisons.
struct Signed128 {
  bool neg = false;
  Uint128 mag{};
};

[[nodiscard]] inline constexpr Signed128 FromI64(int64_t v) noexcept {
  return Signed128{v < 0, Uint128{0, AbsI64ToU64(v)}};
}

[[nodiscard]] inline constexpr Signed128 AddS128(Signed128 a, Signed128 b) noexcept {
  if (a.neg == b.neg) {
    const Uint128 sum = AddU128(a.mag, b.mag);
    return Signed128{(sum.hi == 0 && sum.lo == 0) ? false : a.neg, sum};
  }
  const int cmp = CmpU128(a.mag, b.mag);
  if (cmp == 0) return Signed128{false, Uint128{0, 0}};
  if (cmp > 0) return Signed128{a.neg, SubU128(a.mag, b.mag)};
  return Signed128{b.neg, SubU128(b.mag, a.mag)};
}

[[nodiscard]] inline bool CheckedAddI64(int64_t a, int64_t b, int64_t& out) noexcept {
  if ((b > 0 && a > (std::numeric_limits<int64_t>::max)() - b) ||
      (b < 0 && a < (std::numeric_limits<int64_t>::min)() - b)) {
    return false;
  }
  out = a + b;
  return true;
}

[[nodiscard]] inline bool CheckedSubI64(int64_t a, int64_t b, int64_t& out) noexcept {
  if ((b < 0 && a > (std::numeric_limits<int64_t>::max)() + b) ||
      (b > 0 && a < (std::numeric_limits<int64_t>::min)() + b)) {
    return false;
  }
  out = a - b;
  return true;
}

[[nodiscard]] inline bool CheckedMulI64(int64_t a, int64_t b, int64_t& out) noexcept {
  if (a == 0 || b == 0) {
    out = 0;
    return true;
  }
  const bool neg = (a < 0) != (b < 0);
  const Uint128 prod = MulU64ToU128(AbsI64ToU64(a), AbsI64ToU64(b));
  if (prod.hi != 0) return false;
  if (!neg) {
    if (prod.lo > static_cast<uint64_t>((std::numeric_limits<int64_t>::max)())) return false;
    out = static_cast<int64_t>(prod.lo);
    return true;
  }
  constexpr uint64_t kMaxNegMag = uint64_t{1} << 63;
  if (prod.lo > kMaxNegMag) return false;
  if (prod.lo == kMaxNegMag) {
    out = (std::numeric_limits<int64_t>::min)();
    return true;
  }
  out = -static_cast<int64_t>(prod.lo);
  return true;
}

[[nodiscard]] inline bool U128ToI64Checked(Uint128 mag, bool neg, int64_t& out) noexcept {
  if (mag.hi != 0) return false;
  if (!neg) {
    if (mag.lo > static_cast<uint64_t>((std::numeric_limits<int64_t>::max)())) return false;
    out = static_cast<int64_t>(mag.lo);
    return true;
  }
  constexpr uint64_t kMaxNegMag = uint64_t{1} << 63;
  if (mag.lo > kMaxNegMag) return false;
  if (mag.lo == kMaxNegMag) {
    out = (std::numeric_limits<int64_t>::min)();
    return true;
  }
  out = -static_cast<int64_t>(mag.lo);
  return true;
}

[[nodiscard]] inline bool WideMulDivFloorU64(uint64_t a, uint64_t b, uint64_t den, uint64_t& out) noexcept {
  if (den == 0) return false;
  const Uint128 prod = MulU64ToU128(a, b);
  Uint128 q{};
  uint64_t r = 0;
  DivModU128ByU64(prod, den, q, r);
  if (q.hi != 0) return false;
  out = q.lo;
  return true;
}

[[nodiscard]] inline bool WideMulDivFloorI64(int64_t a, int64_t b, int64_t den, int64_t& out) noexcept {
  if (den == 0) return false;
  if (a == 0 || b == 0) {
    out = 0;
    return true;
  }
  const bool neg = ((a < 0) != (b < 0)) != (den < 0);
  const Uint128 prod = MulU64ToU128(AbsI64ToU64(a), AbsI64ToU64(b));
  const uint64_t d = AbsI64ToU64(den);
  Uint128 q{};
  uint64_t r = 0;
  DivModU128ByU64(prod, d, q, r);
  if (neg && r != 0) {
    q = AddU128(q, Uint128{0, 1});
  }
  return U128ToI64Checked(q, neg, out);
}

[[nodiscard]] inline bool WideMulDivCeilI64(int64_t a, int64_t b, int64_t den, int64_t& out) noexcept {
  if (den == 0) return false;
  if (a == 0 || b == 0) {
    out = 0;
    return true;
  }
  const bool neg = ((a < 0) != (b < 0)) != (den < 0);
  const Uint128 prod = MulU64ToU128(AbsI64ToU64(a), AbsI64ToU64(b));
  const uint64_t d = AbsI64ToU64(den);
  Uint128 q{};
  uint64_t r = 0;
  DivModU128ByU64(prod, d, q, r);
  if (!neg && r != 0) {
    q = AddU128(q, Uint128{0, 1});
  }
  return U128ToI64Checked(q, neg, out);
}

[[nodiscard]] inline bool WideMulDivRoundI64(int64_t a, int64_t b, int64_t den, int64_t& out) noexcept {
  if (den == 0) return false;
  if (a == 0 || b == 0) {
    out = 0;
    return true;
  }
  const bool neg = ((a < 0) != (b < 0)) != (den < 0);
  const Uint128 prod = MulU64ToU128(AbsI64ToU64(a), AbsI64ToU64(b));
  const uint64_t d = AbsI64ToU64(den);
  Uint128 q{};
  uint64_t r = 0;
  DivModU128ByU64(prod, d, q, r);
  // Half away from zero: r * 2 >= d (overflow-safe comparison).
  const bool roundUp = (r >= d - r);
  if (roundUp) {
    q = AddU128(q, Uint128{0, 1});
  }
  return U128ToI64Checked(q, neg, out);
}

// Compute floor((a * b) / den) and exact remainder (a * b) % den for non-negative inputs
// where den can be up to 128-bit or 64-bit; specialized for non-negative 64-bit inputs.
[[nodiscard]] inline bool WideMulDivModNonNegI64(int64_t a, int64_t b, int64_t den,
                                                 int64_t& qOut, uint64_t& rOut) noexcept {
  if (a < 0 || b < 0 || den <= 0) return false;
  const Uint128 prod = MulU64ToU128(static_cast<uint64_t>(a), static_cast<uint64_t>(b));
  Uint128 q{};
  uint64_t r = 0;
  DivModU128ByU64(prod, static_cast<uint64_t>(den), q, r);
  if (!U128ToI64Checked(q, false, qOut)) return false;
  rOut = r;
  return true;
}

// Deterministic FNV-1a 64-bit hash helpers for planDigest and routeHash.
struct Fnv1a64 {
  uint64_t h = 14695981039346656037ULL;

  void MixByte(uint8_t b) noexcept {
    h ^= static_cast<uint64_t>(b);
    h *= 1099511628211ULL;
  }

  void MixU64(uint64_t v) noexcept {
    for (int i = 0; i < 8; ++i) {
      MixByte(static_cast<uint8_t>((v >> (i * 8)) & 0xFFULL));
    }
  }

  void MixI64(int64_t v) noexcept {
    MixU64(static_cast<uint64_t>(v));
  }

  void MixU32(uint32_t v) noexcept {
    for (int i = 0; i < 4; ++i) {
      MixByte(static_cast<uint8_t>((v >> (i * 8)) & 0xFFU));
    }
  }

  void MixBool(bool v) noexcept {
    MixByte(v ? uint8_t{1} : uint8_t{0});
  }

  void MixStr(std::string_view s) noexcept {
    MixU64(static_cast<uint64_t>(s.size()));
    for (char ch : s) {
      MixByte(static_cast<uint8_t>(ch));
    }
  }
};

} // namespace v3::econ_v2_detail

namespace v3::econ_v2 {

// ---- Configuration (all keys map to economy_v2_* namespace) ----
struct EconomyV2Config {
  int64_t k1Fixed = 100000;                        // 1.0 capacity per net non-rail infra
  int64_t cTransFixed = 25000;                     // 0.25 transportation per rail capacity unit
  int64_t seaAccessMinFixed = 0;                   // 0% floor (allows 100% blockade -> C_sea == 0)
  int64_t cartFloorMinMilli = 20000;               // 20 units
  int64_t alphaCartFixed = 50000;                  // 0.50 * grossInfra
  int64_t cartFloorMaxMilli = 120000;              // 120 units
  int64_t distRefMilli = 100000;                   // 100.0 distance reference
  int64_t railBaseRateFixed = 100000;              // GBP 1.00 / distRef reference
  int64_t roadBaseRateFixed = 160000;              // GBP 1.60 / distRef
  int64_t roadPremiumRatioFixed = 160000;          // >= 125000 (1.25x) hard floor
  int64_t riverBaseRateFixed = 85000;              // GBP 0.85 / distRef
  int64_t seaBaseRateFixed = 70000;                // GBP 0.70 / distRef
  int64_t emergencyCartRailMultFixed = 350000;     // 3.5x railBaseRate
  int64_t emergencyCartRoadMultFixed = 200000;     // 2.0x roadUnitRate
  int64_t handlingFeeRailFixed = 10000;            // GBP 0.10 / unit
  int64_t handlingFeeRoadFixed = 15000;            // GBP 0.15 / unit
  int64_t handlingFeeRiverFixed = 12000;           // GBP 0.12 / unit
  int64_t handlingFeeSeaFixed = 20000;             // GBP 0.20 / unit
  int64_t handlingFeeCartFixed = 30000;            // GBP 0.30 / unit

  // Reference weight & volume (milli) per mode for load factor k_m(g).
  std::array<int64_t, 5> stdWeightMilli = {1000, 1000, 1000, 1000, 1000};
  std::array<int64_t, 5> stdVolumeMilli = {1000, 1000, 1000, 1000, 1000};

  int64_t minLotQuantityMilli = kMinLotQuantityMilli;
  int64_t maxOriginPriceStepFixed = 10000;         // +-10% of basePrice per week
  int64_t originDemandEmaFixed = 50000;            // 50% EMA weight on current week
  int64_t dynamicCShareDampingFixed = 50000;       // 50% damping on buyer freight share
  int64_t waterFillBaseWeightFixed = 100000;       // W_base = 1.0
  int64_t waterFillBonusWeightFixed = 200000;      // W_bonus = 2.0
  int64_t waterFillVRefFixed = 3000000;            // V_ref = GBP 30
  int64_t waterFillVCapFixed = 10000000;           // V_cap = GBP 100
  int64_t emergencyStrategicIntakeCapFixed = 15000; // 15% cap for emergency intake
  uint32_t maxBspRounds = kDefaultMaxBspRounds;
  bool enablePriceDamping = true;
  bool enableDynamicC = true;

  [[nodiscard]] bool IsValid() const noexcept {
    if (k1Fixed < 0 || cTransFixed <= 0 || distRefMilli <= 0) return false;
    if (seaAccessMinFixed < 0 || seaAccessMinFixed > kFixedScale) return false;
    if (cartFloorMinMilli < 0 || alphaCartFixed < 0 || cartFloorMaxMilli < cartFloorMinMilli) return false;
    if (railBaseRateFixed <= 0 || roadBaseRateFixed <= 0 || riverBaseRateFixed <= 0 || seaBaseRateFixed <= 0) {
      return false;
    }
    if (roadPremiumRatioFixed < 125000) return false;
    if (emergencyCartRailMultFixed < 100000 || emergencyCartRoadMultFixed < 100000) return false;
    if (handlingFeeRailFixed < 0 || handlingFeeRoadFixed < 0 || handlingFeeRiverFixed < 0 ||
        handlingFeeSeaFixed < 0 || handlingFeeCartFixed < 0) {
      return false;
    }
    for (size_t i = 0; i < 5; ++i) {
      if (stdWeightMilli[i] <= 0 || stdVolumeMilli[i] <= 0) return false;
    }
    if (minLotQuantityMilli <= 0) return false;
    if (maxOriginPriceStepFixed < 0 || maxOriginPriceStepFixed > kFixedScale) return false;
    if (originDemandEmaFixed < 0 || originDemandEmaFixed > kFixedScale) return false;
    if (dynamicCShareDampingFixed < 0 || dynamicCShareDampingFixed > kFixedScale) return false;
    if (waterFillBaseWeightFixed <= 0 || waterFillBonusWeightFixed < 0 ||
        waterFillVRefFixed <= 0 || waterFillVCapFixed <= 0) {
      return false;
    }
    if (emergencyStrategicIntakeCapFixed < 0 || emergencyStrategicIntakeCapFixed > kFixedScale) return false;
    if (maxBspRounds == 0 || maxBspRounds > 32) return false;
    return true;
  }
};

// Lightweight INI/KV parser for economy_v2_* configuration overrides.
inline bool ParseEconomyV2ConfigKv(std::string_view text, EconomyV2Config& cfg) noexcept {
  auto trim = [](std::string_view s) -> std::string_view {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
  };
  auto parseI64 = [](std::string_view s, int64_t& out) -> bool {
    if (s.empty()) return false;
    bool neg = false;
    if (s.front() == '-') {
      neg = true;
      s.remove_prefix(1);
    } else if (s.front() == '+') {
      s.remove_prefix(1);
    }
    if (s.empty()) return false;
    uint64_t acc = 0;
    for (char ch : s) {
      if (ch < '0' || ch > '9') return false;
      const uint64_t digit = static_cast<uint64_t>(ch - '0');
      if (acc > (static_cast<uint64_t>((std::numeric_limits<int64_t>::max)()) - digit) / 10) return false;
      acc = acc * 10 + digit;
    }
    if (!neg) {
      out = static_cast<int64_t>(acc);
    } else {
      out = -static_cast<int64_t>(acc);
    }
    return true;
  };

  size_t pos = 0;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    if (nl == std::string_view::npos) nl = text.size();
    std::string_view line = trim(text.substr(pos, nl - pos));
    pos = nl + 1;
    if (line.empty() || line.front() == '#' || line.front() == ';' || line.front() == '[') continue;
    const size_t eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    const std::string_view key = trim(line.substr(0, eq));
    const std::string_view val = trim(line.substr(eq + 1));
    int64_t num = 0;
    if (key == "economy_v2_road_premium_ratio_fixed") {
      if (!parseI64(val, num)) return false;
      cfg.roadPremiumRatioFixed = (std::max)(int64_t{125000}, num);
    } else if (key == "economy_v2_max_origin_price_step_fixed") {
      if (!parseI64(val, num)) return false;
      cfg.maxOriginPriceStepFixed = num;
    } else if (key == "economy_v2_cart_floor_min_milli") {
      if (!parseI64(val, num)) return false;
      cfg.cartFloorMinMilli = num;
    } else if (key == "economy_v2_cart_floor_max_milli") {
      if (!parseI64(val, num)) return false;
      cfg.cartFloorMaxMilli = num;
    } else if (key == "economy_v2_max_bsp_rounds") {
      if (!parseI64(val, num) || num <= 0 || num > 32) return false;
      cfg.maxBspRounds = static_cast<uint32_t>(num);
    } else if (key == "economy_v2_enable_price_damping") {
      if (!parseI64(val, num)) return false;
      cfg.enablePriceDamping = (num != 0);
    } else if (key == "economy_v2_enable_dynamic_c") {
      if (!parseI64(val, num)) return false;
      cfg.enableDynamicC = (num != 0);
    }
  }
  return cfg.IsValid();
}

// ---- Public Input & Cross-Zone POD Structs ----

struct EconomyV2GoodDef {
  std::string goodKey;
  int64_t basePriceFixed = 2000000;   // GBP 20.00
  bool localOnly = false;
  bool tradeable = true;
  bool fixedPrice = false;
  StrategicTier strategicTier = StrategicTier::General;
  int64_t weightMilli = 1000;         // 1.0
  int64_t volumeMilli = 1000;         // 1.0
  int64_t storageLossRateFixed = 0;   // [0, 100000]
  int64_t transitLossRateFixed = 0;   // [0, 100000]

  [[nodiscard]] bool IsEligible() const noexcept {
    return !goodKey.empty() && !localOnly && tradeable && !fixedPrice && basePriceFixed > 0;
  }
};

struct EconomyV2StateInput {
  uint32_t stateId = 0;
  uint32_t marketId = 0;
  int64_t grossInfraMilli = 0;
  int64_t railInfraMilli = 0;
  int64_t infraUsageMilli = 0;
  int64_t railTransSupplyMilli = 0;
  int64_t localTransPriceFixed = 3000000;
  std::optional<int64_t> seaAccessFixed;      // nullopt for landlocked; 0 = 100% blockaded
  int64_t merchantMarineFactorFixed = 100000; // [0, 200000], scales C_sea
  uint32_t railOperatorBuildingHandle = 0;
  uint32_t portOperatorBuildingHandle = 0;
  int64_t vanillaMapiFixed = 85000;           // Ignored by solver (strict MAPI orthogonality)
  int64_t vanillaOutputCapFixed = 100000;     // Upper bound for deduplicated outputCap = min(vanilla, avail)
};

struct EconomyV2StateGoodFlowInput {
  uint32_t stateId = 0;
  std::string goodKey;
  int64_t producedMilli = 0;
  int64_t desiredDemandMilli = 0;
  std::optional<int64_t> buyerBudgetFixed;
  std::optional<int64_t> sellerBudgetFixed;
  std::optional<int64_t> maxBuyerLandedPerUnitFixed;
};

struct EconomyV2EdgeInput {
  uint64_t edgeId = 0;
  uint32_t fromStateId = 0;
  uint32_t toStateId = 0;
  TransportMode mode = TransportMode::Rail;
  int64_t distanceMilli = 100000;
  int64_t capacityMilli = 0;
  uint32_t transitWeeks = 1;
  uint32_t operatorBuildingHandle = 0;
  bool bidirectional = true;
  bool blocked = false;
};

struct EconomyV2IntlPair1e5 {
  uint64_t pairId = 0;
  uint32_t marketId = 0;
  uint32_t srcStateId = 0; // 0 = external world supply (import into dstStateId)
  uint32_t dstStateId = 0; // 0 = external world sink (export from srcStateId)
  std::string goodKey;
  int64_t amountFixed1e5 = 0;
  bool usesSeaPort = true;
};

struct EconomyV2UnverifiedSeaFlowInput {
  uint32_t marketId = 0;
  uint32_t srcStateId = 0;
  uint32_t dstStateId = 0;
  std::string goodKey;
  int64_t estimatedQuantityMilli = 0;
};

// Cross-zone Mode B warehouse handshake structs (exact field-for-field contract with Zone C).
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
};

struct StateGoodKey {
  uint32_t stateId = 0;
  std::string goodKey;
  auto operator<=>(const StateGoodKey&) const = default;
};

struct MarketGoodKey {
  uint32_t marketId = 0;
  std::string goodKey;
  auto operator<=>(const MarketGoodKey&) const = default;
};

struct PairRemainder1e5 {
  int64_t importRem1e5 = 0; // [0, 99]
  int64_t exportRem1e5 = 0; // [0, 99]
  bool operator==(const PairRemainder1e5&) const = default;
};

struct EconomyV2LegReceipt {
  uint64_t edgeId = 0;
  uint32_t fromStateId = 0;
  uint32_t toStateId = 0;
  TransportMode mode = TransportMode::Rail;
  int64_t distanceMilli = 0;
  int64_t capacityUsedMilli = 0;
  int64_t feeFixed = 0;
  int64_t handlingFeeFixed = 0;
  uint32_t operatorBuildingHandle = 0;
  bool operatorKnown = false;
  bool simulatedOnly = true;

  [[nodiscard]] int64_t TotalFeeFixed() const noexcept { return feeFixed + handlingFeeFixed; }
  bool operator==(const EconomyV2LegReceipt&) const = default;
};

struct EconomyV2InTransitLot {
  uint64_t lotId = 0;
  uint32_t marketId = 0;
  std::string goodKey;
  uint32_t srcStateId = 0;
  uint32_t dstStateId = 0;
  uint64_t departWeek = 0;
  uint64_t arrivalWeek = 0;
  int64_t initialQuantityMilli = 0;
  int64_t remainingQuantityMilli = 0;
  int64_t unitOriginPriceFixed = 0;
  int64_t landedUnitCostFixed = 0;
  int64_t buyerFeeFixed = 0;
  int64_t sellerFeeFixed = 0;
  int64_t buyerPaidFixed = 0;
  int64_t sellerReceivedFixed = 0;
  int64_t attributedCarrierFeeFixed = 0;
  int64_t unattributedCarrierFeeFixed = 0;
  bool isWarehouseIntake = false;
  bool usedEmergencyCart = false;
  std::vector<EconomyV2LegReceipt> legs;
  bool operator==(const EconomyV2InTransitLot&) const = default;
};

struct EconomyV2State {
  uint32_t schemaVersion = kEconomyV2SchemaVersion;
  uint64_t weekIndex = 0;
  uint64_t nextLotId = 1;
  uint64_t lastPlanDigest = 0;
  std::map<StateGoodKey, PairRemainder1e5> pairRemainders;
  std::map<StateGoodKey, int64_t> lastOriginPriceFixed;
  std::map<StateGoodKey, int64_t> originExternalDemandEmaMilli;
  std::map<MarketGoodKey, int64_t> buyerShareFixed;
  std::map<uint32_t, int64_t> previousRawTransportLaFixed;
  std::vector<EconomyV2InTransitLot> inTransitLots;
  bool operator==(const EconomyV2State&) const = default;
};

struct EconomyV2WeekInput {
  uint64_t weekIndex = 0;
  std::vector<EconomyV2GoodDef> goods;
  std::vector<EconomyV2StateInput> states;
  std::vector<EconomyV2StateGoodFlowInput> flows;
  std::vector<EconomyV2EdgeInput> edges;
  std::vector<EconomyV2IntlPair1e5> intlPairs;
  std::vector<EconomyV2UnverifiedSeaFlowInput> unverifiedSeaFlows;
  std::vector<WarehouseWeekIntent> warehouseIntents;
};

struct EconomyV2StateMetrics {
  uint32_t stateId = 0;
  uint32_t marketId = 0;
  int64_t baseCapMilli = 0;
  int64_t railCapMilli = 0;
  int64_t totalCapMilli = 0;
  int64_t seaCapMilli = 0;
  int64_t cartFloorCapMilli = 0;
  int64_t intlCapUsedMilli = 0;
  int64_t outPoolCapMilli = 0;
  int64_t rawTransportLaFixed = kFixedScale;
  int64_t effectiveSupplySecurityFixed = kFixedScale;
  int64_t effectiveOutputCapFixed = kFixedScale;
};

struct EconomyV2StateGoodMetrics {
  uint32_t stateId = 0;
  uint32_t marketId = 0;
  std::string goodKey;
  int64_t originPriceFixed = 0;
  int64_t capOutboundReachableMilli = 0;
  int64_t actualUsedMilli = 0;
  int64_t unsoldSurplusMilli = 0;
  int64_t unmetDemandMilli = 0;
  int64_t deliveredViaTransportMilli = 0;
  int64_t deliveredViaEmergencyCartMilli = 0;
  int64_t weightedBuyerLandedPriceFixed = 0;
  int64_t inTransitInboundIntakeMilli = 0;
};

struct EconomyV2WeekResult {
  EconomyV2Status status = EconomyV2Status::Ok;
  uint64_t weekIndex = 0;
  uint64_t planDigest = 0;

  // Conservation & accounting invariants (must be exactly 0 on Status::Ok).
  int64_t conservationErrorMilli = 0;
  int64_t moneyBalanceErrorFixed = 0;
  int64_t warehouseInTransitErrorMilli = 0;

  // Aggregate flow & revenue totals.
  int64_t totalProducedMilli = 0;
  int64_t totalIntlInEffMilli = 0;
  int64_t totalIntlOutEffMilli = 0;
  int64_t totalActualUsedMilli = 0;
  int64_t totalUnsoldSurplusMilli = 0;
  int64_t totalTransitLossMilli = 0;
  int64_t totalDomesticShippedMilli = 0;
  int64_t totalEmergencyCartShippedMilli = 0;
  int64_t unverifiedSeaEstimatedMilli = 0;

  int64_t totalBuyerPaidFixed = 0;
  int64_t totalSellerReceivedFixed = 0;
  int64_t totalBuyerFeeFixed = 0;
  int64_t totalSellerFeeFixed = 0;
  int64_t totalLegFeesFixed = 0;
  int64_t attributedCarrierRevenueFixed = 0;
  int64_t unattributedCarrierFeeFixed = 0;

  uint32_t bspRoundsExecuted = 0;
  uint32_t monotonicityAnomalyCount = 0;

  std::vector<EconomyV2StateMetrics> stateMetrics;
  std::vector<EconomyV2StateGoodMetrics> stateGoodMetrics;
  std::vector<EconomyV2InTransitLot> committedShipments;
  std::vector<WarehouseWeekCommit> warehouseCommits;
  std::map<StateGoodKey, int64_t> inTransitInboundIntakeMilli;
  std::map<MarketGoodKey, int64_t> updatedBuyerShareFixed;
};

// Optional parallel loop executor callback matching v3mf.task.v1 style fan-out.
using ParallelForFn = std::function<void(size_t count, const std::function<void(size_t)>& body)>;

// Compute mode-specific load factor k_m(g) in milli (>= 100).
[[nodiscard]] inline bool ComputeGoodLoadFactorMilli(const EconomyV2Config& cfg,
                                                     const EconomyV2GoodDef& g,
                                                     TransportMode mode,
                                                     int64_t& outFactorMilli) noexcept {
  const size_t mi = ModeIndex(mode);
  int64_t wFactor = 0;
  int64_t vFactor = 0;
  if (!econ_v2_detail::WideMulDivCeilI64(g.weightMilli, kQuantityScale, cfg.stdWeightMilli[mi], wFactor)) {
    return false;
  }
  if (!econ_v2_detail::WideMulDivCeilI64(g.volumeMilli, kQuantityScale, cfg.stdVolumeMilli[mi], vFactor)) {
    return false;
  }
  outFactorMilli = (std::max)({int64_t{100}, wFactor, vFactor});
  return true;
}

// Compute mode unit distance rate (fixed per distRefMilli) with dynamic road premium floor.
[[nodiscard]] inline bool ComputeEdgeUnitRateFixed(const EconomyV2Config& cfg,
                                                   TransportMode mode,
                                                   int64_t avgLocalTransPriceFixed,
                                                   int64_t avgSeaAccessFixed,
                                                   int64_t avgMerchantMarineFixed,
                                                   int64_t& outUnitRateFixed) noexcept {
  // Reference rail rate driven by local transportation price * cTransFixed / kFixedScale.
  int64_t railRef = 0;
  if (!econ_v2_detail::WideMulDivRoundI64((std::max)(int64_t{1}, avgLocalTransPriceFixed),
                                          cfg.cTransFixed, kFixedScale, railRef)) {
    return false;
  }
  railRef = (std::max)(cfg.railBaseRateFixed, railRef);

  // Dynamic road floor prevents railway death spiral when rail transportation spikes +75%.
  int64_t roadDynFloor = 0;
  if (!econ_v2_detail::WideMulDivRoundI64(cfg.roadPremiumRatioFixed, railRef, kFixedScale, roadDynFloor)) {
    return false;
  }
  const int64_t roadRate = (std::max)(cfg.roadBaseRateFixed, roadDynFloor);

  switch (mode) {
    case TransportMode::Rail:
      outUnitRateFixed = railRef;
      return true;
    case TransportMode::Road:
      outUnitRateFixed = roadRate;
      return true;
    case TransportMode::River:
      outUnitRateFixed = cfg.riverBaseRateFixed;
      return true;
    case TransportMode::VerifiedCoastal: {
      // Scale coastal rate modestly up if sea access or merchant marine is strained.
      const int64_t clampedSea = std::clamp(avgSeaAccessFixed, int64_t{10000}, kFixedScale);
      const int64_t clampedMm = std::clamp(avgMerchantMarineFixed, int64_t{25000}, int64_t{200000});
      int64_t tmp = 0;
      if (!econ_v2_detail::WideMulDivRoundI64(cfg.seaBaseRateFixed, kFixedScale, clampedSea, tmp)) {
        return false;
      }
      if (!econ_v2_detail::WideMulDivRoundI64(tmp, kFixedScale, clampedMm, outUnitRateFixed)) {
        return false;
      }
      outUnitRateFixed = (std::max)(int64_t{1}, outUnitRateFixed);
      return true;
    }
    case TransportMode::EmergencyCart: {
      int64_t fromRail = 0;
      int64_t fromRoad = 0;
      if (!econ_v2_detail::WideMulDivRoundI64(cfg.emergencyCartRailMultFixed, cfg.railBaseRateFixed,
                                              kFixedScale, fromRail)) {
        return false;
      }
      if (!econ_v2_detail::WideMulDivRoundI64(cfg.emergencyCartRoadMultFixed, roadRate,
                                              kFixedScale, fromRoad)) {
        return false;
      }
      outUnitRateFixed = (std::max)(fromRail, fromRoad);
      return true;
    }
  }
  return false;
}

[[nodiscard]] inline int64_t HandlingFeeForModeFixed(const EconomyV2Config& cfg, TransportMode mode) noexcept {
  switch (mode) {
    case TransportMode::Rail: return cfg.handlingFeeRailFixed;
    case TransportMode::Road: return cfg.handlingFeeRoadFixed;
    case TransportMode::River: return cfg.handlingFeeRiverFixed;
    case TransportMode::VerifiedCoastal: return cfg.handlingFeeSeaFixed;
    case TransportMode::EmergencyCart: return cfg.handlingFeeCartFixed;
  }
  return cfg.handlingFeeRoadFixed;
}

// Compute 1.15.3 bounded 75% price curve in [0.25 * basePrice, 1.75 * basePrice] (MAPI-independent).
[[nodiscard]] inline bool ComputeBoundedOriginPriceFixed(int64_t basePriceFixed,
                                                         int64_t supplyMilli,
                                                         int64_t demandMilli,
                                                         int64_t& outPriceFixed) noexcept {
  if (basePriceFixed <= 0 || supplyMilli < 0 || demandMilli < 0) return false;
  int64_t minPrice = 0;
  int64_t maxPrice = 0;
  if (!econ_v2_detail::WideMulDivFloorI64(basePriceFixed, 25000, kFixedScale, minPrice) ||
      !econ_v2_detail::WideMulDivFloorI64(basePriceFixed, 175000, kFixedScale, maxPrice)) {
    return false;
  }
  minPrice = (std::max)(int64_t{1}, minPrice);

  if (supplyMilli == 0 && demandMilli == 0) {
    outPriceFixed = basePriceFixed;
    return true;
  }
  if (demandMilli >= supplyMilli) {
    const int64_t denom = (std::max)(int64_t{1}, supplyMilli);
    const int64_t diff = demandMilli - supplyMilli;
    int64_t ratio = 0;
    if (!econ_v2_detail::WideMulDivFloorI64(diff, kFixedScale, denom, ratio)) {
      ratio = kFixedScale;
    }
    ratio = std::clamp(ratio, int64_t{0}, kFixedScale);
    int64_t delta = 0;
    if (!econ_v2_detail::WideMulDivFloorI64(ratio, 75000, kFixedScale, delta)) return false;
    if (!econ_v2_detail::WideMulDivRoundI64(basePriceFixed, kFixedScale + delta, kFixedScale, outPriceFixed)) {
      return false;
    }
  } else {
    const int64_t denom = (std::max)(int64_t{1}, demandMilli);
    const int64_t diff = supplyMilli - demandMilli;
    int64_t ratio = 0;
    if (!econ_v2_detail::WideMulDivFloorI64(diff, kFixedScale, denom, ratio)) {
      ratio = kFixedScale;
    }
    ratio = std::clamp(ratio, int64_t{0}, kFixedScale);
    int64_t delta = 0;
    if (!econ_v2_detail::WideMulDivFloorI64(ratio, 75000, kFixedScale, delta)) return false;
    if (!econ_v2_detail::WideMulDivRoundI64(basePriceFixed, kFixedScale - delta, kFixedScale, outPriceFixed)) {
      return false;
    }
  }
  outPriceFixed = std::clamp(outPriceFixed, minPrice, maxPrice);
  return true;
}

namespace detail {

struct WaterFillItem {
  size_t index = 0;
  int64_t req = 0;
  int64_t weight = 1;
  uint64_t tieOrder = 0; // canonical rank (smaller wins ties)
};

// Exact integer continuous weighted pro-rata water-filling.
// Guarantees:
//   - 0 <= alloc[i] <= req[i]
//   - sum(alloc[i]) == min(capacity, sum(req[i]))
//   - 100% permutation-invariant (ties broken by canonical tieOrder)
//   - Continuous in weight (no cliff jumps)
//   - Overflow-checked via 128-bit arithmetic.
[[nodiscard]] inline bool SolveWaterFillExact(int64_t capacity,
                                              const std::vector<WaterFillItem>& items,
                                              std::vector<int64_t>& outAlloc) noexcept {
  outAlloc.assign(items.size(), 0);
  if (capacity <= 0 || items.empty()) return true;

  int64_t totalReq = 0;
  bool sumFits = true;
  for (const auto& it : items) {
    if (it.req < 0 || it.weight <= 0) return false;
    if (sumFits) {
      if (!econ_v2_detail::CheckedAddI64(totalReq, it.req, totalReq)) {
        sumFits = false;
      }
    }
  }
  if (sumFits && totalReq <= capacity) {
    for (size_t i = 0; i < items.size(); ++i) outAlloc[i] = items[i].req;
    return true;
  }

  std::vector<uint8_t> active(items.size(), 1);
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i].req == 0) active[i] = 0;
  }
  int64_t remCap = capacity;

  for (;;) {
    econ_v2_detail::Uint128 weightSum{0, 0};
    size_t activeCount = 0;
    for (size_t i = 0; i < items.size(); ++i) {
      if (!active[i]) continue;
      weightSum = econ_v2_detail::AddU128(weightSum, econ_v2_detail::Uint128{0, static_cast<uint64_t>(items[i].weight)});
      ++activeCount;
    }
    if (activeCount == 0 || remCap <= 0) break;

    // To divide by weightSum cleanly with DivModU128ByU64, downshift weights uniformly only if weightSum.hi != 0.
    // Note: weights are <= INT64_MAX; if sum exceeds 2^64-1, scale down by a deterministic power of two.
    uint32_t shift = 0;
    while (weightSum.hi != 0 && shift < 62) {
      ++shift;
      weightSum = econ_v2_detail::Uint128{0, 0};
      for (size_t i = 0; i < items.size(); ++i) {
        if (!active[i]) continue;
        const uint64_t sw = (std::max)(uint64_t{1}, static_cast<uint64_t>(items[i].weight) >> shift);
        weightSum = econ_v2_detail::AddU128(weightSum, econ_v2_detail::Uint128{0, sw});
      }
    }
    const uint64_t denom = weightSum.lo;
    if (denom == 0) return false;

    bool lockedAny = false;
    for (size_t i = 0; i < items.size(); ++i) {
      if (!active[i]) continue;
      const uint64_t w = (shift == 0)
                             ? static_cast<uint64_t>(items[i].weight)
                             : (std::max)(uint64_t{1}, static_cast<uint64_t>(items[i].weight) >> shift);
      // Saturated iff remCap * w >= req * denom.
      const econ_v2_detail::Uint128 lhs = econ_v2_detail::MulU64ToU128(static_cast<uint64_t>(remCap), w);
      const econ_v2_detail::Uint128 rhs = econ_v2_detail::MulU64ToU128(static_cast<uint64_t>(items[i].req), denom);
      if (econ_v2_detail::CmpU128(lhs, rhs) >= 0) {
        outAlloc[i] = items[i].req;
        remCap -= items[i].req;
        active[i] = 0;
        lockedAny = true;
      }
    }
    if (lockedAny) continue;

    // No remaining item is saturated: exact proportional floor + largest-remainder distribution.
    struct RemRank {
      size_t idx = 0;
      uint64_t rem = 0;
      uint64_t tieOrder = 0;
    };
    std::vector<RemRank> ranks;
    ranks.reserve(activeCount);
    int64_t distributed = 0;
    for (size_t i = 0; i < items.size(); ++i) {
      if (!active[i]) continue;
      const uint64_t w = (shift == 0)
                             ? static_cast<uint64_t>(items[i].weight)
                             : (std::max)(uint64_t{1}, static_cast<uint64_t>(items[i].weight) >> shift);
      const econ_v2_detail::Uint128 prod = econ_v2_detail::MulU64ToU128(static_cast<uint64_t>(remCap), w);
      econ_v2_detail::Uint128 q{};
      uint64_t r = 0;
      econ_v2_detail::DivModU128ByU64(prod, denom, q, r);
      int64_t baseAlloc = 0;
      if (!econ_v2_detail::U128ToI64Checked(q, false, baseAlloc)) return false;
      baseAlloc = (std::min)(baseAlloc, items[i].req);
      outAlloc[i] = baseAlloc;
      distributed += baseAlloc;
      if (baseAlloc < items[i].req) {
        ranks.push_back(RemRank{i, r, items[i].tieOrder});
      }
    }

    int64_t leftover = remCap - distributed;
    if (leftover > 0 && !ranks.empty()) {
      std::sort(ranks.begin(), ranks.end(), [](const RemRank& a, const RemRank& b) {
        if (a.rem != b.rem) return a.rem > b.rem;
        return a.tieOrder < b.tieOrder;
      });
      for (const auto& rk : ranks) {
        if (leftover <= 0) break;
        if (outAlloc[rk.idx] < items[rk.idx].req) {
          ++outAlloc[rk.idx];
          --leftover;
        }
      }
    }
    break;
  }
  return true;
}

struct DirEdge {
  uint64_t edgeId = 0;
  uint32_t fromIdx = 0;
  uint32_t toIdx = 0;
  TransportMode mode = TransportMode::Rail;
  int64_t distanceMilli = 0;
  int64_t baseCapMilli = 0;
  uint32_t transitWeeks = 1;
  uint32_t operatorBuildingHandle = 0;
  bool operatorKnown = false;
  int64_t unitRateFixed = 0;       // fixed per distRefMilli
  int64_t handlingFeeFixed = 0;    // fixed per unit quantity
  int64_t emergencyUnitRateFixed = 0;
  int64_t emergencyHandlingFeeFixed = 0;
  bool allowEmergencyCart = false;
  uint32_t dirEdgeIdx = 0;
};

struct CandidateRoute {
  bool valid = false;
  uint32_t srcIdx = 0;
  uint32_t dstIdx = 0;
  bool usesEmergencyCart = false;
  int64_t unitFreightFixed = 0;    // fixed per 1.0 unit (1000 milli)
  int64_t originPriceFixed = 0;
  int64_t landedUnitFixed = 0;
  int64_t maxLoadFactorMilli = 1000;
  uint32_t totalTransitWeeks = 0;
  uint64_t routeHash = 0;
  std::vector<uint32_t> edgeIndices; // sequence of DirEdge indices from src -> dst
};

struct FlowIntent {
  uint32_t marketId = 0;
  uint32_t goodIdx = 0;
  uint32_t srcIdx = 0;
  uint32_t dstIdx = 0;
  uint32_t srcStateId = 0;
  uint32_t dstStateId = 0;
  bool isWarehouseIntake = false;
  bool usesEmergencyCart = false;
  int64_t reqQtyMilli = 0;
  int64_t reqCapMilli = 0;
  int64_t weight = 1;
  int64_t marginalValueFixed = 0;
  int64_t originPriceFixed = 0;
  int64_t unitFreightFixed = 0;
  int64_t maxLoadFactorMilli = 1000;
  uint32_t totalTransitWeeks = 0;
  uint64_t routeHash = 0;
  std::vector<uint32_t> edgeIndices;
  std::vector<uint32_t> visitedStates; // unique states touched (endpoints + transit)
};

// Compute exact leg fees for a lot quantity using ceil >= 1 fixed unit for every positive
// distance/rate leg to prevent split-order rounding arbitrage.
[[nodiscard]] inline bool ComputeLotFeesAndLegs(const EconomyV2Config& cfg,
                                                const std::vector<DirEdge>& edges,
                                                const std::vector<uint32_t>& stateIds,
                                                const FlowIntent& intent,
                                                int64_t qtyMilli,
                                                const std::array<int64_t, 5>& loadFactorsMilli,
                                                std::vector<EconomyV2LegReceipt>& outLegs,
                                                int64_t& outTotalFreightFixed,
                                                int64_t& outAttributedFixed,
                                                int64_t& outUnattributedFixed) noexcept {
  outLegs.clear();
  outLegs.reserve(intent.edgeIndices.size());
  outTotalFreightFixed = 0;
  outAttributedFixed = 0;
  outUnattributedFixed = 0;

  for (uint32_t eIdx : intent.edgeIndices) {
    const DirEdge& e = edges[eIdx];
    const TransportMode effMode = intent.usesEmergencyCart ? TransportMode::EmergencyCart : e.mode;
    const int64_t kLoad = loadFactorsMilli[ModeIndex(effMode)];
    const int64_t unitRate = intent.usesEmergencyCart ? e.emergencyUnitRateFixed : e.unitRateFixed;
    const int64_t handlingRate = intent.usesEmergencyCart ? e.emergencyHandlingFeeFixed : e.handlingFeeFixed;

    int64_t capUsed = 0;
    if (!econ_v2_detail::WideMulDivCeilI64(qtyMilli, kLoad, kQuantityScale, capUsed)) return false;

    // Transport fee = ceil(ceil(qty * dist / distRef) * unitRate / kQuantityScale) with floor >= 1 if positive.
    int64_t legFee = 0;
    if (qtyMilli > 0 && e.distanceMilli > 0 && unitRate > 0) {
      // Exact rational: (qtyMilli * e.distanceMilli * unitRate) / (distRefMilli * kQuantityScale).
      // Step 1: unitLegRate = ceil(unitRate * e.distanceMilli / distRefMilli)
      int64_t perUnitDistFee = 0;
      if (!econ_v2_detail::WideMulDivCeilI64(unitRate, e.distanceMilli, cfg.distRefMilli, perUnitDistFee)) {
        return false;
      }
      // Multiply by load factor (heavy goods cost proportionally more transport capacity/fee).
      int64_t perUnitWeightedFee = 0;
      if (!econ_v2_detail::WideMulDivCeilI64(perUnitDistFee, kLoad, kQuantityScale, perUnitWeightedFee)) {
        return false;
      }
      if (!econ_v2_detail::WideMulDivCeilI64(qtyMilli, perUnitWeightedFee, kQuantityScale, legFee)) {
        return false;
      }
      legFee = (std::max)(int64_t{1}, legFee);
    }

    int64_t handlingFee = 0;
    if (qtyMilli > 0 && handlingRate > 0) {
      if (!econ_v2_detail::WideMulDivCeilI64(qtyMilli, handlingRate, kQuantityScale, handlingFee)) {
        return false;
      }
      handlingFee = (std::max)(int64_t{1}, handlingFee);
    }

    int64_t legTotal = 0;
    if (!econ_v2_detail::CheckedAddI64(legFee, handlingFee, legTotal)) return false;
    if (!econ_v2_detail::CheckedAddI64(outTotalFreightFixed, legTotal, outTotalFreightFixed)) return false;

    const bool knownOp = (!intent.usesEmergencyCart) && e.operatorKnown;
    if (knownOp) {
      if (!econ_v2_detail::CheckedAddI64(outAttributedFixed, legTotal, outAttributedFixed)) return false;
    } else {
      if (!econ_v2_detail::CheckedAddI64(outUnattributedFixed, legTotal, outUnattributedFixed)) return false;
    }

    EconomyV2LegReceipt rec;
    rec.edgeId = e.edgeId;
    rec.fromStateId = stateIds[e.fromIdx];
    rec.toStateId = stateIds[e.toIdx];
    rec.mode = effMode;
    rec.distanceMilli = e.distanceMilli;
    rec.capacityUsedMilli = capUsed;
    rec.feeFixed = legFee;
    rec.handlingFeeFixed = handlingFee;
    rec.operatorBuildingHandle = knownOp ? e.operatorBuildingHandle : 0;
    rec.operatorKnown = knownOp;
    rec.simulatedOnly = !knownOp;
    outLegs.push_back(rec);
  }
  return true;
}

} // namespace detail

// ---- Main Weekly Deterministic Step Engine ----
class EconomyV2Solver {
 public:
  [[nodiscard]] static EconomyV2WeekResult StepWeek(const EconomyV2Config& cfg,
                                                    const EconomyV2WeekInput& input,
                                                    EconomyV2State& state,
                                                    const ParallelForFn& parallelFor = nullptr) {
    EconomyV2WeekResult res;
    res.weekIndex = input.weekIndex;
    if (!cfg.IsValid()) {
      res.status = EconomyV2Status::InvalidConfig;
      return res;
    }
    // Work on a transactional copy so InvalidInput / Overflow leaves caller state untouched.
    EconomyV2State workingState = state;
    EconomyV2State& stRef = workingState;

    // ---- Step 0: Canonicalize goods, states, and CSR edges (100% permutation-invariant) ----
    std::vector<EconomyV2GoodDef> goods;
    goods.reserve(input.goods.size());
    for (const auto& g : input.goods) {
      if (g.goodKey.empty() || g.basePriceFixed <= 0 || g.weightMilli <= 0 || g.volumeMilli <= 0 ||
          g.storageLossRateFixed < 0 || g.storageLossRateFixed > kFixedScale ||
          g.transitLossRateFixed < 0 || g.transitLossRateFixed > kFixedScale) {
        res.status = EconomyV2Status::InvalidInput;
        return res;
      }
      if (g.IsEligible()) goods.push_back(g);
    }
    std::sort(goods.begin(), goods.end(), [](const auto& a, const auto& b) { return a.goodKey < b.goodKey; });
    for (size_t i = 1; i < goods.size(); ++i) {
      if (goods[i].goodKey == goods[i - 1].goodKey) {
        res.status = EconomyV2Status::InvalidInput;
        return res;
      }
    }
    std::map<std::string, uint32_t> goodToIdx;
    for (size_t i = 0; i < goods.size(); ++i) {
      goodToIdx.emplace(goods[i].goodKey, static_cast<uint32_t>(i));
    }

    std::vector<EconomyV2StateInput> states = input.states;
    std::sort(states.begin(), states.end(), [](const auto& a, const auto& b) {
      if (a.marketId != b.marketId) return a.marketId < b.marketId;
      return a.stateId < b.stateId;
    });
    std::map<uint32_t, uint32_t> stateToIdx;
    std::vector<uint32_t> stateIds(states.size(), 0);
    for (size_t i = 0; i < states.size(); ++i) {
      if (states[i].stateId == 0 || states[i].localTransPriceFixed <= 0 || states[i].merchantMarineFactorFixed < 0 ||
          states[i].vanillaOutputCapFixed < 0 || states[i].vanillaOutputCapFixed > kFixedScale) {
        res.status = EconomyV2Status::InvalidInput;
        return res;
      }
      if (states[i].seaAccessFixed.has_value() &&
          (*states[i].seaAccessFixed < 0 || *states[i].seaAccessFixed > kFixedScale)) {
        res.status = EconomyV2Status::InvalidInput;
        return res;
      }
      if (!stateToIdx.emplace(states[i].stateId, static_cast<uint32_t>(i)).second) {
        res.status = EconomyV2Status::InvalidInput;
        return res;
      }
      stateIds[i] = states[i].stateId;
    }

    const size_t S = states.size();
    const size_t G = goods.size();
    const size_t SG = S * G;
    auto sgIdx = [G](size_t s, size_t g) noexcept -> size_t { return s * G + g; };

    // Precompute load factors k_m(g) and minimum load factor per good.
    std::vector<std::array<int64_t, 5>> loadFactors(G);
    std::vector<int64_t> minGoodLoadFactor(G, 1000);
    for (size_t g = 0; g < G; ++g) {
      int64_t minK = (std::numeric_limits<int64_t>::max)();
      for (size_t m = 0; m < 5; ++m) {
        int64_t kf = 0;
        if (!ComputeGoodLoadFactorMilli(cfg, goods[g], static_cast<TransportMode>(m), kf)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
        loadFactors[g][m] = kf;
        if (m < 4 && kf < minK) minK = kf;
      }
      minGoodLoadFactor[g] = (minK == (std::numeric_limits<int64_t>::max)()) ? 1000 : minK;
    }

    // Build canonical directed CSR edge list.
    std::vector<detail::DirEdge> dirEdges;
    dirEdges.reserve(input.edges.size() * 2);
    for (const auto& e : input.edges) {
      if (e.blocked) continue;
      if (e.distanceMilli < 0 || e.capacityMilli < 0) {
        res.status = EconomyV2Status::InvalidInput;
        return res;
      }
      auto itU = stateToIdx.find(e.fromStateId);
      auto itV = stateToIdx.find(e.toStateId);
      if (itU == stateToIdx.end() || itV == stateToIdx.end()) continue;
      const uint32_t u = itU->second;
      const uint32_t v = itV->second;
      if (u == v || states[u].marketId != states[v].marketId) continue;

      auto addHalf = [&](uint32_t fromI, uint32_t toI) -> bool {
        detail::DirEdge de;
        de.edgeId = e.edgeId;
        de.fromIdx = fromI;
        de.toIdx = toI;
        de.mode = e.mode;
        de.distanceMilli = e.distanceMilli;
        de.baseCapMilli = e.capacityMilli;
        de.transitWeeks = e.transitWeeks;
        de.operatorBuildingHandle = e.operatorBuildingHandle;
        if (e.mode == TransportMode::Rail) {
          de.operatorKnown = (e.operatorBuildingHandle != 0 || states[fromI].railOperatorBuildingHandle != 0 ||
                              states[toI].railOperatorBuildingHandle != 0);
          if (de.operatorBuildingHandle == 0) {
            de.operatorBuildingHandle = states[fromI].railOperatorBuildingHandle != 0
                                            ? states[fromI].railOperatorBuildingHandle
                                            : states[toI].railOperatorBuildingHandle;
          }
        } else if (e.mode == TransportMode::VerifiedCoastal) {
          de.operatorKnown = (e.operatorBuildingHandle != 0 || states[fromI].portOperatorBuildingHandle != 0 ||
                              states[toI].portOperatorBuildingHandle != 0);
          if (de.operatorBuildingHandle == 0) {
            de.operatorBuildingHandle = states[fromI].portOperatorBuildingHandle != 0
                                            ? states[fromI].portOperatorBuildingHandle
                                            : states[toI].portOperatorBuildingHandle;
          }
        } else {
          de.operatorKnown = false;
        }

        int64_t transSum = 0;
        if (!econ_v2_detail::CheckedAddI64(states[fromI].localTransPriceFixed,
                                           states[toI].localTransPriceFixed, transSum)) {
          return false;
        }
        const int64_t avgTrans = transSum / 2;
        const int64_t seaFrom = states[fromI].seaAccessFixed.value_or(0);
        const int64_t seaTo = states[toI].seaAccessFixed.value_or(0);
        const int64_t avgSea = (seaFrom + seaTo) / 2;
        int64_t mmSum = 0;
        if (!econ_v2_detail::CheckedAddI64(states[fromI].merchantMarineFactorFixed,
                                           states[toI].merchantMarineFactorFixed, mmSum)) {
          return false;
        }
        const int64_t avgMm = mmSum / 2;
        if (!ComputeEdgeUnitRateFixed(cfg, e.mode, avgTrans, avgSea, avgMm, de.unitRateFixed)) return false;
        de.handlingFeeFixed = HandlingFeeForModeFixed(cfg, e.mode);
        if (!ComputeEdgeUnitRateFixed(cfg, TransportMode::EmergencyCart, avgTrans, avgSea, avgMm,
                                      de.emergencyUnitRateFixed)) {
          return false;
        }
        de.emergencyHandlingFeeFixed = HandlingFeeForModeFixed(cfg, TransportMode::EmergencyCart);
        de.allowEmergencyCart = (e.mode == TransportMode::Road || e.mode == TransportMode::Rail ||
                                 e.mode == TransportMode::EmergencyCart);
        dirEdges.push_back(de);
        return true;
      };

      if (!addHalf(u, v)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
      if (e.bidirectional) {
        if (!addHalf(v, u)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
      }
    }

    std::sort(dirEdges.begin(), dirEdges.end(), [&](const detail::DirEdge& a, const detail::DirEdge& b) {
      if (a.fromIdx != b.fromIdx) return a.fromIdx < b.fromIdx;
      if (a.toIdx != b.toIdx) return a.toIdx < b.toIdx;
      if (a.mode != b.mode) return static_cast<uint8_t>(a.mode) < static_cast<uint8_t>(b.mode);
      return a.edgeId < b.edgeId;
    });
    for (size_t i = 0; i < dirEdges.size(); ++i) {
      dirEdges[i].dirEdgeIdx = static_cast<uint32_t>(i);
    }

    std::vector<uint32_t> csrHead(S + 1, 0);
    for (const auto& de : dirEdges) ++csrHead[de.fromIdx + 1];
    for (size_t s = 0; s < S; ++s) csrHead[s + 1] += csrHead[s];

    // ---- Step 1: Advance existing in-transit lots (single source of truth) ----
    // Measure opening in-transit totals for strict conservation verification.
    int64_t openingEconInTransitTotal = 0;
    std::map<StateGoodKey, int64_t> openingWhInTransitByKey;
    for (const auto& lot : stRef.inTransitLots) {
      if (lot.remainingQuantityMilli < 0) {
        res.status = EconomyV2Status::InvalidInput;
        return res;
      }
      if (!econ_v2_detail::CheckedAddI64(openingEconInTransitTotal, lot.remainingQuantityMilli,
                                         openingEconInTransitTotal)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
      if (lot.isWarehouseIntake) {
        auto& slot = openingWhInTransitByKey[StateGoodKey{lot.dstStateId, lot.goodKey}];
        if (!econ_v2_detail::CheckedAddI64(slot, lot.remainingQuantityMilli, slot)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
      }
    }

    std::vector<int64_t> arrivedDomesticOpMilli(SG, 0);
    std::vector<int64_t> whCrossArrivedMilli(SG, 0);
    std::vector<int64_t> whCrossShippedMilli(SG, 0);
    std::vector<int64_t> whCrossTransitLossMilli(SG, 0);
    std::vector<econ_v2_detail::Uint128> whIntakeCostNum(SG, econ_v2_detail::Uint128{0, 0});
    std::vector<int64_t> whIntakeCostDenMilli(SG, 0);

    // Sort in-transit lots canonically before advancing.
    std::sort(stRef.inTransitLots.begin(), stRef.inTransitLots.end(),
              [](const EconomyV2InTransitLot& a, const EconomyV2InTransitLot& b) {
                if (a.arrivalWeek != b.arrivalWeek) return a.arrivalWeek < b.arrivalWeek;
                if (a.marketId != b.marketId) return a.marketId < b.marketId;
                if (a.goodKey != b.goodKey) return a.goodKey < b.goodKey;
                if (a.srcStateId != b.srcStateId) return a.srcStateId < b.srcStateId;
                if (a.dstStateId != b.dstStateId) return a.dstStateId < b.dstStateId;
                return a.lotId < b.lotId;
              });

    std::vector<EconomyV2InTransitLot> nextInTransit;
    nextInTransit.reserve(stRef.inTransitLots.size());
    for (auto lot : stRef.inTransitLots) {
      auto itG = goodToIdx.find(lot.goodKey);
      auto itDst = stateToIdx.find(lot.dstStateId);
      const int64_t lossRate = (itG != goodToIdx.end()) ? goods[itG->second].transitLossRateFixed : 0;
      int64_t lossMilli = 0;
      if (lossRate > 0 && lot.remainingQuantityMilli > 0) {
        if (!econ_v2_detail::WideMulDivFloorI64(lot.remainingQuantityMilli, lossRate, kFixedScale, lossMilli)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
        lossMilli = std::clamp(lossMilli, int64_t{0}, lot.remainingQuantityMilli);
      }
      lot.remainingQuantityMilli -= lossMilli;
      if (!econ_v2_detail::CheckedAddI64(res.totalTransitLossMilli, lossMilli, res.totalTransitLossMilli)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
      if (lot.isWarehouseIntake && itG != goodToIdx.end() && itDst != stateToIdx.end()) {
        const size_t idx = sgIdx(itDst->second, itG->second);
        if (!econ_v2_detail::CheckedAddI64(whCrossTransitLossMilli[idx], lossMilli, whCrossTransitLossMilli[idx])) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
      }

      if (lot.arrivalWeek <= input.weekIndex) {
        if (itG != goodToIdx.end() && itDst != stateToIdx.end()) {
          const size_t idx = sgIdx(itDst->second, itG->second);
          if (lot.isWarehouseIntake) {
            if (!econ_v2_detail::CheckedAddI64(whCrossArrivedMilli[idx], lot.remainingQuantityMilli,
                                               whCrossArrivedMilli[idx])) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
            if (lot.remainingQuantityMilli > 0 && lot.landedUnitCostFixed > 0) {
              const auto term = econ_v2_detail::MulU64ToU128(static_cast<uint64_t>(lot.remainingQuantityMilli),
                                                             static_cast<uint64_t>(lot.landedUnitCostFixed));
              whIntakeCostNum[idx] = econ_v2_detail::AddU128(whIntakeCostNum[idx], term);
              if (!econ_v2_detail::CheckedAddI64(whIntakeCostDenMilli[idx], lot.remainingQuantityMilli,
                                                 whIntakeCostDenMilli[idx])) {
                res.status = EconomyV2Status::Overflow;
                return res;
              }
            }
          } else {
            if (!econ_v2_detail::CheckedAddI64(arrivedDomesticOpMilli[idx], lot.remainingQuantityMilli,
                                               arrivedDomesticOpMilli[idx])) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
          }
        }
      } else {
        if (lot.remainingQuantityMilli > 0) {
          nextInTransit.push_back(std::move(lot));
        }
      }
    }

    // ---- Step 2: State capacities, C_cart_floor, Tier 0 international & unverified sea isolation ----
    std::vector<EconomyV2StateMetrics> stateMetrics(S);
    std::vector<int64_t> remTotalCap(S, 0);
    std::vector<int64_t> remSeaCap(S, 0);
    std::vector<int64_t> remCartFloorCap(S, 0);
    std::vector<int64_t> remEdgeCap(dirEdges.size(), 0);
    for (size_t e = 0; e < dirEdges.size(); ++e) remEdgeCap[e] = dirEdges[e].baseCapMilli;

    for (size_t s = 0; s < S; ++s) {
      const auto& st = states[s];
      auto& sm = stateMetrics[s];
      sm.stateId = st.stateId;
      sm.marketId = st.marketId;

      int64_t tmp1 = 0;
      int64_t nonRailNet = 0;
      if (!econ_v2_detail::CheckedSubI64(st.grossInfraMilli, st.railInfraMilli, tmp1) ||
          !econ_v2_detail::CheckedSubI64(tmp1, st.infraUsageMilli, nonRailNet)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
      nonRailNet = (std::max)(int64_t{0}, nonRailNet);
      if (!econ_v2_detail::WideMulDivFloorI64(nonRailNet, cfg.k1Fixed, kFixedScale, sm.baseCapMilli)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
      const int64_t posRailSupply = (std::max)(int64_t{0}, st.railTransSupplyMilli);
      if (!econ_v2_detail::WideMulDivFloorI64(posRailSupply, kFixedScale, cfg.cTransFixed, sm.railCapMilli)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
      if (!econ_v2_detail::CheckedAddI64(sm.baseCapMilli, sm.railCapMilli, sm.totalCapMilli)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }

      if (st.seaAccessFixed.has_value()) {
        const int64_t effSea = (*st.seaAccessFixed == 0)
                                   ? int64_t{0}
                                   : std::clamp(*st.seaAccessFixed, cfg.seaAccessMinFixed, kFixedScale);
        int64_t rawSea = 0;
        if (!econ_v2_detail::WideMulDivFloorI64(sm.totalCapMilli, effSea, kFixedScale, rawSea) ||
            !econ_v2_detail::WideMulDivFloorI64(rawSea, st.merchantMarineFactorFixed, kFixedScale, sm.seaCapMilli)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
        sm.seaCapMilli = (std::min)(sm.seaCapMilli, sm.totalCapMilli);
      } else {
        sm.seaCapMilli = 0;
      }

      // Independent high-cost emergency cart floor pool.
      int64_t cartBonus = 0;
      if (!econ_v2_detail::WideMulDivFloorI64(cfg.alphaCartFixed, (std::max)(int64_t{0}, st.grossInfraMilli),
                                              kFixedScale, cartBonus)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
      int64_t rawCart = 0;
      if (!econ_v2_detail::CheckedAddI64(cfg.cartFloorMinMilli, cartBonus, rawCart)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
      sm.cartFloorCapMilli = std::clamp(rawCart, cfg.cartFloorMinMilli, cfg.cartFloorMaxMilli);

      remTotalCap[s] = sm.totalCapMilli;
      remSeaCap[s] = sm.seaCapMilli;
      remCartFloorCap[s] = sm.cartFloorCapMilli;
    }

    // Aggregate unverified sea estimates into isolated simulatedOnly bucket (0 fees, 0 cap, 0 dynamic C).
    for (const auto& uv : input.unverifiedSeaFlows) {
      if (uv.estimatedQuantityMilli < 0) {
        res.status = EconomyV2Status::InvalidInput;
        return res;
      }
      if (!econ_v2_detail::CheckedAddI64(res.unverifiedSeaEstimatedMilli, uv.estimatedQuantityMilli,
                                         res.unverifiedSeaEstimatedMilli)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
    }

    // Aggregate per-(state, good) flows and budgets.
    std::vector<int64_t> producedMilli(SG, 0);
    std::vector<int64_t> desiredDemandMilli(SG, 0);
    std::vector<std::optional<int64_t>> remBuyerBudget(SG);
    std::vector<std::optional<int64_t>> remSellerBudget(SG);
    std::vector<std::optional<int64_t>> explicitWMax(SG);

    for (const auto& f : input.flows) {
      if (f.producedMilli < 0 || f.desiredDemandMilli < 0) {
        res.status = EconomyV2Status::InvalidInput;
        return res;
      }
      if ((f.buyerBudgetFixed.has_value() && *f.buyerBudgetFixed < 0) ||
          (f.sellerBudgetFixed.has_value() && *f.sellerBudgetFixed < 0) ||
          (f.maxBuyerLandedPerUnitFixed.has_value() && *f.maxBuyerLandedPerUnitFixed < 0)) {
        res.status = EconomyV2Status::InvalidInput;
        return res;
      }
      auto itS = stateToIdx.find(f.stateId);
      auto itG = goodToIdx.find(f.goodKey);
      if (itS == stateToIdx.end() || itG == goodToIdx.end()) continue;
      const size_t idx = sgIdx(itS->second, itG->second);
      if (!econ_v2_detail::CheckedAddI64(producedMilli[idx], f.producedMilli, producedMilli[idx]) ||
          !econ_v2_detail::CheckedAddI64(desiredDemandMilli[idx], f.desiredDemandMilli, desiredDemandMilli[idx])) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
      if (f.buyerBudgetFixed.has_value()) {
        if (!remBuyerBudget[idx].has_value()) {
          remBuyerBudget[idx] = *f.buyerBudgetFixed;
        } else {
          int64_t sum = 0;
          if (!econ_v2_detail::CheckedAddI64(*remBuyerBudget[idx], *f.buyerBudgetFixed, sum)) {
            res.status = EconomyV2Status::Overflow;
            return res;
          }
          remBuyerBudget[idx] = sum;
        }
      }
      if (f.sellerBudgetFixed.has_value()) {
        if (!remSellerBudget[idx].has_value()) {
          remSellerBudget[idx] = *f.sellerBudgetFixed;
        } else {
          int64_t sum = 0;
          if (!econ_v2_detail::CheckedAddI64(*remSellerBudget[idx], *f.sellerBudgetFixed, sum)) {
            res.status = EconomyV2Status::Overflow;
            return res;
          }
          remSellerBudget[idx] = sum;
        }
      }
      if (f.maxBuyerLandedPerUnitFixed.has_value()) {
        if (!explicitWMax[idx].has_value()) {
          explicitWMax[idx] = *f.maxBuyerLandedPerUnitFixed;
        } else {
          explicitWMax[idx] = (std::min)(*explicitWMax[idx], *f.maxBuyerLandedPerUnitFixed);
        }
      }
    }

    for (size_t idx = 0; idx < SG; ++idx) {
      if (!econ_v2_detail::CheckedAddI64(res.totalProducedMilli, producedMilli[idx], res.totalProducedMilli)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
    }

    // Tier 0: Process international pairs (1e5 precision with exact [0, 99] cross-week remainder).
    std::vector<EconomyV2IntlPair1e5> intlPairs = input.intlPairs;
    std::sort(intlPairs.begin(), intlPairs.end(), [](const auto& a, const auto& b) {
      if (a.marketId != b.marketId) return a.marketId < b.marketId;
      if (a.goodKey != b.goodKey) return a.goodKey < b.goodKey;
      if (a.srcStateId != b.srcStateId) return a.srcStateId < b.srcStateId;
      if (a.dstStateId != b.dstStateId) return a.dstStateId < b.dstStateId;
      return a.pairId < b.pairId;
    });

    std::vector<int64_t> intlInEffMilli(SG, 0);
    std::vector<int64_t> intlOutEffMilli(SG, 0);
    std::vector<int64_t> intlExportAvailForClamp(SG, 0);
    for (size_t idx = 0; idx < SG; ++idx) {
      if (!econ_v2_detail::CheckedAddI64(producedMilli[idx], arrivedDomesticOpMilli[idx],
                                         intlExportAvailForClamp[idx])) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
    }
    std::map<MarketGoodKey, bool> marketGoodMixedIntl;

    for (const auto& ip : intlPairs) {
      if (ip.amountFixed1e5 < 0) {
        res.status = EconomyV2Status::InvalidInput;
        return res;
      }
      auto itG = goodToIdx.find(ip.goodKey);
      if (itG == goodToIdx.end()) continue;
      const uint32_t gIdx = itG->second;
      const int64_t seaK = loadFactors[gIdx][ModeIndex(TransportMode::VerifiedCoastal)];

      // Export from domestic state (srcStateId != 0).
      if (ip.srcStateId != 0) {
        auto itS = stateToIdx.find(ip.srcStateId);
        if (itS != stateToIdx.end()) {
          const uint32_t sIdx = itS->second;
          const size_t idx = sgIdx(sIdx, gIdx);
          auto& remEntry = stRef.pairRemainders[StateGoodKey{ip.srcStateId, ip.goodKey}];
          int64_t total1e5 = 0;
          if (!econ_v2_detail::CheckedAddI64(remEntry.exportRem1e5, ip.amountFixed1e5, total1e5)) {
            res.status = EconomyV2Status::Overflow;
            return res;
          }
          const int64_t wantMilli = total1e5 / kIntl1e5ToMilliRatio;
          remEntry.exportRem1e5 = total1e5 % kIntl1e5ToMilliRatio;

          // Clamp export to remaining physical local production + arrived domestic supply.
          const int64_t maxExportable = intlExportAvailForClamp[idx];
          // Also bound by port/state capacity if usesSeaPort.
          int64_t capBoundMilli = wantMilli;
          if (ip.usesSeaPort) {
            const int64_t availSea = (std::min)(remSeaCap[sIdx], remTotalCap[sIdx]);
            if (!econ_v2_detail::WideMulDivFloorI64(availSea, kQuantityScale, seaK, capBoundMilli)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
          } else {
            if (!econ_v2_detail::WideMulDivFloorI64(remTotalCap[sIdx], kQuantityScale, seaK, capBoundMilli)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
          }
          const int64_t effExp = (std::min)({wantMilli, maxExportable, capBoundMilli});
          if (effExp > 0) {
            intlExportAvailForClamp[idx] -= effExp;
            if (!econ_v2_detail::CheckedAddI64(intlOutEffMilli[idx], effExp, intlOutEffMilli[idx]) ||
                !econ_v2_detail::CheckedAddI64(res.totalIntlOutEffMilli, effExp, res.totalIntlOutEffMilli)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
            int64_t capUsed = 0;
            if (!econ_v2_detail::WideMulDivCeilI64(effExp, seaK, kQuantityScale, capUsed)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
            const int64_t dedTotal = (std::min)(remTotalCap[sIdx], capUsed);
            remTotalCap[sIdx] -= dedTotal;
            stateMetrics[sIdx].intlCapUsedMilli += dedTotal;
            if (ip.usesSeaPort) {
              remSeaCap[sIdx] -= (std::min)(remSeaCap[sIdx], capUsed);
            }
            marketGoodMixedIntl[MarketGoodKey{states[sIdx].marketId, ip.goodKey}] = true;
          }
        }
      }

      // Import into domestic state (dstStateId != 0).
      if (ip.dstStateId != 0) {
        auto itD = stateToIdx.find(ip.dstStateId);
        if (itD != stateToIdx.end()) {
          const uint32_t dIdx = itD->second;
          const size_t idx = sgIdx(dIdx, gIdx);
          auto& remEntry = stRef.pairRemainders[StateGoodKey{ip.dstStateId, ip.goodKey}];
          int64_t total1e5 = 0;
          if (!econ_v2_detail::CheckedAddI64(remEntry.importRem1e5, ip.amountFixed1e5, total1e5)) {
            res.status = EconomyV2Status::Overflow;
            return res;
          }
          const int64_t wantMilli = total1e5 / kIntl1e5ToMilliRatio;
          remEntry.importRem1e5 = total1e5 % kIntl1e5ToMilliRatio;

          int64_t capBoundMilli = wantMilli;
          if (ip.usesSeaPort) {
            const int64_t availSea = (std::min)(remSeaCap[dIdx], remTotalCap[dIdx]);
            if (!econ_v2_detail::WideMulDivFloorI64(availSea, kQuantityScale, seaK, capBoundMilli)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
          } else {
            if (!econ_v2_detail::WideMulDivFloorI64(remTotalCap[dIdx], kQuantityScale, seaK, capBoundMilli)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
          }
          const int64_t effImp = (std::min)(wantMilli, capBoundMilli);
          if (effImp > 0) {
            if (!econ_v2_detail::CheckedAddI64(intlInEffMilli[idx], effImp, intlInEffMilli[idx]) ||
                !econ_v2_detail::CheckedAddI64(res.totalIntlInEffMilli, effImp, res.totalIntlInEffMilli)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
            int64_t capUsed = 0;
            if (!econ_v2_detail::WideMulDivCeilI64(effImp, seaK, kQuantityScale, capUsed)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
            const int64_t dedTotal = (std::min)(remTotalCap[dIdx], capUsed);
            remTotalCap[dIdx] -= dedTotal;
            stateMetrics[dIdx].intlCapUsedMilli += dedTotal;
            if (ip.usesSeaPort) {
              remSeaCap[dIdx] -= (std::min)(remSeaCap[dIdx], capUsed);
            }
            marketGoodMixedIntl[MarketGoodKey{states[dIdx].marketId, ip.goodKey}] = true;
          }
        }
      }
    }

    // ---- Step 3: Local self-supply + Mode B warehouse local release & export/intake prep ----
    std::vector<std::optional<WarehouseWeekIntent>> whIntents(SG);
    for (const auto& wi : input.warehouseIntents) {
      if (wi.availStockAfterDecayMilli < 0 || wi.decayMilli < 0 ||
          wi.maxLocalReleaseMilli < 0 || wi.maxExportReleaseMilli < 0 ||
          wi.maxLocalSurplusIntakeMilli < 0 || wi.maxCrossStateIntakeMilli < 0 ||
          wi.maxIntakeLandedPriceFixed < 0 || wi.minReleasePriceFixed < 0 ||
          wi.intakeBudgetFixed < 0) {
        res.status = EconomyV2Status::InvalidInput;
        return res;
      }
      auto itS = stateToIdx.find(wi.stateId);
      auto itG = goodToIdx.find(wi.goodKey);
      if (itS == stateToIdx.end() || itG == goodToIdx.end()) continue;
      const size_t idx = sgIdx(itS->second, itG->second);
      if (whIntents[idx].has_value()) {
        res.status = EconomyV2Status::InvalidInput;
        return res;
      }
      whIntents[idx] = wi;
    }

    std::vector<int64_t> actualUsedMilli(SG, 0);
    std::vector<int64_t> remDeficitMilli(SG, 0);
    std::vector<int64_t> remOpSurplusMilli(SG, 0);
    std::vector<int64_t> remWhExportAvailMilli(SG, 0);
    std::vector<int64_t> whActualLocalReleaseMilli(SG, 0);
    std::vector<int64_t> whActualExportReleaseMilli(SG, 0);
    std::vector<int64_t> whActualLocalSurplusIntakeMilli(SG, 0);
    std::vector<int64_t> remWhCrossIntakeMilli(SG, 0);
    std::vector<int64_t> remWhIntakeBudgetFixed(SG, 0);
    std::vector<int64_t> initialCrossStateOpDemandMilli(SG, 0);

    for (size_t s = 0; s < S; ++s) {
      for (size_t g = 0; g < G; ++g) {
        const size_t idx = sgIdx(s, g);
        int64_t supplyPool = 0;
        if (!econ_v2_detail::CheckedAddI64(producedMilli[idx], arrivedDomesticOpMilli[idx], supplyPool) ||
            !econ_v2_detail::CheckedAddI64(supplyPool, intlInEffMilli[idx], supplyPool) ||
            !econ_v2_detail::CheckedSubI64(supplyPool, intlOutEffMilli[idx], supplyPool)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
        if (supplyPool < 0) {
          res.status = EconomyV2Status::InvalidInput;
          return res;
        }

        const int64_t localSat = (std::min)(supplyPool, desiredDemandMilli[idx]);
        actualUsedMilli[idx] = localSat;
        int64_t deficit = desiredDemandMilli[idx] - localSat;
        const int64_t surplus = supplyPool - localSat;

        // Mode B warehouse local release: 0 freight, 0 cash payment, 0 inter-state capacity.
        int64_t whAvail = 0;
        if (whIntents[idx].has_value()) {
          const auto& wi = *whIntents[idx];
          whAvail = wi.availStockAfterDecayMilli;
          if (deficit > 0 && wi.maxLocalReleaseMilli > 0 && whAvail > 0) {
            const int64_t localRel = (std::min)({deficit, wi.maxLocalReleaseMilli, whAvail});
            whActualLocalReleaseMilli[idx] = localRel;
            actualUsedMilli[idx] += localRel;
            deficit -= localRel;
            whAvail -= localRel;
          }
          remWhExportAvailMilli[idx] = (std::min)(wi.maxExportReleaseMilli, whAvail);
          remWhCrossIntakeMilli[idx] = wi.maxCrossStateIntakeMilli;
          remWhIntakeBudgetFixed[idx] = wi.intakeBudgetFixed;
        }

        remDeficitMilli[idx] = deficit;
        initialCrossStateOpDemandMilli[idx] = deficit;
        remOpSurplusMilli[idx] = surplus;
      }
    }

    // ---- Step 4: Multi-good shared Cap_outbound_reachable(s, g) & triple-damped origin pricing ----
    // Precompute market total demand & supply per good for raw external demand.
    std::map<MarketGoodKey, int64_t> marketTotalDeficit;
    std::map<MarketGoodKey, int64_t> marketTotalSupply;
    for (size_t s = 0; s < S; ++s) {
      for (size_t g = 0; g < G; ++g) {
        const size_t idx = sgIdx(s, g);
        const MarketGoodKey mk{states[s].marketId, goods[g].goodKey};
        auto& md = marketTotalDeficit[mk];
        if (!econ_v2_detail::CheckedAddI64(md, remDeficitMilli[idx], md)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
        int64_t sTot = 0;
        if (!econ_v2_detail::CheckedAddI64(remOpSurplusMilli[idx], remWhExportAvailMilli[idx], sTot)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
        auto& ms = marketTotalSupply[mk];
        if (!econ_v2_detail::CheckedAddI64(ms, sTot, ms)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
      }
    }

    std::vector<int64_t> capOutboundReachableMilli(SG, 0);
    std::vector<int64_t> originPriceFixed(SG, 0);

    for (size_t s = 0; s < S; ++s) {
      int64_t outEdgeCapSum = 0;
      for (uint32_t ei = csrHead[s]; ei < csrHead[s + 1]; ++ei) {
        if (dirEdges[ei].mode == TransportMode::VerifiedCoastal) {
          // Coastal edge cannot carry flow if port sea cap is 0.
          if (remSeaCap[s] <= 0 || remSeaCap[dirEdges[ei].toIdx] <= 0) continue;
        }
        if (!econ_v2_detail::CheckedAddI64(outEdgeCapSum, remEdgeCap[ei], outEdgeCapSum)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
      }
      int64_t stateAvailCap = 0;
      if (!econ_v2_detail::CheckedAddI64(remTotalCap[s], remCartFloorCap[s], stateAvailCap)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
      const int64_t outPool = (std::min)((std::max)(int64_t{0}, stateAvailCap), outEdgeCapSum);
      stateMetrics[s].outPoolCapMilli = outPool;

      std::vector<int64_t> dExtRaw(G, 0);
      std::vector<int64_t> reqCap(G, 0);
      int64_t reqSum = 0;
      bool reqSumOverflow = false;
      for (size_t g = 0; g < G; ++g) {
        const size_t idx = sgIdx(s, g);
        const int64_t availOut = remOpSurplusMilli[idx] + remWhExportAvailMilli[idx];
        if (availOut <= 0) continue;
        const MarketGoodKey mk{states[s].marketId, goods[g].goodKey};
        const int64_t otherDeficit = (std::max)(int64_t{0}, marketTotalDeficit[mk] - remDeficitMilli[idx]);
        dExtRaw[g] = otherDeficit;
        if (otherDeficit > 0) {
          if (!econ_v2_detail::WideMulDivCeilI64(otherDeficit, minGoodLoadFactor[g], kQuantityScale, reqCap[g])) {
            res.status = EconomyV2Status::Overflow;
            return res;
          }
          if (!reqSumOverflow) {
            if (!econ_v2_detail::CheckedAddI64(reqSum, reqCap[g], reqSum)) reqSumOverflow = true;
          }
        }
      }

      // Proportional split of C_out_pool(s) across goods so sum(floor(Cap_out * k_min / 1000)) <= C_out_pool(s).
      for (size_t g = 0; g < G; ++g) {
        const size_t idx = sgIdx(s, g);
        int64_t capOutCap = 0;
        if (reqCap[g] > 0 && outPool > 0) {
          if (!reqSumOverflow && reqSum <= outPool) {
            capOutCap = reqCap[g];
          } else {
            // If reqSum overflowed 64-bit, fall back to exact 128-bit weight sum via SolveWaterFillExact.
            if (!reqSumOverflow) {
              if (!econ_v2_detail::WideMulDivFloorI64(reqCap[g], outPool, reqSum, capOutCap)) {
                res.status = EconomyV2Status::Overflow;
                return res;
              }
            }
          }
        }
        if (reqSumOverflow && outPool > 0) {
          // Handled uniformly below if triggered.
        } else if (capOutCap > 0) {
          if (!econ_v2_detail::WideMulDivFloorI64(capOutCap, kQuantityScale, minGoodLoadFactor[g],
                                                  capOutboundReachableMilli[idx])) {
            res.status = EconomyV2Status::Overflow;
            return res;
          }
        }
      }
      if (reqSumOverflow && outPool > 0) {
        std::vector<detail::WaterFillItem> items;
        items.reserve(G);
        for (size_t g = 0; g < G; ++g) {
          if (reqCap[g] > 0) items.push_back(detail::WaterFillItem{g, reqCap[g], reqCap[g], static_cast<uint64_t>(g)});
        }
        std::vector<int64_t> allocCaps;
        if (!detail::SolveWaterFillExact(outPool, items, allocCaps)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
        for (size_t k = 0; k < items.size(); ++k) {
          const size_t g = items[k].index;
          if (!econ_v2_detail::WideMulDivFloorI64(allocCaps[k], kQuantityScale, minGoodLoadFactor[g],
                                                  capOutboundReachableMilli[sgIdx(s, g)])) {
            res.status = EconomyV2Status::Overflow;
            return res;
          }
        }
      }

      // Compute triple-damped origin price for each (s, g).
      for (size_t g = 0; g < G; ++g) {
        const size_t idx = sgIdx(s, g);
        const StateGoodKey sgKey{states[s].stateId, goods[g].goodKey};

        // 1) EMA smoothing on external sales intent.
        int64_t smoothedExt = dExtRaw[g];
        auto itEma = stRef.originExternalDemandEmaMilli.find(sgKey);
        if (itEma != stRef.originExternalDemandEmaMilli.end()) {
          int64_t p1 = 0;
          int64_t p2 = 0;
          if (!econ_v2_detail::WideMulDivRoundI64(itEma->second, kFixedScale - cfg.originDemandEmaFixed,
                                                  kFixedScale, p1) ||
              !econ_v2_detail::WideMulDivRoundI64(dExtRaw[g], cfg.originDemandEmaFixed, kFixedScale, p2) ||
              !econ_v2_detail::CheckedAddI64(p1, p2, smoothedExt)) {
            res.status = EconomyV2Status::Overflow;
            return res;
          }
        }
        const int64_t effExt = (std::min)(smoothedExt, capOutboundReachableMilli[idx]);
        stRef.originExternalDemandEmaMilli[sgKey] = effExt;

        int64_t supplyForPrice = 0;
        if (!econ_v2_detail::CheckedAddI64(producedMilli[idx], arrivedDomesticOpMilli[idx], supplyForPrice) ||
            !econ_v2_detail::CheckedAddI64(supplyForPrice, intlInEffMilli[idx], supplyForPrice) ||
            !econ_v2_detail::CheckedAddI64(supplyForPrice, remWhExportAvailMilli[idx], supplyForPrice)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
        int64_t demandForPrice = 0;
        if (!econ_v2_detail::CheckedAddI64(desiredDemandMilli[idx], effExt, demandForPrice)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }

        int64_t targetPrice = 0;
        if (!ComputeBoundedOriginPriceFixed(goods[g].basePriceFixed, supplyForPrice, demandForPrice, targetPrice)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }

        // 2) Weekly step damping +-maxOriginPriceStepFixed * basePrice.
        int64_t finalPrice = targetPrice;
        if (cfg.enablePriceDamping && cfg.maxOriginPriceStepFixed > 0) {
          auto itPrev = stRef.lastOriginPriceFixed.find(sgKey);
          if (itPrev != stRef.lastOriginPriceFixed.end()) {
            int64_t maxStep = 0;
            if (!econ_v2_detail::WideMulDivFloorI64(goods[g].basePriceFixed, cfg.maxOriginPriceStepFixed,
                                                    kFixedScale, maxStep)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
            maxStep = (std::max)(int64_t{1}, maxStep);
            int64_t lo = 0;
            int64_t hi = 0;
            if (!econ_v2_detail::CheckedSubI64(itPrev->second, maxStep, lo) ||
                !econ_v2_detail::CheckedAddI64(itPrev->second, maxStep, hi)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
            int64_t minP = 0;
            int64_t maxP = 0;
            if (!econ_v2_detail::WideMulDivFloorI64(goods[g].basePriceFixed, 25000, kFixedScale, minP) ||
                !econ_v2_detail::WideMulDivFloorI64(goods[g].basePriceFixed, 175000, kFixedScale, maxP)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
            finalPrice = std::clamp(targetPrice, (std::max)(minP, lo), (std::min)(maxP, hi));
          }
        }
        originPriceFixed[idx] = finalPrice;
        stRef.lastOriginPriceFixed[sgKey] = finalPrice;

        // Enforce warehouse minReleasePriceFixed unless emergencyRelease is active.
        // Keep marketTotalSupply synchronized so Step 5 dynamic C buyer share excludes blocked warehouse stock.
        if (whIntents[idx].has_value()) {
          const auto& wi = *whIntents[idx];
          if (!wi.emergencyRelease && finalPrice < wi.minReleasePriceFixed) {
            const int64_t blockedExport = remWhExportAvailMilli[idx];
            if (blockedExport > 0) {
              const MarketGoodKey mk{states[s].marketId, goods[g].goodKey};
              auto itMs = marketTotalSupply.find(mk);
              if (itMs != marketTotalSupply.end()) {
                itMs->second = (std::max)(int64_t{0}, itMs->second - blockedExport);
              }
              remWhExportAvailMilli[idx] = 0;
            }
          }
        }
      }
    }

    // ---- Step 5: Dynamic C buyer freight share (strictly pre-match domestic op D, S; exclude intake & mixed intl) ----
    std::vector<uint32_t> uniqueMarkets;
    for (const auto& st : states) {
      if (uniqueMarkets.empty() || uniqueMarkets.back() != st.marketId) {
        uniqueMarkets.push_back(st.marketId);
      }
    }

    std::map<MarketGoodKey, int64_t> activeBuyerShare;
    for (uint32_t mId : uniqueMarkets) {
      for (size_t g = 0; g < G; ++g) {
        const MarketGoodKey mk{mId, goods[g].goodKey};
        const int64_t prevShare = stRef.buyerShareFixed.count(mk) ? stRef.buyerShareFixed[mk] : int64_t{50000};
        int64_t updatedShare = prevShare;
        if (cfg.enableDynamicC && !marketGoodMixedIntl[mk]) {
          const int64_t dOp = marketTotalDeficit[mk];
          const int64_t sOp = marketTotalSupply[mk];
          int64_t dsSum = 0;
          if (!econ_v2_detail::CheckedAddI64(dOp, sOp, dsSum)) {
            res.status = EconomyV2Status::Overflow;
            return res;
          }
          if (dsSum > 0) {
            int64_t rawShare = 0;
            if (!econ_v2_detail::WideMulDivRoundI64(dOp, kFixedScale, dsSum, rawShare)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
            int64_t w1 = 0;
            int64_t w2 = 0;
            if (!econ_v2_detail::WideMulDivRoundI64(prevShare, kFixedScale - cfg.dynamicCShareDampingFixed,
                                                    kFixedScale, w1) ||
                !econ_v2_detail::WideMulDivRoundI64(rawShare, cfg.dynamicCShareDampingFixed, kFixedScale, w2) ||
                !econ_v2_detail::CheckedAddI64(w1, w2, updatedShare)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
            updatedShare = std::clamp(updatedShare, int64_t{0}, kFixedScale);
          }
        }
        activeBuyerShare[mk] = updatedShare;
        stRef.buyerShareFixed[mk] = updatedShare;
      }
    }
    res.updatedBuyerShareFixed = activeBuyerShare;

    // Group states by marketId for fast slice indexing.
    struct MarketSlice {
      uint32_t marketId = 0;
      uint32_t goodIdx = 0;
      uint32_t stateBegin = 0;
      uint32_t stateEnd = 0;
    };
    std::vector<MarketSlice> slices;
    {
      size_t sStart = 0;
      while (sStart < S) {
        size_t sEnd = sStart + 1;
        while (sEnd < S && states[sEnd].marketId == states[sStart].marketId) ++sEnd;
        for (size_t g = 0; g < G; ++g) {
          slices.push_back(MarketSlice{states[sStart].marketId, static_cast<uint32_t>(g),
                                       static_cast<uint32_t>(sStart), static_cast<uint32_t>(sEnd)});
        }
        sStart = sEnd;
      }
    }

    // Tracking per-(s,g) delivered amounts and weighted buyer landed cost.
    std::vector<int64_t> deliveredViaTransportMilli(SG, 0);
    std::vector<int64_t> deliveredViaEmergencyCartMilli(SG, 0);
    std::vector<econ_v2_detail::Uint128> buyerLandedNum(SG, econ_v2_detail::Uint128{0, 0});
    std::vector<int64_t> buyerLandedDenMilli(SG, 0);

    // ---- Step 6: BSP Two-Phase Clearing (Bucket 1: Tier 1 Domestic Op, Bucket 2: Tier 2 Cross-State Intake) ----
    auto runBspBucket = [&](bool warehouseIntakeBucket, bool emergencyIntakeOnly) -> EconomyV2Status {
      // For emergency strategic intake, cap total intake draw at emergencyStrategicIntakeCapFixed of remaining supply.
      std::vector<int64_t> emergencySupplyCap(SG, 0);
      if (warehouseIntakeBucket && emergencyIntakeOnly) {
        for (size_t idx = 0; idx < SG; ++idx) {
          const int64_t avail = remOpSurplusMilli[idx];
          if (avail > 0) {
            if (!econ_v2_detail::WideMulDivFloorI64(avail, cfg.emergencyStrategicIntakeCapFixed,
                                                    kFixedScale, emergencySupplyCap[idx])) {
              return EconomyV2Status::Overflow;
            }
          }
        }
      }

      for (uint32_t round = 0; round < cfg.maxBspRounds; ++round) {
        // Frozen read-only snapshot for Phase A workers.
        const std::vector<int64_t>& viewTotalCap = remTotalCap;
        const std::vector<int64_t>& viewSeaCap = remSeaCap;
        const std::vector<int64_t>& viewCartCap = remCartFloorCap;
        const std::vector<int64_t>& viewEdgeCap = remEdgeCap;
        const std::vector<int64_t>& viewOpSurplus = remOpSurplusMilli;
        const std::vector<int64_t>& viewWhExport = remWhExportAvailMilli;
        const std::vector<int64_t>& viewDeficit = remDeficitMilli;
        const std::vector<int64_t>& viewWhIntake = remWhCrossIntakeMilli;
        const std::vector<int64_t>& viewWhBudget = remWhIntakeBudgetFixed;
        const std::vector<std::optional<int64_t>>& viewBuyerBudget = remBuyerBudget;
        const std::vector<std::optional<int64_t>>& viewSellerBudget = remSellerBudget;

        std::vector<std::vector<detail::FlowIntent>> sliceIntents(slices.size());
        std::vector<uint8_t> sliceOverflow(slices.size(), 0);

        auto runSlicePhaseA = [&](size_t sliceIdx) {
          const auto& sl = slices[sliceIdx];
          const uint32_t gIdx = sl.goodIdx;
          const auto& gDef = goods[gIdx];
          const auto& gLoad = loadFactors[gIdx];
          const uint32_t mStates = sl.stateEnd - sl.stateBegin;
          const bool perishable = (gDef.transitLossRateFixed > 0);
          const int64_t buyerShare = activeBuyerShare.at(MarketGoodKey{sl.marketId, gDef.goodKey});

          // Identify active sources and destinations in this (market, good) slice.
          std::vector<uint32_t> sources;
          std::vector<uint32_t> dests;
          for (uint32_t s = sl.stateBegin; s < sl.stateEnd; ++s) {
            const size_t idx = sgIdx(s, gIdx);
            int64_t sup = 0;
            if (warehouseIntakeBucket) {
              // Cross-state intake only draws from domestic production surplus (never warehouse-to-warehouse churn).
              sup = emergencyIntakeOnly ? emergencySupplyCap[idx] : viewOpSurplus[idx];
            } else {
              if (!econ_v2_detail::CheckedAddI64(viewOpSurplus[idx], viewWhExport[idx], sup)) {
                sliceOverflow[sliceIdx] = 1;
                return;
              }
            }
            if (sup >= cfg.minLotQuantityMilli) sources.push_back(s);

            if (warehouseIntakeBucket) {
              if (whIntents[idx].has_value() && viewWhIntake[idx] >= cfg.minLotQuantityMilli &&
                  viewWhBudget[idx] > 0) {
                const bool isEmerg = whIntents[idx]->emergencyStrategicIntake;
                if (isEmerg == emergencyIntakeOnly) dests.push_back(s);
              }
            } else {
              if (viewDeficit[idx] >= cfg.minLotQuantityMilli) dests.push_back(s);
            }
          }
          if (sources.empty() || dests.empty()) return;

          // Find best and second-best routes from all available sources to each destination.
          // Multi-label Dijkstra (up to kMaxPerishableLabels nondominated (cost, weeks) labels for perishables).
          auto findRoutesForMode = [&](bool emergencyCartMode,
                                       std::vector<std::vector<detail::CandidateRoute>>& routesByLocalDst) -> bool {
            struct Label {
              int64_t landedUnitFixed = 0;
              int64_t freightUnitFixed = 0;
              int64_t originPriceFixed = 0;
              int64_t maxK = 1000;
              uint32_t weeks = 0;
              uint32_t srcIdx = 0;
              uint32_t stateIdx = 0;
              uint64_t routeHash = 0;
              std::vector<uint32_t> edges;
            };
            struct PQItem {
              int64_t cost = 0;
              uint32_t weeks = 0;
              uint32_t localState = 0;
              uint32_t labelId = 0;
              bool operator>(const PQItem& o) const noexcept {
                if (cost != o.cost) return cost > o.cost;
                if (weeks != o.weeks) return weeks > o.weeks;
                if (localState != o.localState) return localState > o.localState;
                return labelId > o.labelId;
              }
            };

            const size_t maxLabels = perishable ? kMaxPerishableLabels : size_t{2};
            std::vector<std::vector<Label>> labels(mStates);
            std::priority_queue<PQItem, std::vector<PQItem>, std::greater<PQItem>> pq;

            for (uint32_t src : sources) {
              const uint32_t ls = src - sl.stateBegin;
              if (emergencyCartMode) {
                if (viewCartCap[src] <= 0) continue;
              } else {
                if (viewTotalCap[src] <= 0) continue;
              }
              const int64_t oPrice = originPriceFixed[sgIdx(src, gIdx)];
              Label lb;
              lb.landedUnitFixed = oPrice;
              lb.freightUnitFixed = 0;
              lb.originPriceFixed = oPrice;
              lb.maxK = 100;
              lb.weeks = 0;
              lb.srcIdx = src;
              lb.stateIdx = src;
              econ_v2_detail::Fnv1a64 fh;
              fh.MixU32(states[src].stateId);
              fh.MixBool(emergencyCartMode);
              lb.routeHash = fh.h;
              const uint32_t lid = static_cast<uint32_t>(labels[ls].size());
              labels[ls].push_back(lb);
              pq.push(PQItem{lb.landedUnitFixed, lb.weeks, ls, lid});
            }

            while (!pq.empty()) {
              const PQItem top = pq.top();
              pq.pop();
              if (top.labelId >= labels[top.localState].size()) continue;
              const Label cur = labels[top.localState][top.labelId];
              const uint32_t u = cur.stateIdx;
              if (cur.edges.size() >= 12) continue; // Hop guard.

              for (uint32_t ei = csrHead[u]; ei < csrHead[u + 1]; ++ei) {
                const auto& de = dirEdges[ei];
                const uint32_t v = de.toIdx;
                if (v < sl.stateBegin || v >= sl.stateEnd) continue;
                if (v == cur.srcIdx) continue;
                if (viewEdgeCap[ei] <= 0) continue;

                // Prevent cycles along the path.
                bool visited = false;
                for (uint32_t pe : cur.edges) {
                  if (dirEdges[pe].fromIdx == v || dirEdges[pe].toIdx == v) {
                    visited = true;
                    break;
                  }
                }
                if (visited) continue;

                if (emergencyCartMode) {
                  if (!de.allowEmergencyCart) continue;
                  if (viewCartCap[v] <= 0) continue;
                } else {
                  if (de.mode == TransportMode::EmergencyCart) continue;
                  if (viewTotalCap[v] <= 0) continue;
                  if (de.mode == TransportMode::VerifiedCoastal) {
                    if (viewSeaCap[u] <= 0 || viewSeaCap[v] <= 0) continue;
                  }
                }

                const TransportMode effMode = emergencyCartMode ? TransportMode::EmergencyCart : de.mode;
                const int64_t kLoad = gLoad[ModeIndex(effMode)];
                // Verify minimum lot can fit edge/state capacity.
                int64_t minCapNeed = 0;
                if (!econ_v2_detail::WideMulDivCeilI64(cfg.minLotQuantityMilli, kLoad, kQuantityScale, minCapNeed)) {
                  return false;
                }
                if (viewEdgeCap[ei] < minCapNeed) continue;
                if (emergencyCartMode) {
                  if (viewCartCap[u] < minCapNeed || viewCartCap[v] < minCapNeed) continue;
                } else {
                  if (viewTotalCap[u] < minCapNeed || viewTotalCap[v] < minCapNeed) continue;
                  if (de.mode == TransportMode::VerifiedCoastal &&
                      (viewSeaCap[u] < minCapNeed || viewSeaCap[v] < minCapNeed)) {
                    continue;
                  }
                }

                // Compute exact per-unit freight increment for this leg.
                const int64_t uRate = emergencyCartMode ? de.emergencyUnitRateFixed : de.unitRateFixed;
                const int64_t hFee = emergencyCartMode ? de.emergencyHandlingFeeFixed : de.handlingFeeFixed;
                int64_t distFee = 0;
                int64_t weightedDistFee = 0;
                int64_t legUnitFee = 0;
                if (!econ_v2_detail::WideMulDivCeilI64(uRate, de.distanceMilli, cfg.distRefMilli, distFee) ||
                    !econ_v2_detail::WideMulDivCeilI64(distFee, kLoad, kQuantityScale, weightedDistFee) ||
                    !econ_v2_detail::CheckedAddI64(weightedDistFee, hFee, legUnitFee)) {
                  return false;
                }

                int64_t nextFreight = 0;
                int64_t nextLanded = 0;
                if (!econ_v2_detail::CheckedAddI64(cur.freightUnitFixed, legUnitFee, nextFreight) ||
                    !econ_v2_detail::CheckedAddI64(cur.originPriceFixed, nextFreight, nextLanded)) {
                  return false;
                }
                const uint32_t nextWeeks = cur.weeks + de.transitWeeks;
                const uint32_t lv = v - sl.stateBegin;

                // Dominance / pruning check:
                // For non-perishables keep up to 2 distinct routes (for second-best alternative P_alt);
                // for perishables keep up to kMaxPerishableLabels nondominated (cost, weeks) labels.
                bool dominated = false;
                if (perishable) {
                  for (const auto& ex : labels[lv]) {
                    if (ex.landedUnitFixed <= nextLanded && ex.weeks <= nextWeeks && ex.srcIdx == cur.srcIdx) {
                      dominated = true;
                      break;
                    }
                  }
                } else {
                  size_t betterCount = 0;
                  for (const auto& ex : labels[lv]) {
                    if (ex.landedUnitFixed < nextLanded ||
                        (ex.landedUnitFixed == nextLanded && ex.weeks <= nextWeeks)) {
                      ++betterCount;
                    }
                  }
                  if (betterCount >= 2) dominated = true;
                }
                if (dominated || labels[lv].size() >= maxLabels) continue;

                Label nxt;
                nxt.landedUnitFixed = nextLanded;
                nxt.freightUnitFixed = nextFreight;
                nxt.originPriceFixed = cur.originPriceFixed;
                nxt.maxK = (std::max)(cur.maxK, kLoad);
                nxt.weeks = nextWeeks;
                nxt.srcIdx = cur.srcIdx;
                nxt.stateIdx = v;
                nxt.edges = cur.edges;
                nxt.edges.push_back(ei);
                econ_v2_detail::Fnv1a64 fh;
                fh.h = cur.routeHash;
                fh.MixU64(de.edgeId);
                fh.MixU32(states[v].stateId);
                fh.MixByte(static_cast<uint8_t>(effMode));
                nxt.routeHash = fh.h;

                const uint32_t nlid = static_cast<uint32_t>(labels[lv].size());
                labels[lv].push_back(nxt);
                pq.push(PQItem{nxt.landedUnitFixed, nxt.weeks, lv, nlid});
              }
            }

            // Collect candidate routes to each destination.
            for (uint32_t dst : dests) {
              const uint32_t ld = dst - sl.stateBegin;
              for (const auto& lb : labels[ld]) {
                if (lb.edges.empty()) continue;
                detail::CandidateRoute cr;
                cr.valid = true;
                cr.srcIdx = lb.srcIdx;
                cr.dstIdx = dst;
                cr.usesEmergencyCart = emergencyCartMode;
                cr.unitFreightFixed = lb.freightUnitFixed;
                cr.originPriceFixed = lb.originPriceFixed;
                cr.landedUnitFixed = lb.landedUnitFixed;
                cr.maxLoadFactorMilli = (std::max)(int64_t{100}, lb.maxK);
                cr.totalTransitWeeks = lb.weeks;
                cr.routeHash = lb.routeHash;
                cr.edgeIndices = lb.edges;
                routesByLocalDst[ld].push_back(std::move(cr));
              }
            }
            return true;
          };

          std::vector<std::vector<detail::CandidateRoute>> normalRoutes(mStates);
          std::vector<std::vector<detail::CandidateRoute>> cartRoutes(mStates);
          if (!findRoutesForMode(false, normalRoutes)) {
            sliceOverflow[sliceIdx] = 1;
            return;
          }
          // Only explore emergency cart routes for destinations with no normal route available.
          bool anyNeedsCart = false;
          for (uint32_t dst : dests) {
            if (normalRoutes[dst - sl.stateBegin].empty()) {
              anyNeedsCart = true;
              break;
            }
          }
          if (anyNeedsCart) {
            if (!findRoutesForMode(true, cartRoutes)) {
              sliceOverflow[sliceIdx] = 1;
              return;
            }
          }

          for (uint32_t dst : dests) {
            const uint32_t ld = dst - sl.stateBegin;
            auto& cands = !normalRoutes[ld].empty() ? normalRoutes[ld] : cartRoutes[ld];
            if (cands.empty()) continue;

            // Evaluate effective landed cost accounting for perishable transit loss shrinkage.
            auto effectiveScore = [&](const detail::CandidateRoute& r) -> int64_t {
              if (!perishable || r.totalTransitWeeks == 0) return r.landedUnitFixed;
              // Effective survival rate ~= (1 - lossRate)^weeks, approximated cleanly via exact integer decay.
              int64_t survFixed = kFixedScale;
              for (uint32_t w = 0; w < r.totalTransitWeeks; ++w) {
                int64_t nextSurv = 0;
                if (!econ_v2_detail::WideMulDivFloorI64(survFixed, kFixedScale - gDef.transitLossRateFixed,
                                                        kFixedScale, nextSurv)) {
                  return (std::numeric_limits<int64_t>::max)();
                }
                survFixed = nextSurv;
              }
              if (survFixed <= 0) return (std::numeric_limits<int64_t>::max)();
              int64_t adj = 0;
              if (!econ_v2_detail::WideMulDivCeilI64(r.landedUnitFixed, kFixedScale, survFixed, adj)) {
                return (std::numeric_limits<int64_t>::max)();
              }
              return adj;
            };

            std::sort(cands.begin(), cands.end(), [&](const detail::CandidateRoute& a,
                                                      const detail::CandidateRoute& b) {
              const int64_t sa = effectiveScore(a);
              const int64_t sb = effectiveScore(b);
              if (sa != sb) return sa < sb;
              if (a.totalTransitWeeks != b.totalTransitWeeks) return a.totalTransitWeeks < b.totalTransitWeeks;
              if (states[a.srcIdx].stateId != states[b.srcIdx].stateId) {
                return states[a.srcIdx].stateId < states[b.srcIdx].stateId;
              }
              return a.routeHash < b.routeHash;
            });

            const int64_t bestScore = effectiveScore(cands[0]);
            const uint32_t bestWeeks = cands[0].totalTransitWeeks;
            std::vector<size_t> tiedBestIndices;
            std::vector<uint32_t> seenTiedSrc;
            for (size_t ci = 0; ci < cands.size(); ++ci) {
              if (effectiveScore(cands[ci]) != bestScore || cands[ci].totalTransitWeeks != bestWeeks) break;
              if (std::find(seenTiedSrc.begin(), seenTiedSrc.end(), cands[ci].srcIdx) != seenTiedSrc.end()) {
                continue;
              }
              seenTiedSrc.push_back(cands[ci].srcIdx);
              tiedBestIndices.push_back(ci);
            }

            const size_t dstSg = sgIdx(dst, gIdx);

            // Bounded maximum willingness-to-pay W_max(d, g) (zero infinite divergence).
            int64_t wMax = 0;
            if (warehouseIntakeBucket && whIntents[dstSg].has_value() &&
                whIntents[dstSg]->maxIntakeLandedPriceFixed > 0) {
              wMax = whIntents[dstSg]->maxIntakeLandedPriceFixed;
            } else if (explicitWMax[dstSg].has_value()) {
              wMax = *explicitWMax[dstSg];
            } else {
              int64_t p175 = 0;
              if (!econ_v2_detail::WideMulDivFloorI64(gDef.basePriceFixed, 175000, kFixedScale, p175) ||
                  !econ_v2_detail::WideMulDivFloorI64(StrategicTierMultiplierFixed(gDef.strategicTier), p175,
                                                      kFixedScale, wMax)) {
                sliceOverflow[sliceIdx] = 1;
                return;
              }
            }

            for (size_t bi : tiedBestIndices) {
              const detail::CandidateRoute& best = cands[bi];
              const size_t srcSg = sgIdx(best.srcIdx, gIdx);

              // Reject if best landed cost exceeds W_max.
              if (best.landedUnitFixed > wMax) continue;

              // Bounded alternative threshold price P_alt = min(W_max, P_second_best).
              int64_t pAlt = wMax;
              for (size_t ci = 0; ci < cands.size(); ++ci) {
                if (ci == bi) continue;
                if (cands[ci].routeHash != best.routeHash) {
                  pAlt = (std::min)(wMax, cands[ci].landedUnitFixed);
                  break;
                }
              }

              // Bounded marginal value per capacity unit v(r) in [0, V_cap].
              int64_t marginFixed = (std::max)(int64_t{0}, pAlt - best.landedUnitFixed);
              int64_t vFixed = 0;
              if (!econ_v2_detail::WideMulDivFloorI64(marginFixed, kQuantityScale, best.maxLoadFactorMilli, vFixed)) {
                sliceOverflow[sliceIdx] = 1;
                return;
              }
              vFixed = std::clamp(vFixed, int64_t{0}, cfg.waterFillVCapFixed);

              // Compute requested quantity capped by supply, demand, route physical capacity, and budgets.
              int64_t availSupply = 0;
              if (warehouseIntakeBucket) {
                availSupply = emergencyIntakeOnly ? emergencySupplyCap[srcSg] : viewOpSurplus[srcSg];
              } else {
                if (!econ_v2_detail::CheckedAddI64(viewOpSurplus[srcSg], viewWhExport[srcSg], availSupply)) {
                  sliceOverflow[sliceIdx] = 1;
                  return;
                }
              }
              const int64_t wantDemand = warehouseIntakeBucket ? viewWhIntake[dstSg] : viewDeficit[dstSg];
              int64_t reqQty = (std::min)(availSupply, wantDemand);

              // Physical capacity upper bound along the chosen route.
              for (uint32_t ei : best.edgeIndices) {
                const auto& de = dirEdges[ei];
                const TransportMode effMode = best.usesEmergencyCart ? TransportMode::EmergencyCart : de.mode;
                const int64_t kLoad = gLoad[ModeIndex(effMode)];
                int64_t capLim = viewEdgeCap[ei];
                if (best.usesEmergencyCart) {
                  capLim = (std::min)({capLim, viewCartCap[de.fromIdx], viewCartCap[de.toIdx]});
                } else {
                  capLim = (std::min)({capLim, viewTotalCap[de.fromIdx], viewTotalCap[de.toIdx]});
                  if (de.mode == TransportMode::VerifiedCoastal) {
                    capLim = (std::min)({capLim, viewSeaCap[de.fromIdx], viewSeaCap[de.toIdx]});
                  }
                }
                int64_t qtyLim = 0;
                if (!econ_v2_detail::WideMulDivFloorI64(capLim, kQuantityScale, kLoad, qtyLim)) {
                  sliceOverflow[sliceIdx] = 1;
                  return;
                }
                reqQty = (std::min)(reqQty, qtyLim);
              }

              // Budget upper bounds (buyer & seller).
              int64_t buyerFreightPerUnit = 0;
              if (!econ_v2_detail::WideMulDivRoundI64(best.unitFreightFixed, buyerShare, kFixedScale,
                                                      buyerFreightPerUnit)) {
                sliceOverflow[sliceIdx] = 1;
                return;
              }
              const int64_t sellerFreightPerUnit = best.unitFreightFixed - buyerFreightPerUnit;
              int64_t buyerPerUnit = 0;
              if (!econ_v2_detail::CheckedAddI64(best.originPriceFixed, buyerFreightPerUnit, buyerPerUnit)) {
                sliceOverflow[sliceIdx] = 1;
                return;
              }

              if (warehouseIntakeBucket) {
                if (buyerPerUnit > 0) {
                  int64_t qtyByBudget = 0;
                  if (!econ_v2_detail::WideMulDivFloorI64(viewWhBudget[dstSg], kQuantityScale, buyerPerUnit,
                                                          qtyByBudget)) {
                    sliceOverflow[sliceIdx] = 1;
                    return;
                  }
                  reqQty = (std::min)(reqQty, qtyByBudget);
                }
              } else if (viewBuyerBudget[dstSg].has_value() && buyerPerUnit > 0) {
                int64_t qtyByBudget = 0;
                if (!econ_v2_detail::WideMulDivFloorI64(*viewBuyerBudget[dstSg], kQuantityScale, buyerPerUnit,
                                                        qtyByBudget)) {
                  sliceOverflow[sliceIdx] = 1;
                  return;
                }
                reqQty = (std::min)(reqQty, qtyByBudget);
              }
              if (viewSellerBudget[srcSg].has_value() && sellerFreightPerUnit > 0) {
                int64_t qtyBySeller = 0;
                if (!econ_v2_detail::WideMulDivFloorI64(*viewSellerBudget[srcSg], kQuantityScale,
                                                        sellerFreightPerUnit, qtyBySeller)) {
                  sliceOverflow[sliceIdx] = 1;
                  return;
                }
                reqQty = (std::min)(reqQty, qtyBySeller);
              }

              if (reqQty < cfg.minLotQuantityMilli) continue;

              int64_t reqCap = 0;
              if (!econ_v2_detail::WideMulDivCeilI64(reqQty, best.maxLoadFactorMilli, kQuantityScale, reqCap)) {
                sliceOverflow[sliceIdx] = 1;
                return;
              }

              // Continuous Lipschitz weight w_i = reqCap * (W_base + clamp(v_i * 1e5 / V_ref, 0, W_bonus)) / 1e5.
              int64_t vBonus = 0;
              if (!econ_v2_detail::WideMulDivFloorI64(vFixed, kFixedScale, cfg.waterFillVRefFixed, vBonus)) {
                sliceOverflow[sliceIdx] = 1;
                return;
              }
              vBonus = std::clamp(vBonus, int64_t{0}, cfg.waterFillBonusWeightFixed);
              int64_t mult = 0;
              if (!econ_v2_detail::CheckedAddI64(cfg.waterFillBaseWeightFixed, vBonus, mult)) {
                sliceOverflow[sliceIdx] = 1;
                return;
              }
              int64_t weight = 0;
              if (!econ_v2_detail::WideMulDivFloorI64(reqCap, mult, kFixedScale, weight)) {
                sliceOverflow[sliceIdx] = 1;
                return;
              }
              weight = (std::max)(int64_t{1}, weight);

              detail::FlowIntent intent;
              intent.marketId = sl.marketId;
              intent.goodIdx = gIdx;
              intent.srcIdx = best.srcIdx;
              intent.dstIdx = dst;
              intent.srcStateId = states[best.srcIdx].stateId;
              intent.dstStateId = states[dst].stateId;
              intent.isWarehouseIntake = warehouseIntakeBucket;
              intent.usesEmergencyCart = best.usesEmergencyCart;
              intent.reqQtyMilli = reqQty;
              intent.reqCapMilli = reqCap;
              intent.weight = weight;
              intent.marginalValueFixed = vFixed;
              intent.originPriceFixed = best.originPriceFixed;
              intent.unitFreightFixed = best.unitFreightFixed;
              intent.maxLoadFactorMilli = best.maxLoadFactorMilli;
              intent.totalTransitWeeks = best.totalTransitWeeks;
              intent.routeHash = best.routeHash;
              intent.edgeIndices = best.edgeIndices;

              // Collect deduplicated visited states in canonical order.
              intent.visitedStates.push_back(best.srcIdx);
              for (uint32_t ei : best.edgeIndices) {
                intent.visitedStates.push_back(dirEdges[ei].toIdx);
              }
              std::sort(intent.visitedStates.begin(), intent.visitedStates.end());
              intent.visitedStates.erase(std::unique(intent.visitedStates.begin(), intent.visitedStates.end()),
                                         intent.visitedStates.end());

              sliceIntents[sliceIdx].push_back(std::move(intent));
            }
          }
        };

        // Execute Phase A either via external parallel executor (e.g., v3mf.task.v1 / std::thread) or sequentially.
        if (parallelFor) {
          parallelFor(slices.size(), runSlicePhaseA);
        } else {
          for (size_t si = 0; si < slices.size(); ++si) runSlicePhaseA(si);
        }

        for (uint8_t ov : sliceOverflow) {
          if (ov != 0) return EconomyV2Status::Overflow;
        }

        // ---- Phase B: Order-independent multi-resource joint water-filling ----
        std::vector<detail::FlowIntent> intents;
        for (auto& batch : sliceIntents) {
          for (auto& it : batch) intents.push_back(std::move(it));
        }
        if (intents.empty()) break;

        // Canonical sort (marketId, goodKey, srcStateId, dstStateId, routeHash).
        std::sort(intents.begin(), intents.end(), [&](const detail::FlowIntent& a, const detail::FlowIntent& b) {
          if (a.marketId != b.marketId) return a.marketId < b.marketId;
          if (a.goodIdx != b.goodIdx) return a.goodIdx < b.goodIdx;
          if (a.srcStateId != b.srcStateId) return a.srcStateId < b.srcStateId;
          if (a.dstStateId != b.dstStateId) return a.dstStateId < b.dstStateId;
          if (a.routeHash != b.routeHash) return a.routeHash < b.routeHash;
          if (a.isWarehouseIntake != b.isWarehouseIntake) return a.isWarehouseIntake < b.isWarehouseIntake;
          return a.usesEmergencyCart < b.usesEmergencyCart;
        });

        const size_t N = intents.size();
        std::vector<int64_t> capQtyByFlow(N, 0);
        for (size_t i = 0; i < N; ++i) capQtyByFlow[i] = intents[i].reqQtyMilli;

        // Helper: apply independent water-fill over a single resource (in quantity or capacity units).
        auto applyResourceWaterFill = [&](int64_t resourceAvail,
                                          const std::vector<size_t>& flowIds,
                                          const std::vector<int64_t>& reqUnits,
                                          const std::vector<int64_t>& unitLoadFactors) -> bool {
          if (flowIds.empty()) return true;
          std::vector<detail::WaterFillItem> wfItems;
          wfItems.reserve(flowIds.size());
          for (size_t k = 0; k < flowIds.size(); ++k) {
            wfItems.push_back(detail::WaterFillItem{flowIds[k], reqUnits[k], intents[flowIds[k]].weight,
                                                    static_cast<uint64_t>(flowIds[k])});
          }
          std::vector<int64_t> allocUnits;
          if (!detail::SolveWaterFillExact(resourceAvail, wfItems, allocUnits)) return false;
          for (size_t k = 0; k < flowIds.size(); ++k) {
            const size_t fid = flowIds[k];
            int64_t qtyCap = allocUnits[k];
            if (!unitLoadFactors.empty()) {
              if (!econ_v2_detail::WideMulDivFloorI64(allocUnits[k], kQuantityScale, unitLoadFactors[k], qtyCap)) {
                return false;
              }
            }
            capQtyByFlow[fid] = (std::min)(capQtyByFlow[fid], qtyCap);
          }
          return true;
        };

        // Helper: apply P1 (endpoint) > P2 (pure transit) two-tier water-fill for a state resource.
        auto applyStateP1P2WaterFill = [&](int64_t stateCapAvail,
                                           const std::vector<size_t>& p1Flows,
                                           const std::vector<int64_t>& p1Reqs,
                                           const std::vector<int64_t>& p1Loads,
                                           const std::vector<size_t>& p2Flows,
                                           const std::vector<int64_t>& p2Reqs,
                                           const std::vector<int64_t>& p2Loads) -> bool {
          int64_t remForP2 = stateCapAvail;
          if (!p1Flows.empty()) {
            std::vector<detail::WaterFillItem> wfP1;
            wfP1.reserve(p1Flows.size());
            for (size_t k = 0; k < p1Flows.size(); ++k) {
              wfP1.push_back(detail::WaterFillItem{p1Flows[k], p1Reqs[k], intents[p1Flows[k]].weight,
                                                   static_cast<uint64_t>(p1Flows[k])});
            }
            std::vector<int64_t> allocP1;
            if (!detail::SolveWaterFillExact(stateCapAvail, wfP1, allocP1)) return false;
            int64_t usedP1 = 0;
            for (size_t k = 0; k < p1Flows.size(); ++k) {
              usedP1 += allocP1[k];
              int64_t qtyCap = 0;
              if (!econ_v2_detail::WideMulDivFloorI64(allocP1[k], kQuantityScale, p1Loads[k], qtyCap)) return false;
              capQtyByFlow[p1Flows[k]] = (std::min)(capQtyByFlow[p1Flows[k]], qtyCap);
            }
            remForP2 = (std::max)(int64_t{0}, stateCapAvail - usedP1);
          }
          if (!p2Flows.empty()) {
            if (!applyResourceWaterFill(remForP2, p2Flows, p2Reqs, p2Loads)) return false;
          }
          return true;
        };

        // 1) Independent water-fill per (srcState, good) supply pool.
        {
          std::map<size_t, std::vector<size_t>> bySrcSg;
          for (size_t i = 0; i < N; ++i) bySrcSg[sgIdx(intents[i].srcIdx, intents[i].goodIdx)].push_back(i);
          for (const auto& [srcSg, fids] : bySrcSg) {
            int64_t availSup = 0;
            if (warehouseIntakeBucket) {
              availSup = emergencyIntakeOnly ? emergencySupplyCap[srcSg] : remOpSurplusMilli[srcSg];
            } else {
              if (!econ_v2_detail::CheckedAddI64(remOpSurplusMilli[srcSg], remWhExportAvailMilli[srcSg], availSup)) {
                return EconomyV2Status::Overflow;
              }
            }
            std::vector<int64_t> reqs;
            reqs.reserve(fids.size());
            for (size_t fid : fids) reqs.push_back(intents[fid].reqQtyMilli);
            if (!applyResourceWaterFill(availSup, fids, reqs, {})) return EconomyV2Status::Overflow;
          }
        }

        // 2) Independent water-fill per (dstState, good) demand pool.
        {
          std::map<size_t, std::vector<size_t>> byDstSg;
          for (size_t i = 0; i < N; ++i) byDstSg[sgIdx(intents[i].dstIdx, intents[i].goodIdx)].push_back(i);
          for (const auto& [dstSg, fids] : byDstSg) {
            const int64_t availDem = warehouseIntakeBucket ? remWhCrossIntakeMilli[dstSg] : remDeficitMilli[dstSg];
            std::vector<int64_t> reqs;
            reqs.reserve(fids.size());
            for (size_t fid : fids) reqs.push_back(intents[fid].reqQtyMilli);
            if (!applyResourceWaterFill(availDem, fids, reqs, {})) return EconomyV2Status::Overflow;
          }
        }

        // 3) Independent water-fill per directed edge.
        {
          std::map<uint32_t, std::vector<size_t>> byEdge;
          for (size_t i = 0; i < N; ++i) {
            for (uint32_t ei : intents[i].edgeIndices) byEdge[ei].push_back(i);
          }
          for (const auto& [ei, fids] : byEdge) {
            std::vector<int64_t> reqs;
            std::vector<int64_t> loads;
            reqs.reserve(fids.size());
            loads.reserve(fids.size());
            for (size_t fid : fids) {
              const TransportMode effMode =
                  intents[fid].usesEmergencyCart ? TransportMode::EmergencyCart : dirEdges[ei].mode;
              const int64_t kLoad = loadFactors[intents[fid].goodIdx][ModeIndex(effMode)];
              int64_t cReq = 0;
              if (!econ_v2_detail::WideMulDivCeilI64(intents[fid].reqQtyMilli, kLoad, kQuantityScale, cReq)) {
                return EconomyV2Status::Overflow;
              }
              reqs.push_back(cReq);
              loads.push_back(kLoad);
            }
            if (!applyResourceWaterFill(remEdgeCap[ei], fids, reqs, loads)) return EconomyV2Status::Overflow;
          }
        }

        // 4) Independent P1 > P2 water-fill per state totalCap, seaCap, and cartFloorCap.
        {
          std::vector<std::vector<size_t>> totP1(S), totP2(S), seaP1(S), seaP2(S), cartP1(S), cartP2(S);
          std::vector<std::vector<int64_t>> totP1R(S), totP2R(S), seaP1R(S), seaP2R(S), cartP1R(S), cartP2R(S);
          std::vector<std::vector<int64_t>> totP1K(S), totP2K(S), seaP1K(S), seaP2K(S), cartP1K(S), cartP2K(S);

          for (size_t i = 0; i < N; ++i) {
            const auto& in = intents[i];
            // Compute max load factor touched by each state on this route.
            std::map<uint32_t, int64_t> stateTotalK;
            std::map<uint32_t, int64_t> stateSeaK;
            std::map<uint32_t, int64_t> stateCartK;
            for (uint32_t ei : in.edgeIndices) {
              const auto& de = dirEdges[ei];
              const TransportMode effMode = in.usesEmergencyCart ? TransportMode::EmergencyCart : de.mode;
              const int64_t kLoad = loadFactors[in.goodIdx][ModeIndex(effMode)];
              if (in.usesEmergencyCart) {
                stateCartK[de.fromIdx] = (std::max)(stateCartK[de.fromIdx], kLoad);
                stateCartK[de.toIdx] = (std::max)(stateCartK[de.toIdx], kLoad);
              } else {
                stateTotalK[de.fromIdx] = (std::max)(stateTotalK[de.fromIdx], kLoad);
                stateTotalK[de.toIdx] = (std::max)(stateTotalK[de.toIdx], kLoad);
                if (de.mode == TransportMode::VerifiedCoastal) {
                  stateSeaK[de.fromIdx] = (std::max)(stateSeaK[de.fromIdx], kLoad);
                  stateSeaK[de.toIdx] = (std::max)(stateSeaK[de.toIdx], kLoad);
                }
              }
            }
            for (const auto& [stI, kLoad] : stateTotalK) {
              int64_t cReq = 0;
              if (!econ_v2_detail::WideMulDivCeilI64(in.reqQtyMilli, kLoad, kQuantityScale, cReq)) {
                return EconomyV2Status::Overflow;
              }
              const bool isEndpoint = (stI == in.srcIdx || stI == in.dstIdx);
              if (isEndpoint) {
                totP1[stI].push_back(i);
                totP1R[stI].push_back(cReq);
                totP1K[stI].push_back(kLoad);
              } else {
                totP2[stI].push_back(i);
                totP2R[stI].push_back(cReq);
                totP2K[stI].push_back(kLoad);
              }
            }
            for (const auto& [stI, kLoad] : stateSeaK) {
              int64_t cReq = 0;
              if (!econ_v2_detail::WideMulDivCeilI64(in.reqQtyMilli, kLoad, kQuantityScale, cReq)) {
                return EconomyV2Status::Overflow;
              }
              const bool isEndpoint = (stI == in.srcIdx || stI == in.dstIdx);
              if (isEndpoint) {
                seaP1[stI].push_back(i);
                seaP1R[stI].push_back(cReq);
                seaP1K[stI].push_back(kLoad);
              } else {
                seaP2[stI].push_back(i);
                seaP2R[stI].push_back(cReq);
                seaP2K[stI].push_back(kLoad);
              }
            }
            for (const auto& [stI, kLoad] : stateCartK) {
              int64_t cReq = 0;
              if (!econ_v2_detail::WideMulDivCeilI64(in.reqQtyMilli, kLoad, kQuantityScale, cReq)) {
                return EconomyV2Status::Overflow;
              }
              const bool isEndpoint = (stI == in.srcIdx || stI == in.dstIdx);
              if (isEndpoint) {
                cartP1[stI].push_back(i);
                cartP1R[stI].push_back(cReq);
                cartP1K[stI].push_back(kLoad);
              } else {
                cartP2[stI].push_back(i);
                cartP2R[stI].push_back(cReq);
                cartP2K[stI].push_back(kLoad);
              }
            }
          }

          for (size_t s = 0; s < S; ++s) {
            if (!applyStateP1P2WaterFill(remTotalCap[s], totP1[s], totP1R[s], totP1K[s],
                                         totP2[s], totP2R[s], totP2K[s]) ||
                !applyStateP1P2WaterFill(remSeaCap[s], seaP1[s], seaP1R[s], seaP1K[s],
                                         seaP2[s], seaP2R[s], seaP2K[s]) ||
                !applyStateP1P2WaterFill(remCartFloorCap[s], cartP1[s], cartP1R[s], cartP1K[s],
                                         cartP2[s], cartP2R[s], cartP2K[s])) {
              return EconomyV2Status::Overflow;
            }
          }
        }

        // 5) Independent water-fill per buyer & seller currency budget.
        // Record per-flow budget caps so Step 6.6 enforces each flow's own allocation strictly
        // and prevents earlier canonical flows from borrowing sibling budget under multi-leg ceil rounding.
        std::vector<std::optional<int64_t>> flowBuyerBudgetCap(N, std::nullopt);
        std::vector<std::optional<int64_t>> flowSellerBudgetCap(N, std::nullopt);
        {
          std::map<size_t, std::vector<size_t>> byBuyerSg;
          std::map<size_t, std::vector<size_t>> bySellerSg;
          for (size_t i = 0; i < N; ++i) {
            byBuyerSg[sgIdx(intents[i].dstIdx, intents[i].goodIdx)].push_back(i);
            bySellerSg[sgIdx(intents[i].srcIdx, intents[i].goodIdx)].push_back(i);
          }

          std::vector<EconomyV2LegReceipt> estLegs;
          auto evalExactReqMoney = [&](size_t fid, int64_t& outBuyerPaid, int64_t& outSellerFee) -> bool {
            const auto& in = intents[fid];
            const int64_t share = activeBuyerShare.at(MarketGoodKey{in.marketId, goods[in.goodIdx].goodKey});
            int64_t totalF = 0;
            int64_t attrF = 0;
            int64_t unattrF = 0;
            int64_t gVal = 0;
            int64_t bFee = 0;
            if (!detail::ComputeLotFeesAndLegs(cfg, dirEdges, stateIds, in, in.reqQtyMilli,
                                               loadFactors[in.goodIdx], estLegs, totalF, attrF, unattrF) ||
                !econ_v2_detail::WideMulDivRoundI64(in.reqQtyMilli, in.originPriceFixed, kQuantityScale, gVal) ||
                !econ_v2_detail::WideMulDivRoundI64(totalF, share, kFixedScale, bFee) ||
                !econ_v2_detail::CheckedAddI64(gVal, bFee, outBuyerPaid)) {
              return false;
            }
            outSellerFee = totalF - bFee;
            return true;
          };

          for (const auto& [dstSg, fids] : byBuyerSg) {
            const bool bounded = warehouseIntakeBucket ? true : remBuyerBudget[dstSg].has_value();
            if (!bounded) continue;
            const int64_t availBudget = warehouseIntakeBucket ? remWhIntakeBudgetFixed[dstSg] : *remBuyerBudget[dstSg];
            std::vector<detail::WaterFillItem> wf;
            wf.reserve(fids.size());
            for (size_t fid : fids) {
              int64_t reqBuyerMoney = 0;
              int64_t unusedSellerFee = 0;
              if (!evalExactReqMoney(fid, reqBuyerMoney, unusedSellerFee)) return EconomyV2Status::Overflow;
              wf.push_back(detail::WaterFillItem{fid, reqBuyerMoney, intents[fid].weight,
                                                 static_cast<uint64_t>(fid)});
            }
            std::vector<int64_t> allocMoney;
            if (!detail::SolveWaterFillExact(availBudget, wf, allocMoney)) return EconomyV2Status::Overflow;
            for (size_t k = 0; k < fids.size(); ++k) {
              flowBuyerBudgetCap[fids[k]] = allocMoney[k];
            }
          }

          for (const auto& [srcSg, fids] : bySellerSg) {
            if (!remSellerBudget[srcSg].has_value()) continue;
            const int64_t availBudget = *remSellerBudget[srcSg];
            std::vector<detail::WaterFillItem> wf;
            std::vector<size_t> activeFids;
            for (size_t fid : fids) {
              int64_t unusedBuyerPaid = 0;
              int64_t reqSellerMoney = 0;
              if (!evalExactReqMoney(fid, unusedBuyerPaid, reqSellerMoney)) return EconomyV2Status::Overflow;
              if (reqSellerMoney <= 0) {
                flowSellerBudgetCap[fid] = 0;
                continue;
              }
              activeFids.push_back(fid);
              wf.push_back(detail::WaterFillItem{fid, reqSellerMoney, intents[fid].weight,
                                                 static_cast<uint64_t>(fid)});
            }
            if (wf.empty()) continue;
            std::vector<int64_t> allocMoney;
            if (!detail::SolveWaterFillExact(availBudget, wf, allocMoney)) return EconomyV2Status::Overflow;
            for (size_t k = 0; k < activeFids.size(); ++k) {
              flowSellerBudgetCap[activeFids[k]] = allocMoney[k];
            }
          }
        }

        // 6) Deterministic commit in canonical order.
        bool committedAny = false;
        for (size_t i = 0; i < N; ++i) {
          const auto& in = intents[i];
          int64_t qty = capQtyByFlow[i];
          if (qty < cfg.minLotQuantityMilli) continue;

          const size_t srcSg = sgIdx(in.srcIdx, in.goodIdx);
          const size_t dstSg = sgIdx(in.dstIdx, in.goodIdx);
          const int64_t buyerShare = activeBuyerShare.at(MarketGoodKey{in.marketId, goods[in.goodIdx].goodKey});

          std::vector<EconomyV2LegReceipt> legs;
          int64_t totalFreight = 0;
          int64_t attributedFee = 0;
          int64_t unattributedFee = 0;
          int64_t goodsValue = 0;
          int64_t buyerFee = 0;
          int64_t sellerFee = 0;
          int64_t buyerPaid = 0;
          int64_t sellerReceived = 0;

          // Compute exact fees with ceil>=1 guard; if rounding pushed buyer/seller slightly over budget,
          // binary-shrink qty cleanly to fit both per-flow water-fill cap and bucket remaining budget.
          auto evalFees = [&](int64_t qTry) -> EconomyV2Status {
            if (!detail::ComputeLotFeesAndLegs(cfg, dirEdges, stateIds, in, qTry, loadFactors[in.goodIdx],
                                               legs, totalFreight, attributedFee, unattributedFee)) {
              return EconomyV2Status::Overflow;
            }
            if (!econ_v2_detail::WideMulDivRoundI64(qTry, in.originPriceFixed, kQuantityScale, goodsValue) ||
                !econ_v2_detail::WideMulDivRoundI64(totalFreight, buyerShare, kFixedScale, buyerFee)) {
              return EconomyV2Status::Overflow;
            }
            sellerFee = totalFreight - buyerFee;
            if (!econ_v2_detail::CheckedAddI64(goodsValue, buyerFee, buyerPaid) ||
                !econ_v2_detail::CheckedSubI64(goodsValue, sellerFee, sellerReceived)) {
              return EconomyV2Status::Overflow;
            }
            return EconomyV2Status::Ok;
          };

          auto fitsBudgets = [&]() -> bool {
            if (flowBuyerBudgetCap[i].has_value() && buyerPaid > *flowBuyerBudgetCap[i]) {
              return false;
            }
            if (warehouseIntakeBucket) {
              if (buyerPaid > remWhIntakeBudgetFixed[dstSg]) return false;
            } else if (remBuyerBudget[dstSg].has_value() && buyerPaid > *remBuyerBudget[dstSg]) {
              return false;
            }
            if (flowSellerBudgetCap[i].has_value() && sellerFee > *flowSellerBudgetCap[i]) {
              return false;
            }
            if (remSellerBudget[srcSg].has_value() && sellerFee > *remSellerBudget[srcSg]) return false;
            return true;
          };

          EconomyV2Status fs = evalFees(qty);
          if (fs != EconomyV2Status::Ok) return fs;
          if (!fitsBudgets()) {
            int64_t lo = cfg.minLotQuantityMilli;
            int64_t hi = qty - 1;
            int64_t bestQ = 0;
            while (lo <= hi) {
              const int64_t mid = lo + (hi - lo) / 2;
              fs = evalFees(mid);
              if (fs != EconomyV2Status::Ok) return fs;
              if (fitsBudgets()) {
                bestQ = mid;
                lo = mid + 1;
              } else {
                hi = mid - 1;
              }
            }
            if (bestQ < cfg.minLotQuantityMilli) continue;
            qty = bestQ;
            fs = evalFees(qty);
            if (fs != EconomyV2Status::Ok) return fs;
          }

          // Commit physical capacity deductions (guaranteed non-negative by independent water-fill caps).
          std::map<uint32_t, int64_t> dedTotalState;
          std::map<uint32_t, int64_t> dedSeaState;
          std::map<uint32_t, int64_t> dedCartState;
          for (size_t li = 0; li < in.edgeIndices.size(); ++li) {
            const uint32_t ei = in.edgeIndices[li];
            const auto& de = dirEdges[ei];
            const int64_t capUsed = legs[li].capacityUsedMilli;
            remEdgeCap[ei] = (std::max)(int64_t{0}, remEdgeCap[ei] - capUsed);
            if (in.usesEmergencyCart) {
              dedCartState[de.fromIdx] = (std::max)(dedCartState[de.fromIdx], capUsed);
              dedCartState[de.toIdx] = (std::max)(dedCartState[de.toIdx], capUsed);
            } else {
              dedTotalState[de.fromIdx] = (std::max)(dedTotalState[de.fromIdx], capUsed);
              dedTotalState[de.toIdx] = (std::max)(dedTotalState[de.toIdx], capUsed);
              if (de.mode == TransportMode::VerifiedCoastal) {
                dedSeaState[de.fromIdx] = (std::max)(dedSeaState[de.fromIdx], capUsed);
                dedSeaState[de.toIdx] = (std::max)(dedSeaState[de.toIdx], capUsed);
              }
            }
          }
          for (const auto& [stI, c] : dedTotalState) remTotalCap[stI] = (std::max)(int64_t{0}, remTotalCap[stI] - c);
          for (const auto& [stI, c] : dedSeaState) remSeaCap[stI] = (std::max)(int64_t{0}, remSeaCap[stI] - c);
          for (const auto& [stI, c] : dedCartState) {
            remCartFloorCap[stI] = (std::max)(int64_t{0}, remCartFloorCap[stI] - c);
          }

          // Commit supply & demand deductions.
          if (warehouseIntakeBucket) {
            remOpSurplusMilli[srcSg] -= qty;
            if (emergencyIntakeOnly) emergencySupplyCap[srcSg] -= qty;
            remWhCrossIntakeMilli[dstSg] -= qty;
            remWhIntakeBudgetFixed[dstSg] -= buyerPaid;
            if (!econ_v2_detail::CheckedAddI64(whCrossShippedMilli[dstSg], qty, whCrossShippedMilli[dstSg])) {
              return EconomyV2Status::Overflow;
            }
          } else {
            const int64_t fromOp = (std::min)(remOpSurplusMilli[srcSg], qty);
            const int64_t fromWh = qty - fromOp;
            remOpSurplusMilli[srcSg] -= fromOp;
            remWhExportAvailMilli[srcSg] -= fromWh;
            if (!econ_v2_detail::CheckedAddI64(whActualExportReleaseMilli[srcSg], fromWh,
                                               whActualExportReleaseMilli[srcSg])) {
              return EconomyV2Status::Overflow;
            }
            remDeficitMilli[dstSg] -= qty;
            if (remBuyerBudget[dstSg].has_value()) *remBuyerBudget[dstSg] -= buyerPaid;
          }
          if (remSellerBudget[srcSg].has_value()) *remSellerBudget[srcSg] -= sellerFee;

          // Double-entry financial ledger accumulation.
          if (!econ_v2_detail::CheckedAddI64(res.totalBuyerPaidFixed, buyerPaid, res.totalBuyerPaidFixed) ||
              !econ_v2_detail::CheckedAddI64(res.totalSellerReceivedFixed, sellerReceived,
                                             res.totalSellerReceivedFixed) ||
              !econ_v2_detail::CheckedAddI64(res.totalBuyerFeeFixed, buyerFee, res.totalBuyerFeeFixed) ||
              !econ_v2_detail::CheckedAddI64(res.totalSellerFeeFixed, sellerFee, res.totalSellerFeeFixed) ||
              !econ_v2_detail::CheckedAddI64(res.totalLegFeesFixed, totalFreight, res.totalLegFeesFixed) ||
              !econ_v2_detail::CheckedAddI64(res.attributedCarrierRevenueFixed, attributedFee,
                                             res.attributedCarrierRevenueFixed) ||
              !econ_v2_detail::CheckedAddI64(res.unattributedCarrierFeeFixed, unattributedFee,
                                             res.unattributedCarrierFeeFixed) ||
              !econ_v2_detail::CheckedAddI64(res.totalDomesticShippedMilli, qty, res.totalDomesticShippedMilli)) {
            return EconomyV2Status::Overflow;
          }
          if (in.usesEmergencyCart) {
            if (!econ_v2_detail::CheckedAddI64(res.totalEmergencyCartShippedMilli, qty,
                                               res.totalEmergencyCartShippedMilli) ||
                !econ_v2_detail::CheckedAddI64(deliveredViaEmergencyCartMilli[dstSg], qty,
                                               deliveredViaEmergencyCartMilli[dstSg])) {
              return EconomyV2Status::Overflow;
            }
          }

          int64_t landedPerUnit = 0;
          if (!econ_v2_detail::WideMulDivRoundI64(buyerPaid, kQuantityScale, qty, landedPerUnit)) {
            return EconomyV2Status::Overflow;
          }

          EconomyV2InTransitLot lot;
          lot.lotId = stRef.nextLotId++;
          lot.marketId = in.marketId;
          lot.goodKey = goods[in.goodIdx].goodKey;
          lot.srcStateId = in.srcStateId;
          lot.dstStateId = in.dstStateId;
          lot.departWeek = input.weekIndex;
          lot.arrivalWeek = input.weekIndex + static_cast<uint64_t>(in.totalTransitWeeks);
          lot.initialQuantityMilli = qty;
          lot.remainingQuantityMilli = qty;
          lot.unitOriginPriceFixed = in.originPriceFixed;
          lot.landedUnitCostFixed = landedPerUnit;
          lot.buyerFeeFixed = buyerFee;
          lot.sellerFeeFixed = sellerFee;
          lot.buyerPaidFixed = buyerPaid;
          lot.sellerReceivedFixed = sellerReceived;
          lot.attributedCarrierFeeFixed = attributedFee;
          lot.unattributedCarrierFeeFixed = unattributedFee;
          lot.isWarehouseIntake = warehouseIntakeBucket;
          lot.usedEmergencyCart = in.usesEmergencyCart;
          lot.legs = std::move(legs);

          res.committedShipments.push_back(lot);

          if (!warehouseIntakeBucket) {
            if (!econ_v2_detail::CheckedAddI64(deliveredViaTransportMilli[dstSg], qty,
                                               deliveredViaTransportMilli[dstSg])) {
              return EconomyV2Status::Overflow;
            }
            const auto lTerm = econ_v2_detail::MulU64ToU128(static_cast<uint64_t>(qty),
                                                            static_cast<uint64_t>((std::max)(int64_t{0}, landedPerUnit)));
            buyerLandedNum[dstSg] = econ_v2_detail::AddU128(buyerLandedNum[dstSg], lTerm);
            if (!econ_v2_detail::CheckedAddI64(buyerLandedDenMilli[dstSg], qty, buyerLandedDenMilli[dstSg])) {
              return EconomyV2Status::Overflow;
            }
          }

          if (in.totalTransitWeeks == 0) {
            // Same-week delivery: apply single-step transit loss immediately and settle.
            int64_t immLoss = 0;
            if (goods[in.goodIdx].transitLossRateFixed > 0) {
              if (!econ_v2_detail::WideMulDivFloorI64(lot.remainingQuantityMilli,
                                                      goods[in.goodIdx].transitLossRateFixed,
                                                      kFixedScale, immLoss)) {
                return EconomyV2Status::Overflow;
              }
            }
            const int64_t netDelivered = lot.remainingQuantityMilli - immLoss;
            if (!econ_v2_detail::CheckedAddI64(res.totalTransitLossMilli, immLoss, res.totalTransitLossMilli)) {
              return EconomyV2Status::Overflow;
            }
            if (warehouseIntakeBucket) {
              if (!econ_v2_detail::CheckedAddI64(whCrossTransitLossMilli[dstSg], immLoss,
                                                 whCrossTransitLossMilli[dstSg]) ||
                  !econ_v2_detail::CheckedAddI64(whCrossArrivedMilli[dstSg], netDelivered,
                                                 whCrossArrivedMilli[dstSg])) {
                return EconomyV2Status::Overflow;
              }
              if (netDelivered > 0 && landedPerUnit > 0) {
                const auto term = econ_v2_detail::MulU64ToU128(static_cast<uint64_t>(netDelivered),
                                                               static_cast<uint64_t>(landedPerUnit));
                whIntakeCostNum[dstSg] = econ_v2_detail::AddU128(whIntakeCostNum[dstSg], term);
                if (!econ_v2_detail::CheckedAddI64(whIntakeCostDenMilli[dstSg], netDelivered,
                                                   whIntakeCostDenMilli[dstSg])) {
                  return EconomyV2Status::Overflow;
                }
              }
            } else {
              if (!econ_v2_detail::CheckedAddI64(actualUsedMilli[dstSg], netDelivered, actualUsedMilli[dstSg])) {
                return EconomyV2Status::Overflow;
              }
            }
          } else {
            nextInTransit.push_back(std::move(lot));
          }
          committedAny = true;
        }

        ++res.bspRoundsExecuted;
        if (!committedAny) break;
      }
      return EconomyV2Status::Ok;
    };

    // Bucket 1: Tier 1 Domestic Operational deficits.
    EconomyV2Status st1 = runBspBucket(false, false);
    if (st1 != EconomyV2Status::Ok) {
      res.status = st1;
      return res;
    }
    // Bucket 2a: Emergency strategic warehouse intake (strictly <= 15% remaining surplus cap, real freight & budget).
    EconomyV2Status st2e = runBspBucket(true, true);
    if (st2e != EconomyV2Status::Ok) {
      res.status = st2e;
      return res;
    }
    // Bucket 2b: Regular Tier 2 cross-state warehouse intake (strictly leftover supply & capacity).
    EconomyV2Status st2r = runBspBucket(true, false);
    if (st2r != EconomyV2Status::Ok) {
      res.status = st2r;
      return res;
    }

    // ---- Step 7: Local surplus warehouse intake, dual LA metrics, commits & strict conservation audit ----
    for (size_t s = 0; s < S; ++s) {
      for (size_t g = 0; g < G; ++g) {
        const size_t idx = sgIdx(s, g);
        if (whIntents[idx].has_value() && remOpSurplusMilli[idx] > 0 &&
            whIntents[idx]->maxLocalSurplusIntakeMilli > 0) {
          const auto& wi = *whIntents[idx];
          // Enforce buy-ceiling deadband when maxIntakeLandedPriceFixed > 0 (0 keeps legacy unlimited semantics).
          if (wi.maxIntakeLandedPriceFixed > 0 && originPriceFixed[idx] > wi.maxIntakeLandedPriceFixed) {
            continue;
          }
          int64_t localIn = (std::min)(remOpSurplusMilli[idx], wi.maxLocalSurplusIntakeMilli);
          int64_t localCostFixed = 0;
          // Enforce intakeBudgetFixed when > 0 (0 keeps legacy unlimited semantics).
          if (wi.intakeBudgetFixed > 0 && originPriceFixed[idx] > 0) {
            if (remWhIntakeBudgetFixed[idx] <= 0) {
              localIn = 0;
            } else {
              int64_t budgetCap = 0;
              if (!econ_v2_detail::WideMulDivFloorI64(remWhIntakeBudgetFixed[idx], kQuantityScale,
                                                      originPriceFixed[idx], budgetCap)) {
                res.status = EconomyV2Status::Overflow;
                return res;
              }
              localIn = (std::min)(localIn, budgetCap);
              while (localIn > 0) {
                if (!econ_v2_detail::WideMulDivRoundI64(localIn, originPriceFixed[idx], kQuantityScale,
                                                        localCostFixed)) {
                  res.status = EconomyV2Status::Overflow;
                  return res;
                }
                if (localCostFixed <= remWhIntakeBudgetFixed[idx]) break;
                --localIn;
              }
              if (localIn == 0) localCostFixed = 0;
            }
          }
          if (localIn > 0) {
            whActualLocalSurplusIntakeMilli[idx] = localIn;
            remOpSurplusMilli[idx] -= localIn;
            if (wi.intakeBudgetFixed > 0 && localCostFixed > 0) {
              remWhIntakeBudgetFixed[idx] = (std::max)(int64_t{0}, remWhIntakeBudgetFixed[idx] - localCostFixed);
            }
            if (originPriceFixed[idx] > 0) {
              const auto term = econ_v2_detail::MulU64ToU128(static_cast<uint64_t>(localIn),
                                                             static_cast<uint64_t>(originPriceFixed[idx]));
              whIntakeCostNum[idx] = econ_v2_detail::AddU128(whIntakeCostNum[idx], term);
              if (!econ_v2_detail::CheckedAddI64(whIntakeCostDenMilli[idx], localIn, whIntakeCostDenMilli[idx])) {
                res.status = EconomyV2Status::Overflow;
                return res;
              }
            }
          }
        }
      }
    }

    // Persist updated in-transit lots and compute closing inTransitInboundIntakeMilli.
    stRef.inTransitLots = std::move(nextInTransit);
    stRef.weekIndex = input.weekIndex;

    int64_t closingEconInTransitTotal = 0;
    std::map<StateGoodKey, int64_t> closingWhInTransitByKey;
    for (const auto& lot : stRef.inTransitLots) {
      if (!econ_v2_detail::CheckedAddI64(closingEconInTransitTotal, lot.remainingQuantityMilli,
                                         closingEconInTransitTotal)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
      if (lot.isWarehouseIntake) {
        auto& slot = closingWhInTransitByKey[StateGoodKey{lot.dstStateId, lot.goodKey}];
        if (!econ_v2_detail::CheckedAddI64(slot, lot.remainingQuantityMilli, slot)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
      }
    }
    res.inTransitInboundIntakeMilli = closingWhInTransitByKey;

    // Populate WarehouseWeekCommit outputs and verify cross-week warehouse in-transit invariant == 0.
    int64_t totalWhLocalRel = 0;
    int64_t totalWhExportRel = 0;
    int64_t totalWhLocalIn = 0;
    int64_t totalWhCrossArrived = 0;
    int64_t totalWhCrossShipped = 0;
    int64_t totalWhCrossLoss = 0;

    for (size_t s = 0; s < S; ++s) {
      for (size_t g = 0; g < G; ++g) {
        const size_t idx = sgIdx(s, g);
        const StateGoodKey sgKey{states[s].stateId, goods[g].goodKey};
        const bool hasWhActivity = whIntents[idx].has_value() || whCrossArrivedMilli[idx] > 0 ||
                                   whCrossShippedMilli[idx] > 0 || whCrossTransitLossMilli[idx] > 0 ||
                                   closingWhInTransitByKey.count(sgKey) > 0 ||
                                   openingWhInTransitByKey.count(sgKey) > 0;
        if (hasWhActivity) {
          WarehouseWeekCommit wc;
          wc.stateId = states[s].stateId;
          wc.goodKey = goods[g].goodKey;
          wc.actualLocalReleaseMilli = whActualLocalReleaseMilli[idx];
          wc.actualExportReleaseMilli = whActualExportReleaseMilli[idx];
          wc.actualLocalSurplusIntakeMilli = whActualLocalSurplusIntakeMilli[idx];
          wc.actualCrossStateArrivedIntakeMilli = whCrossArrivedMilli[idx];
          wc.actualCrossStateShippedIntakeMilli = whCrossShippedMilli[idx];
          wc.actualCrossStateTransitLossMilli = whCrossTransitLossMilli[idx];
          if (whIntakeCostDenMilli[idx] > 0) {
            econ_v2_detail::Uint128 q{};
            uint64_t r = 0;
            econ_v2_detail::DivModU128ByU64(whIntakeCostNum[idx],
                                            static_cast<uint64_t>(whIntakeCostDenMilli[idx]), q, r);
            int64_t wCost = 0;
            if (!econ_v2_detail::U128ToI64Checked(q, false, wCost)) {
              res.status = EconomyV2Status::Overflow;
              return res;
            }
            wc.weightedIntakeCostFixed = wCost;
          }
          res.warehouseCommits.push_back(wc);

          // Check per-key cross-week warehouse in-transit balance:
          // closing == opening + shipped - arrived - loss.
          const int64_t openIn = openingWhInTransitByKey.count(sgKey) ? openingWhInTransitByKey[sgKey] : 0;
          const int64_t closeIn = closingWhInTransitByKey.count(sgKey) ? closingWhInTransitByKey[sgKey] : 0;
          const int64_t expectedClose = openIn + wc.actualCrossStateShippedIntakeMilli -
                                        wc.actualCrossStateArrivedIntakeMilli -
                                        wc.actualCrossStateTransitLossMilli;
          const int64_t keyErr = closeIn - expectedClose;
          if (keyErr != 0) res.warehouseInTransitErrorMilli += keyErr;
        }

        if (!econ_v2_detail::CheckedAddI64(totalWhLocalRel, whActualLocalReleaseMilli[idx], totalWhLocalRel) ||
            !econ_v2_detail::CheckedAddI64(totalWhExportRel, whActualExportReleaseMilli[idx], totalWhExportRel) ||
            !econ_v2_detail::CheckedAddI64(totalWhLocalIn, whActualLocalSurplusIntakeMilli[idx], totalWhLocalIn) ||
            !econ_v2_detail::CheckedAddI64(totalWhCrossArrived, whCrossArrivedMilli[idx], totalWhCrossArrived) ||
            !econ_v2_detail::CheckedAddI64(totalWhCrossShipped, whCrossShippedMilli[idx], totalWhCrossShipped) ||
            !econ_v2_detail::CheckedAddI64(totalWhCrossLoss, whCrossTransitLossMilli[idx], totalWhCrossLoss)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
      }
    }
    (void)totalWhCrossShipped;
    (void)totalWhCrossLoss;

    // Populate state & state-good metrics (including dual LA & deduplicated outputCap).
    res.stateGoodMetrics.reserve(SG);
    for (size_t s = 0; s < S; ++s) {
      int64_t stateCrossDemand = 0;
      int64_t stateCrossDelivered = 0;
      int64_t stateTotalDesired = 0;
      int64_t stateTotalUsed = 0;

      for (size_t g = 0; g < G; ++g) {
        const size_t idx = sgIdx(s, g);
        EconomyV2StateGoodMetrics sgm;
        sgm.stateId = states[s].stateId;
        sgm.marketId = states[s].marketId;
        sgm.goodKey = goods[g].goodKey;
        sgm.originPriceFixed = originPriceFixed[idx];
        sgm.capOutboundReachableMilli = capOutboundReachableMilli[idx];
        sgm.actualUsedMilli = actualUsedMilli[idx];
        sgm.unsoldSurplusMilli = remOpSurplusMilli[idx];
        sgm.unmetDemandMilli = remDeficitMilli[idx];
        sgm.deliveredViaTransportMilli = deliveredViaTransportMilli[idx];
        sgm.deliveredViaEmergencyCartMilli = deliveredViaEmergencyCartMilli[idx];
        if (buyerLandedDenMilli[idx] > 0) {
          econ_v2_detail::Uint128 q{};
          uint64_t r = 0;
          econ_v2_detail::DivModU128ByU64(buyerLandedNum[idx], static_cast<uint64_t>(buyerLandedDenMilli[idx]), q, r);
          int64_t landed = 0;
          if (!econ_v2_detail::U128ToI64Checked(q, false, landed)) {
            res.status = EconomyV2Status::Overflow;
            return res;
          }
          sgm.weightedBuyerLandedPriceFixed = landed;
        } else {
          sgm.weightedBuyerLandedPriceFixed = originPriceFixed[idx];
        }
        const StateGoodKey sgKey{states[s].stateId, goods[g].goodKey};
        if (closingWhInTransitByKey.count(sgKey)) {
          sgm.inTransitInboundIntakeMilli = closingWhInTransitByKey[sgKey];
        }
        res.stateGoodMetrics.push_back(std::move(sgm));

        if (!econ_v2_detail::CheckedAddI64(res.totalActualUsedMilli, actualUsedMilli[idx], res.totalActualUsedMilli) ||
            !econ_v2_detail::CheckedAddI64(res.totalUnsoldSurplusMilli, remOpSurplusMilli[idx],
                                           res.totalUnsoldSurplusMilli) ||
            !econ_v2_detail::CheckedAddI64(stateCrossDemand, initialCrossStateOpDemandMilli[idx], stateCrossDemand) ||
            !econ_v2_detail::CheckedAddI64(stateCrossDelivered, deliveredViaTransportMilli[idx],
                                           stateCrossDelivered) ||
            !econ_v2_detail::CheckedAddI64(stateTotalDesired, desiredDemandMilli[idx], stateTotalDesired) ||
            !econ_v2_detail::CheckedAddI64(stateTotalUsed, actualUsedMilli[idx], stateTotalUsed)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
      }

      // Dual LA:
      // 1) rawTransportLaFixed: pure physical transport fulfillment (excludes local warehouse release!).
      //    Note: add back whActualLocalReleaseMilli to denominator? No: initialCrossStateOpDemandMilli is
      //    post-local-release cross-state need, OR to prevent local release from hiding transport deficit,
      //    measure physical transport demand as (desiredDemand - localProductionSatisfied) =
      //    initialCrossStateOpDemand + whLocalRelease!
      int64_t rawTransportDemand = stateCrossDemand;
      for (size_t g = 0; g < G; ++g) {
        const size_t idx = sgIdx(s, g);
        if (!econ_v2_detail::CheckedAddI64(rawTransportDemand, whActualLocalReleaseMilli[idx], rawTransportDemand)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
      }
      if (rawTransportDemand > 0) {
        if (!econ_v2_detail::WideMulDivFloorI64(stateCrossDelivered, kFixedScale, rawTransportDemand,
                                                stateMetrics[s].rawTransportLaFixed)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
        stateMetrics[s].rawTransportLaFixed = std::clamp(stateMetrics[s].rawTransportLaFixed, int64_t{0}, kFixedScale);
      } else {
        stateMetrics[s].rawTransportLaFixed = kFixedScale;
      }

      // 2) effectiveSupplySecurityFixed: includes local production + transport + local warehouse release.
      if (stateTotalDesired > 0) {
        // Also count cross-state shipments that are still in-transit? No, actualUsed only counts physically
        // available supply this week (for multi-week shipments, prior weeks' arrivals enter actualUsed).
        if (!econ_v2_detail::WideMulDivFloorI64(stateTotalUsed, kFixedScale, stateTotalDesired,
                                                stateMetrics[s].effectiveSupplySecurityFixed)) {
          res.status = EconomyV2Status::Overflow;
          return res;
        }
        stateMetrics[s].effectiveSupplySecurityFixed =
            std::clamp(stateMetrics[s].effectiveSupplySecurityFixed, int64_t{0}, kFixedScale);
      } else {
        stateMetrics[s].effectiveSupplySecurityFixed = kFixedScale;
      }

      // Deduplicated production cap: min(vanillaOutputCapFixed, effectiveSupplySecurityFixed).
      stateMetrics[s].effectiveOutputCapFixed =
          (std::min)(states[s].vanillaOutputCapFixed, stateMetrics[s].effectiveSupplySecurityFixed);
      stRef.previousRawTransportLaFixed[states[s].stateId] = stateMetrics[s].rawTransportLaFixed;
    }
    res.stateMetrics = std::move(stateMetrics);

    // Exact mass conservation audit (using 128-bit signed sums so large totals never overflow the check).
    {
      using econ_v2_detail::AddS128;
      using econ_v2_detail::FromI64;
      econ_v2_detail::Signed128 inflow = FromI64(openingEconInTransitTotal);
      inflow = AddS128(inflow, FromI64(res.totalProducedMilli));
      inflow = AddS128(inflow, FromI64(res.totalIntlInEffMilli));
      inflow = AddS128(inflow, FromI64(totalWhLocalRel));
      inflow = AddS128(inflow, FromI64(totalWhExportRel));

      econ_v2_detail::Signed128 outflow = FromI64(closingEconInTransitTotal);
      outflow = AddS128(outflow, FromI64(res.totalIntlOutEffMilli));
      outflow = AddS128(outflow, FromI64(res.totalActualUsedMilli));
      outflow = AddS128(outflow, FromI64(res.totalUnsoldSurplusMilli));
      outflow = AddS128(outflow, FromI64(totalWhLocalIn));
      outflow = AddS128(outflow, FromI64(totalWhCrossArrived));
      outflow = AddS128(outflow, FromI64(res.totalTransitLossMilli));

      outflow.neg = !outflow.neg;
      const econ_v2_detail::Signed128 diff = AddS128(inflow, outflow);
      int64_t err = 0;
      if (!econ_v2_detail::U128ToI64Checked(diff.mag, diff.neg, err)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
      res.conservationErrorMilli = err;
    }

    // Exact double-entry financial balance audit:
    // buyerPaid - sellerReceived == buyerFee + sellerFee == totalLegFees == attributed + unattributed.
    {
      int64_t spread = 0;
      int64_t feeSum = 0;
      int64_t carrierSum = 0;
      if (!econ_v2_detail::CheckedSubI64(res.totalBuyerPaidFixed, res.totalSellerReceivedFixed, spread) ||
          !econ_v2_detail::CheckedAddI64(res.totalBuyerFeeFixed, res.totalSellerFeeFixed, feeSum) ||
          !econ_v2_detail::CheckedAddI64(res.attributedCarrierRevenueFixed, res.unattributedCarrierFeeFixed,
                                         carrierSum)) {
        res.status = EconomyV2Status::Overflow;
        return res;
      }
      const int64_t e1 = spread - feeSum;
      const int64_t e2 = feeSum - res.totalLegFeesFixed;
      const int64_t e3 = res.totalLegFeesFixed - carrierSum;
      if (e1 != 0 || e2 != 0 || e3 != 0) {
        res.moneyBalanceErrorFixed = (e1 != 0) ? e1 : ((e2 != 0) ? e2 : e3);
      }
    }

    // ---- Compute deterministic 64-bit FNV-1a planDigest ----
    {
      econ_v2_detail::Fnv1a64 d;
      d.MixU64(res.weekIndex);
      d.MixI64(res.conservationErrorMilli);
      d.MixI64(res.moneyBalanceErrorFixed);
      d.MixI64(res.warehouseInTransitErrorMilli);
      d.MixI64(res.totalBuyerPaidFixed);
      d.MixI64(res.totalSellerReceivedFixed);
      d.MixI64(res.attributedCarrierRevenueFixed);
      d.MixI64(res.unattributedCarrierFeeFixed);
      d.MixI64(res.unverifiedSeaEstimatedMilli);

      for (const auto& sm : res.stateMetrics) {
        d.MixU32(sm.stateId);
        d.MixU32(sm.marketId);
        d.MixI64(sm.totalCapMilli);
        d.MixI64(sm.seaCapMilli);
        d.MixI64(sm.cartFloorCapMilli);
        d.MixI64(sm.rawTransportLaFixed);
        d.MixI64(sm.effectiveSupplySecurityFixed);
        d.MixI64(sm.effectiveOutputCapFixed);
      }
      for (const auto& sgm : res.stateGoodMetrics) {
        d.MixU32(sgm.stateId);
        d.MixStr(sgm.goodKey);
        d.MixI64(sgm.originPriceFixed);
        d.MixI64(sgm.capOutboundReachableMilli);
        d.MixI64(sgm.actualUsedMilli);
        d.MixI64(sgm.unsoldSurplusMilli);
        d.MixI64(sgm.unmetDemandMilli);
        d.MixI64(sgm.weightedBuyerLandedPriceFixed);
        d.MixI64(sgm.inTransitInboundIntakeMilli);
      }
      for (const auto& sh : res.committedShipments) {
        d.MixU32(sh.marketId);
        d.MixStr(sh.goodKey);
        d.MixU32(sh.srcStateId);
        d.MixU32(sh.dstStateId);
        d.MixI64(sh.initialQuantityMilli);
        d.MixI64(sh.unitOriginPriceFixed);
        d.MixI64(sh.buyerPaidFixed);
        d.MixI64(sh.sellerReceivedFixed);
        d.MixI64(sh.attributedCarrierFeeFixed);
        d.MixI64(sh.unattributedCarrierFeeFixed);
        d.MixBool(sh.isWarehouseIntake);
        d.MixBool(sh.usedEmergencyCart);
        for (const auto& lg : sh.legs) {
          d.MixU64(lg.edgeId);
          d.MixU32(lg.fromStateId);
          d.MixU32(lg.toStateId);
          d.MixByte(static_cast<uint8_t>(lg.mode));
          d.MixI64(lg.feeFixed);
          d.MixI64(lg.handlingFeeFixed);
          d.MixBool(lg.operatorKnown);
        }
      }
      for (const auto& wc : res.warehouseCommits) {
        d.MixU32(wc.stateId);
        d.MixStr(wc.goodKey);
        d.MixI64(wc.actualLocalReleaseMilli);
        d.MixI64(wc.actualExportReleaseMilli);
        d.MixI64(wc.actualLocalSurplusIntakeMilli);
        d.MixI64(wc.actualCrossStateArrivedIntakeMilli);
        d.MixI64(wc.actualCrossStateShippedIntakeMilli);
        d.MixI64(wc.actualCrossStateTransitLossMilli);
        d.MixI64(wc.weightedIntakeCostFixed);
      }
      res.planDigest = d.h;
      stRef.lastPlanDigest = d.h;
    }

    // Commit transactional state only on full success.
    state = std::move(workingState);
    return res;
  }
};

} // namespace v3::econ_v2

#pragma once
#include "freight.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace v3 {

enum class ShadowTransportMode : uint8_t {
  Rail = 0,
  Road = 1,
  River = 2,
  Coastal = 3,
  Count = 4
};

inline constexpr size_t kShadowTransportModeCount =
    static_cast<size_t>(ShadowTransportMode::Count);

inline const char* ShadowModeName(ShadowTransportMode mode) {
  switch (mode) {
    case ShadowTransportMode::Rail: return "rail";
    case ShadowTransportMode::Road: return "road";
    case ShadowTransportMode::River: return "river";
    case ShadowTransportMode::Coastal: return "coastal";
    default: return "unknown";
  }
}

inline std::optional<ShadowTransportMode> ParseShadowMode(std::string_view name) {
  std::string lower;
  lower.reserve(name.size());
  for (char c : name) {
    lower.push_back((c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c);
  }
  if (lower == "rail" || lower == "railway") return ShadowTransportMode::Rail;
  if (lower == "road" || lower == "wagon") return ShadowTransportMode::Road;
  if (lower == "river" || lower == "inland_water") return ShadowTransportMode::River;
  if (lower == "coastal" || lower == "sea") return ShadowTransportMode::Coastal;
  return std::nullopt;
}

// Physical transport characteristics per goods order.
// Unknown or workshop goods automatically fall back to k=1.0 and zero loss.
struct GoodsPhysicalProfile {
  std::string category = "unknown";
  double weight = 1.0;
  double volume = 1.0;
  double storageLossRatePerWeek = 0.0; // [0, 1)
  double transitLossRatePerWeek = 0.0; // [0, 1)
  bool known = false;
  bool operator==(const GoodsPhysicalProfile&) const = default;
};

// Configurable transport parameters for each domestic carriage mode.
// Default values are uncalibrated trial assumptions (ECONOMY_PROPOSAL.md §7).
struct ShadowModeParams {
  double ratePerCapacityPerDistance = 0.05; // GBP per capacity unit per distance unit
  double fixedHandlingFeeGbp = 0.0;         // GBP per capacity unit charged once per leg
  uint32_t transitWeeks = 1;                // integer game weeks in transit
  bool operatorKnownByDefault = false;      // false -> simulatedOnly unless caller verifies operator
  bool operator==(const ShadowModeParams&) const = default;
};

struct ShadowEconomyConfig {
  double stdWeight = 1.0;
  double stdVolume = 1.0;
  uint32_t stockTargetWeeks = 2;       // ECONOMY_PROPOSAL.md §3 default
  uint32_t maxRerouteRounds = 8;       // deterministic residual multi-mode passes
  double servicePerCapPer100Dist = 0.5; // economy_c_trans base (uncalibrated)
  std::array<ShadowModeParams, kShadowTransportModeCount> modes{{
      ShadowModeParams{0.020, 0.00, 1, true},  // Rail
      ShadowModeParams{0.050, 0.00, 2, false}, // Road
      ShadowModeParams{0.025, 0.00, 2, false}, // River
      ShadowModeParams{0.020, 0.10, 3, false}, // Coastal
  }};
  std::map<std::string, GoodsPhysicalProfile> goodsOverrides;

  const ShadowModeParams& Mode(ShadowTransportMode mode) const {
    const size_t idx = static_cast<size_t>(mode);
    return modes[idx < kShadowTransportModeCount ? idx : size_t(ShadowTransportMode::Road)];
  }

  ShadowModeParams& Mode(ShadowTransportMode mode) {
    const size_t idx = static_cast<size_t>(mode);
    return modes[idx < kShadowTransportModeCount ? idx : size_t(ShadowTransportMode::Road)];
  }

  // Capacity units consumed per traded goods order: k = max(weight/stdWeight, volume/stdVolume).
  double CapacityFactor(const GoodsPhysicalProfile& p) const {
    const double sw = (std::isfinite(stdWeight) && stdWeight > 0.0) ? stdWeight : 1.0;
    const double sv = (std::isfinite(stdVolume) && stdVolume > 0.0) ? stdVolume : 1.0;
    const double w = (std::isfinite(p.weight) && p.weight > 0.0) ? p.weight : sw;
    const double v = (std::isfinite(p.volume) && p.volume > 0.0) ? p.volume : sv;
    const double k = std::max(w / sw, v / sv);
    return (std::isfinite(k) && k > 0.0) ? k : 1.0;
  }

  bool operator==(const ShadowEconomyConfig&) const = default;
};

inline GoodsPhysicalProfile DefaultFallbackGoodsProfile() {
  return GoodsPhysicalProfile{"unknown", 1.0, 1.0, 0.0, 0.0, false};
}

inline const std::map<std::string, GoodsPhysicalProfile>& DefaultGoodsPhysicalTable() {
  static const std::map<std::string, GoodsPhysicalProfile> kTable{
      // Heavy industrial & raw bulk goods (weight-bound).
      {"coal", {"bulk_heavy", 1.6, 1.0, 0.0, 0.0, true}},
      {"iron", {"bulk_heavy", 1.8, 0.8, 0.0, 0.0, true}},
      {"lead", {"bulk_heavy", 1.9, 0.8, 0.0, 0.0, true}},
      {"sulfur", {"bulk_heavy", 1.5, 0.9, 0.0, 0.0, true}},
      {"steel", {"bulk_heavy", 1.7, 0.9, 0.0, 0.0, true}},
      {"tools", {"bulk_heavy", 1.3, 1.0, 0.0, 0.0, true}},
      {"engines", {"bulk_heavy", 2.0, 1.6, 0.0, 0.0, true}},
      {"oil", {"bulk_heavy", 1.3, 1.1, 0.0, 0.005, true}},
      {"rubber", {"bulk_heavy", 1.0, 1.1, 0.0, 0.0, true}},
      {"wood", {"bulk_heavy", 1.4, 1.3, 0.0, 0.0, true}},
      {"hardwood", {"bulk_heavy", 1.5, 1.3, 0.0, 0.0, true}},
      {"fertilizer", {"bulk_heavy", 1.3, 1.0, 0.002, 0.002, true}},
      {"explosives", {"bulk_heavy", 1.2, 1.0, 0.0, 0.005, true}},
      {"glass", {"bulk_heavy", 1.1, 1.4, 0.0, 0.01, true}},
      {"small_arms", {"bulk_heavy", 1.1, 1.0, 0.0, 0.0, true}},
      {"artillery", {"bulk_heavy", 2.2, 1.8, 0.0, 0.0, true}},
      {"ammunition", {"bulk_heavy", 1.4, 0.9, 0.0, 0.0, true}},
      {"tanks", {"bulk_heavy", 2.8, 2.2, 0.0, 0.0, true}},
      {"manowars", {"bulk_heavy", 2.5, 2.5, 0.0, 0.0, true}},
      {"ironclads", {"bulk_heavy", 3.0, 2.5, 0.0, 0.0, true}},
      {"aeroplanes", {"light_bulky", 1.5, 2.4, 0.0, 0.0, true}},
      {"automobiles", {"bulk_heavy", 1.8, 2.0, 0.0, 0.0, true}},
      {"telephones", {"light_bulky", 0.8, 1.0, 0.0, 0.0, true}},
      {"radios", {"light_bulky", 0.8, 1.0, 0.0, 0.0, true}},
      {"dye", {"bulk_heavy", 0.9, 0.9, 0.0, 0.0, true}},
      {"gold", {"bulk_heavy", 1.5, 0.5, 0.0, 0.0, true}},
      {"opium", {"dry_staple", 0.6, 0.6, 0.002, 0.002, true}},

      // Dry staples & textiles.
      {"grain", {"dry_staple", 1.2, 1.2, 0.005, 0.005, true}},
      {"sugar", {"dry_staple", 1.1, 1.0, 0.003, 0.003, true}},
      {"coffee", {"dry_staple", 0.9, 1.0, 0.002, 0.002, true}},
      {"tea", {"dry_staple", 0.8, 1.2, 0.002, 0.002, true}},
      {"tobacco", {"dry_staple", 0.8, 1.2, 0.003, 0.003, true}},
      {"fabric", {"dry_staple", 0.8, 1.2, 0.0, 0.0, true}},
      {"silk", {"dry_staple", 0.6, 1.0, 0.0, 0.0, true}},

      // Light, bulky manufactured goods (volume-bound).
      {"clothes", {"light_bulky", 0.6, 1.5, 0.0, 0.0, true}},
      {"luxury_clothes", {"light_bulky", 0.6, 1.6, 0.0, 0.0, true}},
      {"furniture", {"light_bulky", 0.9, 2.0, 0.0, 0.0, true}},
      {"luxury_furniture", {"light_bulky", 1.0, 2.2, 0.0, 0.0, true}},
      {"paper", {"light_bulky", 0.9, 1.3, 0.0, 0.0, true}},
      {"porcelain", {"light_bulky", 0.9, 1.5, 0.0, 0.01, true}},

      // Perishables (storage and transit decay).
      {"meat", {"perishable", 1.1, 1.1, 0.04, 0.06, true}},
      {"fish", {"perishable", 1.1, 1.1, 0.05, 0.08, true}},
      {"fruit", {"perishable", 1.0, 1.2, 0.04, 0.06, true}},
      {"groceries", {"perishable", 1.0, 1.2, 0.015, 0.02, true}},
      {"liquor", {"perishable", 1.2, 1.3, 0.002, 0.005, true}},
      {"wine", {"perishable", 1.2, 1.3, 0.002, 0.005, true}},

      // Local-only / service goods (excluded from cargo routing when localOnly).
      {"transportation", {"service", 1.0, 1.0, 0.0, 0.0, true}},
      {"electricity", {"service", 1.0, 1.0, 0.0, 0.0, true}},
      {"services", {"service", 1.0, 1.0, 0.0, 0.0, true}},
      {"merchant_marine", {"service", 1.0, 1.0, 0.0, 0.0, true}},
  };
  return kTable;
}

inline GoodsPhysicalProfile SanitizeGoodsProfile(GoodsPhysicalProfile p) {
  if (!std::isfinite(p.weight) || p.weight <= 0.0) p.weight = 1.0;
  if (!std::isfinite(p.volume) || p.volume <= 0.0) p.volume = 1.0;
  if (!std::isfinite(p.storageLossRatePerWeek) || p.storageLossRatePerWeek < 0.0) {
    p.storageLossRatePerWeek = 0.0;
  } else if (p.storageLossRatePerWeek >= 1.0) {
    p.storageLossRatePerWeek = 0.999999;
  }
  if (!std::isfinite(p.transitLossRatePerWeek) || p.transitLossRatePerWeek < 0.0) {
    p.transitLossRatePerWeek = 0.0;
  } else if (p.transitLossRatePerWeek >= 1.0) {
    p.transitLossRatePerWeek = 0.999999;
  }
  return p;
}

inline GoodsPhysicalProfile ResolveGoodsProfile(const std::string& goodKey,
                                                const ShadowEconomyConfig& config = {}) {
  if (auto ov = config.goodsOverrides.find(goodKey); ov != config.goodsOverrides.end()) {
    auto p = SanitizeGoodsProfile(ov->second);
    p.known = true;
    return p;
  }
  const auto& table = DefaultGoodsPhysicalTable();
  if (auto it = table.find(goodKey); it != table.end()) {
    return it->second;
  }
  return DefaultFallbackGoodsProfile();
}

inline double ResolveGoodsCapacityFactor(const FreightGood& good,
                                         const ShadowEconomyConfig& config = {}) {
  return config.CapacityFactor(ResolveGoodsProfile(good.key, config));
}

inline int64_t ApplyLossRateMilli(int64_t quantityMilli, double lossRate) {
  if (quantityMilli <= 0 || !std::isfinite(lossRate) || lossRate <= 0.0) return 0;
  if (lossRate >= 1.0) return quantityMilli;
  const double prod = double(quantityMilli) * lossRate;
  const double eps = 1e-12 * std::max(1.0, prod);
  const double raw = std::floor(prod + eps);
  if (!std::isfinite(raw) || raw <= 0.0) return 0;
  if (raw >= double(quantityMilli)) return quantityMilli;
  return static_cast<int64_t>(raw);
}

inline int64_t ApplyCompoundedTransitLossMilli(int64_t quantityMilli, double weeklyRate,
                                               uint64_t elapsedWeeks) {
  if (quantityMilli <= 0 || elapsedWeeks == 0 || !std::isfinite(weeklyRate) || weeklyRate <= 0.0) {
    return 0;
  }
  if (weeklyRate >= 1.0) return quantityMilli;
  const double survive = std::pow(1.0 - weeklyRate, double(elapsedWeeks));
  if (!std::isfinite(survive) || survive <= 0.0) return quantityMilli;
  if (survive >= 1.0) return 0;
  return ApplyLossRateMilli(quantityMilli, 1.0 - survive);
}

inline double ComputeCapacityUnits(int64_t quantityMilli, double capacityFactor) {
  if (quantityMilli <= 0 || !std::isfinite(capacityFactor) || capacityFactor <= 0.0) return 0.0;
  return (double(quantityMilli) / double(kQuantityScale)) * capacityFactor;
}

namespace shadow_cfg_detail {

inline std::string Trim(std::string_view s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
  return std::string(s.substr(a, b - a));
}

inline std::string Lower(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
  }
  return s;
}

inline std::optional<double> ParseDouble(const std::string& s) {
  if (s.empty()) return std::nullopt;
  char* end = nullptr;
  const double v = std::strtod(s.c_str(), &end);
  if (!end || end != s.c_str() + s.size() || !std::isfinite(v)) return std::nullopt;
  return v;
}

inline std::optional<uint32_t> ParseU32(const std::string& s) {
  if (s.empty() || s[0] == '-') return std::nullopt;
  char* end = nullptr;
  const unsigned long v = std::strtoul(s.c_str(), &end, 10);
  if (!end || end != s.c_str() + s.size() || v > UINT32_MAX) return std::nullopt;
  return static_cast<uint32_t>(v);
}

inline std::optional<bool> ParseBool(const std::string& s) {
  const std::string l = Lower(s);
  if (l == "1" || l == "true" || l == "yes" || l == "on") return true;
  if (l == "0" || l == "false" || l == "no" || l == "off") return false;
  return std::nullopt;
}

} // namespace shadow_cfg_detail

// Pure key=value parser for overriding shadow economy physical/mode settings.
// Strips optional UTF-8 BOM, ignores blank lines and #/; comments, never throws.
inline ShadowEconomyConfig ParseShadowEconomyConfig(
    std::string_view text, ShadowEconomyConfig base = {},
    std::vector<std::string>* warnings = nullptr) {
  if (text.size() >= 3 &&
      uint8_t(text[0]) == 0xEF && uint8_t(text[1]) == 0xBB && uint8_t(text[2]) == 0xBF) {
    text.remove_prefix(3);
  }
  auto warn = [&](const std::string& msg) {
    if (warnings) warnings->push_back(msg);
  };
  size_t pos = 0;
  size_t lineNo = 0;
  while (pos <= text.size()) {
    const size_t nl = text.find('\n', pos);
    const std::string_view rawLine = (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
    ++lineNo;
    const std::string line = shadow_cfg_detail::Trim(rawLine);
    if (!line.empty() && line[0] != '#' && line[0] != ';' && line[0] != '[') {
      const size_t eq = line.find('=');
      if (eq == std::string::npos) {
        warn("line " + std::to_string(lineNo) + ": missing '='");
      } else {
        const std::string key = shadow_cfg_detail::Lower(shadow_cfg_detail::Trim(line.substr(0, eq)));
        const std::string val = shadow_cfg_detail::Trim(line.substr(eq + 1));
        if (key == "shadow_std_weight") {
          if (auto d = shadow_cfg_detail::ParseDouble(val); d && *d > 0.0) base.stdWeight = *d;
          else warn("invalid shadow_std_weight: " + val);
        } else if (key == "shadow_std_volume") {
          if (auto d = shadow_cfg_detail::ParseDouble(val); d && *d > 0.0) base.stdVolume = *d;
          else warn("invalid shadow_std_volume: " + val);
        } else if (key == "shadow_stock_target_weeks") {
          if (auto u = shadow_cfg_detail::ParseU32(val); u && *u <= 520) base.stockTargetWeeks = *u;
          else warn("invalid shadow_stock_target_weeks: " + val);
        } else if (key == "shadow_max_reroute_rounds") {
          if (auto u = shadow_cfg_detail::ParseU32(val); u && *u >= 1 && *u <= 64) base.maxRerouteRounds = *u;
          else warn("invalid shadow_max_reroute_rounds: " + val);
        } else if (key == "economy_c_trans") {
          if (auto d = shadow_cfg_detail::ParseDouble(val); d && *d > 0.0) base.servicePerCapPer100Dist = *d;
          else warn("invalid economy_c_trans: " + val);
        } else if (key.rfind("shadow_mode_", 0) == 0) {
          const std::string rest = key.substr(12);
          const size_t us = rest.find('_');
          if (us != std::string::npos) {
            const auto mode = ParseShadowMode(rest.substr(0, us));
            const std::string field = rest.substr(us + 1);
            if (mode) {
              auto& mp = base.Mode(*mode);
              if (field == "rate") {
                if (auto d = shadow_cfg_detail::ParseDouble(val); d && *d >= 0.0) mp.ratePerCapacityPerDistance = *d;
                else warn("invalid " + key + ": " + val);
              } else if (field == "handling") {
                if (auto d = shadow_cfg_detail::ParseDouble(val); d && *d >= 0.0) mp.fixedHandlingFeeGbp = *d;
                else warn("invalid " + key + ": " + val);
              } else if (field == "transit_weeks") {
                if (auto u = shadow_cfg_detail::ParseU32(val); u && *u <= 520) mp.transitWeeks = *u;
                else warn("invalid " + key + ": " + val);
              } else if (field == "operator_known") {
                if (auto b = shadow_cfg_detail::ParseBool(val)) mp.operatorKnownByDefault = *b;
                else warn("invalid " + key + ": " + val);
              }
            }
          }
        } else if (key.rfind("shadow_good_", 0) == 0) {
          const std::string rest = key.substr(12);
          static constexpr std::array<std::string_view, 4> kSuffixes{
              "_storage_loss", "_transit_loss", "_weight", "_volume"};
          for (const auto suf : kSuffixes) {
            if (rest.size() > suf.size() &&
                rest.compare(rest.size() - suf.size(), suf.size(), suf) == 0) {
              const std::string goodKey = rest.substr(0, rest.size() - suf.size());
              auto& prof = base.goodsOverrides.try_emplace(goodKey, ResolveGoodsProfile(goodKey, base)).first->second;
              prof.known = true;
              const auto d = shadow_cfg_detail::ParseDouble(val);
              if (suf == "_weight") {
                if (d && *d > 0.0) prof.weight = *d;
                else warn("invalid " + key + ": " + val);
              } else if (suf == "_volume") {
                if (d && *d > 0.0) prof.volume = *d;
                else warn("invalid " + key + ": " + val);
              } else if (suf == "_storage_loss") {
                if (d && *d >= 0.0 && *d < 1.0) prof.storageLossRatePerWeek = *d;
                else warn("invalid " + key + ": " + val);
              } else if (suf == "_transit_loss") {
                if (d && *d >= 0.0 && *d < 1.0) prof.transitLossRatePerWeek = *d;
                else warn("invalid " + key + ": " + val);
              }
              break;
            }
          }
        }
      }
    }
    if (nl == std::string_view::npos) break;
    pos = nl + 1;
  }
  return base;
}

} // namespace v3

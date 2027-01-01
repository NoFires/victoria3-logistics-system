#pragma once
#include "freight.h"
#include <algorithm>
#include <cmath>

#include <limits>

namespace v3 {

struct DomesticQuoteTotals {
  int64_t quantityMilli=0,goodsFixed=0,buyerPaidFixed=0,sellerReceivedFixed=0;
  uint32_t quoted=0,skipped=0;
  uint32_t mixedCount=0,estimatedCount=0;
  uint32_t skippedNoShare=0,skippedNoRoute=0,skippedEmpty=0,skippedUnpriced=0,skippedFractional=0;
  double remainderMilli=0.0;
};

// 1.15.3 default supply curve. The 75% price range is independent of MAPI.
inline std::optional<int64_t> DomesticPriceFixed(int64_t base, __int128 buy, __int128 sell) {
  // Restoring the international remainder scales a full milli-order counter by 100.
  constexpr __int128 limit = __int128(INT64_MAX) * 100 + 99;
  if (base <= 0 || buy < 0 || sell < 0 || buy > limit || sell > limit) return {};
  if (buy == sell) return base;
  const auto lo = std::min(buy, sell), hi = std::max(buy, sell);
  const auto ratio = lo ? std::min<__int128>(100000, __int128(hi - lo) * 100000 / lo) : 100000;
  const auto delta = (__int128(base) * 75000 / 100000) * ratio / 100000;
  const auto value = buy > sell ? base + delta : base - delta;
  if (value > INT64_MAX) return {};
  return int64_t(value);
}

// Pre-match external orders in one connected market for one good. Only round after smoothing.
inline std::optional<int64_t> NextFreightBuyerShareFixed(
    int64_t demandMilli, int64_t supplyMilli, std::optional<int64_t> previousShareFixed = {}) {
  if (demandMilli < 0 || supplyMilli < 0 ||
      (previousShareFixed && (*previousShareFixed < 0 || *previousShareFixed > 100000))) return {};
  if (!demandMilli || !supplyMilli) return previousShareFixed;
  __int128 numerator = __int128(demandMilli) * 100000;
  __int128 denominator = __int128(demandMilli) + supplyMilli;
  if (previousShareFixed) {
    numerator += *previousShareFixed * denominator;
    denominator *= 2;
  }
  return int64_t((numerator + denominator / 2) / denominator);
}

// One lossless lot. The caller reserves its budget and supplies the locked origin price.
struct FreightQuoteInput {
  int64_t quantityMilli = 0;
  int64_t unitPriceFixed = 0, feeFixed = 0;
  int64_t buyerBudgetFixed = 0, sellerCostsFixed = 0;
  int64_t buyerShareFixed = 50000;
  bool adjustable = true;
};

struct FreightQuote {
  int64_t goodsFixed, buyerFeeFixed, sellerFeeFixed;
  int64_t buyerPaidFixed, sellerReceivedFixed;
  int64_t quantityMilli;
};

inline std::optional<FreightQuote> QuoteFreight(const FreightQuoteInput& lot) {
  if (lot.quantityMilli <= 0 || lot.unitPriceFixed <= 0 || lot.feeFixed < 0 ||
      lot.buyerBudgetFixed < 0 || lot.sellerCostsFixed < 0 ||
      lot.buyerShareFixed < 0 || lot.buyerShareFixed > 100000) return {};
  const auto value = (__int128(lot.quantityMilli) * lot.unitPriceFixed + kQuantityScale / 2) / kQuantityScale;
  if (!value || value > lot.buyerBudgetFixed || value < lot.sellerCostsFixed) return {};
  const auto goods = int64_t(value);
  const auto lower = std::max<int64_t>(0, lot.feeFixed - (goods - lot.sellerCostsFixed));
  const auto upper = std::min(lot.feeFixed, lot.buyerBudgetFixed - goods);
  if (lower > upper) return {};
  const auto target = int64_t((__int128(lot.buyerShareFixed) * lot.feeFixed + 50000) / 100000);
  const auto buyer = std::clamp(target, lower, upper);
  if (!lot.adjustable && buyer != target) return {};
  const auto seller = lot.feeFixed - buyer;
  return FreightQuote{goods, buyer, seller, goods + buyer, goods - seller, lot.quantityMilli};
}

// Lossless delivery. Quantity is the original order. Fees and costs cover only
// the carried portion. Do not round fractional milli-orders independently across lots.
inline std::optional<int64_t> CarriedQuantityMilli(int64_t ordered, double requestedFreight, double carriedFreight) {
  if (ordered <= 0 || !std::isfinite(requestedFreight) || !std::isfinite(carriedFreight) ||
      carriedFreight <= 0 || carriedFreight > requestedFreight) return {};
  if (carriedFreight < requestedFreight) {
    if (ordered > (int64_t{1} << 53)) return {};
    const double whole = std::round(double(ordered) * (carriedFreight / requestedFreight));
    if (whole <= 0 || whole >= ordered) return {};
    // Compare the cross products before rounding can hide a fractional milli-order.
    const double product = whole * requestedFreight;
    if (!std::isfinite(product)) return {};
    const double error = std::fma(double(ordered), carriedFreight, -product)
                       - std::fma(whole, requestedFreight, -product);
    if (std::abs(error) > 1e-7 * requestedFreight) return {};
    return int64_t(whole);
  }
  return ordered;
}

inline std::optional<FreightQuote> QuoteCarriedFreight(FreightQuoteInput lot,
                                                       double requestedFreight, double carriedFreight) {
  const auto quantity = CarriedQuantityMilli(lot.quantityMilli, requestedFreight, carriedFreight);
  if (!quantity) return {};
  lot.quantityMilli = *quantity;
  return QuoteFreight(lot);
}

struct DeterministicCarriedQuantity {
  int64_t quantityMilli = 0;
  // Non-negative rounding residual in milli-orders; sum(quantityMilli + remainderMilli) == exact.
  double remainderMilli = 0.0;
  bool exact = true;
  bool clamped = false;
};

// Deterministic floor-based partial delivery preserving exact milli-order remainders.
// Clamps only tiny floating-point overshoots (<= 4 ULPs) to requestedFreight; rejects larger overshoots.
inline std::optional<DeterministicCarriedQuantity> CarriedQuantityMilliDeterministic(
    int64_t ordered, double requestedFreight, double carriedFreight) {
  if (ordered <= 0 || !std::isfinite(requestedFreight) || requestedFreight <= 0.0 ||
      !std::isfinite(carriedFreight) || carriedFreight <= 0.0) return {};
  bool clamped = false;
  if (carriedFreight > requestedFreight) {
    const double tol = 4.0 * std::numeric_limits<double>::epsilon() * requestedFreight;
    if (carriedFreight - requestedFreight > tol) return {};
    carriedFreight = requestedFreight;
    clamped = true;
  }
  if (carriedFreight == requestedFreight) {
    return DeterministicCarriedQuantity{ordered, 0.0, true, clamped};
  }
  if (ordered > (int64_t{1} << 53)) return {};
  const double scaled = double(ordered) * (carriedFreight / requestedFreight);
  if (!std::isfinite(scaled)) return {};
  const double nearest = std::round(scaled);
  double chosen = std::floor(scaled);
  bool exact = false;
  if (nearest >= 0.0 && nearest <= double(ordered)) {
    const double prod = nearest * requestedFreight;
    if (!std::isfinite(prod)) return {};
    const double err = std::fma(double(ordered), carriedFreight, -prod)
                     - std::fma(nearest, requestedFreight, -prod);
    if (std::abs(err) <= 1e-9 * requestedFreight) {
      chosen = nearest;
      exact = true;
    }
  }
  if (chosen < 0.0 || chosen > double(ordered)) return {};
  const double prod = chosen * requestedFreight;
  const double errFreight = std::fma(double(ordered), carriedFreight, -prod)
                          - std::fma(chosen, requestedFreight, -prod);
  const double remMilli = exact ? 0.0 : std::max(0.0, errFreight / requestedFreight);
  return DeterministicCarriedQuantity{int64_t(chosen), remMilli, exact, clamped};
}

inline std::optional<FreightQuote> QuoteCarriedFreightDeterministic(
    FreightQuoteInput lot, double requestedFreight, double carriedFreight,
    double* outRemainderMilli = nullptr, bool* outClamped = nullptr) {
  const auto quantity = CarriedQuantityMilliDeterministic(lot.quantityMilli, requestedFreight, carriedFreight);
  if (!quantity || quantity->quantityMilli <= 0) return {};
  lot.quantityMilli = quantity->quantityMilli;
  auto quote = QuoteFreight(lot);
  if (!quote) return {};
  if (outRemainderMilli) *outRemainderMilli = quantity->remainderMilli;
  if (outClamped) *outClamped = quantity->clamped;
  return quote;
}

} // namespace v3

#pragma once
#include "freight.h"
#include <algorithm>

namespace v3 {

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
  return FreightQuote{goods, buyer, seller, goods + buyer, goods - seller};
}

} // namespace v3

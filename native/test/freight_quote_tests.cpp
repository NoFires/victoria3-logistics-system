#include "freight_quote.h"
#include <cstdio>
#include <cstdlib>

using namespace v3;

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); std::exit(1); } } while (0)

int main() {
  constexpr int64_t pound = 100000, unit = kQuantityScale;
  CHECK(DomesticPriceFixed(20*pound,100,100)==20*pound);
  const __int128 full = __int128(INT64_MAX) * 100;
  CHECK(DomesticPriceFixed(20*pound,full+75,full+75)==20*pound);
  CHECK(DomesticPriceFixed(20*pound,full/2,full)==5*pound);
  CHECK(!DomesticPriceFixed(20*pound,full+100,full));
  CHECK(DomesticPriceFixed(20*pound,150,100)==2750000);
  CHECK(DomesticPriceFixed(20*pound,100,150)==1250000);
  CHECK(DomesticPriceFixed(20*pound,0,100)==5*pound);
  CHECK(DomesticPriceFixed(20*pound,1,0)==35*pound);
  CHECK(!DomesticPriceFixed(0,1,1) && !DomesticPriceFixed(pound,-1,1));
  CHECK(!DomesticPriceFixed(INT64_MAX,2,1));
  CHECK(DomesticPriceFixed(20*pound,0,0)==20*pound);
  const auto share = NextFreightBuyerShareFixed(150 * unit, 100 * unit);
  CHECK(share == 60000);
  CHECK(NextFreightBuyerShareFixed(1, 3) == 25000);
  CHECK(NextFreightBuyerShareFixed(1, 1) == 50000);
  CHECK(NextFreightBuyerShareFixed(3, 1) == 75000);
  for (int refresh = 0; refresh < 3; ++refresh)
    CHECK(NextFreightBuyerShareFixed(3, 1, 50000) == 62500);
  CHECK(NextFreightBuyerShareFixed(1, 3, 62500) == 43750);
  CHECK(NextFreightBuyerShareFixed(2, 1, 50000) == 58333);
  CHECK(NextFreightBuyerShareFixed(0, 100, share) == share);
  CHECK(NextFreightBuyerShareFixed(100, 0, share) == share);
  CHECK(!NextFreightBuyerShareFixed(0, 0));
  CHECK(!NextFreightBuyerShareFixed(-1, 1, share));
  CHECK(!NextFreightBuyerShareFixed(1, 1, 100001));
  CHECK(NextFreightBuyerShareFixed(INT64_MAX, INT64_MAX, 50000) == 50000);

  // R308: the same 100 units of coal at 27.50, with rail and road fees paid once.
  FreightQuoteInput lot{100 * unit, 2750000, (20 * 2 + 80 * 5) * pound, 3200 * pound, 0, *share};
  auto checkBill = [&](int64_t paid, int64_t received) {
    const auto q = QuoteFreight(lot);
    CHECK(q && q->goodsFixed == 2750 * pound);
    CHECK(q->buyerPaidFixed == paid * pound && q->sellerReceivedFixed == received * pound);
    CHECK(q->buyerFeeFixed + q->sellerFeeFixed == lot.feeFixed);
    CHECK(q->buyerPaidFixed - q->sellerReceivedFixed == lot.feeFixed);
  };
  checkBill(3014, 2574);
  const auto half = QuoteCarriedFreight(lot, 200, 100);
  CHECK(half && half->goodsFixed == 1375 * pound && half->buyerPaidFixed - half->sellerReceivedFixed == lot.feeFixed);
  CHECK(!QuoteCarriedFreight(lot, 100, 0));
  CHECK(!QuoteCarriedFreight(lot, 100, 101));
  CHECK(!QuoteCarriedFreight(lot, 0, 1));
  CHECK(!QuoteCarriedFreight(lot, NAN, 1));
  CHECK(!QuoteCarriedFreight(lot, 100, INFINITY));
  // Two deliveries of half a milli-order must not turn into two billable milli-orders.
  CHECK(!QuoteCarriedFreight({1, pound, 0, pound}, .001, .0005));
  CHECK(!QuoteCarriedFreight({INT64_MAX, pound, 0, INT64_MAX}, 2, 1));
  // The rounded double for this three-quarter load hides a quarter milli-order.
  constexpr int64_t large = int64_t{1} << 53;
  CHECK(!QuoteCarriedFreight({large - 1, 1, 0, INT64_MAX}, 4, 3));
  CHECK(QuoteCarriedFreight({large, 1, 0, INT64_MAX}, 4, 3));
  lot.adjustable = false;
  lot.buyerShareFixed = 100000;
  checkBill(3190, 2750);
  lot.buyerShareFixed = 75000;
  checkBill(3080, 2640);
  lot.buyerBudgetFixed = 3100 * pound;
  lot.sellerCostsFixed = 2630 * pound;
  lot.buyerShareFixed = 100000;
  CHECK(!QuoteFreight(lot));
  lot.adjustable = true;
  lot.buyerShareFixed = *share;
  checkBill(3070, 2630);
  lot.sellerCostsFixed = 2670 * pound;
  CHECK(!QuoteFreight(lot));
  lot.sellerCostsFixed = 0;
  lot.buyerBudgetFixed = 2950 * pound;
  checkBill(2950, 2510);
  lot.feeFixed = (60 * 2 + 40 * 5) * pound;
  checkBill(2942, 2622);

  const auto rail = QuoteFreight({20 * unit, 2750000, 40 * pound, 3014 * pound, 0, *share});
  CHECK(rail && rail->buyerPaidFixed == 574 * pound);
  const auto road = QuoteFreight({80 * unit, 2750000, 400 * pound, 3014 * pound - rail->buyerPaidFixed, 0, *share});
  CHECK(road && rail->buyerPaidFixed + road->buyerPaidFixed == 3014 * pound);
  CHECK(rail->sellerReceivedFixed + road->sellerReceivedFixed == 2574 * pound);

  // Of 100 consumed, only the 30 purchased externally incur freight.
  const auto mixed = QuoteFreight({(100 - 70) * unit, 27 * pound, 30 * 2 * pound, 900 * pound, 0, *share});
  CHECK(mixed && mixed->buyerPaidFixed == 846 * pound && mixed->sellerReceivedFixed == 786 * pound);
  CHECK(!QuoteFreight({unit, 30 * pound, 2 * pound, 3050000, 2950000}));
  CHECK(!QuoteFreight({unit, 5, 0, 4, 0}));
  CHECK(!QuoteFreight({unit, 5, 0, 5, 6}));
  CHECK(!QuoteFreight({0, 1, 1, 20, 0}));
  CHECK(!QuoteFreight({unit, 0, 1, 20, 0}));
  CHECK(!QuoteFreight({unit, 5, -1, 20, 0}));
  CHECK(!QuoteFreight({unit, 5, 1, -1, 0}));
  CHECK(!QuoteFreight({unit, 5, 1, 20, -1}));
  CHECK(!QuoteFreight({unit, 5, 1, 20, 0, -1}));
  const auto local = QuoteFreight({unit, 5, 0, 5, 5});
  CHECK(local && local->buyerPaidFixed == 5 && local->sellerReceivedFixed == 5);
  const auto rounded = QuoteFreight({unit / 2, 5, 3, 5, 0});
  CHECK(rounded && rounded->goodsFixed == 3 && rounded->buyerFeeFixed == 2 && rounded->sellerFeeFixed == 1);
  CHECK(!QuoteFreight({INT64_MAX, INT64_MAX, 0, INT64_MAX, 0}));
  CHECK(!QuoteFreight({unit, INT64_MAX, 1, INT64_MAX, INT64_MAX}));
  const auto limit = QuoteFreight({unit, INT64_MAX, INT64_MAX, INT64_MAX, 0});
  CHECK(limit && limit->buyerPaidFixed == INT64_MAX && limit->sellerReceivedFixed == 0);

  // Deterministic milli-order allocation preserves remainders and clamps only 1-4 ULP overshoots.
  const auto detExact = CarriedQuantityMilliDeterministic(100 * unit, 200.0, 100.0);
  CHECK(detExact && detExact->quantityMilli == 50 * unit && detExact->remainderMilli == 0.0 &&
        detExact->exact && !detExact->clamped);
  const auto detHalf = CarriedQuantityMilliDeterministic(1, 0.001, 0.0005);
  CHECK(detHalf && detHalf->quantityMilli == 0 && detHalf->remainderMilli == 0.5 && !detHalf->exact && !detHalf->clamped);
  CHECK(!QuoteCarriedFreightDeterministic({1, pound, 0, pound}, 0.001, 0.0005));
  double rem = -1.0;
  bool clamped = false;
  const auto detThird = QuoteCarriedFreightDeterministic({100, pound, 0, 100 * pound, 0, 50000}, 3.0, 1.0, &rem, &clamped);
  CHECK(detThird && detThird->quantityMilli == 33 && !clamped && std::abs(rem - (1.0 / 3.0)) < 1e-9);
  CHECK(3 * detThird->quantityMilli + int64_t(std::llround(3 * rem)) == 100);
  const auto detUlp = CarriedQuantityMilliDeterministic(100 * unit, 100.0, std::nextafter(100.0, INFINITY));
  CHECK(detUlp && detUlp->quantityMilli == 100 * unit && detUlp->exact && detUlp->clamped && detUlp->remainderMilli == 0.0);
  const auto detUlpQuote = QuoteCarriedFreightDeterministic(lot, 100.0, std::nextafter(100.0, INFINITY), &rem, &clamped);
  CHECK(detUlpQuote && clamped && rem == 0.0 && detUlpQuote->quantityMilli == 100 * unit);
  CHECK(!CarriedQuantityMilliDeterministic(100 * unit, 100.0, 100.0001));
  CHECK(!CarriedQuantityMilliDeterministic(100 * unit, 100.0, 0.0));
  CHECK(!CarriedQuantityMilliDeterministic(100 * unit, 0.0, 1.0));
  CHECK(!CarriedQuantityMilliDeterministic(100 * unit, NAN, 1.0));
  CHECK(!CarriedQuantityMilliDeterministic(0, 100.0, 50.0));
  CHECK(!CarriedQuantityMilliDeterministic(large + 1, 4.0, 3.0));
  const auto detLargeExact = CarriedQuantityMilliDeterministic(large, 4.0, 3.0);
  CHECK(detLargeExact && detLargeExact->quantityMilli == (large / 4) * 3 && detLargeExact->exact && detLargeExact->remainderMilli == 0.0);
  const auto detLargeRem = CarriedQuantityMilliDeterministic(large - 1, 4.0, 3.0);
  CHECK(detLargeRem && detLargeRem->quantityMilli == (large / 4) * 3 - 1 && !detLargeRem->exact &&
        std::abs(detLargeRem->remainderMilli - 0.25) < 1e-9);
  DomesticQuoteTotals totals{};
  CHECK(!totals.mixedCount && !totals.estimatedCount && !totals.skippedNoShare && !totals.skippedNoRoute &&
        !totals.skippedEmpty && !totals.skippedUnpriced && !totals.skippedFractional && totals.remainderMilli == 0.0);
  std::puts("PASS: fixed-point freight quotes, supply and demand, budgets and carrier income");
}

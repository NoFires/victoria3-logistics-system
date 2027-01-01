#pragma once
#include "freight.h"
#include "freight_goods_profile.h"
#include "freight_quote.h"
#include "native_splines.h"
#include "native_world_trade.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstdint>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <queue>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace v3 {

inline constexpr int64_t kShadowCurrencyScale = 100000; // £1 = 100,000 fixed units
inline constexpr int64_t kShadowShareScale = 100000;    // 100% = 100,000 fixed units
inline constexpr uint32_t kShadowStateSchemaVersion = 1;

struct ShadowStateGoodKey {
  uint32_t state = 0;
  uint32_t good = 0;
  auto operator<=>(const ShadowStateGoodKey&) const = default;
};

// Tracks exact 1e5 residuals left after converting NativeStateTradePair amounts
// into milli-orders (ratio 100). Never drops amount % 100.
struct ShadowPairRemainder {
  int64_t importFixed1e5 = 0; // [0, 99]
  int64_t exportFixed1e5 = 0; // [0, 99]
  bool operator==(const ShadowPairRemainder&) const = default;
};

struct ShadowInventoryState {
  int64_t stockMilli = 0; // Zero free opening stock on fresh save/world.
  int64_t lastWeekUsedMilli = 0;
  int64_t lastWeekReceivedMilli = 0;
  int64_t lastWeekShippedMilli = 0;
  int64_t lastWeekStorageLossMilli = 0;
  bool operator==(const ShadowInventoryState&) const = default;
};

struct ShadowLegReceipt {
  uint64_t edgeId = 0;
  uint32_t fromState = 0;
  uint32_t toState = 0;
  ShadowTransportMode mode = ShadowTransportMode::Rail;
  double distance = 0.0;
  double capacityUsed = 0.0;
  int64_t feeFixed = 0;         // transport fee (excluding handling)
  int64_t handlingFeeFixed = 0; // transfer/handling fee charged once per leg
  uint32_t operatorBuildingHandle = 0;
  bool operatorKnown = false;
  bool simulatedOnly = true;
  bool operator==(const ShadowLegReceipt&) const = default;
  int64_t TotalFeeFixed() const { return feeFixed + handlingFeeFixed; }
};

struct ShadowInTransitLot {
  uint64_t lotId = 0;
  uint32_t market = 0;
  uint32_t good = 0;
  uint32_t source = 0;
  uint32_t destination = 0;
  uint64_t departWeek = 0;
  uint64_t arrivalWeek = 0;
  int64_t quantityMilli = 0;
  int64_t unitPriceFixed = 0;
  int64_t buyerFeeFixed = 0;
  int64_t sellerFeeFixed = 0;
  int64_t buyerPaidFixed = 0;
  int64_t sellerReceivedFixed = 0;
  bool estimated = false;
  bool mixedWithInternational = false;
  bool simulatedOnly = true;
  std::vector<ShadowLegReceipt> legs;
  bool operator==(const ShadowInTransitLot&) const = default;
};

struct ShadowCommittedContract {
  uint64_t lotId = 0;
  uint32_t market = 0;
  uint32_t good = 0;
  uint32_t source = 0;
  uint32_t destination = 0;
  uint64_t lockedWeek = 0;
  int64_t quantityMilli = 0;
  int64_t unitPriceFixed = 0;
  int64_t buyerShareFixed = 50000;
  int64_t buyerReservedFixed = 0;
  int64_t sellerReservedFixed = 0;
  bool operator==(const ShadowCommittedContract&) const = default;
};

struct ShadowEconomyState {
  uint32_t schemaVersion = kShadowStateSchemaVersion;
  uint64_t weekIndex = 0; // game hour / 168
  bool initialized = false;
  uint64_t nextLotId = 1;
  uint64_t lastPlanDigest = 0;
  std::map<uint32_t, double> previousLa;
  NativeBuyerShares previousShares;
  std::map<ShadowStateGoodKey, ShadowInventoryState> inventory;
  std::map<ShadowStateGoodKey, ShadowPairRemainder> pairRemainders;
  std::vector<ShadowInTransitLot> inTransit;
  std::vector<ShadowCommittedContract> lockedContracts;
  std::map<ShadowStateGoodKey, int64_t> lastLandedCostFixed;
  bool operator==(const ShadowEconomyState&) const = default;
};

// Budget and reservation limits for a buyer/seller state-good pair.
// Absent optionals mean unbounded (read-only estimate mode).
struct ShadowBudgetInput {
  // Total remaining fee budget above goods payment for all lots bought/sold this week.
  std::optional<int64_t> extraBuyerFeeBudgetFixed;
  std::optional<int64_t> maxSellerFeeContributionFixed;
  // Optional per-unit thresholds (e.g. buyer max £30.50, seller min £29.50).
  std::optional<int64_t> maxBuyerLandedPerUnitFixed;
  std::optional<int64_t> minSellerNetPerUnitFixed;
};

struct ShadowStateInput {
  uint32_t state = 0;
  uint32_t market = 0;
  // Explicit nullopt for landlocked states; 0.0 represents a coastal state under 100% blockade.
  std::optional<double> seaAccessFactor;
  bool grossInfraFallback = false;
  double vanillaOutputCapRatio = 1.0; // combined with availInputRatio via min(), never multiplied
  std::optional<double> stateCapacityLimit; // optional aggregate state cap (capacity units)
  int64_t localTransPriceFixed = 0;   // optional service price fallback for carrier estimation
};

struct ShadowOrderInput {
  uint32_t state = 0;
  uint32_t market = 0;
  uint32_t good = 0;
  int64_t localProductionMilli = 0;
  int64_t localConsumptionMilli = 0;
  // Optional override when origin price is explicitly set for a controlled fixture/experiment.
  std::optional<int64_t> originPriceOverrideFixed;
  // Optional explicit external demand override (milli-orders) for pre-match dynamic C / pricing.
  std::optional<int64_t> externalDemandMilliOverride;
  // Optional explicit external supply override (milli-orders) for pre-match dynamic C / pricing.
  std::optional<int64_t> externalSupplyMilliOverride;
  // True if this good is a required production input for output-cap calculation.
  bool requiredInput = false;
  // Optional flag indicating vanilla balance already includes verified international legs.
  // When false, statePairs are subtracted in 1e5 precision with remainder tracking.
  bool intlAlreadyNetted = false;
  ShadowBudgetInput budget;
};

struct ShadowRouteLegInput {
  uint64_t edgeId = 0;
  uint32_t fromState = 0;
  uint32_t toState = 0;
  ShadowTransportMode mode = ShadowTransportMode::Rail;
  double distance = 0.0;
  std::optional<double> capacityLimit; // remaining edge capacity in capacity units
  std::optional<double> ratePerCapacityPerDistanceOverride;
  std::optional<double> handlingFeePerCapacityOverride;
  std::optional<uint32_t> transitWeeksOverride;
  uint32_t operatorBuildingHandle = 0;
  std::optional<bool> operatorKnownOverride;
  bool usesSeaGate = false;
  bool bidirectional = true;
};

struct ShadowEconomyInput {
  uint64_t worldEpoch = 0;
  uint64_t hour = 0; // game hour; weekIndex = hour / 168
  std::vector<FreightGood> goods;
  std::vector<ShadowStateInput> states;
  std::vector<ShadowOrderInput> orders;
  std::vector<NativeStateTradePair> statePairs; // exact 1e5 original trade pairs
  std::vector<ShadowRouteLegInput> legs;
  // Optional reference-only metadata: NEVER used in shadow pricing, routing, or bills.
  std::map<uint32_t, double> referenceMapiIgnored;
  std::map<uint32_t, double> referenceMarketAccessIgnored;
};

// Deterministic milli-order rounding output for a partial-carriage request.
struct ShadowCarrierRequest {
  uint64_t lotKey = 0;
  int64_t orderedMilli = 0;
  double requestedFreight = 0.0;
  double carriedFreight = 0.0;
};

struct ShadowCarrierAllocation {
  uint64_t lotKey = 0;
  int64_t carriedMilli = 0;
  double fractionalRemainderMilli = 0.0; // [0, 1)
  bool exactLossless = false;
  bool rounded = false;
  bool skipped = false;
  std::string reason;
};

// Never wipes out sibling lots when one request carries a fractional milli-order.
inline std::vector<ShadowCarrierAllocation> AllocateCarriedMilliDeterministic(
    const std::vector<ShadowCarrierRequest>& requests) {
  std::vector<ShadowCarrierAllocation> out;
  out.reserve(requests.size());
  std::vector<size_t> order(requests.size());
  std::iota(order.begin(), order.end(), 0);
  std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
    return requests[a].lotKey < requests[b].lotKey;
  });
  out.resize(requests.size());
  for (size_t idx : order) {
    const auto& req = requests[idx];
    ShadowCarrierAllocation row;
    row.lotKey = req.lotKey;
    if (req.orderedMilli <= 0 || !std::isfinite(req.requestedFreight) ||
        !std::isfinite(req.carriedFreight) || req.requestedFreight <= 0.0 ||
        req.carriedFreight <= 0.0) {
      row.skipped = true;
      row.reason = "zero_or_invalid_carriage";
      out[idx] = std::move(row);
      continue;
    }
    const double overTol = 4.0 * std::numeric_limits<double>::epsilon() * req.requestedFreight;
    if (req.carriedFreight > req.requestedFreight + overTol) {
      row.skipped = true;
      row.reason = "over_carried";
      out[idx] = std::move(row);
      continue;
    }
    const double clampedCarried = std::min(req.carriedFreight, req.requestedFreight);
    if (auto exact = CarriedQuantityMilli(req.orderedMilli, req.requestedFreight, clampedCarried)) {
      row.carriedMilli = *exact;
      row.exactLossless = true;
      out[idx] = std::move(row);
      continue;
    }
    // Deterministic floor + explicit fractional remainder tracking (never rounds up independently).
    const long double ratio = static_cast<long double>(clampedCarried) /
                              static_cast<long double>(req.requestedFreight);
    const long double exactMilli = static_cast<long double>(req.orderedMilli) * ratio;
    const int64_t floored = std::clamp<int64_t>(
        static_cast<int64_t>(std::floor(exactMilli + 1e-12L)), 0, req.orderedMilli);
    row.carriedMilli = floored;
    row.fractionalRemainderMilli = std::clamp(double(exactMilli - floored), 0.0, 1.0);
    row.rounded = true;
    row.reason = "deterministic_floor_remainder_tracked";
    out[idx] = std::move(row);
  }
  return out;
}

// Per-scheme freight settlement breakdown computed side-by-side from identical inputs.
struct ShadowSchemeBill {
  int64_t buyerShareTargetFixed = 50000;
  int64_t buyerShareEffectiveFixed = 50000;
  int64_t goodsFixed = 0;
  int64_t feeFixed = 0;
  int64_t lowerBoundFixed = 0; // L = max(0, F - sellerCanBear)
  int64_t upperBoundFixed = 0; // U = min(F, buyerCanBear)
  int64_t buyerFeeFixed = 0;
  int64_t sellerFeeFixed = 0;
  int64_t buyerPaidFixed = 0;
  int64_t sellerReceivedFixed = 0;
  bool feasible = false;
  bool clamped = false;
  std::string reason;
};

struct ShadowSchemeComparison {
  ShadowSchemeBill dynamicC;     // primary: smoothed D/(D+S), adjustable within [L, U]
  ShadowSchemeBill buyerPaysAllA; // comparison: 100/0, non-adjustable
  ShadowSchemeBill fixed75_25;   // comparison: 75/25, non-adjustable
};

inline ShadowSchemeBill EvaluateSingleScheme(
    int64_t quantityMilli, int64_t unitPriceFixed, int64_t feeFixed,
    int64_t buyerBudgetFixed, int64_t sellerCostsFixed,
    int64_t buyerShareFixed, bool adjustable) {
  ShadowSchemeBill bill;
  bill.buyerShareTargetFixed = buyerShareFixed;
  bill.feeFixed = feeFixed;
  if (quantityMilli <= 0 || unitPriceFixed <= 0 || feeFixed < 0 ||
      buyerBudgetFixed < 0 || sellerCostsFixed < 0 ||
      buyerShareFixed < 0 || buyerShareFixed > kShadowShareScale) {
    bill.reason = "invalid_input";
    return bill;
  }
  const __int128 goods128 =
      (__int128(quantityMilli) * unitPriceFixed + kQuantityScale / 2) / kQuantityScale;
  if (goods128 <= 0 || goods128 > INT64_MAX) {
    bill.reason = "invalid_goods_value";
    return bill;
  }
  const int64_t goods = int64_t(goods128);
  bill.goodsFixed = goods;
  if (goods > buyerBudgetFixed) {
    bill.reason = "buyer_cannot_afford_goods";
    return bill;
  }
  if (goods < sellerCostsFixed) {
    bill.reason = "negative_seller_margin";
    return bill;
  }
  const int64_t sellerCanBear = goods - sellerCostsFixed;
  const int64_t buyerCanBear = buyerBudgetFixed - goods;
  bill.lowerBoundFixed = std::max<int64_t>(0, feeFixed - sellerCanBear);
  bill.upperBoundFixed = std::min(feeFixed, buyerCanBear);
  if (bill.lowerBoundFixed > bill.upperBoundFixed) {
    bill.reason = "insufficient_joint_budget";
    return bill;
  }
  const int64_t target = int64_t((__int128(buyerShareFixed) * feeFixed + 50000) / 100000);
  const auto q = QuoteFreight({quantityMilli, unitPriceFixed, feeFixed,
                               buyerBudgetFixed, sellerCostsFixed, buyerShareFixed, adjustable});
  if (!q) {
    bill.reason = adjustable ? "quote_rejected" : "fixed_share_exceeds_budget";
    return bill;
  }
  bill.buyerFeeFixed = q->buyerFeeFixed;
  bill.sellerFeeFixed = q->sellerFeeFixed;
  bill.buyerPaidFixed = q->buyerPaidFixed;
  bill.sellerReceivedFixed = q->sellerReceivedFixed;
  bill.buyerShareEffectiveFixed = feeFixed > 0
      ? int64_t((__int128(q->buyerFeeFixed) * kShadowShareScale + feeFixed / 2) / feeFixed)
      : buyerShareFixed;
  bill.feasible = true;
  bill.clamped = q->buyerFeeFixed != target;
  if (!bill.clamped) bill.reason = "ok";
  else if (q->buyerFeeFixed == bill.lowerBoundFixed) bill.reason = "clamped_to_lower";
  else bill.reason = "clamped_to_upper";
  return bill;
}

inline ShadowSchemeComparison CompareFreightSchemes(
    int64_t quantityMilli, int64_t unitPriceFixed, int64_t feeFixed,
    int64_t buyerBudgetFixed, int64_t sellerCostsFixed,
    int64_t dynamicBuyerShareFixed) {
  return ShadowSchemeComparison{
      EvaluateSingleScheme(quantityMilli, unitPriceFixed, feeFixed,
                           buyerBudgetFixed, sellerCostsFixed, dynamicBuyerShareFixed, true),
      EvaluateSingleScheme(quantityMilli, unitPriceFixed, feeFixed,
                           buyerBudgetFixed, sellerCostsFixed, 100000, false),
      EvaluateSingleScheme(quantityMilli, unitPriceFixed, feeFixed,
                           buyerBudgetFixed, sellerCostsFixed, 75000, false),
  };
}

struct ShadowLotRecord {
  uint64_t lotId = 0;
  uint32_t market = 0;
  uint32_t good = 0;
  uint32_t source = 0;
  uint32_t destination = 0;
  uint64_t departWeek = 0;
  uint64_t arrivalWeek = 0;
  int64_t orderedMilli = 0;
  int64_t carriedMilli = 0;
  double fractionalRemainderMilli = 0.0;
  int64_t originPriceFixed = 0;
  int64_t totalFeeFixed = 0;
  int64_t dynamicBuyerShareFixed = 50000;
  double capacityFactor = 1.0;
  bool rounded = false;
  bool estimated = false;
  bool mixedWithInternational = false;
  bool simulatedOnly = true;
  bool blockedByBudget = false;
  ShadowSchemeComparison schemes;
  std::vector<ShadowLegReceipt> legs;
  std::string note;
};

struct ShadowInventoryReport {
  uint32_t state = 0;
  uint32_t market = 0;
  uint32_t good = 0;
  int64_t openingStockMilli = 0;
  int64_t localProducedMilli = 0;
  int64_t intlImportMilli = 0;
  int64_t intlExportMilli = 0;
  int64_t domesticArrivedMilli = 0;
  int64_t domesticTransitLossMilli = 0;
  int64_t localTargetUseMilli = 0;
  int64_t actualUsedMilli = 0;
  int64_t domesticShippedMilli = 0;
  int64_t storageLossMilli = 0;
  int64_t closingStockMilli = 0;
  int64_t targetStockMilli = 0;
  int64_t replenishmentDemandMilli = 0; // replaces raw net demand, never added
  int64_t operatingDemandMilli = 0;     // drives dynamic C D/(D+S)
  int64_t safetyStockDemandMilli = 0;   // excluded from dynamic C D/(D+S)
  int64_t unmetSourceMilli = 0;
  int64_t unmetTransportMilli = 0;
  int64_t unmetBudgetMilli = 0;
  double availInputRatio = 1.0;
  double vanillaOutputCapRatio = 1.0;
  double effectiveOutputCapRatio = 1.0; // min(vanilla, avail), never multiplied
  bool mixedWithInternational = false;
  int64_t intlImportRemainder1e5 = 0;
  int64_t intlExportRemainder1e5 = 0;
};

// Read-only valuation snapshot for future integration with V3 Performance #26.
// Never mutates engine memory, RNG state, or vanilla orders.
struct ShadowValuationSnapshot {
  uint64_t worldEpoch = 0;
  uint64_t weekIndex = 0;
  uint64_t planDigest = 0;
  bool readOnly = true;

  struct Entry {
    uint32_t market = 0;
    uint32_t state = 0;
    uint32_t good = 0;
    int64_t originPriceFixed = 0;
    int64_t landedUnitPriceFixed = 0;
    int64_t marginalUnitFreightFixed = 0;
    int64_t deliveredMilli = 0;
    int64_t unmetSourceMilli = 0;
    int64_t unmetTransportMilli = 0;
    int64_t stockMilli = 0;
    double stockCoverageWeeks = 0.0;
    double effectiveOutputCapRatio = 1.0;
    int64_t buyerShareFixed = -1;
    bool estimated = false;
    bool mixedWithInternational = false;
    bool simulatedOnly = false;
  };

  std::map<ShadowStateGoodKey, Entry> entries;
  std::map<uint32_t, int64_t> carrierRevenueByBuildingFixed; // verified operatorBuildingHandle != 0
  std::map<uint32_t, int64_t> simulatedRevenueByStateFixed;  // unverified/simulated legs only
  std::vector<ShadowLotRecord> lots;

  bool AllAccountingIdentitiesHold() const {
    for (const auto& lot : lots) {
      if (!lot.schemes.dynamicC.feasible) continue;
      const auto& b = lot.schemes.dynamicC;
      if (b.buyerPaidFixed - b.sellerReceivedFixed != b.feeFixed) return false;
      if (b.buyerFeeFixed + b.sellerFeeFixed != b.feeFixed) return false;
      int64_t legSum = 0;
      for (const auto& leg : lot.legs) legSum += leg.TotalFeeFixed();
      if (legSum != b.feeFixed) return false;
    }
    return true;
  }
};

struct ShadowWeekResult {
  bool advanced = false; // false when same-week idempotent call did not step state
  bool rolledBackReset = false;
  uint64_t weekIndex = 0;
  ShadowEconomyState nextState;
  std::vector<ShadowInventoryReport> inventoryReports;
  std::vector<ShadowLotRecord> lots;
  std::map<uint32_t, double> stateOutputCapRatios; // min(vanilla, min required input ratio)
  int64_t marketConservationErrorMilli = 0;        // should always be 0
  ShadowValuationSnapshot valuation;
  std::vector<std::string> diagnostics;
};

// Net resource cost-benefit helper (ECONOMY_PROPOSAL.md §6).
struct RailExpansionBenefit {
  double shiftedVolume = 0.0;
  double resourceSavings = 0.0;
  double fixedCostDelta = 0.0;
  double netResourceGain = 0.0;
  double breakEvenVolume = 0.0;
  double railOperatorProfitDelta = 0.0;
  double roadOperatorProfitDelta = 0.0;
  double shipperSavings = 0.0;
};

inline RailExpansionBenefit EvaluateRailExpansionCostBenefit(
    double deliveredVolume, double oldRailCap, double newRailCap,
    double railResourceCost, double roadResourceCost, double fixedCostPerCap,
    double oldRailPrice, double roadPrice, double newRailPrice = -1.0) {
  RailExpansionBenefit b;
  if (newRailPrice < 0.0) newRailPrice = oldRailPrice;
  const double addedCap = std::max(0.0, newRailCap - oldRailCap);
  const double oldRailVol = std::min(std::max(0.0, deliveredVolume), std::max(0.0, oldRailCap));
  const double newRailVol = std::min(std::max(0.0, deliveredVolume), std::max(0.0, newRailCap));
  b.shiftedVolume = std::max(0.0, newRailVol - oldRailVol);
  const double unitSaving = roadResourceCost - railResourceCost;
  b.resourceSavings = b.shiftedVolume * unitSaving;
  b.fixedCostDelta = addedCap * fixedCostPerCap;
  b.netResourceGain = b.resourceSavings - b.fixedCostDelta;
  b.breakEvenVolume = (unitSaving > 0.0) ? (b.fixedCostDelta / unitSaving) : std::numeric_limits<double>::infinity();
  const double oldRailProfit = oldRailVol * (oldRailPrice - railResourceCost);
  const double newRailProfit = newRailVol * (newRailPrice - railResourceCost) - b.fixedCostDelta;
  b.railOperatorProfitDelta = newRailProfit - oldRailProfit;
  b.roadOperatorProfitDelta = -b.shiftedVolume * (roadPrice - roadResourceCost);
  const double oldFreight = oldRailVol * oldRailPrice + (deliveredVolume - oldRailVol) * roadPrice;
  const double newFreight = newRailVol * newRailPrice + (deliveredVolume - newRailVol) * roadPrice;
  b.shipperSavings = oldFreight - newFreight;
  return b;
}

namespace shadow_detail {

inline uint64_t Fnv1aMix(uint64_t h, uint64_t v) {
  for (int i = 0; i < 8; ++i) {
    h ^= (v >> (i * 8)) & 0xFFu;
    h *= 1099511628211ULL;
  }
  return h;
}

inline int64_t RoundGbpToFixed(double gbp) {
  if (!std::isfinite(gbp) || gbp <= 0.0) return 0;
  const double scaled = gbp * double(kShadowCurrencyScale);
  if (scaled >= double(INT64_MAX)) return INT64_MAX;
  return std::llround(scaled);
}

inline int64_t FeeForCapacityFixed(double capUnits, double ratePerCapPerDist,
                                   double distance, double handlingPerCap,
                                   int64_t* outHandlingFixed = nullptr) {
  const double transport = capUnits * distance * ratePerCapPerDist;
  const double handling = capUnits * handlingPerCap;
  const int64_t hFixed = RoundGbpToFixed(handling);
  if (outHandlingFixed) *outHandlingFixed = hFixed;
  return RoundGbpToFixed(transport);
}

inline int64_t ClampBudgetForUnitBounds(int64_t quantityMilli, int64_t goodsFixed,
                                        bool isBuyer, const ShadowBudgetInput& b,
                                        int64_t remainingExtraBudget) {
  if (isBuyer) {
    int64_t maxTotal = INT64_MAX;
    if (remainingExtraBudget < INT64_MAX - goodsFixed) {
      maxTotal = std::min(maxTotal, goodsFixed + std::max<int64_t>(0, remainingExtraBudget));
    }
    if (b.maxBuyerLandedPerUnitFixed) {
      const __int128 cap = (__int128(quantityMilli) * *b.maxBuyerLandedPerUnitFixed) / kQuantityScale;
      maxTotal = std::min<int64_t>(maxTotal, int64_t(std::clamp<__int128>(cap, 0, INT64_MAX)));
    }
    return maxTotal;
  }
  // Seller minimum net revenue after bearing seller's share of freight.
  int64_t minNet = 0;
  if (b.maxSellerFeeContributionFixed) {
    minNet = std::max<int64_t>(minNet, goodsFixed - std::max<int64_t>(0, remainingExtraBudget));
  }
  if (b.minSellerNetPerUnitFixed) {
    const __int128 floorVal =
        (__int128(quantityMilli) * *b.minSellerNetPerUnitFixed + kQuantityScale - 1) / kQuantityScale;
    minNet = std::max<int64_t>(minNet, int64_t(std::clamp<__int128>(floorVal, 0, INT64_MAX)));
  }
  return minNet;
}

inline int64_t SaturatingAddI64(int64_t a, int64_t b) {
  const __int128 s = __int128(a) + __int128(b);
  return int64_t(std::clamp<__int128>(s, INT64_MIN, INT64_MAX));
}

inline int64_t SaturatingMulNonNegI64(uint64_t a, int64_t b) {
  if (b <= 0 || a == 0) return 0;
  const __int128 p = __int128(a) * __int128(b);
  return int64_t(std::min<__int128>(p, INT64_MAX));
}

struct UnionFind {
  std::map<uint32_t, uint32_t> p;
  explicit UnionFind(const std::vector<uint32_t>& ids) {
    for (uint32_t id : ids) p[id] = id;
  }
  uint32_t Find(uint32_t x) {
    auto it = p.find(x);
    if (it == p.end()) return x;
    if (it->second == x) return x;
    return it->second = Find(it->second);
  }
  void Unite(uint32_t a, uint32_t b) {
    a = Find(a);
    b = Find(b);
    if (a != b) {
      if (a < b) p[b] = a;
      else p[a] = b;
    }
  }
};

} // namespace shadow_detail

// Runs one deterministic weekly step of the R308 read-only domestic shadow economy.
// Does NOT read MAPI or vanillaMarketAccess; does NOT write to any engine object.
inline ShadowWeekResult EvaluateDomesticShadowWeek(
    const ShadowEconomyConfig& config,
    const ShadowEconomyInput& input,
    const ShadowEconomyState& previousState) {
  ShadowWeekResult res;
  const uint64_t week = input.hour / 168ULL;
  res.weekIndex = week;

  // Idempotency: same game week does not advance inventory, transit, losses, or shares.
  if (previousState.initialized && week == previousState.weekIndex) {
    res.advanced = false;
    res.nextState = previousState;
    res.valuation.worldEpoch = input.worldEpoch;
    res.valuation.weekIndex = week;
    res.valuation.planDigest = previousState.lastPlanDigest;
    res.diagnostics.push_back("same_week_idempotent");
    return res;
  }

  ShadowEconomyState state;
  if (previousState.initialized && week < previousState.weekIndex) {
    // Defense-in-depth if caller did not roll back via ShadowStateStore first.
    res.rolledBackReset = true;
    res.diagnostics.push_back("time_went_backwards_reset");
  } else {
    state = previousState;
  }
  state.schemaVersion = kShadowStateSchemaVersion;
  state.weekIndex = week;
  state.initialized = true;
  res.advanced = true;

  // Goods catalog lookup (sorted deterministically by id).
  std::map<uint32_t, const FreightGood*> goodMap;
  for (const auto& g : input.goods) goodMap.emplace(g.id, &g);

  // State lookup (sorted deterministically by state id).
  std::map<uint32_t, ShadowStateInput> stateMap;
  std::map<uint32_t, std::vector<uint32_t>> marketStates;
  for (const auto& s : input.states) {
    stateMap[s.state] = s;
  }
  for (const auto& [sid, s] : stateMap) {
    marketStates[s.market].push_back(sid);
  }

  // Exact 1e5 international pair aggregation with preserved remainders (never drops % 100).
  std::map<ShadowStateGoodKey, std::array<int64_t, 2>> pairFixed1e5; // [0]=import, [1]=export
  for (const auto& pair : input.statePairs) {
    auto srcIt = stateMap.find(pair.source);
    auto dstIt = stateMap.find(pair.destination);
    if (srcIt == stateMap.end() || dstIt == stateMap.end()) continue;
    for (const auto& amt : pair.goods) {
      if (amt.valueFixed <= 0 || !goodMap.count(amt.good)) continue;
      auto& srcExp = pairFixed1e5[{pair.source, amt.good}][1];
      auto& dstImp = pairFixed1e5[{pair.destination, amt.good}][0];
      srcExp = shadow_detail::SaturatingAddI64(srcExp, amt.valueFixed);
      dstImp = shadow_detail::SaturatingAddI64(dstImp, amt.valueFixed);
    }
  }

  // Convert 1e5 pairs + carried remainders into whole milli-orders + new remainders.
  struct IntlNet {
    int64_t importMilli = 0;
    int64_t exportMilli = 0;
    int64_t importRem1e5 = 0;
    int64_t exportRem1e5 = 0;
    bool mixed = false;
  };
  std::map<ShadowStateGoodKey, IntlNet> intlNet;
  std::set<ShadowStateGoodKey> allKeys;
  for (const auto& [k, rem] : state.pairRemainders) {
    if (!stateMap.count(k.state) || !goodMap.count(k.good)) continue;
    allKeys.insert(k);
    intlNet[k].importRem1e5 = std::clamp<int64_t>(rem.importFixed1e5, 0, 99);
    intlNet[k].exportRem1e5 = std::clamp<int64_t>(rem.exportFixed1e5, 0, 99);
  }
  for (const auto& [k, raw] : pairFixed1e5) {
    if (!stateMap.count(k.state) || !goodMap.count(k.good)) continue;
    allKeys.insert(k);
    auto& entry = intlNet[k];
    entry.mixed = true;
    const __int128 impTotal = __int128(raw[0]) + entry.importRem1e5;
    const __int128 expTotal = __int128(raw[1]) + entry.exportRem1e5;
    entry.importMilli = int64_t(std::min<__int128>(impTotal / 100, INT64_MAX));
    entry.importRem1e5 = int64_t(impTotal % 100);
    entry.exportMilli = int64_t(std::min<__int128>(expTotal / 100, INT64_MAX));
    entry.exportRem1e5 = int64_t(expTotal % 100);
    state.pairRemainders[k] = {entry.importRem1e5, entry.exportRem1e5};
  }

  // Canonical order map.
  std::map<ShadowStateGoodKey, ShadowOrderInput> orderMap;
  for (const auto& o : input.orders) {
    if (!stateMap.count(o.state) || !goodMap.count(o.good)) continue;
    ShadowStateGoodKey key{o.state, o.good};
    orderMap[key] = o;
    allKeys.insert(key);
  }
  for (const auto& [k, inv] : state.inventory) {
    if (stateMap.count(k.state) && goodMap.count(k.good)) allKeys.insert(k);
  }

  // Step 1: Receive due in-transit lots (apply compounded transit loss deterministically)
  // and retire settled lockedContracts alongside them.
  struct Receipt {
    int64_t quantity = 0;
    int64_t paid = 0;
    int64_t marginalFreight = 0;
    int64_t buyerShare = -1;
    bool estimated = false;
    bool simulated = false;
    bool mixed = false;
    void Add(int64_t usable, int64_t payment, int64_t freight, int64_t share,
             bool estimate, bool simulation, bool international) {
      if (usable <= 0) return;
      quantity = shadow_detail::SaturatingAddI64(quantity, usable);
      paid = shadow_detail::SaturatingAddI64(paid, payment);
      marginalFreight = freight;
      buyerShare = share;
      estimated |= estimate;
      simulated |= simulation;
      mixed |= international;
    }
  };
  std::map<ShadowStateGoodKey, int64_t> openingStock;
  std::map<ShadowStateGoodKey, Receipt> receipts;
  std::map<ShadowStateGoodKey, int64_t> expectedInbound;
  std::map<ShadowStateGoodKey, int64_t> transitLossMilli;
  std::map<ShadowStateGoodKey, int64_t> shippedMilli;
  int64_t openingInTransitTotal = 0;
  std::vector<ShadowInTransitLot> stillInTransit;
  std::set<uint64_t> activeLotIds;
  stillInTransit.reserve(state.inTransit.size());
  for (const auto& lot : state.inTransit) {
    const auto sIt = stateMap.find(lot.destination);
    const auto gIt = goodMap.find(lot.good);
    if (sIt == stateMap.end() || gIt == goodMap.end()) {
      res.diagnostics.push_back("skipped_unknown_in_transit_endpoint");
      continue;
    }
    openingInTransitTotal = shadow_detail::SaturatingAddI64(openingInTransitTotal, lot.quantityMilli);
    const double rate = ResolveGoodsProfile(gIt->second->key, config).transitLossRatePerWeek;
    const uint64_t elapsed = lot.arrivalWeek - std::min(lot.arrivalWeek, lot.departWeek);
    const int64_t loss = ApplyCompoundedTransitLossMilli(lot.quantityMilli, rate, elapsed);
    const int64_t usable = lot.quantityMilli - loss;
    const ShadowStateGoodKey dstKey{lot.destination, lot.good};
    if (lot.arrivalWeek <= week) {
      allKeys.insert(dstKey);
      const int64_t fee = shadow_detail::SaturatingAddI64(lot.buyerFeeFixed, lot.sellerFeeFixed);
      const int64_t share = fee > 0
          ? int64_t((__int128(lot.buyerFeeFixed) * kShadowShareScale + fee / 2) / fee) : -1;
      const int64_t freight = usable > 0
          ? int64_t(std::min<__int128>((__int128(fee) * kQuantityScale + usable / 2) / usable, INT64_MAX)) : 0;
      receipts[dstKey].Add(usable, lot.buyerPaidFixed, freight, share, lot.estimated,
                           lot.simulatedOnly, lot.mixedWithInternational);
      transitLossMilli[dstKey] = shadow_detail::SaturatingAddI64(transitLossMilli[dstKey], loss);
    } else {
      expectedInbound[dstKey] = shadow_detail::SaturatingAddI64(expectedInbound[dstKey], usable);
      activeLotIds.insert(lot.lotId);
      stillInTransit.push_back(lot);
    }
  }
  state.inTransit = std::move(stillInTransit);
  std::erase_if(state.lockedContracts, [&](const ShadowCommittedContract& c) {
    return !activeLotIds.count(c.lotId);
  });

  int64_t openingStockTotal = 0;
  for (const auto& k : allKeys) {
    const auto it = state.inventory.find(k);
    const int64_t stock = (it != state.inventory.end()) ? std::max<int64_t>(0, it->second.stockMilli) : 0;
    openingStock[k] = stock;
    openingStockTotal = shadow_detail::SaturatingAddI64(openingStockTotal, stock);
  }

  // Build mutable edge state and connectivity per market.
  std::vector<ShadowRouteLegInput> sortedLegs = input.legs;
  std::sort(sortedLegs.begin(), sortedLegs.end(), [](const auto& a, const auto& b) {
    return a.edgeId < b.edgeId;
  });
  std::vector<double> legRemCap(sortedLegs.size(), std::numeric_limits<double>::infinity());
  for (size_t i = 0; i < sortedLegs.size(); ++i) {
    if (sortedLegs[i].capacityLimit) {
      legRemCap[i] = std::max(0.0, *sortedLegs[i].capacityLimit);
    }
  }
  std::map<uint32_t, double> stateRemCap;
  std::map<uint32_t, double> stateSeaRemCap;
  auto seaEligible = [&](const ShadowStateInput& s) {
    return !s.grossInfraFallback && s.seaAccessFactor.has_value() && *s.seaAccessFactor > 1e-12;
  };
  for (const auto& [sid, s] : stateMap) {
    if (s.grossInfraFallback) stateRemCap[sid] = 0.0;
    else if (s.stateCapacityLimit) stateRemCap[sid] = std::max(0.0, *s.stateCapacityLimit);
    else stateRemCap[sid] = std::numeric_limits<double>::infinity();
    if (s.seaAccessFactor.has_value()) {
      const double fSea = std::clamp(*s.seaAccessFactor, 0.0, 1.0);
      if (s.grossInfraFallback || fSea <= 1e-12) stateSeaRemCap[sid] = 0.0;
      else if (s.stateCapacityLimit) stateSeaRemCap[sid] = std::max(0.0, *s.stateCapacityLimit) * fSea;
      else stateSeaRemCap[sid] = std::numeric_limits<double>::infinity();
    }
  }

  // Compute physical connected components per market for dynamic C buyer-share isolation.
  std::map<std::pair<uint32_t, uint32_t>, std::vector<uint32_t>> stateComponentMembers;
  for (const auto& [market, states] : marketStates) {
    shadow_detail::UnionFind uf(states);
    for (size_t i = 0; i < sortedLegs.size(); ++i) {
      const auto& leg = sortedLegs[i];
      auto fa = stateMap.find(leg.fromState);
      auto fb = stateMap.find(leg.toState);
      if (fa == stateMap.end() || fb == stateMap.end()) continue;
      if (fa->second.market != market || fb->second.market != market) continue;
      if (fa->second.grossInfraFallback || fb->second.grossInfraFallback) continue;
      if (leg.usesSeaGate && (!seaEligible(fa->second) || !seaEligible(fb->second))) continue;
      if (leg.capacityLimit && *leg.capacityLimit <= 1e-12) continue;
      uf.Unite(leg.fromState, leg.toState);
    }
    std::map<uint32_t, std::vector<uint32_t>> comps;
    for (uint32_t sid : states) comps[uf.Find(sid)].push_back(sid);
    for (const auto& [root, members] : comps) {
      for (uint32_t sid : members) {
        stateComponentMembers[{market, sid}] = members;
      }
    }
  }

  // Compute per-state-good balances, operating/replenishment demands, and exportable supply.
  struct WorkingNode {
    int64_t intlImp = 0;
    int64_t intlExp = 0;
    int64_t localProd = 0;
    int64_t localUseTarget = 0;
    int64_t operatingDemand = 0;     // current period shortfall -> enters dynamic C D
    int64_t safetyStockDemand = 0;   // stock-building request -> excluded from dynamic C D
    int64_t replenishmentDemand = 0; // operating + safety (replaces raw net demand)
    int64_t availExport = 0;         // surplus available for external sale (before dispatch)
    int64_t remainingExport = 0;
    int64_t remainingOperatingNeed = 0;
    int64_t remainingSafetyNeed = 0;
    int64_t originPriceFixed = 0;
    int64_t unmetSource = 0;
    int64_t unmetTransport = 0;
    int64_t unmetBudget = 0;
    int64_t buyerExtraFeeRem = INT64_MAX;
    int64_t sellerExtraFeeRem = INT64_MAX;
    bool buyerBudgetLimited = false;
    bool sellerBudgetLimited = false;
    bool mixed = false;
    bool tradeEligible = false;
  };
  std::map<ShadowStateGoodKey, WorkingNode> nodes;
  std::set<std::pair<uint32_t, uint32_t>> activeMarketGoods;

  std::set<std::tuple<uint32_t, std::vector<uint32_t>, uint32_t>> mixedComponentGoods;
  for (const auto& [k, net] : intlNet) {
    if (!net.mixed) continue;
    const auto sIt = stateMap.find(k.state);
    if (sIt == stateMap.end()) continue;
    const uint32_t mkt = sIt->second.market;
    mixedComponentGoods.insert({mkt, stateComponentMembers.at({mkt, k.state}), k.good});
  }

  for (const auto& k : allKeys) {
    const auto sIt = stateMap.find(k.state);
    const auto gIt = goodMap.find(k.good);
    if (sIt == stateMap.end() || gIt == goodMap.end()) continue;
    const auto& s = sIt->second;
    const auto& g = *gIt->second;
    WorkingNode wn;
    auto iIt = intlNet.find(k);
    if (iIt != intlNet.end()) {
      wn.intlImp = iIt->second.importMilli;
      wn.intlExp = iIt->second.exportMilli;
      wn.mixed = iIt->second.mixed;
    }
    const auto& compMembers = stateComponentMembers.at({s.market, k.state});
    if (mixedComponentGoods.count({s.market, compMembers, k.good})) wn.mixed = true;

    auto oIt = orderMap.find(k);
    if (oIt != orderMap.end()) {
      const auto& o = oIt->second;
      wn.localProd = std::max<int64_t>(0, o.localProductionMilli);
      wn.localUseTarget = std::max<int64_t>(0, o.localConsumptionMilli);
      if (o.budget.extraBuyerFeeBudgetFixed) {
        wn.buyerExtraFeeRem = std::max<int64_t>(0, *o.budget.extraBuyerFeeBudgetFixed);
        wn.buyerBudgetLimited = true;
      }
      if (o.budget.maxSellerFeeContributionFixed) {
        wn.sellerExtraFeeRem = std::max<int64_t>(0, *o.budget.maxSellerFeeContributionFixed);
        wn.sellerBudgetLimited = true;
      }
    }

    const int64_t intlDelta = (oIt != orderMap.end() && oIt->second.intlAlreadyNetted)
        ? 0
        : (wn.intlImp - wn.intlExp);
    const int64_t open = openingStock[k];
    const int64_t arr = receipts[k].quantity;
    // Pre-dispatch available resource (never double-counts goods already used locally).
    const int64_t availLocal = shadow_detail::SaturatingAddI64(
        shadow_detail::SaturatingAddI64(open, wn.localProd),
        shadow_detail::SaturatingAddI64(intlDelta, arr));
    const int64_t targetStock = shadow_detail::SaturatingMulNonNegI64(
        uint64_t(config.stockTargetWeeks), wn.localUseTarget);
    // Current operating gap strictly before safety stock building.
    wn.operatingDemand = std::max<int64_t>(0, shadow_detail::SaturatingAddI64(wn.localUseTarget, -availLocal));
    // Pending receipts can replace safety orders, never today's physical input.
    wn.safetyStockDemand = std::max<int64_t>(0, targetStock - expectedInbound[k]);
    wn.availExport = std::max<int64_t>(0, shadow_detail::SaturatingAddI64(availLocal, -wn.localUseTarget));
    if (oIt != orderMap.end() && oIt->second.externalSupplyMilliOverride) {
      wn.availExport = std::clamp<int64_t>(*oIt->second.externalSupplyMilliOverride, 0, wn.availExport);
    }
    if (oIt != orderMap.end() && oIt->second.externalDemandMilliOverride) {
      wn.operatingDemand = std::max<int64_t>(0, *oIt->second.externalDemandMilliOverride);
    }
    wn.remainingExport = wn.availExport;
    wn.remainingOperatingNeed = wn.operatingDemand;

    wn.tradeEligible = g.tradeable && !g.localOnly && !g.fixedPrice && !g.freightIntermediary &&
                       g.basePriceFixed > 0;
    nodes.emplace(k, wn);
    if (wn.tradeEligible && (wn.availExport > 0 || wn.operatingDemand > 0 || wn.safetyStockDemand > 0)) {
      activeMarketGoods.insert({s.market, k.good});
    }
  }

  // Step 2: Pre-match dynamic C buyer share per (market, connected component, good)
  // using operating demand D and exportable supply S (excluding pure safety stock!).
  // Inactive components retain their prior share; mixed components never overwrite baseline history.
  std::map<std::tuple<uint32_t, std::vector<uint32_t>, uint32_t>, int64_t> compBuyerShare;
  for (const auto& [mgMarket, goodId] : activeMarketGoods) {
    // Group states in this market by connected component.
    std::map<std::vector<uint32_t>, std::pair<int64_t, int64_t>> ds; // {D, S}
    for (uint32_t sid : marketStates[mgMarket]) {
      const auto& members = stateComponentMembers.at({mgMarket, sid});
      auto& acc = ds[members];
      auto it = nodes.find({sid, goodId});
      if (it != nodes.end()) {
        acc.first = shadow_detail::SaturatingAddI64(acc.first, it->second.operatingDemand);
        acc.second = shadow_detail::SaturatingAddI64(acc.second, it->second.availExport);
      }
    }
    for (const auto& [members, signal] : ds) {
      const auto shareKey = std::pair{mgMarket, members};
      std::optional<int64_t> prev;
      if (auto it = state.previousShares.find(shareKey); it != state.previousShares.end()) {
        if (auto git = it->second.find(goodId); git != it->second.end()) prev = git->second;
      }
      const auto next = NextFreightBuyerShareFixed(signal.first, signal.second, prev);
      const int64_t resolved = next.value_or(prev.value_or(50000));
      const bool isMixedComp = mixedComponentGoods.count({mgMarket, members, goodId}) > 0;
      if (next && !isMixedComp) {
        state.previousShares[shareKey][goodId] = *next;
      }
      compBuyerShare[{mgMarket, members, goodId}] = resolved;
    }
  }

  // Step 3: Lock origin prices once per (origin, good) before routing.
  // Prorate component external demand across exporting origins by exportable supply share
  // so multi-source components never multiply demand by the number of exporters.
  for (auto& [k, wn] : nodes) {
    if (!wn.tradeEligible) continue;
    const auto& g = *goodMap.at(k.good);
    auto oIt = orderMap.find(k);
    if (oIt != orderMap.end() && oIt->second.originPriceOverrideFixed &&
        *oIt->second.originPriceOverrideFixed > 0) {
      wn.originPriceFixed = *oIt->second.originPriceOverrideFixed;
      continue;
    }
    const int64_t intlDelta = (oIt != orderMap.end() && oIt->second.intlAlreadyNetted)
        ? 0
        : (wn.intlImp - wn.intlExp);
    const int64_t supplyForQuote = std::max<int64_t>(0, shadow_detail::SaturatingAddI64(
        shadow_detail::SaturatingAddI64(openingStock[k], wn.localProd),
        shadow_detail::SaturatingAddI64(intlDelta, receipts[k].quantity)));
    int64_t buyForQuote = wn.localUseTarget;
    if (wn.availExport > 0) {
      const uint32_t mkt = stateMap.at(k.state).market;
      const auto& members = stateComponentMembers.at({mkt, k.state});
      int64_t compDemand = 0;
      int64_t compTotalExport = 0;
      for (uint32_t m : members) {
        if (auto it = nodes.find({m, k.good}); it != nodes.end()) {
          if (m != k.state) {
            compDemand = shadow_detail::SaturatingAddI64(compDemand, it->second.operatingDemand);
          }
          if (it->second.availExport > 0) {
            compTotalExport = shadow_detail::SaturatingAddI64(compTotalExport, it->second.availExport);
          }
        }
      }
      const int64_t assignedDemand = (compTotalExport > 0)
          ? int64_t((__int128(compDemand) * wn.availExport + compTotalExport / 2) / compTotalExport)
          : 0;
      buyForQuote = shadow_detail::SaturatingAddI64(buyForQuote, assignedDemand);
    }
    wn.originPriceFixed = DomesticPriceFixed(g.basePriceFixed, buyForQuote, supplyForQuote)
                              .value_or(g.basePriceFixed);
  }

  // Reverse adjacency list built once (canonical sorted order for deterministic tie-breaking).
  struct AdjEdge {
    size_t legIdx = 0;
    uint32_t from = 0;
  };
  std::map<uint32_t, std::vector<AdjEdge>> revAdj;
  for (size_t i = 0; i < sortedLegs.size(); ++i) {
    const auto& leg = sortedLegs[i];
    if (!stateMap.count(leg.fromState) || !stateMap.count(leg.toState)) continue;
    revAdj[leg.toState].push_back({i, leg.fromState});
    if (leg.bidirectional) revAdj[leg.fromState].push_back({i, leg.toState});
  }

  struct BestPath {
    int64_t budgetShortfall = 0;
    int64_t expectedLanded = INT64_MAX;
    int64_t totalUnitFreightFixed = 0;
    std::vector<size_t> legIndices;
    ShadowLotRecord lot;
  };

  auto findCheapestPath = [&](uint32_t market, uint32_t dst, uint32_t goodId,
                              double capFactor, double lossRate, int64_t need) {
    BestPath best;
    const auto& members = stateComponentMembers.at({market, dst});
    const double minimum = ComputeCapacityUnits(1, capFactor);
    if (minimum <= 0 || stateRemCap[dst] <= 0 || stateRemCap[dst] + 1e-12 < minimum ||
        std::none_of(members.begin(), members.end(), [&](uint32_t sid) {
          auto it = nodes.find({sid, goodId});
          return sid != dst && it != nodes.end() && it->second.remainingExport > 0;
        })) return best;
    const int64_t share = compBuyerShare.at({market, members, goodId});
    const auto& buyer = nodes.at({dst, goodId});
    const ShadowBudgetInput unlimited;
    auto budget = [&](uint32_t sid) -> const ShadowBudgetInput& {
      auto it = orderMap.find({sid, goodId});
      return it == orderMap.end() ? unlimited : it->second.budget;
    };
    const auto& buyerBounds = budget(dst);

    // Reverse search. For perishable cargo a costlier but faster route may be
    // the only affordable one. Keep bounded, non-dominated cost/time labels.
    struct Label {
      double cost;
      uint32_t weeks, node;
      size_t edge, next;
      double capacity;
      bool operator>(const Label& b) const {
        return std::tie(cost, weeks, node, edge, next) > std::tie(b.cost, b.weeks, b.node, b.edge, b.next);
      }
    };
    std::vector<Label> labels;
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> visits; // count, fastest so far
    std::map<uint32_t, int64_t> blockedSupply;
    const uint32_t limit = lossRate > 0.0 ? 8 : 1;
    std::priority_queue<Label, std::vector<Label>, std::greater<Label>> pq;
    pq.push({0, 0, dst, 0, 0, stateRemCap[dst]});
    while (!pq.empty()) {
      const auto cur = pq.top();
      pq.pop();
      auto& [count, fastest] = visits[cur.node];
      if (count >= limit || (count && fastest <= cur.weeks)) continue;
      ++count;
      fastest = cur.weeks;
      const size_t index = labels.size();
      labels.push_back(cur);
      if (auto it = revAdj.find(cur.node); it != revAdj.end()) {
        for (const auto& ae : it->second) {
          const auto& leg = sortedLegs[ae.legIdx];
          const uint32_t u = ae.from;
          if (stateMap.at(u).market != market) continue;
          double cap = std::min({cur.capacity, stateRemCap[u], legRemCap[ae.legIdx]});
          if (leg.usesSeaGate) {
            if (!seaEligible(stateMap.at(u)) || !seaEligible(stateMap.at(cur.node))) continue;
            cap = std::min({cap, stateSeaRemCap.at(u), stateSeaRemCap.at(cur.node)});
          }
          if (cap <= 0 || cap + 1e-12 < minimum) continue;
          const auto& mode = config.Mode(leg.mode);
          const uint32_t weeks = leg.transitWeeksOverride.value_or(mode.transitWeeks);
          if (weeks > UINT32_MAX - cur.weeks) continue;
          const auto& [n, t] = visits[u];
          if (n >= limit || (n && t <= cur.weeks + weeks)) continue;
          const double rate = leg.ratePerCapacityPerDistanceOverride.value_or(mode.ratePerCapacityPerDistance);
          const double handling = leg.handlingFeePerCapacityOverride.value_or(mode.fixedHandlingFeeGbp);
          const double cost = cur.cost + (std::max(0.0, rate * leg.distance) + std::max(0.0, handling)) * capFactor;
          if (std::isfinite(cost)) pq.push({cost, cur.weeks + weeks, u, ae.legIdx, index, cap});
        }
      }
      const auto sIt = nodes.find({cur.node, goodId});
      if (cur.node == dst || sIt == nodes.end()) continue;
      const auto& seller = sIt->second;
      if (seller.remainingExport <= 0 || seller.originPriceFixed <= 0) continue;
      const auto& sellerBounds = budget(cur.node);
      const int64_t desired = std::min(need, seller.remainingExport);
      const double reqCap = ComputeCapacityUnits(desired, capFactor);
      ShadowCarrierAllocation alloc;
      alloc.carriedMilli = desired;
      if (cur.capacity + 1e-12 < reqCap) {
        alloc = AllocateCarriedMilliDeterministic({{state.nextLotId, desired, reqCap, cur.capacity}}).front();
        if (alloc.skipped || alloc.carriedMilli <= 0) continue;
      }

      // Use the same rounded receipts and surviving quantity for the budget
      // check, route comparison and eventual settlement.
      ShadowLotRecord candidate;
      candidate.simulatedOnly = false;
      std::vector<size_t> path;
      for (size_t i = index; i != 0; i = labels[i].next) {
        const auto& hop = labels[i];
        const auto& leg = sortedLegs[hop.edge];
        const auto& mode = config.Mode(leg.mode);
        const bool known = leg.operatorKnownOverride.value_or(leg.operatorBuildingHandle != 0 ||
                                                               mode.operatorKnownByDefault);
        path.push_back(hop.edge);
        candidate.legs.push_back({leg.edgeId, hop.node, labels[hop.next].node, leg.mode, leg.distance,
                                  0, 0, 0, known ? leg.operatorBuildingHandle : 0, known, !known});
        candidate.simulatedOnly |= !known;
      }
      int64_t usable = 0, buyerBudget = 0, sellerCosts = 0;
      auto quote = [&](int64_t q) {
        const double used = ComputeCapacityUnits(q, capFactor);
        candidate.totalFeeFixed = 0;
        for (size_t i = 0; i < path.size(); ++i) {
          auto& rec = candidate.legs[i];
          const auto& leg = sortedLegs[path[i]];
          const auto& mode = config.Mode(leg.mode);
          rec.capacityUsed = used;
          rec.feeFixed = shadow_detail::FeeForCapacityFixed(
              used, leg.ratePerCapacityPerDistanceOverride.value_or(mode.ratePerCapacityPerDistance),
              leg.distance, leg.handlingFeePerCapacityOverride.value_or(mode.fixedHandlingFeeGbp),
              &rec.handlingFeeFixed);
          if (rec.feeFixed > INT64_MAX - rec.handlingFeeFixed ||
              rec.TotalFeeFixed() > INT64_MAX - candidate.totalFeeFixed) return false;
          candidate.totalFeeFixed += rec.TotalFeeFixed();
        }
        usable = q - ApplyCompoundedTransitLossMilli(q, lossRate, cur.weeks);
        if (usable <= 0) return false;
        const __int128 value = (__int128(q) * seller.originPriceFixed + kQuantityScale / 2) / kQuantityScale;
        if (value <= 0 || value > INT64_MAX) return false;
        buyerBudget = shadow_detail::ClampBudgetForUnitBounds(
            usable, int64_t(value), true, buyerBounds, buyer.buyerExtraFeeRem);
        sellerCosts = shadow_detail::ClampBudgetForUnitBounds(
            q, int64_t(value), false, sellerBounds, seller.sellerExtraFeeRem);
        return QuoteFreight({q, seller.originPriceFixed, candidate.totalFeeFixed,
                             buyerBudget, sellerCosts, share, true}).has_value();
      };
      int64_t q = alloc.carriedMilli;
      if (!quote(q)) {
        if (usable <= 0) continue;
        // Count the available supply once, even if several routes fail the same budget.
        auto& blocked = blockedSupply[cur.node];
        blocked = std::max(blocked, q);
        if (!buyer.buyerBudgetLimited && !seller.sellerBudgetLimited) continue;
        // A fixed weekly fee pool may fund a smaller lot. Probe whole milli-orders only.
        int64_t lo = 0, hi = q;
        while (hi - lo > 1) {
          const int64_t mid = lo + (hi - lo) / 2;
          if (quote(mid)) lo = mid;
          else hi = mid;
        }
        if (!lo || !quote(lo)) continue;
        q = lo;
      }
      candidate.schemes = CompareFreightSchemes(q, seller.originPriceFixed, candidate.totalFeeFixed,
                                                 buyerBudget, sellerCosts, share);
      const auto& bill = candidate.schemes.dynamicC;
      if (!bill.feasible) continue;
      const int64_t landed = int64_t(std::min<__int128>(
          (__int128(bill.buyerPaidFixed) * kQuantityScale + usable / 2) / usable, INT64_MAX));
      const uint64_t arrival = week + cur.weeks;
      if (best.lot.carriedMilli > 0 && std::tie(landed, arrival, cur.node) >=
          std::tie(best.expectedLanded, best.lot.arrivalWeek, best.lot.source)) continue;
      candidate.market = market;
      candidate.good = goodId;
      candidate.source = cur.node;
      candidate.destination = dst;
      candidate.departWeek = week;
      candidate.arrivalWeek = arrival;
      candidate.orderedMilli = desired;
      candidate.carriedMilli = q;
      candidate.fractionalRemainderMilli = alloc.fractionalRemainderMilli;
      candidate.originPriceFixed = seller.originPriceFixed;
      candidate.dynamicBuyerShareFixed = share;
      candidate.capacityFactor = capFactor;
      candidate.rounded = alloc.rounded;
      candidate.mixedWithInternational = seller.mixed || buyer.mixed;
      candidate.estimated = candidate.mixedWithInternational || candidate.rounded || candidate.simulatedOnly;
      best.expectedLanded = landed;
      best.budgetShortfall = alloc.carriedMilli - q;
      best.totalUnitFreightFixed = shadow_detail::RoundGbpToFixed(cur.cost);
      best.legIndices = std::move(path);
      best.lot = std::move(candidate);
    }
    if (best.lot.carriedMilli == 0) {
      for (const auto& [sid, blocked] : blockedSupply) {
        best.budgetShortfall += std::min(need - best.budgetShortfall, blocked);
      }
    }
    return best;
  };

  // Step 4: Multi-round sourcing & carriage allocation.
  auto dispatchPhase = [&](bool safetyStockPass) {
    for (const auto& [market, goodId] : activeMarketGoods) {
      const auto& g = *goodMap.at(goodId);
      const auto prof = ResolveGoodsProfile(g.key, config);
      const double capFactor = config.CapacityFactor(prof);
      for (uint32_t dst : marketStates[market]) {
        auto dIt = nodes.find({dst, goodId});
        if (dIt == nodes.end()) continue;
        auto& dstNode = dIt->second;
        // Reopening an unfilled operating order as safety stock counts the same blocked supply twice.
        if (safetyStockPass && dstNode.remainingOperatingNeed > 0) continue;
        int64_t& need = safetyStockPass ? dstNode.remainingSafetyNeed : dstNode.remainingOperatingNeed;
        for (uint32_t round = 0; need > 0 && round < config.maxRerouteRounds; ++round) {
          auto best = findCheapestPath(market, dst, goodId, capFactor, prof.transitLossRatePerWeek, need);
          auto& lot = best.lot;
          const int64_t carriedMilli = lot.carriedMilli;
          if (carriedMilli <= 0 || round + 1 == config.maxRerouteRounds) {
            dstNode.unmetBudget = shadow_detail::SaturatingAddI64(dstNode.unmetBudget, best.budgetShortfall);
          }
          if (carriedMilli <= 0) break;
          lot.lotId = state.nextLotId++;
          auto& srcNode = nodes.at({lot.source, goodId});
          const double usedCap = ComputeCapacityUnits(carriedMilli, capFactor);
          // A through port is shared by its two adjacent sea legs.
          bool previousSea = false;
          stateRemCap[lot.source] -= usedCap;
          for (size_t i = 0; i < best.legIndices.size(); ++i) {
            const size_t li = best.legIndices[i];
            const auto& leg = lot.legs[i];
            legRemCap[li] = std::max(0.0, legRemCap[li] - usedCap);
            stateRemCap[leg.toState] = std::max(0.0, stateRemCap[leg.toState] - usedCap);
            if (sortedLegs[li].usesSeaGate) {
              if (!previousSea) stateSeaRemCap[leg.fromState] -= usedCap;
              stateSeaRemCap[leg.toState] -= usedCap;
            }
            previousSea = sortedLegs[li].usesSeaGate;
          }

          const auto& dc = lot.schemes.dynamicC;
          if (dstNode.buyerBudgetLimited) {
            dstNode.buyerExtraFeeRem = std::max<int64_t>(0, dstNode.buyerExtraFeeRem - dc.buyerFeeFixed);
          }
          if (srcNode.sellerBudgetLimited) {
            srcNode.sellerExtraFeeRem = std::max<int64_t>(0, srcNode.sellerExtraFeeRem - dc.sellerFeeFixed);
          }
          srcNode.remainingExport -= carriedMilli;
          need -= carriedMilli;
          shippedMilli[{lot.source, goodId}] += carriedMilli;

          if (lot.arrivalWeek <= week) {
            receipts[{dst, goodId}].Add(carriedMilli, dc.buyerPaidFixed, best.totalUnitFreightFixed,
                                        dc.buyerShareEffectiveFixed, lot.estimated,
                                        lot.simulatedOnly, lot.mixedWithInternational);
          } else {
            state.inTransit.push_back(ShadowInTransitLot{
                lot.lotId, lot.market, lot.good, lot.source, lot.destination,
                lot.departWeek, lot.arrivalWeek, lot.carriedMilli, lot.originPriceFixed,
                dc.buyerFeeFixed, dc.sellerFeeFixed, dc.buyerPaidFixed, dc.sellerReceivedFixed,
                lot.estimated, lot.mixedWithInternational, lot.simulatedOnly, lot.legs});
            state.lockedContracts.push_back(ShadowCommittedContract{
                lot.lotId, lot.market, lot.good, lot.source, lot.destination,
                week, lot.carriedMilli, lot.originPriceFixed, dc.buyerShareEffectiveFixed,
                dc.buyerPaidFixed, dc.sellerReceivedFixed});
          }

          // Carrier revenue accounting: separate verified operators from simulated fees.
          for (const auto& rec : lot.legs) {
            if (rec.operatorKnown && rec.operatorBuildingHandle != 0) {
              res.valuation.carrierRevenueByBuildingFixed[rec.operatorBuildingHandle] += rec.TotalFeeFixed();
            } else {
              res.valuation.simulatedRevenueByStateFixed[rec.fromState] += rec.TotalFeeFixed();
            }
          }

          res.lots.push_back(std::move(lot));
        }
      }
    }
  };
  dispatchPhase(false); // operating demand first
  // Reserve local stock only after all operating orders. A state cannot sell
  // the same surplus it is currently trying to replenish.
  for (auto& [k, wn] : nodes) {
    const int64_t target = shadow_detail::SaturatingMulNonNegI64(config.stockTargetWeeks, wn.localUseTarget);
    wn.safetyStockDemand = std::max<int64_t>(0, wn.safetyStockDemand - wn.remainingExport);
    wn.replenishmentDemand = shadow_detail::SaturatingAddI64(wn.operatingDemand, wn.safetyStockDemand);
    wn.remainingSafetyNeed = wn.safetyStockDemand;
    wn.remainingExport = std::max<int64_t>(0, wn.remainingExport - target);
  }
  dispatchPhase(true);  // safety stock replenishment second

  // Step 5: Compute actual usage, storage loss, closing stock, output caps & conservation check.
  std::map<uint32_t, double> stateMinInputRatio;
  int64_t closingStockTotal = 0;
  int64_t closingInTransitTotal = 0;
  for (const auto& lot : state.inTransit) closingInTransitTotal += lot.quantityMilli;

  int64_t totalProduced = 0, totalIntlNet = 0, totalUsed = 0;
  int64_t totalStorageLoss = 0, totalTransitLoss = 0;

  for (const auto& k : allKeys) {
    auto nIt = nodes.find(k);
    auto sIt = stateMap.find(k.state);
    auto gIt = goodMap.find(k.good);
    if (nIt == nodes.end() || sIt == stateMap.end() || gIt == goodMap.end()) continue;
    auto& wn = nIt->second;
    const auto& s = sIt->second;
    const auto& g = *gIt->second;
    const auto prof = ResolveGoodsProfile(g.key, config);
    const auto oIt = orderMap.find(k);
    const int64_t intlDelta = (oIt != orderMap.end() && oIt->second.intlAlreadyNetted)
        ? 0
        : (wn.intlImp - wn.intlExp);
    const int64_t open = openingStock[k];
    const auto& receipt = receipts[k];
    const int64_t arr = receipt.quantity;
    const int64_t ship = shippedMilli[k];
    const int64_t rawAvailForUse = shadow_detail::SaturatingAddI64(
        shadow_detail::SaturatingAddI64(open, wn.localProd),
        shadow_detail::SaturatingAddI64(intlDelta, arr - ship));
    int64_t effectiveIntlDelta = intlDelta;
    int64_t availForUse = rawAvailForUse;
    if (rawAvailForUse < 0) {
      effectiveIntlDelta = shadow_detail::SaturatingAddI64(intlDelta, -rawAvailForUse);
      availForUse = 0;
      res.diagnostics.push_back("intl_export_exceeded_available");
    }
    const int64_t actualUsed = std::min(availForUse, wn.localUseTarget);
    const int64_t preLossClosing = availForUse - actualUsed;
    const int64_t storageLoss = ApplyLossRateMilli(preLossClosing, prof.storageLossRatePerWeek);
    const int64_t closing = preLossClosing - storageLoss;

    const double availRatio = (wn.localUseTarget > 0)
        ? std::clamp(double(actualUsed) / double(wn.localUseTarget), 0.0, 1.0)
        : 1.0;
    const double vanillaCap = std::clamp(s.vanillaOutputCapRatio, 0.0, 1.0);
    if (oIt != orderMap.end() && oIt->second.requiredInput && wn.localUseTarget > 0) {
      auto rIt = stateMinInputRatio.find(k.state);
      if (rIt == stateMinInputRatio.end()) stateMinInputRatio[k.state] = availRatio;
      else rIt->second = std::min(rIt->second, availRatio);
    }

    // Separate unmet source vs transport gap (excluding budget-blocked lots already tracked).
    const int64_t remainingNeed = shadow_detail::SaturatingAddI64(wn.remainingOperatingNeed, wn.remainingSafetyNeed);
    if (remainingNeed > 0) {
      int64_t marketSpareSupply = 0;
      for (uint32_t sid : marketStates[s.market]) {
        if (sid == k.state) continue;
        if (auto it = nodes.find({sid, k.good}); it != nodes.end()) {
          marketSpareSupply = shadow_detail::SaturatingAddI64(marketSpareSupply, it->second.remainingExport);
        }
      }
      const int64_t remainingUnbudgeted = std::max<int64_t>(0, remainingNeed - wn.unmetBudget);
      wn.unmetTransport = std::min(remainingUnbudgeted, std::max<int64_t>(0, marketSpareSupply - wn.unmetBudget));
      wn.unmetSource = remainingUnbudgeted - wn.unmetTransport;
    }

    ShadowInventoryState inv;
    inv.stockMilli = closing;
    inv.lastWeekUsedMilli = actualUsed;
    inv.lastWeekReceivedMilli = arr;
    inv.lastWeekShippedMilli = ship;
    inv.lastWeekStorageLossMilli = storageLoss;
    state.inventory[k] = inv;

    if (arr > 0) {
      state.lastLandedCostFixed[k] = int64_t(std::min<__int128>(
          (__int128(receipt.paid) * kQuantityScale + arr / 2) / arr, INT64_MAX));
    } else if (wn.originPriceFixed > 0) {
      state.lastLandedCostFixed[k] = wn.originPriceFixed;
    }

    ShadowInventoryReport rep;
    rep.state = k.state;
    rep.market = s.market;
    rep.good = k.good;
    rep.openingStockMilli = open;
    rep.localProducedMilli = wn.localProd;
    rep.intlImportMilli = wn.intlImp;
    rep.intlExportMilli = wn.intlExp;
    rep.domesticArrivedMilli = arr;
    rep.domesticTransitLossMilli = transitLossMilli[k];
    rep.localTargetUseMilli = wn.localUseTarget;
    rep.actualUsedMilli = actualUsed;
    rep.domesticShippedMilli = ship;
    rep.storageLossMilli = storageLoss;
    rep.closingStockMilli = closing;
    rep.targetStockMilli = shadow_detail::SaturatingMulNonNegI64(
        uint64_t(config.stockTargetWeeks), wn.localUseTarget);
    rep.replenishmentDemandMilli = wn.replenishmentDemand;
    rep.operatingDemandMilli = wn.operatingDemand;
    rep.safetyStockDemandMilli = wn.safetyStockDemand;
    rep.unmetSourceMilli = wn.unmetSource;
    rep.unmetTransportMilli = wn.unmetTransport;
    rep.unmetBudgetMilli = wn.unmetBudget;
    rep.availInputRatio = availRatio;
    rep.vanillaOutputCapRatio = vanillaCap;
    rep.effectiveOutputCapRatio = std::min(vanillaCap, availRatio);
    rep.mixedWithInternational = wn.mixed || receipt.mixed;
    if (auto iIt = intlNet.find(k); iIt != intlNet.end()) {
      rep.intlImportRemainder1e5 = iIt->second.importRem1e5;
      rep.intlExportRemainder1e5 = iIt->second.exportRem1e5;
    }
    res.inventoryReports.push_back(rep);

    closingStockTotal = shadow_detail::SaturatingAddI64(closingStockTotal, closing);
    totalProduced = shadow_detail::SaturatingAddI64(totalProduced, wn.localProd);
    totalIntlNet = shadow_detail::SaturatingAddI64(totalIntlNet, effectiveIntlDelta);
    totalUsed = shadow_detail::SaturatingAddI64(totalUsed, actualUsed);
    totalStorageLoss = shadow_detail::SaturatingAddI64(totalStorageLoss, storageLoss);
    totalTransitLoss = shadow_detail::SaturatingAddI64(totalTransitLoss, transitLossMilli[k]);
  }

  for (const auto& [sid, s] : stateMap) {
    const double vanillaCap = std::clamp(s.vanillaOutputCapRatio, 0.0, 1.0);
    const auto rIt = stateMinInputRatio.find(sid);
    const double availRatio = (rIt != stateMinInputRatio.end()) ? rIt->second : 1.0;
    // Never multiply vanillaCap * availRatio (ECONOMY_PROPOSAL.md §3 line 125).
    res.stateOutputCapRatios[sid] = std::min(vanillaCap, availRatio);
  }

  // Market-wide conservation check: Δ(stock + inTransit) == produced + intlNet - used - losses.
  const int64_t lhs = (closingStockTotal + closingInTransitTotal) -
                      (openingStockTotal + openingInTransitTotal);
  const int64_t rhs = totalProduced + totalIntlNet - totalUsed - totalStorageLoss - totalTransitLoss;
  res.marketConservationErrorMilli = lhs - rhs;

  // Deterministic plan digest covering all feasible lots and closing inventory.
  uint64_t digest = 14695981039346656037ULL;
  // Process-local world epochs change across reloads, even for the same economic inputs.
  digest = shadow_detail::Fnv1aMix(digest, week);
  for (const auto& lot : res.lots) {
    digest = shadow_detail::Fnv1aMix(digest, lot.source);
    digest = shadow_detail::Fnv1aMix(digest, lot.destination);
    digest = shadow_detail::Fnv1aMix(digest, lot.good);
    digest = shadow_detail::Fnv1aMix(digest, uint64_t(lot.carriedMilli));
    digest = shadow_detail::Fnv1aMix(digest, uint64_t(lot.schemes.dynamicC.buyerPaidFixed));
    digest = shadow_detail::Fnv1aMix(digest, uint64_t(lot.schemes.dynamicC.sellerReceivedFixed));
  }
  for (const auto& [k, inv] : state.inventory) {
    digest = shadow_detail::Fnv1aMix(digest, k.state);
    digest = shadow_detail::Fnv1aMix(digest, k.good);
    digest = shadow_detail::Fnv1aMix(digest, uint64_t(inv.stockMilli));
  }
  state.lastPlanDigest = digest;

  // Export read-only ShadowValuationSnapshot.
  res.valuation.worldEpoch = input.worldEpoch;
  res.valuation.weekIndex = week;
  res.valuation.planDigest = digest;
  res.valuation.readOnly = true;
  res.valuation.lots = res.lots;
  for (const auto& rep : res.inventoryReports) {
    const ShadowStateGoodKey k{rep.state, rep.good};
    const auto& wn = nodes.at(k);
    ShadowValuationSnapshot::Entry e;
    e.market = rep.market;
    e.state = rep.state;
    e.good = rep.good;
    e.originPriceFixed = wn.originPriceFixed;
    const auto& receipt = receipts.at(k);
    e.landedUnitPriceFixed = receipt.quantity > 0 ? state.lastLandedCostFixed.at(k) : wn.originPriceFixed;
    e.marginalUnitFreightFixed = receipt.marginalFreight;
    e.deliveredMilli = receipt.quantity;
    e.unmetSourceMilli = rep.unmetSourceMilli;
    e.unmetTransportMilli = rep.unmetTransportMilli;
    e.stockMilli = rep.closingStockMilli;
    e.stockCoverageWeeks = rep.localTargetUseMilli > 0
        ? double(rep.closingStockMilli) / double(rep.localTargetUseMilli)
        : 0.0;
    e.effectiveOutputCapRatio = res.stateOutputCapRatios[rep.state];
    e.buyerShareFixed = receipt.buyerShare;
    e.estimated = receipt.estimated || rep.mixedWithInternational;
    e.mixedWithInternational = rep.mixedWithInternational;
    e.simulatedOnly = receipt.simulated;
    res.valuation.entries.emplace(k, e);
  }

  res.nextState = std::move(state);
  return res;
}

// Adapter from an existing EconomySnapshot (read-only copy) into ShadowEconomyInput.
// Never reads MAPI/market-access weights into shadow pricing fields.
inline std::optional<ShadowEconomyInput> BuildShadowInputFromSnapshot(
    const EconomySnapshot& snapshot, uint64_t hour, std::string* error = nullptr) {
  auto fail = [&](const char* msg) -> std::optional<ShadowEconomyInput> {
    if (error) *error = msg;
    return std::nullopt;
  };
  if (!snapshot.nativeTrade || !snapshot.nativeTrade->domestic) {
    return fail("snapshot missing nativeTrade domestic sources");
  }
  const auto& trade = *snapshot.nativeTrade;
  ShadowEconomyInput out;
  out.worldEpoch = snapshot.world;
  out.hour = hour;
  out.goods = snapshot.goods;
  out.statePairs = trade.statePairs;

  std::map<uint32_t, const NativeStateCapacitySnapshot*> capacities;
  for (const auto& sc : trade.stateCapacities) {
    if (!capacities.emplace(sc.state, &sc).second) return fail("duplicate shadow state capacity");
  }
  const auto& params = trade.capacityParams;
  if (!(params.transportPerFreight > 0) || !std::isfinite(params.transportPerFreight) ||
      !(params.k1 >= 0) || !std::isfinite(params.k1)) return fail("invalid shadow capacity parameters");

  auto splineDistance = [&](uint64_t splineKey) -> double {
    if (!trade.geometry || splineKey == UINT64_MAX) return 1.0;
    const auto conn = trade.geometry->connections.find(splineKey);
    if (conn == trade.geometry->connections.end() || conn->second.empty()) return 1.0;
    double len = 0.0;
    for (uint64_t stripId : conn->second) {
      const auto stIt = trade.geometry->strips.find(stripId);
      if (stIt == trade.geometry->strips.end() || stIt->second.size() < 2) return 1.0;
      const NativeSplinePoint* prevPt = nullptr;
      for (uint32_t pid : stIt->second) {
        const auto pIt = trade.geometry->points.find(pid);
        if (pIt == trade.geometry->points.end() ||
            !std::isfinite(pIt->second.x) || !std::isfinite(pIt->second.z)) {
          return 1.0;
        }
        if (prevPt) {
          len += std::hypot(double(pIt->second.x) - prevPt->x, double(pIt->second.z) - prevPt->z);
        }
        prevPt = &pIt->second;
      }
    }
    return (std::isfinite(len) && len > 0.0) ? len : 1.0;
  };

  std::map<uint32_t, uint32_t> stateMarket;
  for (const auto& st : trade.states) {
    stateMarket[st.id] = st.market;
    ShadowStateInput s;
    s.state = st.id;
    s.market = st.market;
    s.grossInfraFallback = true;
    s.stateCapacityLimit = 0.0;
    if (auto it = capacities.find(st.id); it != capacities.end()) {
      const auto cap = ToStateCapacityInput(*it->second);
      s.localTransPriceFixed = cap.localTransPriceFixed;
      s.grossInfraFallback = cap.grossInfraFallback;
      s.seaAccessFactor = cap.seaAccessFactor;
      const auto net = *cap.grossInfrastructure - (cap.railInfrastructure + cap.infrastructureUsage);
      s.stateCapacityLimit = std::max(0.0, net) * params.k1 +
                             cap.availableTransportSupply * params.RailPerTransport();
      if (!std::isfinite(*s.stateCapacityLimit)) return fail("invalid shadow state capacity");
      // Keep vanilla MAPI/market access strictly in ignored reference fields.
      out.referenceMarketAccessIgnored[st.id] = cap.vanillaMarketAccess;
      out.referenceMapiIgnored[st.id] = cap.basePriceImpact + cap.scriptPriceModifiers;
    }
    out.states.push_back(s);
  }

  for (const auto& ord : trade.domestic->orders) {
    ShadowOrderInput o;
    o.state = ord.state;
    o.market = ord.market;
    o.good = ord.good;
    o.localProductionMilli = ord.production;
    o.localConsumptionMilli = ord.consumption;
    out.orders.push_back(o);
  }

  for (const auto& lc : trade.domestic->land) {
    if (!stateMarket.count(lc.source) || !stateMarket.count(lc.destination)) continue;
    ShadowRouteLegInput leg;
    leg.edgeId = uint64_t(lc.id);
    leg.fromState = lc.source;
    leg.toState = lc.destination;
    leg.mode = (lc.type == 4) ? ShadowTransportMode::Rail : ShadowTransportMode::Road;
    leg.operatorKnownOverride = false;
    leg.distance = lc.direct ? double(lc.direct->distanceFixed) / 100000.0 : splineDistance(lc.spline);
    out.legs.push_back(leg);
  }
  for (const auto& lane : trade.domestic->shipping.lanes) {
    if (lane.kind != 0 || lane.provinces.empty() || lane.fromState == lane.toState ||
        !stateMarket.count(lane.fromState) || !stateMarket.count(lane.toState)) continue;
    if (stateMarket[lane.fromState] != stateMarket[lane.toState]) continue;
    ShadowRouteLegInput leg;
    leg.edgeId = (uint64_t(1) << 63) | uint64_t(lane.id);
    leg.fromState = lane.fromState;
    leg.toState = lane.toState;
    leg.mode = ShadowTransportMode::Coastal;
    leg.operatorKnownOverride = false;
    leg.distance = double(lane.travelDistanceFixed) / double(kNativeShippingDistanceScale);
    leg.usesSeaGate = true;
    out.legs.push_back(leg);
  }
  if (error) error->clear();
  return out;
}

} // namespace v3

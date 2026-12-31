#pragma once
#include "freight.h"
#include "logistics_capacity.h"
#include <optional>

namespace v3 {
struct NativeTradeView;
struct ScopeCapacitySummary {
  double rawLa=1.0,dampedLa=1.0;
  double targetTotal=0.0,fulfilledTotal=0.0;
  UnmetBreakdown unmet;
  double baseCapacity=0.0,railCapacity=0.0,totalCapacity=0.0;
  std::optional<double> seaCapacity;
  double baseCarried=0.0,railCarried=0.0,seaCarried=0.0,endpointCarried=0.0,transitCarried=0.0;
  double estimatedTransportDemand=0.0,settledTransportDemand=0.0;
  double priceDelta=0.0,finalPriceImpact=0.75,effectivePriceWeight=0.75;
  uint32_t stateCount=0,scheme3ACount=0;
  bool priceImpactKnown=true;
  bool laSmoothed=false;
};
struct NativeTradeSummary {
  int64_t marketQuantity=0,scopeQuantity=0,scopeDrawable=0,selectionQuantity=0,filteredQuantity=0;
  int64_t domesticMarketQuantity=0,domesticScopeQuantity=0,domesticSelectionQuantity=0;
};
enum class GoodsCategory : uint8_t { Staple=1, Industrial=2, Luxury=4, Military=8 };
struct LogisticsOrders { std::string name; double quantity=0; };
struct LogisticsGood {
  uint32_t id=0;
  std::string name,key,category;
  std::optional<double> price, priceDeviation;
  double freight=0,share=0,sellOrders=0,buyOrders=0;
  std::vector<LogisticsOrders> sellers,buyers;
  std::optional<FreightDemand> intermediaryDemand;
  std::optional<int64_t> tradeQuantity; // original1e5 units, distinct from model work
  std::string domesticQuote="--";
};
struct LogisticsMarket { uint32_t id=0; std::string name; };
struct LogisticsState { uint32_t id=0,market=0; std::string name; };
struct LogisticsQuote {
  uint32_t market=0,good=0;
  std::optional<double> price,basePrice;
};
// Copied presentation data only. Missing prices/calibration remain unknown,
// never zero or invented game readings. Build it outside the render callback.
struct LogisticsDocument {
  uint64_t world=0,revision=0;
  uint32_t market=0;
  FreightViewKind kind=FreightViewKind::Market;
  uint32_t state=UINT32_MAX;
  std::vector<LogisticsMarket> markets;
  std::vector<LogisticsState> states;
  std::vector<LogisticsGood> goods;
  double allFreight=0,filteredFreight=0,builtRailLength=0;
  double selectionFreight=0; // card total before transient map-only hover
  // Model demand for the selected scope, in orders. Allocated is bounded by
  // target; unmet is the difference and is never folded into drawn freight.
  double targetImport=0,allocatedImport=0,unmetDemand=0;
  std::optional<FreightDemand> intermediaryDemand;
  uint32_t freightDemandRevision=0;
  // True only for the explicit debug test input; the UI must label it and the
  // native game panel must never receive such a document.
  bool synthetic=false;
  // Market heat reference from the immutable FreightView. Zero means the market
  // has no freight; the legend must not invent a full scale.
  double heatReference=0;
  uint32_t heatScaleRevision=0;
  std::optional<double> railKilometres;
  std::optional<double> railMapUnits; // authored 2D polyline length; no kilometre calibration implied
  std::optional<NativeTradeSummary> nativeTrade;
  std::optional<ScopeCapacitySummary> scopeCapacity;
};
LogisticsDocument BuildLogisticsDocument(const EconomySnapshot&,const NativeTradeView&,const FreightFilter&);
std::string FormatNativeTradeQuantity(int64_t quantity,bool compact=false);
LogisticsDocument BuildLogisticsDocument(const EconomySnapshot&, const FreightResult&,
    const FreightFilter&, const std::vector<LogisticsQuote>& quotes={},
    const std::vector<LogisticsMarket>& markets={}, const std::vector<LogisticsState>& states={},
    std::optional<double> mapUnitsPerKilometre={});
// Player-facing variable value. Missing, synthetic or invalid data stays --.
std::string FormatFreightDemand(const LogisticsDocument*);
std::string FormatFreightDemandLedger(const LogisticsDocument*);
// Native card work for the current filters; hover does not change this total.
std::string FormatFreightWork(const LogisticsDocument*);
std::string FormatLaidTrack(const LogisticsDocument*);
// Canonical per-good native variable payload; missing/synthetic input clears it.
std::vector<std::pair<std::string,std::string>> FormatFreightGoods(const LogisticsDocument*);
// State work uses separate keys; a market document or different state is refused.
std::vector<std::pair<std::string,std::string>> FormatStateFreightGoods(const LogisticsDocument*,uint32_t state);
// Overload for callers that already own the cached aggregate: avoids rebuilding
// the view on the UI thread.
LogisticsDocument BuildLogisticsDocument(const EconomySnapshot&, const FreightResult&,
    const FreightView&, const FreightFilter&, const std::vector<LogisticsQuote>& quotes={},
    const std::vector<LogisticsMarket>& markets={}, const std::vector<LogisticsState>& states={},
    std::optional<double> mapUnitsPerKilometre={});

// View navigation is separate from the freight filter. A row hover temporarily
// overrides only map selection; it cannot erase category/search/detail state.
struct LogisticsSelection {
  uint32_t market=0,state=0;
  uint8_t categories=15;
  std::string search;
  bool flowsVisible=true;
  int64_t selectedGood=-1,hoverGood=-1;
  int mapDirection=0;
  FreightTransport mapTransport=FreightTransport::All;
  FreightColorMode colorMode=FreightColorMode::Business;
  FreightViewKind kind=FreightViewKind::Market;
  bool restrictGoods=false;
  std::vector<uint32_t> allowedGoods;
  bool explicitMarket=false; // native ID 0 differs from an unspecified legacy selection
  void SetCategory(GoodsCategory category);
  void AllCategories();
  void Search(std::string value);
  void OpenGood(uint32_t good);
  void Back();
  void SelectMarket(uint32_t id);
  void SelectState(uint32_t id);
  bool Matches(const LogisticsGood&) const;
  FreightFilter Filter() const;
};
} // namespace v3

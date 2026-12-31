#include "logistics_ui.h"
#include "log.h"
#include "native_trade_view.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>

namespace v3 {
namespace {
std::string Lower(std::string value) {
  for (char& c:value) if (c>='A' && c<='Z') c+=32;
  return value;
}
uint8_t Category(const std::string& name) {
  if (name=="staple") return 1;
  if (name=="industrial") return 2;
  if (name=="luxury") return 4;
  if (name=="military") return 8;
  return 0;
}
std::string CompactQuantity(double value) {
  static constexpr const char* suffixes[]={"","k","M","B","T"};
  unsigned suffix=0;
  while(value>=1000 && suffix<4){value/=1000;++suffix;}
  if(std::round(value*100)>=100000 && suffix<4){value/=1000;++suffix;}
  char text[64];
  std::snprintf(text,sizeof(text),"%.*f",value>0 && value<0.01?5:2,value);
  std::string result=text;
  while(result.back()=='0')result.pop_back();
  if(result.back()=='.')result.pop_back();
  return result+suffixes[suffix];
}
} // namespace
std::string FormatNativeTradeQuantity(int64_t quantity,bool compact) {
  if(quantity<0)return "--";
  if(compact)return CompactQuantity(double(quantity)/kNativeTradeQuantityScale);
  char fraction[8];std::snprintf(fraction,sizeof(fraction),"%05lld",(long long)(quantity%kNativeTradeQuantityScale));
  std::string value=std::to_string(quantity/kNativeTradeQuantityScale)+"."+fraction;
  while(value.back()=='0' && value.size()-value.find('.')>3)value.pop_back();
  return value;
}
static std::string FormatDemand(const std::optional<FreightDemand>& demand) {
  if (!demand) return "-- / -- / --";
  const auto& d = *demand;
  if (!std::isfinite(d.target) || !std::isfinite(d.fulfilled) || !std::isfinite(d.unmet) ||
      d.target < 0 || d.fulfilled < 0 || d.unmet < 0 || d.fulfilled > d.target)
    return "-- / -- / --";
  char buffer[192];
  std::snprintf(buffer, sizeof(buffer), "%.2f / %.2f / %.2f", d.target, d.fulfilled, d.unmet);
  return buffer;
}
// One compact line for the base-scope demand ledger: the total plus every
// good with a nonzero contribution, so live sessions can reconcile rows
// against the ledger without pixel forensics. Empty when nothing to report.
std::string FormatFreightDemandLedger(const LogisticsDocument* document) {
  if (!document || !document->world || document->synthetic ||
      document->freightDemandRevision != kFreightDemandRevision || !document->intermediaryDemand ||
      document->goods.size() > 128) return {};
  std::string goods;
  char item[96];
  for (const auto& good:document->goods) {
    if (!good.intermediaryDemand) continue;
    if (good.key.empty() || good.key.size() > 32 ||
        std::any_of(good.key.begin(),good.key.end(),[](char c){
            return !((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_');})) return {};
    const auto& d = *good.intermediaryDemand;
    if (!std::isfinite(d.target) || !std::isfinite(d.fulfilled) || !std::isfinite(d.unmet)) return {};
    if (d.target == 0 && d.fulfilled == 0 && d.unmet == 0) continue;
    std::snprintf(item, sizeof(item), "%s:%.2f/%.2f/%.2f", good.key.c_str(), d.target, d.fulfilled, d.unmet);
    if (!goods.empty()) goods += ' ';
    goods += item;
  }
  if (goods.empty()) return {};
  const auto& t = *document->intermediaryDemand;
  char ledger[96];
  std::snprintf(ledger, sizeof(ledger), "total=%.2f/%.2f/%.2f ", t.target, t.fulfilled, t.unmet);
  return ledger + goods;
}
std::string FormatFreightDemand(const LogisticsDocument* document) {
  if (!document || !document->world || document->synthetic ||
      document->freightDemandRevision != kFreightDemandRevision) return "-- / -- / --";
  return FormatDemand(document->intermediaryDemand);
}
std::string FormatFreightWork(const LogisticsDocument* document) {
  if(document && document->world && !document->synthetic && document->nativeTrade){
    const auto& value=*document->nativeTrade;
    if(value.marketQuantity<0 || value.scopeQuantity<0 || value.scopeDrawable<0 || value.selectionQuantity<0 ||
       value.scopeQuantity>value.marketQuantity || value.scopeDrawable>value.scopeQuantity || value.selectionQuantity>value.scopeQuantity)return "--";
    return FormatNativeTradeQuantity(value.selectionQuantity);
  }
  if (!document || !document->world || document->synthetic ||
      !std::isfinite(document->allFreight) || document->allFreight < 0 ||
      !std::isfinite(document->selectionFreight) || document->selectionFreight < 0 ||
      document->selectionFreight > document->allFreight) return "--";
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "%.2f", document->selectionFreight);
  return buffer;
}
std::string FormatLaidTrack(const LogisticsDocument* document) {
  if(!document || !document->world || document->synthetic)return "--";
  const auto value=document->railKilometres?document->railKilometres:document->railMapUnits;
  if(!value || !std::isfinite(*value) || *value<0)return "--";
  char buffer[64];std::snprintf(buffer,sizeof(buffer),"%.2f %s",*value,document->railKilometres?"km":"MU");
  return buffer;
}
static std::string FormatDomesticQuote(const DomesticQuoteTotals& q) {
  const auto coverage=" · "+std::to_string(q.quoted)+"/"+std::to_string(uint64_t(q.quoted)+q.skipped);
  if(!q.quoted)return q.skipped?"--"+coverage:"--";
  if(q.quantityMilli<=0 || q.goodsFixed<=0 || q.sellerReceivedFixed<0 ||
     q.sellerReceivedFixed>q.goodsFixed || q.buyerPaidFixed<q.goodsFixed)return "--";
  // Amounts in 1e-5 pounds divided by milli-units give pence per quoted unit.
  const auto price=[&](int64_t amount){
    const auto pence=int64_t((__int128(amount)+q.quantityMilli/2)/q.quantityMilli);
    if(amount && !pence)return std::string("<£0.01");
    char text[32];
    std::snprintf(text,sizeof(text),"£%lld.%02d",(long long)(pence/100),int(pence%100));
    return std::string(text);
  };
  std::string result = price(q.buyerPaidFixed)+" / "+price(q.sellerReceivedFixed)+" / "+
      price(q.buyerPaidFixed-q.sellerReceivedFixed)+coverage;
  if(q.mixedCount)result+=" [mix:"+std::to_string(q.mixedCount)+"]";
  if(q.estimatedCount)result+=" [est:"+std::to_string(q.estimatedCount)+"]";
  return result;
}
static std::vector<std::pair<std::string,std::string>> FreightGoodsVariables(const LogisticsDocument* document,bool compact) {
  if (!document || !document->world || document->synthetic || document->goods.size()>128 ||
      !std::isfinite(document->allFreight) || document->allFreight<0) return {};
  std::map<std::string,std::string> values;
  for (const auto& good:document->goods) {
    if (good.key.empty() || good.key.size()>128 || std::any_of(good.key.begin(),good.key.end(),[](char c){
        return !((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_');})) return {};
    values.emplace("ironroad_good_demand_"+good.key,
        FormatDemand(document->freightDemandRevision==kFreightDemandRevision && document->intermediaryDemand
                     ?good.intermediaryDemand:std::nullopt));
    if(document->nativeTrade){
      values.emplace("ironroad_good_quote_"+good.key,good.domesticQuote);
      const int64_t total=document->nativeTrade->marketQuantity;
      const bool valid=total>=0 && good.tradeQuantity && *good.tradeQuantity>=0 && *good.tradeQuantity<=total;
      const auto quantity=valid?FormatNativeTradeQuantity(*good.tradeQuantity,compact):"--";
      char share[64];
      if(valid && total>0)std::snprintf(share,sizeof(share),"%.1f%%",double(*good.tradeQuantity)/double(total)*100);
      else std::strcpy(share,"--");
      if(!values.emplace("ironroad_good_work_"+good.key,quantity).second)return {};
      values.emplace("ironroad_good_share_"+good.key,share);continue;
    }
    const bool valid=std::isfinite(good.freight) && good.freight>=0 && good.freight<=document->allFreight;
    char work[64],share[64];
    if (valid && compact) std::snprintf(work,sizeof(work),"%s",CompactQuantity(good.freight).c_str());
    else if (valid) std::snprintf(work,sizeof(work),"%.2f",good.freight);
    else std::strcpy(work,"--");
    if (valid && document->allFreight>0)
      std::snprintf(share,sizeof(share),"%.1f%%",good.freight/document->allFreight*100);
    else std::strcpy(share,"--");
    if (!values.emplace("ironroad_good_work_"+good.key,work).second) return {};
    values.emplace("ironroad_good_share_"+good.key,share);
  }
  return {values.begin(),values.end()};
}

LogisticsDocument BuildLogisticsDocument(const EconomySnapshot& snapshot,const NativeTradeView& view,const FreightFilter& filter) {
  LogisticsDocument document;
  if(!snapshot.nativeTrade || !snapshot.world || view.world!=snapshot.world || view.revision!=snapshot.revision)return document;
  document.world=snapshot.world;document.revision=snapshot.revision;document.market=filter.market;
  document.kind=filter.kind;document.state=filter.kind==FreightViewKind::State?filter.state:UINT32_MAX;
  document.nativeTrade=NativeTradeSummary{view.marketQuantity,view.scopeQuantity,view.scopeDrawable,view.selectionQuantity,view.filteredQuantity};
  document.nativeTrade->domesticMarketQuantity=view.domesticMarketQuantity;
  document.nativeTrade->domesticScopeQuantity=view.domesticScopeQuantity;
  document.nativeTrade->domesticSelectionQuantity=view.domesticSelectionQuantity;
  document.railMapUnits=view.builtRailMapLength;
  if(document.railMapUnits)document.builtRailLength=*document.railMapUnits;
  document.targetImport=double(view.domesticTarget)/kQuantityScale;
  document.allocatedImport=double(view.domesticAllocated)/kQuantityScale;
  document.unmetDemand=double(view.domesticUnmet)/kQuantityScale;
  document.intermediaryDemand=view.domesticDemand;
  if(view.domesticDemand)document.freightDemandRevision=kFreightDemandRevision;
  document.heatReference=double(view.heatReference)/kNativeTradeQuantityScale;document.heatScaleRevision=kHeatScaleRevision;
  std::set<uint32_t> markets;
  for(const auto& state:snapshot.nativeTrade->states){
    document.states.push_back({state.id,state.market,"State "+std::to_string(state.id)});markets.insert(state.market);
  }
  for(uint32_t market:markets)document.markets.push_back({market,"Market "+std::to_string(market)});
  std::map<uint32_t,int64_t> quantities;
  for(const auto& row:view.goods)quantities.emplace(row.good,row.quantity);
  for(const auto& good:snapshot.goods){
    LogisticsGood row;row.id=good.id;row.key=good.key;row.name=good.name.empty()?good.key:good.name;row.category=good.category;
    const auto quantity=quantities.find(good.id);
    if(quantity!=quantities.end())row.tradeQuantity=quantity->second;
    if(const auto quote=view.domesticQuotes.find(good.id);quote!=view.domesticQuotes.end())
      row.domesticQuote=FormatDomesticQuote(quote->second);
    if(row.tradeQuantity && view.marketQuantity>0)row.share=double(*row.tradeQuantity)/double(view.marketQuantity);
    if(document.intermediaryDemand){
      row.intermediaryDemand=FreightDemand{};
      if(const auto demand=view.domesticGoodDemand.find(good.id);demand!=view.domesticGoodDemand.end())
        row.intermediaryDemand=demand->second;
    }
    document.goods.push_back(std::move(row));
  }
  // Base scope only: hovers and searches republish constantly, and their
  // demand payload is unchanged by construction (covered by tests).
  if(view.capacity){
    ScopeCapacitySummary cap;
    double weightedRawLa=0.0,weightedDampedLa=0.0,weightedImpact=0.0,weightedWeight=0.0,laDenom=0.0,priceDenom=0.0;
    bool anySmoothed=false;
    for(const auto& st:snapshot.nativeTrade->states){
      if(st.market!=filter.market)continue;
      if(filter.kind==FreightViewKind::State && st.id!=filter.state)continue;
      const auto it=view.capacity->states.find(st.id);
      if(it==view.capacity->states.end()){cap.stateCount=0;break;}
      const auto& o=it->second;
      ++cap.stateCount;
      if(o.transportLimited)++cap.scheme3ACount;
      cap.targetTotal+=o.TargetTotal();
      cap.fulfilledTotal+=o.FulfilledTotal();
      cap.unmet.upstreamShortage+=o.unmet.upstreamShortage;
      cap.unmet.disconnected+=o.unmet.disconnected;
      cap.unmet.seaAccessCap+=o.unmet.seaAccessCap;
      cap.unmet.landCapacityCap+=o.unmet.landCapacityCap;
      cap.unmet.transitCapacityCap+=o.unmet.transitCapacityCap;
      cap.baseCapacity+=o.baseCapacity;
      cap.railCapacity+=o.railCapacity;
      cap.totalCapacity+=o.totalCapacity;
      if(o.seaCapacity)cap.seaCapacity=cap.seaCapacity.value_or(0.0)+*o.seaCapacity;
      cap.baseCarried+=o.baseCarried;
      cap.railCarried+=o.railCarried;
      cap.seaCarried+=o.seaCarried;
      cap.endpointCarried+=o.endpointCarried;
      cap.transitCarried+=o.transitCarried;
      cap.estimatedTransportDemand+=o.estimatedTransportDemand;
      cap.settledTransportDemand+=double(o.plannedTransportFixed)/100000.0;
      if(snapshot.nativeTrade->previousLa.count(st.id) || std::abs(o.dampedLa-o.rawLa)>1e-12)anySmoothed=true;
      // Weight market LA by the same shippable demand that each state uses.
      // A state badge still shows its own damped value when its demand vanishes.
      const double w=filter.kind==FreightViewKind::State?1.0:ShippableTarget(o.FulfilledTotal(),o.unmet);
      weightedRawLa+=o.rawLa*w;
      weightedDampedLa+=o.dampedLa*w;
      laDenom+=w;
      if(!o.priceImpactUnreliable){
        cap.priceDelta+=o.priceDelta*w;
        weightedImpact+=o.finalPriceImpact*w;
        weightedWeight+=o.effectivePriceWeight*w;
        priceDenom+=w;
      }
    }
    if(cap.stateCount>0){
      cap.laSmoothed=anySmoothed;
      if(laDenom>1e-12){
        cap.rawLa=weightedRawLa/laDenom;
        cap.dampedLa=weightedDampedLa/laDenom;
      }
      if(priceDenom>1e-12){
        cap.priceDelta/=priceDenom;
        cap.finalPriceImpact=weightedImpact/priceDenom;
        cap.effectivePriceWeight=weightedWeight/priceDenom;
        cap.priceImpactKnown=true;
      }else{
        cap.priceDelta=0.0;
        cap.finalPriceImpact=0.0;
        cap.effectivePriceWeight=0.0;
        cap.priceImpactKnown=false;
      }
      document.scopeCapacity=cap;
    }
  }
  if(filter.hoverGood<0 && filter.search.empty()){
    if(const auto ledger=FormatFreightDemandLedger(&document);!ledger.empty())
      V3_INFO("native freight demand ledger: world=%llu market=%u %s",
              (unsigned long long)document.world,filter.market,ledger.c_str());
    if(document.scopeCapacity){
      const auto& c=*document.scopeCapacity;
      V3_INFO("native logistics access: world=%llu kind=%d market=%u state=%u states=%u la=%.4f raw_la=%.4f "
              "target=%.2f fulfilled=%.2f unmet=%.2f (short=%.2f disc=%.2f sea=%.2f land=%.2f transit=%.2f) "
              "cap_base=%.2f cap_rail=%.2f carried_base=%.2f carried_rail=%.2f d_trans=%.2f planned_trans=%.2f limited_states=%u",
              (unsigned long long)document.world,int(filter.kind),filter.market,
              filter.kind==FreightViewKind::State?filter.state:UINT32_MAX,c.stateCount,
              c.dampedLa,c.rawLa,c.targetTotal,c.fulfilledTotal,c.unmet.Total(),
              c.unmet.upstreamShortage,c.unmet.disconnected,c.unmet.seaAccessCap,
              c.unmet.landCapacityCap,c.unmet.transitCapacityCap,
              c.baseCapacity,c.railCapacity,c.baseCarried,c.railCarried,
              c.estimatedTransportDemand,c.settledTransportDemand,c.scheme3ACount);
    }
  }
  return document;
}
static std::string FormatScopeCapacityTooltip(const ScopeCapacitySummary& c,bool state,bool en) {
  const auto& u=c.unmet;
  const struct {double amount;const char* advice;} causes[]={
    {u.upstreamShortage,en?"Increase supply for shortages. Find buyers for surpluses.":"缺货时增加供给，积压时寻找买家。"},
    {u.disconnected,en?"Connect isolated states by rail or port.":"为断路州接通铁路或港口。"},
    {u.seaAccessCap,en?"Check port access and blockades.":"检查港口通行和封锁情况。"},
    {u.landCapacityCap,en?"Compare spare capacity at both ends before expanding railways.":"先比较收发两端的剩余运力，再决定在哪里扩建铁路。"},
    {u.transitCapacityCap,en?"Expand railways in transit states.":"扩建沿途州的铁路。"}
  };
  const auto largest=std::max_element(std::begin(causes),std::end(causes),
      [](const auto& a,const auto& b){return a.amount<b.amount;});
  const auto ratio=[](double used,double limit){return CompactQuantity(used)+" / "+CompactQuantity(limit);};
  char title[144];
  if(c.laSmoothed)
    std::snprintf(title,sizeof(title),en?"%s logistics access %.1f%% (smoothed) | Current %.1f%%":"%s物流接入度 %.1f%%（平滑后） | 当前 %.1f%%",
        state?(en?"State":"本州"):(en?"Market":"市场加权"),c.dampedLa*100,c.rawLa*100);
  else
    std::snprintf(title,sizeof(title),en?"%s logistics access %.1f%% | Current %.1f%%":"%s物流接入度 %.1f%% | 当前 %.1f%%",
        state?(en?"State":"本州"):(en?"Market":"市场加权"),c.dampedLa*100,c.rawLa*100);
  std::string tip=title;
  tip+=en?"\nAccess is weighted by shippable demand only.":"\n接入度按可运输的收发量计算，剔除供需缺口。";
  tip+=(en?"\nDelivered / target  ":"\n收发满足量 / 目标  ")+ratio(c.fulfilledTotal,c.targetTotal);
  tip+=(en?"  |  Unmet ":"  |  未满足 ")+CompactQuantity(u.Total());
  tip+=(en?"\nUnmatched ":"\n供需缺口 ")+CompactQuantity(u.upstreamShortage);
  tip+=(en?"  |  Disconnected ":"  |  断路 ")+CompactQuantity(u.disconnected);
  tip+=(en?"\nSea limit ":"\n海运受限 ")+CompactQuantity(u.seaAccessCap);
  tip+=(en?"  |  Endpoint limit ":"  |  收发端受限 ")+CompactQuantity(u.landCapacityCap);
  tip+=(en?"  |  Transit ":"  |  过境拥堵 ")+CompactQuantity(u.transitCapacityCap);
  tip+='\n';
  tip+=largest->amount>1e-9?largest->advice:(en?"No unmet demand.":"当前无缺口。");
  tip+=(en?"\n\nLocal traffic ":"\n\n本地收发 ")+CompactQuantity(c.endpointCarried);
  tip+=(en?"  |  Through traffic ":"  |  过境承运 ")+CompactQuantity(c.transitCarried);
  tip+=(en?"\nBase used ":"\n基础运力已用 ")+ratio(c.baseCarried,c.baseCapacity);
  tip+=(en?"  |  Rail ":"  |  铁路 ")+ratio(c.railCarried,c.railCapacity);
  tip+=en?"\nOf which by sea (used / limit)  ":"\n其中海运（已用 / 上限）  ";
  tip+=c.seaCapacity?ratio(c.seaCarried,*c.seaCapacity):"--";
  tip+=(en?"\nTransport orders (model)  Needed ":"\n运力买单（模型估算）  需求 ")+CompactQuantity(c.estimatedTransportDemand);
  tip+=(en?" / planned ":" / 计划 ")+CompactQuantity(c.settledTransportDemand);
  if(c.scheme3ACount)tip+=en?" (limited)":"（已限额）";
  if(state || ShippableTarget(c.fulfilledTotal,u)>1e-12){
    if(c.priceImpactKnown){
      char price[160];
      std::snprintf(price,sizeof(price),en?"\nPrice impact %.1f%% (%+.1f pp) | Weight %.1f%%":"\n价格影响 %.1f%%（修正 %+.1f 个百分点） | 权重 %.1f%%",
          c.finalPriceImpact*100,c.priceDelta*100,c.effectivePriceWeight*100);
      tip+=price;
    }else{
      tip+=en?"\nPrice impact -- | Weight --":"\n价格影响 -- | 权重 --";
    }
  }
  return tip;
}
static void AppendCapacity(std::vector<std::pair<std::string,std::string>>& rows,
                           const ScopeCapacitySummary& c,bool state) {
  if(rows.empty() || !c.stateCount || !std::isfinite(c.priceDelta) ||
     c.settledTransportDemand>c.estimatedTransportDemand+1e-9)return;
  for(double value:{c.rawLa,c.dampedLa,c.finalPriceImpact,c.effectivePriceWeight})
    if(!std::isfinite(value) || value<0 || value>1)return;
  for(double value:{c.targetTotal,c.fulfilledTotal,c.unmet.upstreamShortage,c.unmet.disconnected,
                    c.unmet.seaAccessCap,c.unmet.landCapacityCap,c.unmet.transitCapacityCap,
                    c.baseCapacity,c.railCapacity,c.seaCapacity.value_or(0),c.baseCarried,c.railCarried,
                    c.seaCarried,c.endpointCarried,c.transitCarried,c.estimatedTransportDemand,c.settledTransportDemand})
    if(!std::isfinite(value) || value<0)return;
  const std::string prefix=state?"ironroad_state_access":"ironroad_access";
  char la[32];
  std::snprintf(la,sizeof(la),"%.1f%%%s",c.dampedLa*100,state?" (LA)":"");
  rows.emplace_back(prefix+"_v1",la);
  rows.emplace_back(prefix+"_tip_v1",FormatScopeCapacityTooltip(c,state,false));
  rows.emplace_back(prefix+"_tip_en_v1",FormatScopeCapacityTooltip(c,state,true));
}

std::vector<std::pair<std::string,std::string>> FormatFreightGoods(const LogisticsDocument* document) {
  auto rows=FreightGoodsVariables(document,true);
  if(document && document->kind==FreightViewKind::Market && document->scopeCapacity)
    AppendCapacity(rows,*document->scopeCapacity,false);
  return rows;
}
std::vector<std::pair<std::string,std::string>> FormatStateFreightGoods(const LogisticsDocument* document,uint32_t state) {
  if (!document || state==UINT32_MAX || document->kind!=FreightViewKind::State ||
      document->state!=state || !document->revision) return {};
  if (std::count_if(document->states.begin(),document->states.end(),[&](const auto& s){return s.id==state;})!=1 ||
      std::none_of(document->states.begin(),document->states.end(),[&](const auto& s){return s.id==state && s.market==document->market;})) return {};
  std::vector<std::pair<std::string,std::string>> values;
  for (auto& [key,value]:FreightGoodsVariables(document,true))
    for (const std::string field:{"work_","demand_","quote_"}) {
      const std::string prefix="ironroad_good_"+field;
      if (key.starts_with(prefix)) values.emplace_back("ironroad_state_"+field+std::to_string(int32_t(state))+"_"+key.substr(prefix.size()),std::move(value));
    }
  if(document->scopeCapacity)AppendCapacity(values,*document->scopeCapacity,true);
  return values;
}
void LogisticsSelection::SetCategory(GoodsCategory category) {
  const auto bit=static_cast<uint8_t>(category);
  categories=categories==15?bit:categories^bit;
  selectedGood=hoverGood=-1;
}
void LogisticsSelection::AllCategories() { categories=15; selectedGood=hoverGood=-1; }
void LogisticsSelection::Search(std::string value) { search=std::move(value); selectedGood=hoverGood=-1; }
void LogisticsSelection::OpenGood(uint32_t good) { selectedGood=good; hoverGood=-1; }
void LogisticsSelection::Back() { selectedGood=hoverGood=-1; }
void LogisticsSelection::SelectMarket(uint32_t id) {
  explicitMarket=true;
  if (market==id) return;
  market=id; state=0; selectedGood=hoverGood=-1;
}
void LogisticsSelection::SelectState(uint32_t id) {
  if (state==id) return;
  state=id; selectedGood=hoverGood=-1;
}
bool LogisticsSelection::Matches(const LogisticsGood& good) const {
  if (restrictGoods && std::find(allowedGoods.begin(),allowedGoods.end(),good.id)==allowedGoods.end()) return false;
  if (categories!=15 && !(categories & Category(good.category))) return false;
  return search.empty() || Lower(good.name+" "+good.key).find(Lower(search))!=std::string::npos;
}
FreightFilter LogisticsSelection::Filter() const {
  FreightFilter filter;
  filter.kind=kind;filter.market=market;filter.state=state;filter.search=search;
  filter.hoverGood=hoverGood>=0?hoverGood:selectedGood;
  filter.mapDirection=mapDirection;filter.mapTransport=mapTransport;
  filter.colorMode=colorMode;
  filter.restrictCategories=categories!=15;
  filter.restrictGoods=restrictGoods;
  if(restrictGoods){
    filter.allowedGoods=allowedGoods;
    std::sort(filter.allowedGoods.begin(),filter.allowedGoods.end());
    filter.allowedGoods.erase(std::unique(filter.allowedGoods.begin(),filter.allowedGoods.end()),filter.allowedGoods.end());
  }
  for (const auto* name:{"staple","industrial","luxury","military"})
    if (categories & Category(name)) filter.categories.emplace_back(name);
  return filter;
}

LogisticsDocument BuildLogisticsDocument(const EconomySnapshot& snapshot,const FreightResult& result,
    const FreightFilter& filter,const std::vector<LogisticsQuote>& quotes,
    const std::vector<LogisticsMarket>& marketNames,const std::vector<LogisticsState>& stateNames,
    std::optional<double> mapUnitsPerKilometre) {
  if (!result.complete || result.world!=snapshot.world || result.snapshotRevision!=snapshot.revision)
    return {};
  return BuildLogisticsDocument(snapshot,result,BuildFreightView(snapshot,result,filter),filter,
                                quotes,marketNames,stateNames,mapUnitsPerKilometre);
}

LogisticsDocument BuildLogisticsDocument(const EconomySnapshot& snapshot,const FreightResult& result,
    const FreightView& view,const FreightFilter& filter,const std::vector<LogisticsQuote>& quotes,
    const std::vector<LogisticsMarket>& marketNames,const std::vector<LogisticsState>& stateNames,
    std::optional<double> mapUnitsPerKilometre) {
  LogisticsDocument doc;
  if (!result.complete || result.world!=snapshot.world || result.snapshotRevision!=snapshot.revision) return doc;
  doc.world=snapshot.world;doc.revision=snapshot.revision;doc.market=filter.market;
  doc.kind=filter.kind;doc.state=filter.kind==FreightViewKind::State?filter.state:UINT32_MAX;
  doc.markets=marketNames;doc.states=stateNames;
  doc.allFreight=view.marketFreight;doc.filteredFreight=view.filteredFreight;doc.builtRailLength=view.builtRailLength;
  doc.selectionFreight=view.selectionFreight;
  doc.targetImport=view.targetImport;doc.allocatedImport=view.allocatedImport;doc.unmetDemand=view.unmetDemand;
  doc.intermediaryDemand=view.intermediaryDemand;doc.freightDemandRevision=result.freightDemandRevision;
  doc.heatReference=view.heatReference;doc.heatScaleRevision=view.heatScaleRevision;
  if (mapUnitsPerKilometre && std::isfinite(*mapUnitsPerKilometre) && *mapUnitsPerKilometre>0)
    doc.railKilometres=doc.builtRailLength/ *mapUnitsPerKilometre;
  std::map<uint32_t,std::string> names;
  for (const auto& state:stateNames) names[state.id]=state.name;
  std::map<uint32_t,LogisticsGood> goods;
  for (const auto& good:snapshot.goods) {
    auto& row=goods[good.id];row.id=good.id;row.key=good.key;row.name=good.name.empty()?good.key:good.name;row.category=good.category;
    if (doc.intermediaryDemand) row.intermediaryDemand = FreightDemand{};
  }
  for (const auto& balance : result.balances) {
    if (balance.market != filter.market || !goods.count(balance.good) ||
        (filter.kind == FreightViewKind::State && balance.state != filter.state)) continue;
    auto& demand = goods.at(balance.good).intermediaryDemand;
    if (!demand) continue;
    demand->target += balance.freightDemand.target;
    demand->fulfilled += balance.freightDemand.fulfilled;
    demand->unmet += balance.freightDemand.unmet;
  }
  std::map<uint32_t,bool> present;
  for (const auto& orders:snapshot.orders) {
    const auto name=names.count(orders.state)?names.at(orders.state):"State "+std::to_string(orders.state);
    if (std::none_of(doc.markets.begin(),doc.markets.end(),[&](const auto& market){return market.id==orders.market;}))
      doc.markets.push_back({orders.market,"Market "+std::to_string(orders.market)});
    if (std::none_of(doc.states.begin(),doc.states.end(),[&](const auto& state){return state.id==orders.state;}))
      doc.states.push_back({orders.state,orders.market,name});
    if (orders.market!=filter.market || !goods.count(orders.good)) continue;
    present[orders.good]=true;
    auto& row=goods.at(orders.good);
    const double production=double(orders.production)/kQuantityScale,consumption=double(orders.consumption)/kQuantityScale;
    row.sellOrders+=production;row.buyOrders+=consumption;
    if (production>0) row.sellers.push_back({name,production});
    if (consumption>0) row.buyers.push_back({name,consumption});
  }
  for (const auto& total:view.goods) if (goods.count(total.good)) {
    goods.at(total.good).freight=total.freight;goods.at(total.good).share=total.share;
  }
  for (const auto& quote:quotes) if (quote.market==filter.market && goods.count(quote.good) &&
      quote.price && std::isfinite(*quote.price) && *quote.price>=0) {
    auto& row=goods.at(quote.good);row.price=quote.price;
    if (quote.basePrice && std::isfinite(*quote.basePrice) && *quote.basePrice>0)
      row.priceDeviation=*quote.price/ *quote.basePrice-1;
  }
  const auto descending=[](const auto& a,const auto& b){return a.quantity>b.quantity;};
  for (auto& [id,row]:goods) if (present[id]) {
    std::stable_sort(row.sellers.begin(),row.sellers.end(),descending);
    std::stable_sort(row.buyers.begin(),row.buyers.end(),descending);
    doc.goods.push_back(std::move(row));
  }
  std::stable_sort(doc.goods.begin(),doc.goods.end(),[](const auto& a,const auto& b){
    return a.freight!=b.freight?a.freight>b.freight:a.id<b.id;
  });
  return doc;
}
} // namespace v3

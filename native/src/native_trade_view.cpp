#include "native_trade_view.h"
#include "arrow_geometry.h"
#include "flow_width.h"
#include <chrono>
#include <limits>
#include <queue>
#include <unordered_map>

namespace v3 {
namespace {
uint64_t ElapsedUs(std::chrono::steady_clock::time_point start,
                   std::chrono::steady_clock::time_point end) {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(end - start).count());
}
bool Add(int64_t& total,int64_t value){
  if(value<0 || total>INT64_MAX-value)return false;total+=value;return true;
}
std::string Lower(std::string text){for(char& c:text)if(c>='A' && c<='Z')c+='a'-'A';return text;}
bool Matches(const FreightGood& good,const FreightFilter& filter){
  if(filter.restrictGoods)return std::find(filter.allowedGoods.begin(),filter.allowedGoods.end(),good.id)!=filter.allowedGoods.end();
  return (filter.search.empty() || Lower(good.key+" "+good.name).find(Lower(filter.search))!=std::string::npos) &&
      (filter.category.empty() || good.category==filter.category) &&
      (!filter.restrictCategories || std::find(filter.categories.begin(),filter.categories.end(),good.category)!=filter.categories.end());
}

struct DomesticTrip { size_t shipment; uint32_t from,to; };

// One residual pass on the same physical hubs, without reopening any committed allocation.
bool RerouteTransit(const NativeDomesticModel& dom,const std::vector<DomesticTrip>& trips,
    const LogisticsCapacityParams& params,const std::vector<StateCapacityInput>& states,
    const std::vector<LogisticsCandidateFlow>& flows,LogisticsCapacityReport& report,
    std::vector<NativeDomesticCarriage>& carriage,
    const std::function<bool()>& cancelled){
  constexpr double eps=1e-9;
  auto flowFor=[&](const DomesticTrip& t)->const auto& {return report.flows[*carriage[t.shipment].flow];};
  auto needsReroute=[](const FlowCapacityOutcome& f){
    return f.lostTransitCapacity>eps || f.lostSeaAccess>eps;
  };
  if(std::none_of(trips.begin(),trips.end(),[&](const auto& t){return needsReroute(flowFor(t));}))
    return true;
  detail::GateBudgets free;
  for(const auto& [id,s]:report.states){
    free.totalRem[id]=std::max(0.0,s.totalCapacity-s.endpointCarried-s.transitCarried);
    free.seaRem[id]=std::max(0.0,s.seaCapacity.value_or(0.0)-s.seaCarried);
  }
  std::map<uint32_t,std::vector<DomesticTrip>> pending;
  for(const auto& trip:trips){
    const auto& f=flowFor(trip);
    if(needsReroute(f) && free.totalRem.at(f.source)>eps && free.totalRem.at(f.destination)>eps)
      pending[trip.from].push_back(trip);
  }
  if(pending.empty())return true;

  std::vector<std::vector<uint32_t>> adjacent;
  for(uint32_t i=0;i<dom.graphEdges.size();++i){
    const auto& e=dom.graphEdges[i];
    const auto last=std::max(e.from,e.to);
    if(last>=adjacent.size())adjacent.resize(last+1);
    auto open=[&](uint32_t s){
      return free.totalRem.contains(s) && free.totalRem.at(s)>eps && (!dom.seaEdges[i] || free.seaRem.at(s)>eps);
    };
    if(e.from==e.to || !open(dom.edgeStates[i][0]) || !open(dom.edgeStates[i][1]))continue;
    adjacent[e.from].push_back(i);adjacent[e.to].push_back(i);
  }
  auto other=[](const auto& edge,uint32_t node){return edge.from==node?edge.to:edge.from;};
  std::vector<detail::NormalizedFlow> alternatives;
  std::vector<double> distance(adjacent.size());
  std::vector<uint32_t> parent(adjacent.size());
  using Step=std::pair<double,uint32_t>;
  for(const auto& [source,requests]:pending){
    if(cancelled && cancelled())return false;
    std::set<uint32_t> targets;
    for(const auto& trip:requests)targets.insert(trip.to);
    std::fill(distance.begin(),distance.end(),std::numeric_limits<double>::infinity());
    std::priority_queue<Step,std::vector<Step>,std::greater<Step>> queue;
    distance[source]=0;queue.push({0,source});size_t visited=0;
    while(!queue.empty()){
      const auto [d,u]=queue.top();queue.pop();
      if(d>distance[u])continue;
      if((++visited&255)==0 && cancelled && cancelled())return false;
      targets.erase(u);if(targets.empty())break;
      for(auto i:adjacent[u]){
        const auto& e=dom.graphEdges[i];
        const auto v=other(e,u);
        if(d+e.cost+eps>=distance[v])continue;
        distance[v]=d+e.cost;parent[v]=i;queue.push({distance[v],v});
      }
    }
    for(const auto& trip:requests){
      if(!std::isfinite(distance[trip.to]))continue;
      const auto& f=flowFor(trip);
      // Share by pending demand and apply the new path's physical gates once.
      detail::NormalizedFlow path{trip.shipment,f.good,f.source,f.destination,f.requested-f.allocated};
      auto& route=carriage[trip.shipment].detour;
      std::map<uint32_t,bool> visits{{f.source,false},{f.destination,false}};
      for(uint32_t v=trip.to;v!=source;){
        const auto i=parent[v];
        route.push_back({i,dom.graphEdges[i].to==v});
        for(auto state:dom.edgeStates[i])visits[state]|=dom.seaEdges[i];
        v=other(dom.graphEdges[i],v);
      }
      std::reverse(route.begin(),route.end());
      for(const auto& [s,sea]:visits)
        (s==f.source || s==f.destination?path.endpointVisits:path.transitVisits).push_back({s,sea});
      alternatives.push_back(std::move(path));
    }
  }
  if(alternatives.empty())return true;
  const auto extra=detail::RunProgressiveBottleneck(alternatives,free);
  // Track endpoint (P1) and total (P1+P2) sea usage separately so unrelated P2 transit
  // detours never alter another flow's P1 endpoint seaAccess/transit loss attribution.
  constexpr uint8_t origin=1,destination=2;
  std::map<uint32_t,double> seaP1Used;
  auto seaGates=[&](const auto& f,const auto& visits,double amount){
    uint8_t gates=0;
    for(const auto& v:visits)if(v.usesSeaGate){
      if(v.state==f.source)gates|=origin;
      else if(v.state==f.destination)gates|=destination;
    }
    // Physical routes may leave and re-enter a state. Each endpoint pays once per branch.
    if(gates&origin)seaP1Used[f.source]+=amount;
    if(gates&destination)seaP1Used[f.destination]+=amount;
    return gates;
  };
  std::vector<std::pair<uint8_t,uint8_t>> ports(flows.size());
  std::vector<std::vector<uint32_t>> detourTransitSea(flows.size());
  for(size_t i=0;i<flows.size();++i){
    const auto gates=seaGates(flows[i],flows[i].visits,report.flows[i].allocated);
    ports[i]={gates,gates};
  }
  for(size_t i=0;i<alternatives.size();++i){
    const auto& path=alternatives[i];
    auto& row=carriage[path.originalIndex];
    auto& f=report.flows[*row.flow];
    const double q=std::min(extra.allocated[i],std::max(0.0,f.requested-f.allocated));
    if(q<=0.0){
      row.detour.clear();
      // Keep saturated transit sea states visible even when a blocked detour carried zero.
      for(const auto& v:path.transitVisits)if(v.usesSeaGate)detourTransitSea[*row.flow].push_back(v.state);
      continue;
    }
    row.detourFreight=q;
    ports[*row.flow].second=seaGates(f,path.endpointVisits,q);
    for(const auto& v:path.transitVisits)if(v.usesSeaGate)detourTransitSea[*row.flow].push_back(v.state);
    f.allocated=std::min(f.requested,f.allocated+q);
    detail::RecordCarried(report,path,q);
  }
  for(auto& [id,s]:report.states)
    s.unmet.seaAccessCap=s.unmet.landCapacityCap=s.unmet.transitCapacityCap=0;
  auto seaRoom=[&](uint32_t id,bool endpointOnly){
    const auto& s=report.states.at(id);
    if(!s.seaCapacity)return std::numeric_limits<double>::infinity();
    const double used=endpointOnly?seaP1Used.at(id):s.seaCarried;
    return *s.seaCapacity<s.totalCapacity-eps?std::max(0.0,*s.seaCapacity-used):
                                             std::numeric_limits<double>::infinity();
  };
  for(size_t i=0;i<report.flows.size();++i){
    auto& f=report.flows[i];
    const auto [primary,detour]=ports[i];
    double room=f.requested;
    if(primary && detour){
      const auto shared=primary&detour;
      if(shared&origin)room=std::min(room,seaRoom(f.source,true));
      if(shared&destination)room=std::min(room,seaRoom(f.destination,true));
      // Opposite single-port paths can use their respective spare capacity independently.
      if(!shared)room=seaRoom(f.source,true)+seaRoom(f.destination,true);
    }
    for(uint32_t st:detourTransitSea[i])room=std::min(room,seaRoom(st,false));
    detail::RecordCapacityLoss(report,f,room);
  }
  for(const auto& s:states)detail::FinalizeLogisticsState(params,s,report.states.at(s.state));
  return true;
}
// Shadow prices only. Uses deterministic milli-order truncation with remainder tracking
// so a single fractional lot never wipes out confirmed sibling buyers at the same origin.
// Never feeds vanilla blended local goods prices or estimated payments back into orders.
void EstimateDomesticQuotes(const EconomySnapshot& snapshot,const std::vector<StateOrders>& adjustedOrders,
    NativeTradeFacts& facts){
  const auto quoteStart=std::chrono::steady_clock::now();
  const auto& trade=*snapshot.nativeTrade;
  const auto& dom=*facts.domestic;
  const auto& lots=dom.allocation.shipments;
  facts.domesticQuoteSummary={};
  facts.shadowValuation={};
  facts.shadowValuation.worldEpoch=snapshot.world;
  facts.shadowValuation.readOnly=true;
  std::map<uint32_t,const FreightGood*> goods;
  bool localService=false;
  for(const auto& g:snapshot.goods){
    goods.emplace(g.id,&g);
    if(g.key=="transportation" && g.localOnly)localService=true;
  }
  if(!localService || lots.empty()){
    facts.timing.quoteUs+=ElapsedUs(quoteStart,std::chrono::steady_clock::now());
    return;
  }
  using Key=std::pair<uint32_t,uint32_t>;
  struct Origin {int64_t sales=0,price=0;bool known=true;};
  std::map<Key,Origin> origins;
  std::vector<int64_t> carried(lots.size());
  std::vector<bool> lotEstimated(lots.size()),lotMixed(lots.size());
  std::vector<double> lotRemainder(lots.size());
  // Count ALL verified carried sales into origin.sales (even if buyerShareFixed < 0)
  // so sibling confirmed buyers at the same origin are never underpriced.
  for(size_t i=0;i<lots.size();++i){
    const auto& s=lots[i];auto& row=facts.domesticCarriage[i];
    const bool mixed=i<dom.shipmentMixed.size() && dom.shipmentMixed[i];
    lotMixed[i]=mixed;
    row.mixedWithInternational=mixed;
    auto& origin=origins[{s.source,s.good}];
    if(!row.flow){origin.known=false;continue;}
    const auto& flow=facts.capacity->flows[*row.flow];
    if(!flow.allocated)continue;
    auto det=CarriedQuantityMilliDeterministic(s.quantity,flow.requested,flow.allocated);
    if(!det)continue; // Do not poison sibling buyers for a single invalid/unrounded lot.
    lotRemainder[i]=det->remainderMilli;
    row.remainderMilli=det->remainderMilli;
    lotEstimated[i]=!det->exact || det->clamped;
    row.estimated=lotEstimated[i] || mixed;
    if(det->quantityMilli<=0)continue;
    if(!Add(origin.sales,det->quantityMilli)){origin.known=false;continue;}
    carried[i]=det->quantityMilli;
  }
  // Use the allocator's supply (including imports) and demand (including exports).
  // Only verified domestic carriage is billed below.
  for(const auto& o:adjustedOrders){
    const auto it=origins.find({o.state,o.good});
    if(it==origins.end())continue;
    const auto gIt=goods.find(o.good);
    if(gIt==goods.end())continue;
    auto& origin=it->second;
    const auto& g=*gIt->second;
    if(!origin.known || !origin.sales || g.fixedPrice || g.localOnly || !g.tradeable ||
       g.basePriceFixed<=0 || o.production<o.consumption || origin.sales>o.production-o.consumption)continue;
    const auto rem=dom.externalRemainders.find({o.state,o.good});
    const auto [imports,exports]=rem==dom.externalRemainders.end()?std::array<int64_t,2>{}:rem->second;
    origin.price=DomesticPriceFixed(g.basePriceFixed,__int128(o.consumption+origin.sales)*100+exports,
                                   __int128(o.production)*100+imports).value_or(0);
  }
  std::map<uint32_t,int64_t> rates;
  for(const auto& s:trade.stateCapacities)rates.emplace(s.state,s.localTransPriceFixed);
  auto& summary=facts.domesticQuoteSummary;
  struct PendingShadow {size_t index;int64_t price,feeFixed;std::vector<ShadowLegReceipt> legs;};
  std::vector<PendingShadow> shadowLots;
  for(size_t i=0;i<lots.size();++i){
    const auto& s=lots[i];auto& row=facts.domesticCarriage[i];
    const bool noShare=i>=dom.buyerShareFixed.size() || dom.buyerShareFixed[i]<0;
    if(noShare || !carried[i]){
      ++summary.skipped;
      summary.remainderMilli+=row.remainderMilli;
      if(noShare)++summary.skippedNoShare;
      else if(!row.flow)++summary.skippedNoRoute;
      else if(!row.primaryFreight && !row.detourFreight)++summary.skippedEmpty;
      else ++summary.skippedFractional;
      continue;
    }
    const auto price=origins.at({s.source,s.good}).price;
    if(!price){
      ++summary.skipped;++summary.skippedUnpriced;summary.remainderMilli+=row.remainderMilli;
      continue;
    }
    // Trial rate: transportPerFreight services per 100 weighted map units.
    // Price each leg at its two endpoints and round once for the whole shipment.
    double fee=0;
    std::vector<ShadowLegReceipt> legs;
    auto charge=[&](const auto& path,double freight){
      if(!freight)return true;
      if(path.empty())return false;
      for(const auto& edge:path){
        const auto [a,b]=dom.edgeStates[edge.id];
        const auto cost=dom.graphEdges[edge.id].cost;
        if(!cost)continue;
        const auto x=rates.find(a),y=rates.find(b);
        if(x==rates.end() || y==rates.end() || x->second<=0 || y->second<=0)return false;
        const double legFee=freight*cost*(double(x->second)+double(y->second))*trade.capacityParams.transportPerFreight/200;
        fee+=legFee;
        ShadowLegReceipt rec;
        rec.edgeId=edge.id;
        rec.fromState=edge.forward?a:b;
        rec.toState=edge.forward?b:a;
        rec.mode=dom.seaEdges[edge.id]?ShadowTransportMode::Coastal:
                 dom.graphEdges[edge.id].rail?ShadowTransportMode::Rail:ShadowTransportMode::Road;
        rec.distance=cost;
        rec.capacityUsed=freight;
        rec.feeFixed=std::isfinite(legFee) && legFee>0 && legFee<double(INT64_MAX)?std::llround(legFee):0;
        rec.operatorKnown=false;
        rec.simulatedOnly=true;
        legs.push_back(rec);
      }
      return true;
    };
    if(!charge(s.route,row.primaryFreight) || !charge(row.detour,row.detourFreight) ||
       !std::isfinite(fee) || fee<0 || fee>=double(INT64_MAX)){
      ++summary.skipped;++summary.skippedUnpriced;summary.remainderMilli+=row.remainderMilli;
      continue;
    }
    const int64_t feeFixed=std::llround(fee);
    // Unknown budgets cannot justify shifting the quoted split or settling cash.
    row.estimate=QuoteFreight({carried[i],price,feeFixed,INT64_MAX,0,dom.buyerShareFixed[i],false});
    row.estimated=lotEstimated[i] || lotMixed[i];
    if(row.estimate){
      ++summary.quoted;
      summary.quantityMilli+=row.estimate->quantityMilli;
      summary.goodsFixed+=row.estimate->goodsFixed;
      summary.buyerPaidFixed+=row.estimate->buyerPaidFixed;
      summary.sellerReceivedFixed+=row.estimate->sellerReceivedFixed;
      summary.remainderMilli+=row.remainderMilli;
      if(row.mixedWithInternational)++summary.mixedCount;
      if(row.estimated)++summary.estimatedCount;
      shadowLots.push_back({i,price,feeFixed,std::move(legs)});
    }else{
      ++summary.skipped;++summary.skippedUnpriced;summary.remainderMilli+=row.remainderMilli;
    }
  }
  const auto shadowStart=std::chrono::steady_clock::now();
  facts.timing.quoteUs+=ElapsedUs(quoteStart,shadowStart);
  auto& val=facts.shadowValuation;
  auto satAdd=[](int64_t& dst,int64_t add){
    const __int128 sum=__int128(dst)+__int128(add);
    if(sum>INT64_MAX)dst=INT64_MAX;
    else if(sum<INT64_MIN)dst=INT64_MIN;
    else dst=int64_t(sum);
  };
  auto clampI64=[](__int128 v)->int64_t{
    if(v>INT64_MAX)return INT64_MAX;
    if(v<INT64_MIN)return INT64_MIN;
    return int64_t(v);
  };
  struct EntryAcc {
    __int128 buyerPaidSum=0;
    __int128 originGoodsSum=0;
    __int128 shareWeightedSum=0;
    __int128 qty=0;
  };
  std::map<ShadowStateGoodKey,EntryAcc> entryAcc;
  for(auto& item:shadowLots){
    const auto& s=lots[item.index];
    const auto& row=facts.domesticCarriage[item.index];
    const auto& q=*row.estimate;
    int64_t legSum=0;
    for(const auto& leg:item.legs)legSum+=leg.TotalFeeFixed();
    if(!item.legs.empty() && legSum!=item.feeFixed){
      int64_t adj=item.feeFixed-legSum;
      if(adj>0){
        item.legs.back().feeFixed+=adj;
      }else{
        for(auto it=item.legs.rbegin();it!=item.legs.rend() && adj<0;++it){
          const int64_t take=std::min(it->feeFixed,-adj);
          it->feeFixed-=take;
          adj+=take;
        }
      }
    }
    ShadowLotRecord rec;
    rec.lotId=item.index+1;
    rec.market=s.market;rec.good=s.good;rec.source=s.source;rec.destination=s.destination;
    rec.orderedMilli=s.quantity;rec.carriedMilli=q.quantityMilli;
    rec.fractionalRemainderMilli=row.remainderMilli;
    rec.originPriceFixed=item.price;rec.totalFeeFixed=item.feeFixed;
    rec.dynamicBuyerShareFixed=dom.buyerShareFixed[item.index];
    rec.rounded=lotEstimated[item.index];
    rec.estimated=row.estimated;
    rec.mixedWithInternational=row.mixedWithInternational;
    rec.simulatedOnly=true;
    rec.schemes=CompareFreightSchemes(q.quantityMilli,item.price,item.feeFixed,INT64_MAX,0,rec.dynamicBuyerShareFixed);
    for(const auto& leg:item.legs)satAdd(val.simulatedRevenueByStateFixed[leg.fromState],leg.TotalFeeFixed());
    rec.legs=std::move(item.legs);
    val.lots.push_back(std::move(rec));
    const ShadowStateGoodKey dstKey{s.destination,s.good};
    auto& acc=entryAcc[dstKey];
    acc.buyerPaidSum+=__int128(q.buyerPaidFixed);
    acc.originGoodsSum+=__int128(item.price)*__int128(q.quantityMilli);
    acc.shareWeightedSum+=__int128(dom.buyerShareFixed[item.index])*__int128(q.quantityMilli);
    acc.qty+=__int128(q.quantityMilli);
    auto& entry=val.entries[dstKey];
    entry.market=s.market;entry.state=s.destination;entry.good=s.good;
    entry.deliveredMilli=clampI64(acc.qty);
    entry.originPriceFixed=acc.qty>0?clampI64((acc.originGoodsSum+acc.qty/2)/acc.qty):item.price;
    entry.landedUnitPriceFixed=acc.qty>0?clampI64((acc.buyerPaidSum*kQuantityScale+acc.qty/2)/acc.qty):item.price;
    entry.buyerShareFixed=acc.qty>0?clampI64((acc.shareWeightedSum+acc.qty/2)/acc.qty):dom.buyerShareFixed[item.index];
    entry.estimated=entry.estimated || row.estimated;
    entry.mixedWithInternational=entry.mixedWithInternational || row.mixedWithInternational;
    entry.simulatedOnly=true;
  }
  facts.timing.shadowUs+=ElapsedUs(shadowStart,std::chrono::steady_clock::now());
}
} // namespace

std::optional<NativeTradeFacts> BuildNativeTradeFacts(const EconomySnapshot& snapshot,
    const std::function<bool()>& cancelled,std::string* error){
  const auto totalStart=std::chrono::steady_clock::now();
  auto fail=[&](const char* why)->std::optional<NativeTradeFacts>{if(error)*error=why;return {};};
  if(cancelled && cancelled())return fail("cancelled");
  if(!snapshot.world || !snapshot.revision || !snapshot.nativeTrade || !snapshot.nativeTrade->geometry ||
     !snapshot.nativeTrade->seaGeography || !snapshot.nativeTrade->geometry->width || !snapshot.nativeTrade->geometry->height)
    return fail("native trade geometry unavailable");
  std::set<uint32_t> goods;
  for(const auto& good:snapshot.goods)if(good.key.empty() || !goods.insert(good.id).second)return fail("invalid native trade goods catalog");
  if(goods.empty() || goods.size()>128)return fail("invalid native trade goods catalog");
  auto bindings=BindNativeTradeRoutes(*snapshot.nativeTrade,error);if(!bindings)return {};
  NativeTradeFacts result;result.world=snapshot.world;result.revision=snapshot.revision;
  result.source=snapshot.nativeTrade;result.bindings=std::move(*bindings);
  std::unordered_map<uint32_t,size_t> ports;
  if(result.source->domestic)for(const auto& transfer:result.source->domestic->portTransfers)++ports[transfer.state];
  std::map<std::tuple<size_t,size_t,std::optional<uint32_t>>,size_t> shapes;
  for(const auto& binding:result.bindings){
    if(cancelled && cancelled())return fail("cancelled");
    for(const auto& amount:result.source->statePairs[binding.pair].goods)
      if(!goods.count(amount.good))return fail("native trade good outside catalog");
    std::optional<size_t> shape;
    if(binding.sourceGroup && binding.route){
      const auto selected=result.source->statePairs[binding.pair].selectedPath;
      const auto key=std::tuple{*binding.sourceGroup,*binding.route,selected};
      auto found=shapes.find(key);
      if(found==shapes.end()){
        const auto& destination=result.source->groups[*binding.sourceGroup].destinations[*binding.route];
        NativeTradeShape value;
        const auto path=selected?selected:destination.selected;
        if(!path)value.unavailable="native route not selected";
        else if(!ports.empty() && (ports[binding.sourceCenter]>1 || ports[destination.state]>1))
          value.unavailable="ambiguous native endpoint port transfer";
        else value.geometry=BuildNativeTradeGeometry(*result.source,binding.sourceCenter,destination,&value.unavailable,cancelled,!ports.empty(),false,selected);
        if(value.unavailable=="cancelled")return fail("cancelled");
        // A port alone is evidence only for a selected single sea province
        // ending at that exact anchor, never for a blocked or missing sea leg.
        if(value.geometry && !value.geometry->complete && value.geometry->connections.sea.keys.empty()){
          const auto& ranges=destination.candidates[*path].provinces;
          const auto loose=value.geometry->connections.ports[0]?value.geometry->endAnchor:value.geometry->startAnchor;
          if(ranges.size()!=1 || ranges[0].first!=ranges[0].last ||
             loose!=(((result.source->seaGeography->provinces.at(ranges[0].first).region.geo*100)&0x1fffffff)|0x800000)){
            value.geometry.reset();value.unavailable="unwitnessed native port-only path";
          }
        }
        found=shapes.emplace(key,result.shapes.size()).first;result.shapes.push_back(std::move(value));
      }
      shape=found->second;
    }
    result.shapeForBinding.push_back(shape);
  }
  std::vector<StateOrders> adjustedOrders;
  if(result.source->domestic){
    const auto domesticStart=std::chrono::steady_clock::now();
    result.domestic=BuildNativeDomesticModel(snapshot,cancelled,error,&adjustedOrders);
    result.timing.domesticModelUs=ElapsedUs(domesticStart,std::chrono::steady_clock::now());
    if(!result.domestic)return {};
    result.domesticCarriage.resize(result.domestic->allocation.shipments.size());
    const auto& network=*result.source->geometry;
    std::map<uint32_t,uint32_t> markets;std::map<uint32_t,std::set<uint64_t>> physical;
    for(const auto& state:result.source->states){markets.emplace(state.id,state.market);physical.try_emplace(state.market);}
    std::set<uint32_t> handles;
    for(const auto& rail:result.source->domestic->builtRails){
      if(cancelled && cancelled())return fail("cancelled");
      if(rail.type!=4 || (rail.spline&63)!=1 || !handles.insert(rail.id).second ||
         !markets.count(rail.source) || !markets.count(rail.destination))return fail("invalid current built rail identity");
      const auto binding=network.connections.find(rail.spline);
      if(binding==network.connections.end() || binding->second.empty())return fail("current built rail binding unavailable");
      uint32_t anchor=uint32_t(rail.spline>>6)&0x1fffffff;
      for(uint64_t id:binding->second){
        const auto strip=network.strips.find(id);
        if((id&63)!=1 || strip==network.strips.end() || strip->second.size()<2)return fail("invalid current built rail strip");
        const auto& controls=strip->second;
        if(controls.front()==anchor)anchor=controls.back();
        else if(controls.back()==anchor)anchor=controls.front();
        else return fail("disconnected current built rail strips");
        if(markets.at(rail.source)==markets.at(rail.destination))physical.at(markets.at(rail.source)).insert(id);
      }
      if(anchor!=uint32_t(rail.spline>>35))return fail("current built rail endpoints differ");
    }
    std::map<uint32_t,double> lengths;
    for(const auto& [market,strips]:physical){
      double length=0;
      for(uint64_t id:strips){
        if(cancelled && cancelled())return fail("cancelled");
        const NativeSplinePoint* previous=nullptr;
        for(uint32_t control:network.strips.at(id)){
          const auto point=network.points.find(control);
          if(point==network.points.end() || !std::isfinite(point->second.x) || !std::isfinite(point->second.z))
            return fail("current built rail control unavailable");
          if(previous)length+=std::hypot(double(point->second.x)-previous->x,double(point->second.z)-previous->z);
          previous=&point->second;
        }
      }
      if(!std::isfinite(length))return fail("current built rail length overflow");
      lengths.emplace(market,length);
    }
    result.builtRailMapLengths=std::move(lengths);
  }
  const auto& trade=*result.source;
  if(!trade.stateCapacities.empty()){
    std::map<uint32_t,double> freightScale;
    for(const auto& g:snapshot.goods){
      freightScale[g.id]=(!g.freightIntermediary && !g.localOnly && g.tradeable &&
                          std::isfinite(g.freightPerOrder) && g.freightPerOrder>=0.0)
          ?g.freightPerOrder:0.0;
    }
    std::vector<StateCapacityInput> capStates;
    capStates.reserve(trade.stateCapacities.size());
    std::map<uint32_t,bool> knownCapStates; // state -> capacity verified
    std::set<uint32_t> seaConnectedStates;
    for(const auto& raw:trade.stateCapacities){
      std::optional<double> prev;
      if(auto it=trade.previousLa.find(raw.state);it!=trade.previousLa.end())prev=it->second;
      capStates.push_back(ToStateCapacityInput(raw,prev));
      knownCapStates.emplace(raw.state,!raw.capacityUnreliable);
      if(capStates.back().seaAccessFactor.has_value())seaConnectedStates.insert(raw.state);
    }
    std::map<std::pair<uint32_t,uint32_t>,StateEndpointDemand> demandMap;
    std::vector<LogisticsCandidateFlow> capFlows;
    std::vector<DomesticTrip> domesticTrips;
    std::vector<size_t> unverifiedTrips;

    if(result.domestic){
      const auto& dom=*result.domestic;
      const auto& alloc=dom.allocation;
      // Exclude routed domestic shipments where only one endpoint has capacity data,
      // keeping target == fulfilled + unmet exact for the known endpoint.
      std::map<std::pair<uint32_t,uint32_t>,int64_t> excludedOut,excludedIn;
      for(const auto& s:alloc.shipments){
        if(s.quantity<=0)continue;
        const bool hasSrc=knownCapStates.count(s.source)!=0;
        const bool hasDst=knownCapStates.count(s.destination)!=0;
        if(hasSrc!=hasDst){
          if(hasSrc)excludedOut[{s.source,s.good}]+=s.quantity;
          if(hasDst)excludedIn[{s.destination,s.good}]+=s.quantity;
        }
      }
      struct ResidualSide {
        int64_t total=0,sea=0;
        std::vector<std::pair<uint32_t,double>> seaShares;
      };
      std::map<std::pair<uint32_t,uint32_t>,std::pair<ResidualSide,ResidualSide>> marketUnrouted;
      for(const auto& b:alloc.balances){
        const auto uExp=b.availableExport-b.allocatedExport,uImp=b.targetImport-b.allocatedImport;
        if(!uExp && !uImp)continue;
        auto& [out,in]=marketUnrouted[{b.market,b.good}];
        out.total+=uExp;in.total+=uImp;
        if(seaConnectedStates.count(b.state)){out.sea+=uExp;in.sea+=uImp;}
      }
      for(const auto& b:alloc.balances){
        if(!knownCapStates.count(b.state))continue;
        const double rawSc=freightScale.count(b.good)?freightScale.at(b.good):1.0;
        if(rawSc<=0.0)continue;
        const double sc=0.001*rawSc;
        auto& d=demandMap[std::make_pair(b.state,b.good)];
        d.state=b.state;d.good=b.good;
        const auto exOutIt=excludedOut.find({b.state,b.good});
        const auto exInIt=excludedIn.find({b.state,b.good});
        const int64_t knownOut=std::max<int64_t>(0,b.availableExport-(exOutIt==excludedOut.end()?0:exOutIt->second));
        const int64_t knownIn=std::max<int64_t>(0,b.targetImport-(exInIt==excludedIn.end()?0:exInIt->second));
        d.targetOut+=double(knownOut)*sc;
        d.targetIn+=double(knownIn)*sc;
        const auto uExp=b.availableExport-b.allocatedExport,uImp=b.targetImport-b.allocatedImport;
        if(!uExp && !uImp)continue;
        auto& [out,in]=marketUnrouted.at({b.market,b.good});
        const auto paired=std::min(out.total,in.total),routable=std::min(out.sea,in.sea);
        // Match eligible ports first so isolated orders cannot reserve their counterparts.
        auto account=[&](ResidualSide& side,int64_t units,double& disconnected,double& shortage){
          if(!units)return;
          double remaining=double(units);
          if(routable && seaConnectedStates.count(b.state)){
            const double share=double(units)/side.sea;
            side.seaShares.emplace_back(b.state,share);
            remaining=double(side.sea-routable)*share;
          }
          if(side.total==routable)return;
          const double share=remaining/(side.total-routable);
          disconnected+=double(paired-routable)*share*sc;
          shortage+=double(side.total-paired)*share*sc;
        };
        account(out,uExp,d.disconnectedOut,d.upstreamShortageOut);
        account(in,uImp,d.disconnectedIn,d.upstreamShortageIn);
      }
      // Route intra-market custom-union maritime residual across sea-connected ports (gated by C_sea).
      for(const auto& [mg,pool]:marketUnrouted){
        const auto& [out,in]=pool;
        const double routable=double(std::min(out.sea,in.sea))*0.001*freightScale.at(mg.second);
        for(const auto& [source,exportShare]:out.seaShares){
          for(const auto& [destination,importShare]:in.seaShares){
            const double q=routable*exportShare*importShare;
            capFlows.push_back({mg.second,source,destination,q,{{source,true},{destination,true}}});
          }
        }
      }
      for(size_t index=0;index<alloc.shipments.size();++index){
        const auto& s=alloc.shipments[index];
        if(s.quantity<=0 || !knownCapStates.count(s.source) || !knownCapStates.count(s.destination))continue;
        const double rawSc=freightScale.count(s.good)?freightScale.at(s.good):1.0;
        if(rawSc<=0.0)continue;
        const double sc=0.001*rawSc;
        LogisticsCandidateFlow cf;
        cf.good=s.good;cf.source=s.source;cf.destination=s.destination;
        cf.quantity=double(s.quantity)*sc;
        bool verified=true;
        auto appendVisit=[&](uint32_t st,bool sea){
          const auto state=knownCapStates.find(st);
          if(state==knownCapStates.end()){verified=false;return;}
          verified&=state->second;
          // Unreliable or non-sea-eligible states must not request a sea gate (avoids whole-map fail).
          const bool gateSea=sea && state->second && seaConnectedStates.count(st)!=0;
          if(!cf.visits.empty() && cf.visits.back().state==st){
            cf.visits.back().usesSeaGate=cf.visits.back().usesSeaGate || gateSea;
          }else{
            cf.visits.push_back(LogisticsStateVisit{st,gateSea});
          }
        };
        appendVisit(s.source,false);
        for(const auto& te:s.route){
          if(te.id>=dom.edgeStates.size() || te.id>=dom.seaEdges.size()){verified=false;continue;}
          const bool sea=dom.seaEdges[te.id];
          uint32_t stA=dom.edgeStates[te.id][0],stB=dom.edgeStates[te.id][1];
          if(!te.forward)std::swap(stA,stB);
          appendVisit(stA,sea);
          appendVisit(stB,sea);
        }
        appendVisit(s.destination,false);
        if(!s.route.empty()){
          result.domesticCarriage[index].flow=capFlows.size();
          if(!verified)unverifiedTrips.push_back(index);
          // A direct coastal route can still have a parallel overland path.
          else if(cf.visits.size()>2 || cf.visits.front().usesSeaGate || cf.visits.back().usesSeaGate){
            const auto& a=dom.graphEdges.at(s.route.front().id);
            const auto& b=dom.graphEdges.at(s.route.back().id);
            domesticTrips.push_back({index,s.route.front().forward?a.from:a.to,s.route.back().forward?b.to:b.from});
          }
        }
        capFlows.push_back(std::move(cf));
      }
    }

    // International statePairs consume endpoint sea gates C_sea (when sea-eligible) and count into LA.
    for(const auto& b:result.bindings){
      const auto& pair=trade.statePairs.at(b.pair);
      if(!knownCapStates.count(pair.source) || !knownCapStates.count(pair.destination))continue;
      const bool srcSea=seaConnectedStates.count(pair.source)!=0;
      const bool dstSea=seaConnectedStates.count(pair.destination)!=0;
      for(const auto& amount:pair.goods){
        if(amount.valueFixed<=0)continue;
        const double sc=freightScale.count(amount.good)?freightScale.at(amount.good):0.0;
        if(sc<=0.0)continue;
        const double q=(double(amount.valueFixed)/double(kNativeTradeQuantityScale))*sc;
        if(q<=1e-12)continue;
        auto& dSrc=demandMap[std::make_pair(pair.source,amount.good)];
        dSrc.state=pair.source;dSrc.good=amount.good;dSrc.targetOut+=q;
        auto& dDst=demandMap[std::make_pair(pair.destination,amount.good)];
        dDst.state=pair.destination;dDst.good=amount.good;dDst.targetIn+=q;
        LogisticsCandidateFlow cf;
        cf.good=amount.good;cf.source=pair.source;cf.destination=pair.destination;cf.quantity=q;
        cf.visits.push_back(LogisticsStateVisit{pair.source,srcSea});
        if(pair.destination!=pair.source)cf.visits.push_back(LogisticsStateVisit{pair.destination,dstSea});
        capFlows.push_back(std::move(cf));
      }
    }

    std::vector<StateEndpointDemand> capDemands;
    capDemands.reserve(demandMap.size());
    for(auto& [key,val]:demandMap)capDemands.push_back(val);
    std::string capErr;
    const auto capStart=std::chrono::steady_clock::now();
    auto capReport=EvaluateLogisticsCapacity(trade.capacityParams,capStates,capDemands,capFlows,&capErr);
    result.timing.capacityUs=ElapsedUs(capStart,std::chrono::steady_clock::now());
    if(!capReport)return fail(capErr.empty()?"logistics capacity evaluation failed":capErr.c_str());
    for(auto& row:result.domesticCarriage)if(row.flow)row.primaryFreight=capReport->flows[*row.flow].allocated;
    // Clear unverified trips before RerouteTransit so they never allocate spare detour capacity.
    for(auto i:unverifiedTrips)result.domesticCarriage[i]={};
    if(!domesticTrips.empty()){
      const auto rerouteStart=std::chrono::steady_clock::now();
      const bool ok=RerouteTransit(*result.domestic,domesticTrips,trade.capacityParams,capStates,capFlows,*capReport,
                                   result.domesticCarriage,cancelled);
      result.timing.rerouteUs=ElapsedUs(rerouteStart,std::chrono::steady_clock::now());
      if(!ok)return fail("cancelled");
    }
    result.capacity=std::make_shared<const LogisticsCapacityReport>(std::move(*capReport));
    if(result.domestic)EstimateDomesticQuotes(snapshot,adjustedOrders,result);
  }
  result.timing.totalUs=ElapsedUs(totalStart,std::chrono::steady_clock::now());
  if(error)error->clear();return result;
}

std::optional<NativeTradeView> BuildNativeTradeView(const EconomySnapshot& snapshot,const NativeTradeFacts& facts,
    const FreightFilter& filter,const std::function<bool()>& cancelled,std::string* error){
  auto fail=[&](const char* why)->std::optional<NativeTradeView>{if(error)*error=why;return {};};
  if(cancelled && cancelled())return fail("cancelled");
  if(filter.mapDirection<-1 || filter.mapDirection>1 ||
     (filter.mapDirection && filter.kind!=FreightViewKind::State) ||
     (filter.mapTransport!=FreightTransport::All && filter.mapTransport!=FreightTransport::Land &&
      filter.mapTransport!=FreightTransport::Sea))return fail("invalid native map filter");
  if(filter.colorMode!=FreightColorMode::Business && filter.colorMode!=FreightColorMode::Goods &&
     filter.colorMode!=FreightColorMode::Native)return fail("invalid native color mode");
  const auto transportMatches=[&](bool sea){return filter.mapTransport==FreightTransport::All ||
      filter.mapTransport==(sea?FreightTransport::Sea:FreightTransport::Land);};
  if(!snapshot.world || !snapshot.revision || snapshot.world!=facts.world || snapshot.revision!=facts.revision ||
     !facts.source || facts.shapeForBinding.size()!=facts.bindings.size())
    return fail("native trade facts unavailable");
  std::unordered_map<uint32_t,uint32_t> markets;
  markets.reserve(facts.source->states.size());
  for(const auto& state:facts.source->states)markets.emplace(state.id,state.market);
  if(std::none_of(markets.begin(),markets.end(),[&](const auto& row){return row.second==filter.market;}) ||
     (filter.kind==FreightViewKind::State && (!markets.count(filter.state) || markets.at(filter.state)!=filter.market)))
    return fail("native trade scope unavailable");
  struct GoodTotal {int64_t quantity;bool selected;};
  std::map<uint32_t,GoodTotal> goods;
  for(const auto& good:snapshot.goods)goods.emplace(good.id,GoodTotal{0,Matches(good,filter)});
  for(uint32_t id:filter.allowedGoods)if(filter.restrictGoods && !goods.count(id))return fail("unknown native filtered good");
  if(filter.hoverGood>=0 && (uint64_t(filter.hoverGood)>UINT32_MAX || !goods.count(uint32_t(filter.hoverGood))))return fail("unknown native hovered good");
  NativeTradeView result;result.world=snapshot.world;result.revision=snapshot.revision;
  result.colorMode=filter.colorMode;result.highlightGood=filter.hoverGood;
  if(facts.builtRailMapLengths){
    const auto length=facts.builtRailMapLengths->find(filter.market);
    if(length==facts.builtRailMapLengths->end())return fail("current market railway scope unavailable");
    result.builtRailMapLength=length->second;
  }
  result.capacity=facts.capacity;
  struct Traffic {int64_t heat=0;std::array<NativeSegmentQuantity,2> visible{};};
  std::unordered_map<uint64_t,Traffic> traffic;
  auto accumulate=[&](uint64_t id,bool forward,int direction,int64_t total,int64_t shown){
    auto& row=traffic[id];
    if(!Add(row.heat,total))return false;
    if(shown){
      // A view has either two state directions (-1,+1) or one market direction (0).
      // Each visible sum and its signed net are bounded by the checked full-market heat.
      auto& segment=row.visible[direction>0];segment.strip=id;segment.direction=direction;
      segment.quantity+=shown;segment.netQuantity+=forward?shown:-shown;
    }
    return true;
  };
  for(size_t i=0;i<facts.bindings.size();++i){
    if(cancelled && cancelled())return fail("cancelled");
    const auto& binding=facts.bindings[i];const auto& pair=facts.source->statePairs.at(binding.pair);
    if(markets.at(pair.source)!=filter.market && markets.at(pair.destination)!=filter.market)continue;
    const NativeTradeGeometry* geometry=nullptr;
    if(const auto shape=facts.shapeForBinding[i]){
      if(*shape>=facts.shapes.size())return fail("invalid native trade shape identity");
      if(facts.shapes[*shape].geometry)geometry=&*facts.shapes[*shape].geometry;
    }
    const bool scoped=filter.kind!=FreightViewKind::State || pair.source==filter.state || pair.destination==filter.state;
    const int direction=filter.kind==FreightViewKind::State?(pair.destination==filter.state?1:-1):0;
    int64_t total=0,shown=0;
    for(const auto& amount:pair.goods){
      auto good=goods.find(amount.good);
      if(good==goods.end())return fail("native trade good outside catalog");
      if(!Add(result.marketQuantity,amount.valueFixed))return fail("native trade quantity overflow");
      total+=amount.valueFixed;
      if(!scoped)continue;
      if(!Add(result.scopeQuantity,amount.valueFixed) || !Add(good->second.quantity,amount.valueFixed) ||
         (geometry && !Add(geometry->complete?result.scopeDrawable:result.scopePartial,amount.valueFixed)))
        return fail("native scope quantity overflow");
      if(!good->second.selected)continue;
      if(!Add(result.selectionQuantity,amount.valueFixed))return fail("native selection quantity overflow");
      if(filter.hoverGood>=0 && uint64_t(filter.hoverGood)!=amount.good)continue;
      if(filter.colorMode==FreightColorMode::Goods && filter.hoverGood<0)continue;
      if((filter.mapDirection && direction!=filter.mapDirection) || !transportMatches(true))continue;
      if(!Add(result.filteredQuantity,amount.valueFixed))return fail("native filtered quantity overflow");
      shown+=amount.valueFixed;
    }
    // A peer's goods share one selected path. Visit it once after accounting for each good.
    if(geometry)for(const auto& strip:geometry->strips)
      if(!accumulate(strip.id,strip.forward,direction,total,shown))return fail("native heat quantity overflow");
  }
  if(facts.domestic){
    if(facts.domestic->seaEdges.size()!=facts.domestic->edges.size())return fail("domestic transport identity unavailable");
    result.domesticDemand=FreightDemand{};
    for(const auto& balance:facts.domestic->allocation.balances){
      if(balance.market!=filter.market || (filter.kind==FreightViewKind::State && balance.state!=filter.state))continue;
      if(!Add(result.domesticTarget,balance.targetImport) || !Add(result.domesticAllocated,balance.allocatedImport) ||
         balance.allocatedImport>balance.targetImport || !Add(result.domesticUnmet,balance.targetImport-balance.allocatedImport))
        return fail("domestic demand quantity overflow");
      result.domesticDemand->target+=balance.freightDemand.target;
      result.domesticDemand->fulfilled+=balance.freightDemand.fulfilled;
      result.domesticDemand->unmet+=balance.freightDemand.unmet;
      auto& goodDemand=result.domesticGoodDemand[balance.good];
      goodDemand.target+=balance.freightDemand.target;
      goodDemand.fulfilled+=balance.freightDemand.fulfilled;
      goodDemand.unmet+=balance.freightDemand.unmet;
    }
    for(size_t i=0;i<facts.domestic->allocation.shipments.size();++i){
      const auto& shipment=facts.domestic->allocation.shipments[i];
      if(cancelled && cancelled())return fail("cancelled");
      if(shipment.market!=filter.market)continue;
      auto good=goods.find(shipment.good);
      if(shipment.quantity<=0 || shipment.quantity>INT64_MAX/100 || good==goods.end())
        return fail("invalid domestic allocated quantity");
      const int64_t quantity=shipment.quantity*100;
      if(!Add(result.marketQuantity,quantity) || !Add(result.domesticMarketQuantity,quantity))
        return fail("domestic market quantity overflow");
      const bool scoped=filter.kind!=FreightViewKind::State || shipment.source==filter.state || shipment.destination==filter.state;
      if(scoped && i<facts.domesticCarriage.size()){
        auto& total=result.domesticQuotes[shipment.good];
        const auto& row=facts.domesticCarriage[i];
        const auto& q=row.estimate;
        auto next=total;
        if(q && Add(next.quantityMilli,q->quantityMilli) && Add(next.goodsFixed,q->goodsFixed) &&
           Add(next.buyerPaidFixed,q->buyerPaidFixed) && Add(next.sellerReceivedFixed,q->sellerReceivedFixed)){
          ++next.quoted;
          if(row.mixedWithInternational)++next.mixedCount;
          if(row.estimated)++next.estimatedCount;
          next.remainderMilli+=row.remainderMilli;
          total=next;
        }else{
          ++total.skipped;
          total.remainderMilli+=row.remainderMilli;
          if(i>=facts.domestic->buyerShareFixed.size() || facts.domestic->buyerShareFixed[i]<0)++total.skippedNoShare;
          else if(!row.flow)++total.skippedNoRoute;
          else if(!row.primaryFreight && !row.detourFreight)++total.skippedEmpty;
          else if(!q && facts.capacity){
            const auto& flow=facts.capacity->flows[*row.flow];
            const auto det=CarriedQuantityMilliDeterministic(shipment.quantity,flow.requested,flow.allocated);
            if(flow.allocated>0 && det && det->quantityMilli>0)++total.skippedUnpriced;
            else ++total.skippedFractional;
          }else ++total.skippedFractional;
        }
      }
      const int direction=filter.kind==FreightViewKind::State?(shipment.destination==filter.state?1:-1):0;
      const bool selected=scoped && good->second.selected;
      const bool hovered=selected && (filter.hoverGood<0 || uint64_t(filter.hoverGood)==shipment.good) &&
          (filter.colorMode!=FreightColorMode::Goods || filter.hoverGood>=0) &&
          (!filter.mapDirection || direction==filter.mapDirection);
      bool complete=!shipment.route.empty(),hasStrips=false,modeMatches=false;
      for(const auto& edge:shipment.route){
        if(edge.id>=facts.domestic->edges.size())return fail("invalid domestic allocated edge identity");
        const auto& geometry=facts.domestic->edges[edge.id];
        complete&=geometry.complete;
        hasStrips|=!geometry.strips.empty();
        const bool shown=hovered && transportMatches(facts.domestic->seaEdges[edge.id]);
        modeMatches|=shown;
        for(const auto& strip:geometry.strips)
          if(!accumulate(strip.id,strip.forward==edge.forward,direction,quantity,shown?quantity:0))
            return fail("domestic heat quantity overflow");
      }
      if(scoped && (!Add(result.scopeQuantity,quantity) || !Add(result.domesticScopeQuantity,quantity) ||
         ((complete || hasStrips) && !Add(complete?result.scopeDrawable:result.scopePartial,quantity)) ||
         !Add(good->second.quantity,quantity)))return fail("domestic scope quantity overflow");
      if(selected && (!Add(result.selectionQuantity,quantity) || !Add(result.domesticSelectionQuantity,quantity)))
        return fail("domestic selection quantity overflow");
      if(modeMatches && !Add(result.filteredQuantity,quantity))return fail("domestic filtered quantity overflow");
    }
  }
  result.scopeMissing=result.scopeQuantity-result.scopeDrawable-result.scopePartial;
  for(const auto& [id,row]:traffic){
    result.heatReference=std::max(result.heatReference,row.heat);
    for(const auto& segment:row.visible)if(segment.quantity)result.segments.push_back(segment);
  }
  std::sort(result.segments.begin(),result.segments.end(),[](const auto& a,const auto& b){
    return a.strip==b.strip?a.direction<b.direction:a.strip<b.strip;
  });
  for(const auto& [id,good]:goods)result.goods.push_back({id,good.quantity});
  for(auto& segment:result.segments){
    const double relative=result.heatReference>0?double(segment.quantity)/double(result.heatReference):0;
    segment.band=uint8_t(std::min(4u,unsigned(std::min(1.0,relative)*5)));
  }
  if(error)error->clear();return result;
}

std::optional<RibbonBatch> BuildNativeTradeRibbons(const NativeTradeFacts& facts,const NativeTradeView& view,
    float coordScale,float heightOffset,const std::function<bool()>& cancelled,std::string* error){
  auto fail=[&](const char* why)->std::optional<RibbonBatch>{if(error)*error=why;return {};};
  if(cancelled && cancelled())return fail("cancelled");
  if(!view.world || view.world!=facts.world || view.revision!=facts.revision)return fail("stale native trade geometry scope");
  if(!facts.source || !facts.source->geometry)return fail("native spline geometry unavailable");
  if(view.colorMode!=FreightColorMode::Business && view.colorMode!=FreightColorMode::Goods &&
     view.colorMode!=FreightColorMode::Native)return fail("invalid native color mode");
  if(view.colorMode==FreightColorMode::Goods && !view.segments.empty() &&
     (view.highlightGood<0 || uint64_t(view.highlightGood)>UINT32_MAX))return fail("single-good color identity unavailable");
  const auto& network=*facts.source->geometry;RibbonBatch result;
  static constexpr const char* palettes[]={"ironroadTrafficGreen","ironroadTrafficLime","ironroadTrafficYellow","ironroadTrafficOrange","ironroadTrafficRed"};
  for(const auto& segment:view.segments){
    if(cancelled && cancelled())return fail("cancelled");
    if(segment.quantity<=0)return fail("invalid native segment quantity");
    const auto strip=network.strips.find(segment.strip);
    const bool forward=segment.netQuantity>=0;std::vector<Vec3> points;
    if(segment.strip&(uint64_t(1)<<63)){
      if(!facts.domestic)return fail("native port transfer geometry unavailable");
      const auto path=facts.domestic->portPaths.find(segment.strip);
      if(path==facts.domestic->portPaths.end())return fail("native port transfer geometry unavailable");
      for(size_t i=0;i<path->second.size();++i){
        const auto& p=path->second[forward?i:path->second.size()-1-i];points.push_back({p.x,0,p.z});
      }
    }else{
      if(strip==network.strips.end())return fail("native strip geometry unavailable");
      for(size_t i=0;i<strip->second.size();++i){
        const auto point=network.points.find(strip->second[forward?i:strip->second.size()-i-1]);
        if(point==network.points.end())return fail("native control point unavailable");
        points.push_back({point->second.x,0,point->second.z});
      }
    }
    std::string palette=segment.direction>0?"ironroadBuildingOutput":segment.direction<0?"ironroadBuildingInput":palettes[std::min<unsigned>(segment.band,4)];
    if(view.colorMode==FreightColorMode::Native)palette="ironroadBuildingOutput";
    else if(view.colorMode==FreightColorMode::Goods)palette=palettes[uint64_t(view.highlightGood)%5];
    if(!segment.netQuantity)palette+="Balanced";
    auto ribbon=MakeRibbon(FlowWidthStyle(palette,double(segment.quantity)/kNativeTradeQuantityScale),
        NativeArrowPoints(points,float(network.height),coordScale,0,heightOffset,false,true));
    if(!ribbon)return fail("invalid native ribbon geometry or style");
    result.push_back(std::move(ribbon));
  }
  if(error)error->clear();return PrepareRibbonBatch(std::move(result));
}
} // namespace v3

#include "native_trade_view.h"
#include "freight_quote.h"
#include "freight_engine.h"
#include "logistics_session.h"
#include "native_state_owner.h"
#include "native_market_owner.h"
#include "native_trade_identity.h"
#include "native_lane_access.h"
#include <cstdio>
#include <cstdlib>

using namespace v3;
void Check(bool value,const char* why){if(!value){std::printf("FAIL: %s\n",why);std::exit(1);}}
EconomySnapshot Snapshot(){
  EconomySnapshot snapshot;snapshot.world=1;snapshot.revision=1;snapshot.primaryMarket=7;
  snapshot.goods={{0,"unused","luxury",1,false},{1,"grain","staple",50,false},{2,"iron","industrial",70,false}};
  auto trade=std::make_shared<NativeWorldTradeSnapshot>();
  trade->states={{100,1,7},{200,4,8},{300,4,8},{400,5,7}};
  trade->centers={{100,100},{200,200},{300,200},{400,UINT32_MAX}};
  NativeTradeDestination destination;destination.state=200;destination.selected=0;
  destination.candidates={{{{10,10}},{},100000}};
  auto reverse=destination;reverse.state=100;
  trade->groups={{100,{100},{destination}},{200,{200,300},{reverse}}};
  trade->statePairs={{100,200,{{1,100001},{2,200003}}},{200,100,{{1,100001}}},
      {300,100,{{2,300007}}},{200,300,{{1,900011}}}};
  trade->groupPairs={{100,200,{{1,100001},{2,200003}}},{200,100,{{1,100001}}},
      {300,100,{{2,300007}}},{200,200,{{1,900011}}}};
  NativeSplineNetwork network;network.width=8192;network.height=3616;
  network.points={{0x800064,{0,1}},{0x8493e0,{10,1}},{0x800190,{20,1}},{71,{4,4}},{72,{16,4}}};
  network.strips={{0x100000003,{0x800064,71,0x8493e0}},{0x200000003,{0x800190,72,0x8493e0}}};
  network.connections={{0x04249f0020001903,{0x100000003}},{0x04249f0020006403,{0x200000003}}};
  NativeSeaGeography sea;sea.definitions={{0,{10,11}}};sea.provinces={{10,{{310,3000},{20}}}};
  sea.states={{100,{1,1}},{200,{4,4}},{300,{4,4}},{400,{5,5}}};
  sea.stateHubs={{100,true},{200,true},{300,true},{400,false}};
  trade->geometry=std::make_shared<const NativeSplineNetwork>(network);
  trade->seaGeography=std::make_shared<const NativeSeaGeography>(sea);snapshot.nativeTrade=trade;
  return snapshot;
}
int64_t Good(const NativeTradeView& view,uint32_t id){for(const auto& row:view.goods)if(row.good==id)return row.quantity;return -1;}
std::string Variable(const auto& rows,const std::string& key){for(const auto& [name,value]:rows)if(name==key)return value;return {};}
std::shared_ptr<const LogisticsDocument> Await(LogisticsSession& session){
  const auto deadline=GetTickCount64()+5000;
  while(GetTickCount64()<deadline){if(auto doc=session.Poll())return doc;Sleep(1);}return {};
}
int main(){
  {
    auto input=Snapshot();
    auto trade=std::make_shared<NativeWorldTradeSnapshot>();input.nativeTrade=trade;
    trade->states={{100,1,7},{200,2,7},{300,3,7},{400,4,7},{500,4,8}};
    trade->capacityParams.k1=20;trade->capacityParams.beta=1;trade->previousLa[100]=0.5;
    for(const auto& state:trade->states)
      trade->stateCapacities.push_back({.state=state.id,.world=1,.grossInfrastructureFixed=state.id==300?100000:1000000});
    auto& source=trade->stateCapacities.front();
    source.grossInfrastructureFixed=100000;source.availableTransportSupplyFixed=9000000;
    source.stateOutputValueFixed=1000000000;source.localTransPriceFixed=100000;
    auto network=std::make_shared<NativeSplineNetwork>();trade->geometry=network;
    network->width=8192;network->height=3616;
    network->points={{100,{1,1}},{200,{9,1}},{300,{5,6}},{400,{5,8}},{401,{6,8}}};
    auto sea=std::make_shared<NativeSeaGeography>();trade->seaGeography=sea;
    sea->states={{400,{4,4}},{500,{4,4}}};
    auto dom=std::make_shared<NativeDomesticSources>();trade->domestic=dom;
    dom->orders={{100,UINT32_MAX,7,1,100000,0},{200,UINT32_MAX,7,1,0,100000}};
    dom->landHubs={{100,{100}},{200,{200}}};
    auto link=[&](uint32_t from,uint32_t to,bool rail){
      const uint64_t key=(uint64_t(to)<<35)|(uint64_t(from)<<6)|rail;
      network->connections[key]={key};network->strips[key]={from,to};
      dom->land.push_back({uint32_t(network->connections.size()),from==401?400:from,to,rail?4u:2u,key,true});
      if(rail)dom->builtRails.push_back(dom->land.back());
    };
    link(100,200,false);link(100,300,true);link(300,200,true);
    auto facts=BuildNativeTradeFacts(input);
    Check(facts && facts->domestic && facts->capacity && facts->domestic->allocation.shipments.size()==1 &&
          facts->domestic->allocation.shipments.front().route.size()==2 &&
          facts->domestic->allocation.shipments.front().quantity==100000,"stage one keeps the cheaper rail shipment");
    Check(facts->capacity->flows.size()==1 && facts->capacity->flows.front().allocated==100 &&
          facts->capacity->states.at(300).transitCarried==20 &&
          facts->capacity->states.at(200).fulfilledIn==100 && facts->capacity->states.at(100).rawLa==1,
          "the old road carries the remaining 80 without double-counting the rail shipment");
    Check(facts->domesticCarriage.size()==1,"one carriage record per allocated shipment");
    const auto& carried=facts->domesticCarriage.front();
    Check(carried.flow==0 && carried.primaryFreight==20 && carried.detourFreight==80 &&
          carried.detour.size()==1 && carried.detour.front().forward &&
          facts->domestic->edgeStates.at(carried.detour.front().id)==std::array<uint32_t,2>{100,200},
          "the primary freight follows the two rail legs and only the extra freight uses the road");
    FreightFilter filter;filter.market=7;
    auto view=BuildNativeTradeView(input,*facts,filter);
    Check(view && view->domesticMarketQuantity==10000000 && view->segments.size()==2,
          "the order map retains the original allocation without adding a second shipment");
    const auto& settled=facts->capacity->states.at(100);
    Check(settled.plannedTransportFixed==4000000 && std::abs(settled.effectivePriceWeight-0.6)<1e-9,
          "transport and price use final throughput and only one LA step");
    // R308: the prices per unit of freight are fixture inputs,
    // never monetary interpretations of the router's relative edge costs.
    dom->orders[1].consumption=150000;
    input.goods[0].key="transportation";input.goods[0].localOnly=true;
    input.goods[1].basePriceFixed=2000000;
    for(auto& state:trade->stateCapacities)state.localTransPriceFixed=100000;
    auto estimate=[&](FreightFilter scope){
      auto data=BuildNativeTradeFacts(input);
      Check(bool(data),"domestic estimates must not prevent physical allocation");
      auto v=BuildNativeTradeView(input,*data,scope);
      Check(bool(v),"domestic estimate view");
      return v->domesticQuotes[1];
    };
    const auto full=estimate(filter);
    auto receipt=BuildNativeTradeFacts(input);
    Check(receipt && receipt->shadowValuation.lots.size()==1,"one receipt for the split shipment");
    const auto& legs=receipt->shadowValuation.lots.front().legs;
    Check(legs.size()==3 && legs[0].mode==ShadowTransportMode::Rail && legs[1].mode==ShadowTransportMode::Rail &&
          legs[2].mode==ShadowTransportMode::Road,"the two railway legs and road detour retain their modes");
    Check(full.quoted==1 && !full.skipped && full.quantityMilli==100000 &&
          full.goodsFixed==200000000 && full.buyerPaidFixed>full.goodsFixed &&
          full.sellerReceivedFixed<full.goodsFixed,"independent prices and transport on the actual two branches");
    const auto feeTotal=full.buyerPaidFixed-full.sellerReceivedFixed;
    Check(full.buyerPaidFixed-full.goodsFixed==(feeTotal*6+5)/10,"effective demand sets buyer share");
    auto hidden=filter;hidden.restrictGoods=true;hidden.allowedGoods={2};
    Check(estimate(hidden).buyerPaidFixed==full.buyerPaidFixed,"UI filtering never changes quotes");
    auto stateFilter=filter;stateFilter.kind=FreightViewKind::State;stateFilter.state=200;
    Check(estimate(stateFilter).buyerPaidFixed==full.buyerPaidFixed,"destination sees the same lot");
    stateFilter.state=300;
    Check(!estimate(stateFilter).quoted,"transit state cannot sell the lot again");
    input.goods[1].fixedPrice=true;
    Check(estimate(filter).skipped==1,"fixed-price goods stay native");
    input.goods[1].fixedPrice=false;
    trade->stateCapacities[2].localTransPriceFixed=0;
    Check(estimate(filter).skipped==1,"a missing transit rate is not free carriage");
    trade->stateCapacities[2].localTransPriceFixed=100000;
    dom->orders.push_back({100,UINT32_MAX,7,2,100000,0});
    dom->orders.push_back({400,UINT32_MAX,7,1,100000,0}); // disconnected
    const auto quote=[&]{
      auto f=BuildNativeTradeFacts(input);
      Check(f && f->domestic && f->domesticCarriage.size()==1 && f->domesticCarriage[0].flow,
            "require one verified domestic shipment");
      const auto& shipment=f->domestic->allocation.shipments.front();
      int64_t demand=0,supply=0;
      for(const auto& b:f->domestic->allocation.balances){
        if(b.good!=shipment.good || b.market!=shipment.market ||
           (b.state!=shipment.source && b.state!=shipment.destination && b.state!=300))continue;
        demand+=b.targetImport;supply+=b.availableExport;
      }
      const auto share=NextFreightBuyerShareFixed(demand,supply);
      Check(share==60000,"the offer uses pre-match supply and demand, not delivered volumes");
      const auto& r=f->domesticCarriage.front();
      const auto fee=std::llround((r.primaryFreight*2+r.detourFreight*5)*100000);
      const auto& flow=f->capacity->flows.at(*r.flow);
      Check(flow.allocated==r.primaryFreight+r.detourFreight,"bill both carried paths exactly once");
      return QuoteCarriedFreight({shipment.quantity,2750000,fee,320000000,0,*share},flow.requested,flow.allocated);
    };
    const auto oldBase=source.basePriceImpactFixed;
    const auto oldAccess=source.vanillaMarketAccessFixed;
    for(int mapi=0;mapi<=100000;mapi+=5000){
      source.basePriceImpactFixed=mapi;
      source.vanillaMarketAccessFixed=100000-mapi;
      const auto bill=quote();
      Check(bill && bill->buyerPaidFixed==301400000 && bill->sellerReceivedFixed==257400000,
            "MAPI does not enter the domestic quote or charge a second time");
      const auto projected=estimate(filter);
      Check(projected.buyerPaidFixed==full.buyerPaidFixed && projected.sellerReceivedFixed==full.sellerReceivedFixed,
            "production quote ignores MAPI, the other good and the disconnected market participant");
    }
    source.basePriceImpactFixed=oldBase;
    source.vanillaMarketAccessFixed=oldAccess;
    source.priceImpactUnreliable=true;
    Check(estimate(filter).buyerPaidFixed==full.buyerPaidFixed,"missing vanilla price weights do not prevent independent quotes");
    source.priceImpactUnreliable=false;
    input.goods[0].localOnly=false;
    Check(!estimate(filter).quoted,"a blended transport price cannot become the independent service rate");
    input.goods[0].localOnly=true;
    // 200 units of freight are needed for 100 heavy goods. Only 100 can arrive.
    trade->stateCapacities[1].grossInfrastructureFixed=500000;
    input.goods[1].freightPerOrder=2;
    const auto heavy=quote();
    const auto partial=estimate(filter);
    Check(partial.quantityMilli==50000 && partial.goodsFixed==25000000 &&
          partial.buyerPaidFixed-partial.sellerReceivedFixed==feeTotal,"half a load bills half the quantity at the surplus origin price");
    Check(heavy && heavy->goodsFixed==137500000 && heavy->buyerPaidFixed==163900000 &&
          heavy->sellerReceivedFixed==119900000,"only 50 delivered goods are billed, with 20 rail and 80 road freight");
    input.goods[1].freightPerOrder=1;
    trade->stateCapacities[1].grossInfrastructureFixed=1000000;
    trade->stateCapacities[2].grossInfrastructureFixed=300000;
    const auto expanded=quote();
    const auto moreRail=estimate(filter);
    Check(moreRail.goodsFixed==full.goodsFixed && moreRail.buyerPaidFixed<full.buyerPaidFixed &&
          moreRail.sellerReceivedFixed>full.sellerReceivedFixed,"lower detour costs benefit both trading parties");
    Check(expanded && expanded->buyerPaidFixed==294200000 && expanded->sellerReceivedFixed==262200000,
          "an actual capacity change affects both sides of the quote");
    trade->stateCapacities[2].grossInfrastructureFixed=100000;
    dom->orders.resize(2);
    dom->orders[1].consumption=100000;
    trade->stateCapacities[1].seaAccessFactorFixed=trade->stateCapacities[3].seaAccessFactorFixed=100000;
    dom->orders.push_back({400,UINT32_MAX,7,2,10000,0});dom->orders.push_back({200,UINT32_MAX,7,2,0,10000});
    facts=BuildNativeTradeFacts(input);
    Check(facts && facts->capacity && facts->capacity->flows.size()==2 && facts->domesticCarriage.size()==1 &&
          facts->domesticCarriage[0].flow==1 && facts->domesticCarriage[0].detourFreight==80 &&
          facts->capacity->flows[1].good==1,"estimated sea freight does not take the domestic route's identity");
    dom->orders.resize(2);
    trade->stateCapacities[1].seaAccessFactorFixed=trade->stateCapacities[3].seaAccessFactorFixed=0;
    // Both endpoints cap the final 200 requested units at 100, even though the first 20 went by rail.
    source.availableTransportSupplyFixed=4000000;
    trade->stateCapacities[1].grossInfrastructureFixed=500000;
    for(int64_t first:{100000,150000}){
      const auto second=200000-first;
      dom->orders={{100,UINT32_MAX,7,1,first,0},{200,UINT32_MAX,7,1,0,first},
                   {100,UINT32_MAX,7,2,second,0},{200,UINT32_MAX,7,2,0,second}};
      facts=BuildNativeTradeFacts(input);
      Check(facts && facts->capacity && facts->capacity->flows.size()==2,"two goods have known capacity");
      for(const auto& f:facts->capacity->flows){
        Check(std::abs(f.allocated-f.requested/2)<1e-8,"the road shares spare capacity by pending demand");
        Check(std::abs(f.lostLandCapacity-f.requested/2)<1e-8 && f.lostTransitCapacity<1e-8,
              "final endpoint use determines the loss after both goods detour");
      }
      for(uint32_t id:{100,200}){
        const auto& st=facts->capacity->states.at(id);
        Check(std::abs(st.endpointCarried-100)<1e-8 && std::abs(st.unmet.landCapacityCap-100)<1e-8 &&
              st.unmet.transitCapacityCap<1e-8,"final endpoint losses match the flow ledger");
      }
    }
    network->points[101]={2,1};dom->landHubs[100]={101};
    dom->portAccess={{9,100,{101,100},{{{200000,100000},{100000,100000}}},100000}};
    source.seaAccessFactorFixed=80000;
    facts=BuildNativeTradeFacts(input);
    Check(facts && facts->capacity && facts->capacity->states.at(100).seaCarried==80 &&
          facts->capacity->states.at(100).unmet.seaAccessCap==120,
          "the shared departure port caps the primary and detour together");
    link(101,200,false);dom->land.back().source=100;
    facts=BuildNativeTradeFacts(input);
    Check(facts && facts->capacity && facts->capacity->states.at(100).seaCarried==20 &&
          facts->capacity->states.at(100).unmet.landCapacityCap==100 &&
          facts->capacity->states.at(100).unmet.seaAccessCap==0,
          "a direct land detour neither consumes the original port nor blames it for the shortfall");
    network->points[201]={8,1};
    dom->portAccess.push_back({10,200,{201,200},{{{800000,100000},{900000,100000}}},100000});
    dom->land.pop_back();link(101,201,false);dom->land.back().source=100;dom->land.back().destination=200;
    source.seaAccessFactorFixed=trade->stateCapacities[1].seaAccessFactorFixed=30000;
    facts=BuildNativeTradeFacts(input);
    Check(facts && facts->capacity && facts->capacity->states.at(100).seaCarried==20 &&
          facts->capacity->states.at(200).seaCarried==30 &&
          facts->capacity->states.at(100).unmet.seaAccessCap==130 &&
          facts->capacity->states.at(100).unmet.transitCapacityCap==20,
          "only the departure port has spare capacity when the detour fills a separate arrival port");
    dom->land.pop_back();dom->landHubs[100]={100};dom->portAccess.clear();
    source.seaAccessFactorFixed=trade->stateCapacities[1].seaAccessFactorFixed=0;
    dom->orders={{100,UINT32_MAX,7,1,100000,0},{200,UINT32_MAX,7,1,0,100000}};
    source.availableTransportSupplyFixed=9000000;trade->stateCapacities[1].grossInfrastructureFixed=1000000;
    dom->land.erase(dom->land.begin());
    link(100,400,false);link(401,200,false);
    facts=BuildNativeTradeFacts(input);
    Check(facts && facts->capacity && facts->capacity->states.at(200).fulfilledIn==20 &&
          facts->domesticCarriage[0].primaryFreight==20 && facts->domesticCarriage[0].detour.empty(),
          "two physically separate hubs in one state cannot provide a detour");
    dom->portAccess={{1,500,{400,401},{{{500000,800000},{600000,800000}}},100000}};
    facts=BuildNativeTradeFacts(input);
    Check(facts && facts->capacity && facts->capacity->states.at(200).fulfilledIn==20,
          "a transfer with identical controls in another market cannot complete a detour");
    dom->portAccess.front().state=400;
    trade->stateCapacities[3].hasSeaAccess=true;
    for(auto& o:dom->orders)std::swap(o.production,o.consumption);
    facts=BuildNativeTradeFacts(input);
    Check(facts && facts->capacity && facts->capacity->states.at(100).fulfilledIn==40 &&
          facts->capacity->states.at(400).seaCarried==20 && facts->capacity->states.at(400).transitCarried==20,
          "a reverse detour respects the transfer's sea gate and counts each state once");
    const auto& reverse=facts->domesticCarriage[0].detour;
    Check(reverse.size()==3 && !reverse[0].forward && !reverse[1].forward && !reverse[2].forward &&
          facts->domestic->edgeStates.at(reverse[0].id)[1]==200 && facts->domestic->seaEdges.at(reverse[1].id) &&
          facts->domestic->edgeStates.at(reverse[2].id)[0]==100,"detour edges are ordered in travel direction");
    dom->portAccess.clear();
    for(auto& o:dom->orders)std::swap(o.production,o.consumption);
    dom->land.pop_back();link(400,200,false);
    dom->orders.push_back({100,UINT32_MAX,7,2,100000,0});dom->orders.push_back({200,UINT32_MAX,7,2,0,100000});
    trade->stateCapacities[3].grossInfrastructureFixed=300000;
    facts=BuildNativeTradeFacts(input);
    Check(facts && facts->capacity && facts->capacity->flows.size()==2 &&
          facts->capacity->states.at(400).transitCarried==60 && facts->capacity->states.at(200).fulfilledIn==80 &&
          facts->capacity->states.at(100).unmet.transitCapacityCap==120,
          "a second transit bottleneck limits the rerouted quantity");
    for(const auto& f:facts->capacity->flows)
      Check(f.allocated==40 && f.lostTransitCapacity==60,"both goods share the remaining corridor");
    for(size_t i=0;i<facts->domesticCarriage.size();++i){
      const auto& row=facts->domesticCarriage[i];
      Check(row.flow && facts->capacity->flows.at(*row.flow).good==facts->domestic->allocation.shipments[i].good &&
            row.primaryFreight==10 && row.detourFreight==30,"the unmet part never appears on a carried path");
    }
    source.grossInfrastructureFixed=source.availableTransportSupplyFixed=0;
    facts=BuildNativeTradeFacts(input);
    Check(facts && facts->domesticCarriage[0].flow && facts->domesticCarriage[0].primaryFreight==0 &&
          facts->domesticCarriage[0].detour.empty(),"a blocked route records known zero carriage");
    source.grossInfrastructureFixed=1000000;
    trade->stateCapacities[2].capacityUnreliable=true;
    facts=BuildNativeTradeFacts(input);
    Check(facts && facts->capacity && facts->capacity->states.at(400).transitCarried==0 &&
          !facts->domesticCarriage[0].flow && facts->domesticCarriage[0].detour.empty(),
          "an unreliable gate prevents the unverified trip from leaking detour capacity");
    trade->stateCapacities.resize(2);
    facts=BuildNativeTradeFacts(input);
    Check(facts && facts->capacity && !facts->domesticCarriage[0].flow,
          "endpoint capacity alone cannot establish carriage through an unknown transit state");
    trade->stateCapacities.clear();
    facts=BuildNativeTradeFacts(input);
    Check(facts && facts->domesticCarriage.size()==2 && !facts->domesticCarriage[0].flow,
          "without capacity data actual carriage remains unknown");
  }
  {
    auto input=Snapshot();
    auto trade=std::make_shared<NativeWorldTradeSnapshot>();
    trade->geometry=input.nativeTrade->geometry;trade->seaGeography=input.nativeTrade->seaGeography;
    trade->states={{100,1,7},{200,2,7},{300,3,7},{400,4,7}};
    trade->capacityParams.k1=20;
    for(const auto& s:trade->states)
      trade->stateCapacities.push_back({.state=s.id,.world=input.world,.grossInfrastructureFixed=1000000,
                                        .seaAccessFactorFixed=s.id<=200?100000:0});
    auto domestic=std::make_shared<NativeDomesticSources>();trade->domestic=domestic;input.nativeTrade=trade;
    for(bool reverse:{false,true})for(int64_t extra:{0,100,900}){
      const int64_t isolatedDemand=extra>100?50:0;
      domestic->orders={{100,UINT32_MAX,7,1,100000,0},{200,UINT32_MAX,7,1,0,100000},
                        {300,UINT32_MAX,7,1,extra*1000,0},{400,UINT32_MAX,7,1,0,isolatedDemand*1000}};
      if(reverse)for(auto& o:domestic->orders)std::swap(o.production,o.consumption);
      auto facts=BuildNativeTradeFacts(input);
      Check(facts && facts->capacity && facts->domestic && facts->domestic->allocation.shipments.empty(),
            "residual sea estimates do not create domestic routes");
      const auto& report=*facts->capacity;
      Check(report.flows.size()==1 && report.flows[0].source==(reverse?200:100) &&
            report.flows[0].destination==(reverse?100:200) && report.flows[0].allocated==100,
            "isolated residual supply or demand cannot displace an eligible sea pair");
      for(const auto& [id,row]:report.states){
        Check(std::abs(row.TargetTotal()-row.FulfilledTotal()-row.unmet.Total())<1e-8,
              "residual sea matching conserves all five causes per state");
        if(id<=200)Check(row.rawLa==1 && row.seaCarried==100,"eligible sea endpoints stay fully served");
        else Check(row.seaCarried==0 && row.unmet.disconnected==isolatedDemand,
                   "only the remaining pairs are disconnected");
      }
    }
    trade->stateCapacities[2].seaAccessFactorFixed=100000;
    domestic->orders={{100,UINT32_MAX,7,1,100000,0},{200,UINT32_MAX,7,1,0,100000},
                      {300,UINT32_MAX,7,1,300000,0},{400,UINT32_MAX,7,1,0,100000}};
    auto facts=BuildNativeTradeFacts(input);
    Check(facts && facts->capacity && facts->capacity->flows.size()==2,"two eligible sea exporters");
    const auto& states=facts->capacity->states;
    for(auto id:{100,300}){
      const auto& row=states.at(id);
      const double share=id==100?25:75;
      Check(row.seaCarried==share && row.unmet.disconnected==share && row.unmet.upstreamShortage==2*share,
            "only residual orders share disconnected and unmatched quantities after proportional sea matching");
    }
  }
  {
    auto input=Snapshot();
    auto trade=std::make_shared<NativeWorldTradeSnapshot>(*input.nativeTrade);input.nativeTrade=trade;
    for(const auto& state:trade->states)trade->stateCapacities.push_back({.state=state.id,.world=input.world});
    auto facts=BuildNativeTradeFacts(input);
    Check(facts && facts->capacity && !facts->capacity->flows.empty() && facts->domesticCarriage.empty(),
          "native international flows are not domestic carriage");
    FreightFilter filter;filter.market=7;
    auto market=BuildNativeTradeView(input,*facts,filter);
    filter.kind=FreightViewKind::State;filter.state=100;
    auto state=BuildNativeTradeView(input,*facts,filter);
    Check(market && state && market->capacity && state->capacity &&
          &*market->capacity==&*facts->capacity && &*state->capacity==&*facts->capacity,
          "market and state views share the snapshot capacity report");
    facts.reset();market.reset();
    Check(state->capacity->states.at(100).targetOut>0 && !state->capacity->flows.empty(),
          "a retained state view owns its report after facts and other views expire");
  }
  {
    // Two importing countries share one destination hub. Only the first may use the direct strait.
    auto input=Snapshot();
    auto trade=std::make_shared<NativeWorldTradeSnapshot>(*input.nativeTrade);input.nativeTrade=trade;
    trade->states[2].market=9;
    trade->hasGroupedExports=false;trade->groupPairs.clear();
    trade->statePairs={{100,200,{{1,100001}},0},{100,300,{{2,200003}},1}};
    constexpr uint32_t strait=0x12000001;
    auto& route=trade->groups[0].destinations[0];route.selected.reset();
    route.candidates={{{{10,10},{12,12}},{strait},100000},{{{10,12}},{},300000}};
    trade->straits={{strait,{10,12},{},0}};
    auto sea=std::make_shared<NativeSeaGeography>(*trade->seaGeography);trade->seaGeography=sea;
    sea->definitions={{0,{10,12}}};
    sea->provinces={{10,{{310,3000},{11,12}}},{11,{{311,3001},{10,12}}},{12,{{312,3002},{10,11}}}};
    constexpr uint32_t a=0x800064,b=0x800190,s=0x8493e0,m=s+100,t=m+100;
    constexpr uint64_t portA=67,portB=131,direct=194,detourA=258,detourB=322;
    const auto keyA=NativePortSplineKeys(3000,1)[0],keyB=NativePortSplineKeys(3002,4)[0];
    auto network=std::make_shared<NativeSplineNetwork>();trade->geometry=network;
    network->width=8192;network->height=3616;
    network->points={{a,{1,1}},{s,{2,1}},{m,{3,3}},{t,{4,1}},{b,{5,1}}};
    network->strips={{portA,{a,s}},{portB,{b,t}},{direct,{s,t}},{detourA,{s,m}},{detourB,{m,t}}};
    network->connections={{keyA,{portA}},{keyB,{portB}},{NativeSeaSplineKeys(3000,3002)[0],{direct}},
        {NativeSeaSplineKeys(3000,3001)[0],{detourA}},{NativeSeaSplineKeys(3001,3002)[0],{detourB}}};
    auto domestic=std::make_shared<NativeDomesticSources>();trade->domestic=domestic;
    domestic->portTransfers={{1,100,{a,s},keyA,true},{2,200,{b,t},keyB,true}};
    FreightFilter market;market.market=7;FreightEngine engine({});
    auto quantity=[](const auto& frame,uint64_t strip){
      for(const auto& segment:frame->nativeView->segments)if(segment.strip==strip)return segment.quantity;
      return int64_t(0);
    };
    Check(engine.SetSnapshot(input),"peer-specific trade enters the production engine");
    auto frame=engine.Build(market);
    Check(frame->nativeFacts && frame->nativeFacts->shapes.size()==2 && frame->nativeView && frame->ribbons.size()==5 &&
        frame->nativeView->marketQuantity==300004 && frame->nativeView->scopeDrawable==300004 &&
        frame->nativeView->scopePartial==0 && frame->nativeView->scopeMissing==0 &&
        quantity(frame,portA)==300004 && quantity(frame,portB)==300004 && quantity(frame,direct)==100001 &&
        quantity(frame,detourA)==200003 && quantity(frame,detourB)==200003,
        "shared hub keeps separate country choices and merges only the two shared port strips");
    auto iron=market;iron.hoverGood=2;auto hover=engine.Build(iron);
    Check(hover->nativeFacts==frame->nativeFacts && hover->nativeView && hover->ribbons.size()==4 &&
        quantity(hover,direct)==0 && quantity(hover,detourB)==200003 && hover->nativeView->marketQuantity==300004,
        "goods hover isolates the importing country's detour without changing the denominator");
    Check(hover->nativeView->heatReference==300004 &&
        std::is_sorted(frame->nativeView->segments.begin(),frame->nativeView->segments.end(),
            [](const auto& a,const auto& b){return a.strip<b.strip;}),
        "visible strips retain canonical order and use unfiltered heat");
    auto malformed=*frame->nativeFacts;
    auto& shipment=malformed.domestic->allocation.shipments.emplace_back(Shipment{100,200,7,1,1});
    shipment.route={{0,true},{UINT32_MAX,false}};
    std::string error;
    Check(!BuildNativeTradeView(input,malformed,iron,{},&error) && error=="invalid domestic allocated edge identity",
        "a hidden shipment cannot bypass edge validation");
    shipment.quantity=INT64_MAX/100-10000;shipment.route={{0,true},{0,false}};
    Check(!BuildNativeTradeView(input,malformed,iron,{},&error) && error=="domestic heat quantity overflow",
        "opposite traversals cannot cancel an overflow of unfiltered strip heat");
    auto changed=std::make_shared<NativeWorldTradeSnapshot>(*trade);auto next=input;next.nativeTrade=changed;
    std::reverse(changed->statePairs.begin(),changed->statePairs.end());
    Check(NativeTradeEquivalent(*trade,*changed) && engine.SetSnapshot(next) && engine.Build(market)->nativeView==frame->nativeView,
        "reordering peers reuses the original view");
    changed=std::make_shared<NativeWorldTradeSnapshot>(*trade);next.nativeTrade=changed;
    changed->statePairs[1].selectedPath=0;
    Check(!NativeTradeEquivalent(*trade,*changed) && engine.SetSnapshot(next),"changing one peer invalidates same-revision choices");
    auto switched=engine.Build(market);
    Check(switched->nativeFacts && switched->nativeFacts!=frame->nativeFacts && switched->nativeFacts->shapes.size()==1 &&
        switched->nativeView && switched->ribbons.size()==3 && quantity(switched,direct)==300004 && quantity(switched,detourA)==0,
        "peers choosing the same path share one refreshed shape");
    auto reject=[&](auto alter,const char* why){
      auto bad=std::make_shared<NativeWorldTradeSnapshot>(*trade);alter(*bad);auto invalid=input;invalid.nativeTrade=bad;
      Check(!BuildNativeTradeFacts(invalid),why);
    };
    reject([](auto& t){t.groupPairs=t.statePairs;},"retired grouped table cannot accompany detailed-only exports");
    reject([](auto& t){t.statePairs[0].goods[0].valueFixed=-1;},"detailed-only records still validate positive amounts");
    reject([](auto& t){t.statePairs[1].goods={{1,INT64_MAX}};},"detailed-only exports still check summed hub overflow");
    reject([](auto& t){t.statePairs[1].goods={{3,1}};},"detailed-only exports reject goods outside the captured catalog");
    reject([](auto& t){t.statePairs[1].selectedPath=2;},"peer index outside the shared alternatives rejected");
    reject([](auto& t){t.groups[0].destinations[0].selected=0;},"group and peer choices cannot conflict");
    changed=std::make_shared<NativeWorldTradeSnapshot>(*trade);next.nativeTrade=changed;
    changed->statePairs[1].selectedPath.reset();Check(engine.SetSnapshot(next),"unselected peer accepted");
    auto unknown=engine.Build(market);
    Check(unknown->nativeView && unknown->nativeView->scopeQuantity==300004 && unknown->nativeView->scopeDrawable==100001 &&
        quantity(unknown,direct)==100001 && quantity(unknown,detourA)==0,"unknown peer path retains quantity without borrowing a route");
    auto invalid=std::make_shared<NativeWorldTradeSnapshot>(*changed);next.nativeTrade=invalid;
    invalid->statePairs[1].selectedPath=UINT32_MAX;
    Check(!BuildNativeTradeFacts(next) && engine.SetSnapshot(next) && !engine.Build(market)->error.empty(),
        "an invalid peer index must not hit the cached unselected path");
    Check(engine.SetSnapshot(input) && engine.Build(market)->error.empty(),"a valid peer snapshot recovers after rejection");
    auto legacy=std::make_shared<NativeWorldTradeSnapshot>(*trade);next.nativeTrade=legacy;legacy->hasGroupedExports=true;
    Check(!NativeTradeEquivalent(*trade,*legacy) && engine.SetSnapshot(next) && !engine.Build(market)->error.empty(),
        "a changed grouped-export contract cannot reuse cached detailed-only facts");
    for(bool missingSource:{false,true}){
      changed=std::make_shared<NativeWorldTradeSnapshot>(*trade);next.nativeTrade=changed;
      auto ports=std::make_shared<NativeDomesticSources>(*domestic);changed->domestic=ports;
      ports->portTransfers.erase(ports->portTransfers.begin()+(missingSource?0:1));
      Check(engine.SetSnapshot(next),"single-ended international path enters the production engine");
      auto partial=engine.Build(market);
      Check(partial->nativeView && partial->nativeView->scopeQuantity==300004 && partial->nativeView->scopeDrawable==0 &&
          partial->nativeView->scopePartial==300004 && partial->nativeView->scopeMissing==0 &&
          partial->ribbons.size()==4 && quantity(partial,missingSource?portA:portB)==0 &&
          quantity(partial,missingSource?portB:portA)==300004 && quantity(partial,direct)==100001 &&
          quantity(partial,detourA)==200003 && quantity(partial,detourB)==200003,
          "a unique current port orients only the witnessed international strips without completing the route");
      for(const auto& segment:partial->nativeView->segments)
        Check(segment.netQuantity==(segment.strip==portB?-segment.quantity:segment.quantity),
            "a destination witness preserves forward sea flow and reverses the landing strip");
      auto hovered=engine.Build(iron);
      Check(hovered->nativeView && hovered->nativeView->scopePartial==300004 && hovered->nativeView->filteredQuantity==200003 &&
          hovered->nativeView->heatReference==300004 && quantity(hovered,direct)==0 && hovered->ribbons.size()==3,
          "hover keeps unfiltered partial coverage and paints only the selected country's path");
    }
    auto coverage=[&](std::vector<NativePortTransfer> transfers,auto edit,int64_t partial,const char* why){
      auto current=std::make_shared<NativeWorldTradeSnapshot>(*trade);
      auto ports=std::make_shared<NativeDomesticSources>();ports->portTransfers=std::move(transfers);
      current->domestic=ports;edit(*current);next.nativeTrade=current;
      auto facts=BuildNativeTradeFacts(next);Check(bool(facts),why);
      auto view=BuildNativeTradeView(next,*facts,market);
      Check(view && view->scopeQuantity==300004 && view->scopeDrawable==0 && view->scopePartial==partial &&
          view->scopeMissing==300004-partial && view->segments.empty()==!partial,why);
    };
    const auto own=domestic->portTransfers.front();
    coverage({own},[](auto& t){t.statePairs[1].selectedPath.reset();},100001,
        "an unselected peer keeps its quantity without adopting the other partial route");
    coverage({own},[](auto& t){t.groups[0].destinations[0].candidates[0].straits.clear();},200003,
        "a closed strait cannot turn into a lone port strip");
    coverage({own},[](auto& t){
      auto& paths=t.groups[0].destinations[0].candidates;
      paths[0].provinces={{10,10}};paths[1].provinces={{12,12}};
    },100001,"a port alone requires the selected single sea province to match its sea anchor");
    coverage({{3,300,{b,t},keyB,true}},[](auto&){},0,
        "another state in the destination region cannot witness either missing port");
    coverage({own,{3,100,{b,t},keyB,true}},[](auto&){},0,
        "ambiguous state transfers cannot be resolved by choosing the first port");
  }
  {
    auto snapshot=Snapshot();
    FreightFilter filter;filter.market=7;
    NativeTradeView view;view.world=snapshot.world;view.revision=snapshot.revision;
    LogisticsCapacityReport report;auto& states=report.states;
    auto& active=states[100];active.state=100;
    active.targetIn=100;active.fulfilledIn=40;active.unmet={20,5,25,4,6};
    active.rawLa=.50;active.dampedLa=.60;active.priceDelta=-.15;
    active.endpointCarried=40;active.transitCarried=10;
    active.baseCapacity=30;active.railCapacity=20;active.totalCapacity=50;
    active.baseCarried=30;active.railCarried=20;active.seaCarried=15;active.seaCapacity=15;
    active.estimatedTransportDemand=10;active.plannedTransportFixed=500000;active.transportLimited=true;
    states[400].state=400;
    view.capacity=std::make_shared<const LogisticsCapacityReport>(report);
    auto doc=BuildLogisticsDocument(snapshot,view,filter);
    Check(doc.scopeCapacity && std::abs(doc.scopeCapacity->rawLa-.50)<1e-8 &&
          std::abs(doc.scopeCapacity->dampedLa-.60)<1e-8,
          "market LA excludes upstream shortages and gives zero weight to idle states");
    auto rows=FormatFreightGoods(&doc);
    const auto zh=Variable(rows,"ironroad_access_tip_v1"),en=Variable(rows,"ironroad_access_tip_en_v1");
    Check(Variable(rows,"ironroad_access_v1")=="60.0%" && en.find("60.0%")!=std::string::npos &&
          en.find("50.0%")!=std::string::npos && en.find("-15.0 pp")!=std::string::npos &&
          zh.find("海运")!=std::string::npos && en.find("15 / 15")!=std::string::npos,
          "access tips explain smoothing, the price delta and the separate sea limit");
    Check(en.find("Check port access")!=std::string::npos && zh.find("检查港口")!=std::string::npos,
          "the largest sea bottleneck suggests a port intervention");
    Check(zh.find("计划")!=std::string::npos && zh.find("结算买单")==std::string::npos &&
          en.find("planned")!=std::string::npos && en.find("settled")==std::string::npos &&
          en.find("3A")==std::string::npos && en.find("40")!=std::string::npos,
          "planned orders do not claim a live settlement or a real charge");
    filter.hoverGood=1;filter.search="grain";
    auto hover=BuildLogisticsDocument(snapshot,view,filter);
    Check(FormatFreightGoods(&hover)==rows,"hover and search leave access and explanations unchanged");
    filter.kind=FreightViewKind::State;filter.state=400;
    auto idle=BuildLogisticsDocument(snapshot,view,filter);
    auto stateRows=FormatStateFreightGoods(&idle,400);
    Check(Variable(stateRows,"ironroad_state_access_v1")=="100.0% (LA)" &&
          Variable(stateRows,"ironroad_state_access_tip_en_v1").find("--")!=std::string::npos &&
          Variable(stateRows,"ironroad_state_access_tip_v1").find("无缺口")!=std::string::npos,
          "a self-sufficient state has full access without inventing sea capacity or a bottleneck");
    states.erase(400);filter.kind=FreightViewKind::Market;
    view.capacity=std::make_shared<const LogisticsCapacityReport>(std::move(report));
    auto partial=BuildLogisticsDocument(snapshot,view,filter);
    Check(!partial.scopeCapacity && !FormatFreightGoods(&partial).empty(),
          "incomplete state capacity cannot masquerade as the whole market or suppress goods");
  }
  {
    EconomySnapshot input;input.world=1;input.revision=1;input.goods={{1,"grain","staple",1,false}};
    auto trade=std::make_shared<NativeWorldTradeSnapshot>();trade->states={{10,UINT32_MAX,7},{20,UINT32_MAX,7}};
    auto network=std::make_shared<NativeSplineNetwork>();network->width=8192;network->height=3616;
    network->points={{100,{1,1}},{200,{6,1}}};
    auto sea=std::make_shared<NativeSeaGeography>();sea->states={{10,{1,1}},{20,{2,2}}};
    auto sources=std::make_shared<NativeDomesticSources>();sources->landHubs={{10,{100}},{20,{200}}};
    sources->orders={{10,UINT32_MAX,7,1,1000,0},{20,UINT32_MAX,7,1,0,1000}};
    constexpr uint64_t first=kNativeAnonymousLandNode|7,second=kNativeAnonymousLandNode|8;
    NativeDirectLandLeg start{{100,first},{{{100000,100000},{300000,100000}}},200000},
        finish{{first,200},{{{300000,100000},{600000,100000}}},300000};
    sources->localLand={{1,10,10,2,UINT64_MAX,true,start}};
    sources->land={{2,10,20,2,UINT64_MAX,true,finish}};
    trade->domestic=sources;trade->geometry=network;trade->seaGeography=sea;input.nativeTrade=trade;
    for(unsigned reverse=0;reverse<2;++reverse){
      auto facts=BuildNativeTradeFacts(input);FreightFilter filter;filter.market=7;
      auto view=facts?BuildNativeTradeView(input,*facts,filter):std::nullopt;
      auto ribbons=view?BuildNativeTradeRibbons(*facts,*view):std::nullopt;
      Check(view && view->selectionQuantity==100000 && view->segments.size()==2 && ribbons && ribbons->size()==2,
          "copied original keyless land legs reach formal quantities and ribbons in both directions");
      const auto& model=*facts->domestic;const auto& shipment=model.allocation.shipments[0];
      Check(shipment.source==(reverse?20u:10u) && shipment.route.size()==2 && std::abs(shipment.distance-5)<.00001 &&
          model.seaEdges==std::vector<bool>{false,false},"keyless original distances and land transport identity are retained");
      float previous=reverse?6:1;
      for(const auto& edge:shipment.route){
        const auto& strip=model.edges[edge.id].strips[0];
        const auto& points=model.portPaths.at(strip.id);
        Check((strip.id&(uint64_t(1)<<62)) && points[edge.forward?0:1].x==previous,
            "anonymous native waypoint joins exact original directed leg endpoints");
        previous=points[edge.forward?1:0].x;
      }
      Check(previous==(reverse?1:6),"keyless route reaches its actual final endpoint");
      std::swap(sources->orders[0].production,sources->orders[0].consumption);
      std::swap(sources->orders[1].production,sources->orders[1].consumption);
    }
    auto changed=std::make_shared<NativeWorldTradeSnapshot>(*trade);
    auto changedSources=std::make_shared<NativeDomesticSources>(*sources);changed->domestic=changedSources;
    changedSources->land[0].direct->distanceFixed++;
    Check(!NativeTradeEquivalent(*trade,*changed),"same-revision keyless native distance invalidates allocation identity");
    sources->land[0].direct->anchors[0]=second;
    auto missing=BuildNativeDomesticModel(input);
    Check(missing && missing->allocation.shipments.empty(),"distinct anonymous nodes at the same position cannot impersonate a shared sentinel");
    NativeDirectLandLeg link{{first,second},{{{300000,100000},{300000,100000}}},0};
    sources->localLand.push_back({3,10,10,2,UINT64_MAX,true,link});
    auto restored=BuildNativeDomesticModel(input);
    Check(restored && restored->allocation.shipments.size()==1 && restored->allocation.shipments[0].route.size()==3 &&
          restored->portPaths.size()==2,"only an actual zero-length native connector can join the separate anonymous nodes");
    sources->localLand.pop_back();sources->land[0].direct->anchors[0]=first;
    sources->land[0].direct->positions[0][0]++;
    Check(!BuildNativeDomesticModel(input),"one anonymous runtime node cannot have conflicting copied positions");
    sources->land[0].direct->positions[0][0]--;
    sources->localLand[0].direct->positions[1][0]=INT64_MAX;
    sources->land[0].direct->positions[0][0]=INT64_MAX;
    Check(!BuildNativeDomesticModel(input),"unbounded anonymous coordinates cannot enter native ribbons");
    sources->localLand[0].direct->positions[1]={100000,100000};sources->land[0].direct->positions[0]={100000,100000};
    sources->localLand[0].direct->distanceFixed=0;
    auto zero=BuildNativeDomesticModel(input);
    Check(zero && zero->allocation.shipments.size()==1 && std::abs(zero->allocation.shipments[0].distance-3)<.00001 &&
          zero->portPaths.size()==1,"valid zero-distance ground leg retains the final shipment without a fake line");
    sources->land[0].type=4;
    Check(!BuildNativeDomesticModel(input),"a keyless road cannot masquerade as a built railway");
  }
  {
    auto input=Snapshot();auto trade=std::make_shared<NativeWorldTradeSnapshot>(*input.nativeTrade);
    trade->states={{100,1,7},{200,1,7},{400,5,7}};trade->statePairs.clear();
    auto geo=std::make_shared<NativeSeaGeography>(*trade->seaGeography);
    geo->states[200]=geo->states.at(100);trade->seaGeography=geo;
    auto network=std::make_shared<NativeSplineNetwork>(*trade->geometry);
    constexpr uint32_t city=101,exit=102,destination=103;
    constexpr uint64_t local=(uint64_t(exit)<<35)|(uint64_t(city)<<6),
        onward=(uint64_t(destination)<<35)|(uint64_t(exit)<<6);
    network->points[city]={0,0};network->points[exit]={3,0};network->points[destination]={7,0};
    network->strips[704]={city,exit};network->strips[768]={exit,destination};
    network->connections[local]={704};network->connections[onward]={768};trade->geometry=network;
    auto sources=std::make_shared<NativeDomesticSources>();
    sources->orders={{200,UINT32_MAX,7,1,1000,0},{400,UINT32_MAX,7,1,0,1000}};
    sources->land={{1,100,200,2,local,true},{2,200,400,2,onward,true}};
    sources->landHubs={{100,{city}},{400,{destination}}};
    trade->domestic=sources;input.nativeTrade=trade;
    auto model=BuildNativeDomesticModel(input);
    Check(model && model->allocation.shipments.size()==1 && model->allocation.shipments[0].route.size()==2 &&
        std::abs(model->allocation.shipments[0].distance-7)<.00001,
        "split-state supply must traverse actual local road from the same-market native primary hub");
    sources->orders={{400,UINT32_MAX,7,1,1000,0},{200,UINT32_MAX,7,1,0,1000}};
    auto incoming=BuildNativeDomesticModel(input);
    Check(incoming && incoming->allocation.shipments.size()==1 && incoming->allocation.shipments[0].route.size()==2 &&
        !incoming->allocation.shipments[0].route.back().forward && std::abs(incoming->allocation.shipments[0].distance-7)<.00001,
        "split-state imports follow the same real road back to the native primary hub");
    sources->land.erase(sources->land.begin());auto blocked=BuildNativeDomesticModel(input);
    Check(blocked && blocked->allocation.shipments.empty() && blocked->allocation.balances[0].allocatedImport==0,
        "known primary hub without a connecting road leaves demand unmet instead of unloading at another access point");
    trade->states[0].market=8;auto foreign=BuildNativeDomesticModel(input);
    Check(foreign && foreign->allocation.shipments.size()==1 && foreign->allocation.shipments[0].route.size()==1,
        "another market's primary hub cannot relocate this state's known loading points");
    trade->states[0].market=7;sources->landHubs[200]={exit};
    auto shared=BuildNativeDomesticModel(input);
    Check(shared && shared->allocation.complete && shared->allocation.shipments.size()==1 &&
        std::abs(shared->allocation.shipments[0].quantity-1000)<.00001,
        "two witnessed hubs in one region and market each inject at their own state");
    sources->landHubs.erase(200);sources->landHubs[999]={city};
    Check(!BuildNativeDomesticModel(input),"primary hub must belong to a current full state");
    sources->landHubs.erase(999);sources->landHubs[100]={999};
    Check(!BuildNativeDomesticModel(input),"primary hub must have a current control point");
    sources->landHubs[100]={city};
    auto changed=std::make_shared<NativeWorldTradeSnapshot>(*trade);
    auto changedSources=std::make_shared<NativeDomesticSources>(*sources);changedSources->landHubs[100]={exit};changed->domestic=changedSources;
    Check(!NativeTradeEquivalent(*trade,*changed),"same-revision primary hub change invalidates domestic allocation identity");
    changedSources=std::make_shared<NativeDomesticSources>(*sources);changedSources->landHubs[100]={city,exit};changed->domestic=changedSources;
    Check(!NativeTradeEquivalent(*trade,*changed),"adding a witnessed hub changes domestic allocation identity");
  }
  {
    auto input=Snapshot();auto trade=std::make_shared<NativeWorldTradeSnapshot>(*input.nativeTrade);
    trade->states={{100,1,7},{200,4,7},{500,6,7},{700,7,7}};trade->statePairs.clear();
    auto network=std::make_shared<NativeSplineNetwork>(*trade->geometry);
    constexpr uint32_t port=0x800190,city=900,inland=901,alternative=902;
    constexpr uint64_t local=(uint64_t(city)<<35)|(uint64_t(port)<<6),
        onward=(uint64_t(inland)<<35)|(uint64_t(city)<<6),
        real=(uint64_t(alternative)<<35)|(uint64_t(inland)<<6);
    network->points[city]={22,1};network->points[inland]={25,1};network->points[alternative]={33,1};
    network->strips[704]={port,city};network->strips[768]={city,inland};network->strips[832]={inland,alternative};
    network->connections[local]={704};network->connections[onward]={768};network->connections[real]={832};
    trade->geometry=network;
    auto sources=std::make_shared<NativeDomesticSources>();
    sources->orders={{100,UINT32_MAX,7,1,1000,0},{500,UINT32_MAX,7,1,0,1000}};
    NativeShippingLane lane;lane.fromState=100;lane.toState=200;lane.provinces={{10,10}};lane.travelDistanceFixed=100000;
    sources->shipping.lanes={lane};sources->land={{1,200,500,2,onward,true}};trade->domestic=sources;input.nativeTrade=trade;
    auto blocked=BuildNativeDomesticModel(input);
    Check(blocked && blocked->allocation.shipments.empty() && blocked->allocation.balances[1].allocatedImport==0 &&
        blocked->allocation.balances[1].freightDemand.unmet==1,
        "disconnected port and road hubs cannot satisfy demand through a logical intermediate state");
    sources->orders.push_back({700,UINT32_MAX,7,1,1000,0});sources->land.push_back({2,500,700,2,real,true});
    auto rerouted=BuildNativeDomesticModel(input);
    Check(rerouted && rerouted->allocation.shipments.size()==1 && rerouted->allocation.shipments[0].source==700 &&
        rerouted->allocation.shipments[0].destination==500 && rerouted->allocation.shipments[0].quantity==1000 &&
        std::abs(rerouted->allocation.shipments[0].distance-8)<.00001 && rerouted->allocation.balances[0].allocatedExport==0,
        "real alternate supply wins over a cheaper state-level route with a disconnected physical transfer");
    sources->localLand={{3,200,200,2,local,true}};
    auto connected=BuildNativeDomesticModel(input);
    Check(connected && connected->allocation.shipments.size()==1 && connected->allocation.shipments[0].source==100 &&
        connected->allocation.shipments[0].route.size()==3 && std::abs(connected->allocation.shipments[0].distance-6)<.00001,
        "restoring the actual connector makes its full physical path and cost eligible before allocation");
  }
  {
    auto input=Snapshot();auto trade=std::make_shared<NativeWorldTradeSnapshot>(*input.nativeTrade);
    trade->states={{100,1,7},{200,4,7},{500,6,7}};trade->statePairs.clear();
    auto network=std::make_shared<NativeSplineNetwork>(*trade->geometry);
    constexpr uint32_t port=0x800190,city=900,inland=901;
    constexpr uint64_t localKey=(uint64_t(city)<<35)|(uint64_t(port)<<6),
        onwardKey=(uint64_t(inland)<<35)|(uint64_t(city)<<6);
    network->points[city]={22,1};network->points[inland]={25,1};
    network->strips[704]={port,city};network->strips[768]={city,inland};
    network->connections[localKey]={704};network->connections[onwardKey]={768};trade->geometry=network;
    auto sources=std::make_shared<NativeDomesticSources>();
    sources->orders={{100,UINT32_MAX,7,1,1000,0},{500,UINT32_MAX,7,1,0,1000}};
    NativeShippingLane lane;lane.fromState=100;lane.toState=200;lane.provinces={{10,10}};lane.travelDistanceFixed=100000;
    sources->shipping.lanes={lane};sources->land={{1,200,500,2,onwardKey,true}};
    sources->localLand={{2,200,200,2,localKey,true}};
    trade->domestic=sources;input.nativeTrade=trade;
    auto model=BuildNativeDomesticModel(input);
    Check(model && model->allocation.shipments.size()==1,"port-to-interior fixture allocates one final shipment");
    const auto& shipment=model->allocation.shipments[0];
    Check(shipment.quantity==1000 && shipment.route.size()==3,"same-state port-to-city connector belongs to final shipment route");
    uint32_t previous=0;bool first=true;
    for(const auto& edge:shipment.route){
      auto strips=model->edges.at(edge.id).strips;
      if(!edge.forward){std::reverse(strips.begin(),strips.end());for(auto& strip:strips)strip.forward=!strip.forward;}
      for(const auto& strip:strips){
        const auto& points=network->strips.at(strip.id);auto from=strip.forward?points.front():points.back();
        Check(first || previous==from,"sea, port, intra-state road and onward road share exact current controls");
        previous=strip.forward?points.back():points.front();first=false;
      }
    }
    sources->localLand.clear();auto missing=BuildNativeDomesticModel(input);
    Check(missing && missing->allocation.shipments.empty() && missing->allocation.balances[1].allocatedImport==0,
        "missing current local connectivity leaves domestic demand unmet before allocation");
    constexpr uint32_t landPort=0x8001C2,landHub=0x1C2;
    constexpr uint64_t portSpline=(uint64_t(port)<<35)|(uint64_t(landPort)<<6)|3;
    network->points[landPort]={20.5f,1};network->points[landHub]={21.25f,1};
    network->strips[963]={landPort,port};network->connections[portSpline]={963};
    auto portTrade=std::make_shared<NativeWorldTradeSnapshot>(*trade);
    portTrade->states={{200,4,7}};portTrade->statePairs.clear();
    auto portNetwork=std::make_shared<NativeSplineNetwork>(*network);
    portTrade->geometry=portNetwork;
    auto portSources=std::make_shared<NativeDomesticSources>();
    portSources->landHubs={{200,{landHub}}};
    portSources->portTransfers={{9,200,{landPort,port},portSpline,true}};
    portTrade->domestic=portSources;
    auto portInput=input;portInput.nativeTrade=portTrade;
    std::string portError;
    auto portModel=BuildNativeDomesticModel(portInput,{},&portError);
    Check(portModel && portModel->allocation.complete,portError.empty()?"1.15 port access builds with the witnessed hub connector":portError.c_str());
    bool synthetic=false;
    for(size_t e=0;e<portModel->edges.size();++e)
      for(const auto& strip:portModel->edges[e].strips)
        if(strip.id&(uint64_t(1)<<63))synthetic=true;
    Check(!synthetic && portModel->portPaths.empty(),
        "a matching hub suffix cannot fabricate the missing hub-to-port connection");
    portSources->portAccess={{10,200,{landHub,landPort},{{{2100000,100000},{2000000,100000}}},500000}};
    portModel=BuildNativeDomesticModel(portInput,{},&portError);
    Check(portModel && portModel->portPaths.size()==1 && portModel->edges.size()==2 &&
        portModel->portPaths.begin()->second.size()==2 && portModel->edges[1].complete,
        "only the copied original access leg connects the physical land and naval port anchors");
    auto knownHub=portNetwork->points.at(landHub);portNetwork->points.erase(landHub);
    auto missingGeometry=BuildNativeDomesticModel(portInput,{},&portError);
    Check(missingGeometry && missingGeometry->allocation.complete && missingGeometry->edges.size()==2 &&
        !missingGeometry->edges[1].complete && missingGeometry->edges[1].strips.empty(),
        "a witnessed landing hub without a graphics control keeps connectivity and marks missing geometry");
    portNetwork->points[landHub]=knownHub;
    auto beforeAccess=*portSources;
    portSources->portAccess[0].distanceFixed++;
    auto changedAccess=std::make_shared<NativeWorldTradeSnapshot>(*portTrade);
    changedAccess->domestic=std::make_shared<const NativeDomesticSources>(beforeAccess);
    Check(!NativeTradeEquivalent(*portTrade,*changedAccess),"native port distance invalidates the cached allocation identity");
    portSources->portAccess[0].positions[0][0]++;
    Check(!BuildNativeDomesticModel(portInput),"native access with mismatched current geometry rejected");
    sources->orders={{100,UINT32_MAX,7,1,1000,0},{500,UINT32_MAX,7,1,0,1000}};
    sources->portTransfers.clear();sources->localLand.clear();
    trade->states.push_back({600,4,7});
    auto splitGeo=std::make_shared<NativeSeaGeography>(*trade->seaGeography);
    splitGeo->states[600]=splitGeo->states.at(200);trade->seaGeography=splitGeo;
    sources->localLand={{2,600,600,2,localKey,true}};
    auto split=BuildNativeDomesticModel(input);
    Check(split && split->allocation.shipments[0].quantity==1000 &&
        split->edges[split->allocation.shipments[0].route[1].id].complete,
        "same-market split state can supply the actual same-region transfer road");
    constexpr uint32_t middle=902;
    constexpr uint64_t enterKey=(uint64_t(middle)<<35)|(uint64_t(port)<<6),
        leaveKey=(uint64_t(city)<<35)|(uint64_t(middle)<<6);
    network->points[middle]={21,1};network->strips[832]={port,middle};network->strips[896]={middle,city};
    network->connections[enterKey]={832};network->connections[leaveKey]={896};
    sources->localLand.clear();sources->land.push_back({3,200,600,2,enterKey,true});
    sources->land.push_back({4,600,200,2,leaveKey,true});
    auto crossing=BuildNativeDomesticModel(input);
    Check(crossing && crossing->allocation.shipments[0].quantity==1000 && crossing->allocation.shipments[0].route.size()==4 &&
        crossing->edges[crossing->allocation.shipments[0].route[1].id].strips[0].id==832 &&
        crossing->edges[crossing->allocation.shipments[0].route[2].id].strips[0].id==896,
        "physical transfer can cross split ownership boundary and return within the same region and market");
    splitGeo->states[600]={9,9};
    auto detour=BuildNativeDomesticModel(input);
    Check(detour && detour->allocation.shipments[0].quantity==1000 && detour->allocation.shipments[0].route.size()==4 &&
        detour->edges[detour->allocation.shipments[0].route[1].id].strips[0].id==832 &&
        detour->edges[detour->allocation.shipments[0].route[2].id].strips[0].id==896 &&
        std::abs(detour->allocation.shipments[0].distance-6)<.00001,
        "current same-market physical roads can leave a region and return without a state-terminal jump");
    sources->land[1]={3,600,200,2,enterKey,false};sources->land[2]={4,200,600,2,leaveKey,false};
    auto reverseDefinitions=BuildNativeDomesticModel(input);
    Check(reverseDefinitions && reverseDefinitions->allocation.shipments[0].route.size()==4 &&
        reverseDefinitions->edges[reverseDefinitions->allocation.shipments[0].route[1].id].strips[0].forward==
          reverseDefinitions->allocation.shipments[0].route[1].forward &&
        reverseDefinitions->edges[reverseDefinitions->allocation.shipments[0].route[2].id].strips[0].forward==
          reverseDefinitions->allocation.shipments[0].route[2].forward,
        "cross-region transfer binds canonical anchors to the correct runtime state when native definition reverses");
    splitGeo->states[600]=splitGeo->states.at(200);
    sources->land.resize(1);sources->localLand={{2,600,600,2,localKey,true}};
    trade->states.back().market=8;
    auto foreign=BuildNativeDomesticModel(input);
    Check(foreign && foreign->allocation.shipments.empty(),
        "same-region road in another market cannot complete transfer");
    trade->states.back().market=7;splitGeo->states[600]={9,9};
    auto unrelated=BuildNativeDomesticModel(input);
    Check(unrelated && unrelated->allocation.shipments.empty(),
        "coincident controls in unrelated region cannot complete transfer");
    splitGeo->states[600]={UINT32_MAX,4};auto unknown=BuildNativeDomesticModel(input);
    Check(unknown && unknown->allocation.shipments.empty(),
        "unknown region definition cannot grant shared split-state access");
  }
  {
    EconomySnapshot input;input.world=1;input.revision=1;input.goods={{1,"grain","staple",1,false}};
    auto trade=std::make_shared<NativeWorldTradeSnapshot>();trade->states={{10,UINT32_MAX,7},{20,UINT32_MAX,7}};
    auto network=std::make_shared<NativeSplineNetwork>();network->width=8192;network->height=3616;
    constexpr uint32_t ha=100,hb=200,pa=103,pb=203,na=0x800064,nb=0x8000c8,sa=0x8493e0,sb=0x849444;
    constexpr uint64_t ra=(uint64_t(pa)<<35)|(uint64_t(ha)<<6),
        rb=(uint64_t(hb)<<35)|(uint64_t(pb)<<6),
        ka=(uint64_t(sa)<<35)|(uint64_t(na)<<6)|3,
        kb=(uint64_t(nb)<<35)|(uint64_t(sb)<<6)|3;
    network->points={{ha,{0,1}},{pa,{3,1}},{na,{4,1}},{sa,{6,1}},
                     {hb,{30,1}},{pb,{27,1}},{nb,{26,1}},{sb,{24,1}}};
    network->strips={{64,{ha,pa}},{128,{pb,hb}},{195,{na,sa}},{259,{sb,nb}},{322,{sa,sb}}};
    network->connections={{ra,{64}},{rb,{128}},{ka,{195}},{kb,{259}},
                          {NativeSeaSplineKeys(3000,3001)[0],{322}}};
    auto sea=std::make_shared<NativeSeaGeography>();sea->states={{10,{1,1}},{20,{2,2}}};
    sea->provinces={{10,{{1,3000},{11}}},{11,{{2,3001},{10}}}};
    auto sources=std::make_shared<NativeDomesticSources>();sources->landHubs={{10,{ha}},{20,{hb}}};
    sources->localLand={{1,10,10,2,ra,true},{2,20,20,2,rb,true}};
    sources->portTransfers={{3,10,{na,sa},ka,true},{4,20,{nb,sb},kb,true}};
    sources->orders={{10,UINT32_MAX,7,1,1000,0},{20,UINT32_MAX,7,1,0,1000}};
    NativeShippingLane lane;lane.id=1;lane.country=5;lane.fromState=10;lane.toState=20;
    lane.provinces={{10,11}};lane.travelDistanceFixed=1000000;sources->shipping.lanes={lane};
    trade->domestic=sources;trade->geometry=network;trade->seaGeography=sea;input.nativeTrade=trade;
    auto missing=BuildNativeDomesticModel(input);
    Check(missing && missing->allocation.shipments.empty() && missing->allocation.balances[1].freightDemand.unmet==1,
        "port splines and matching hub suffixes cannot bridge missing physical access legs");
    sources->portAccess={{5,10,{pa,na},{{{300000,100000},{400000,100000}}},500000},
                         {6,20,{pb,nb},{{{2700000,100000},{2600000,100000}}},600000}};
    for(unsigned reverse=0;reverse<2;++reverse){
      auto model=BuildNativeDomesticModel(input);
      Check(model && model->allocation.shipments.size()==1 && model->allocation.shipments[0].quantity==1000 &&
          model->allocation.shipments[0].route.size()==7 && std::abs(model->allocation.shipments[0].distance-31)<.00001,
          "original access legs restore the full seven-edge shipment and retain native leg distances");
      uint32_t previous=0;bool first=true;
      for(const auto& edge:model->allocation.shipments[0].route){
        auto strips=model->edges[edge.id].strips;
        if(!edge.forward){std::reverse(strips.begin(),strips.end());for(auto& strip:strips)strip.forward=!strip.forward;}
        for(const auto& strip:strips){
          const auto owned=model->portPaths.find(strip.id);
          const auto& points=owned==model->portPaths.end()?network->strips.at(strip.id):
              (strip.id==((uint64_t(1)<<63)|(uint64_t(5)<<6))?std::vector<uint32_t>{pa,na}:std::vector<uint32_t>{pb,nb});
          const auto from=strip.forward?points.front():points.back();
          Check(first || previous==from,"roads, original port access, port splines and sea share exact controls in both directions");
          first=false;previous=strip.forward?points.back():points.front();
        }
      }
      auto facts=BuildNativeTradeFacts(input);FreightFilter filter;filter.market=7;
      auto view=facts?BuildNativeTradeView(input,*facts,filter):std::nullopt;
      Check(view && view->selectionQuantity==100000 && view->domesticAllocated==1000 && view->domesticUnmet==0 &&
          view->segments.size()==7 && BuildNativeTradeRibbons(*facts,*view).has_value(),
          "all seven real route legs reach the formal view and ribbon builder without changing final quantity");
      std::swap(sources->orders[0].production,sources->orders[0].consumption);
      std::swap(sources->orders[1].production,sources->orders[1].consumption);
    }
    const uint64_t direct=(uint64_t(hb)<<35)|(uint64_t(ha)<<6);
    network->strips[384]={ha,hb};network->connections[direct]={384};
    sources->land.push_back({7,10,20,2,direct,true});
    trade->capacityParams.k1=1;
    trade->stateCapacities={{.state=10,.world=1,.grossInfrastructureFixed=100000,.seaAccessFactorFixed=20000},
                            {.state=20,.world=1,.grossInfrastructureFixed=100000,.seaAccessFactorFixed=100000}};
    auto split=BuildNativeTradeFacts(input);
    Check(split && split->capacity && split->domesticCarriage.size()==1 &&
          split->domesticCarriage[0].primaryFreight==0.2 && split->domesticCarriage[0].detourFreight==0.8 &&
          split->capacity->states.at(10).seaCarried==0.2 && split->capacity->states.at(20).rawLa==1,
          "a two-state shipping lane can use the direct road after the departure port fills");
    sources->land.clear();trade->stateCapacities.clear();
    const auto originalPort=network->points.at(na);
    network->points[na]=network->points.at(pa);
    sources->portAccess[0].positions[1]=sources->portAccess[0].positions[0];
    for(int64_t distance:{0LL,500000LL}){
      sources->portAccess[0].distanceFixed=distance;
      auto facts=BuildNativeTradeFacts(input);FreightFilter filter;filter.market=7;
      auto view=facts?BuildNativeTradeView(input,*facts,filter):std::nullopt;
      auto ribbons=view?BuildNativeTradeRibbons(*facts,*view):std::nullopt;
      Check(view && view->selectionQuantity==100000 && view->domesticAllocated==1000 &&
          view->segments.size()==6 && ribbons && ribbons->size()==6,
          "coincident native access keeps connectivity/quantity without submitting a degenerate ribbon");
      const auto& model=*facts->domestic;
      Check(model.edges[5].strips.empty() && model.edges[5].complete==(distance==0) &&
          std::abs(model.allocation.shipments[0].distance-(27+double(distance)/100000))<.00001,
          "zero-distance native terminal is complete; positive native distance with no visible span remains partial");
    }
    network->points[na]=originalPort;sources->portAccess[0].positions[1]={400000,100000};
    sources->portAccess[0].distanceFixed=500000;
    sources->localLand.erase(sources->localLand.begin());
    missing=BuildNativeDomesticModel(input);
    Check(missing && missing->allocation.shipments.empty(),"a missing real hub-to-port road stays disconnected even with valid port access");
  }
  {
    EconomySnapshot input;input.world=1;input.revision=1;input.goods={{1,"grain","staple",1,false}};
    auto trade=std::make_shared<NativeWorldTradeSnapshot>();trade->states={{100,UINT32_MAX,7},{400,UINT32_MAX,7}};
    NativeSplineNetwork network;network.width=8192;network.height=3616;
    constexpr uint32_t a=0x800000+100,b=0x800000+500,s=0x800000+300000,t=0x800000+300100;
    constexpr uint64_t p=(uint64_t(1)<<32)|3,q=(uint64_t(2)<<32)|3,e=(uint64_t(3)<<32)|2;
    network.points={{a,{1,1}},{s,{2,1}},{t,{3,1}},{b,{4,1}}};
    network.strips={{p,{a,s}},{e,{s,t}},{q,{t,b}}};
    network.connections={{NativePortSplineKeys(3000,1)[0],{p}},{NativeSeaSplineKeys(3000,3001)[0],{e}},
                         {NativePortSplineKeys(3001,5)[0],{q}}};
    NativeSeaGeography geo;geo.definitions={{0,{10,11}}};
    geo.provinces={{10,{{300,3000},{11,20}}},{11,{{301,3001},{10,21}}}};
    geo.states={{100,{1,1}},{400,{5,5}}};geo.stateHubs={{100,true},{400,true}};
    trade->geometry=std::make_shared<const NativeSplineNetwork>(network);
    trade->seaGeography=std::make_shared<const NativeSeaGeography>(geo);
    trade->straits={{0x1000001,{10,11},{0,0},0}};
    auto sources=std::make_shared<NativeDomesticSources>();
    sources->orders={{100,UINT32_MAX,7,1,1000,0},{400,UINT32_MAX,7,1,0,1000}};
    NativeShippingLane lane;lane.id=1;lane.country=5;lane.fromState=100;lane.toState=400;lane.provinces={{10,11}};
    sources->shipping.lanes.push_back(lane);lane.id=2;lane.country=9;sources->shipping.lanes.push_back(lane);
    sources->straitAccess=std::map<uint32_t,std::vector<uint32_t>>{{5,{0x1000001}},{9,{}}};
    sources->portTransfers={{10,100,{a,s},NativePortSplineKeys(3000,1)[0],true},
                            {11,400,{b,t},NativePortSplineKeys(3001,5)[0],true}};
    trade->domestic=sources;input.nativeTrade=trade;
    auto facts=BuildNativeDomesticModel(input);
    Check(facts && facts->edges.size()==4 && facts->edges[0].complete && !facts->edges[1].complete &&
          facts->allocation.shipments.size()==1 && facts->allocation.shipments[0].quantity==1000,
          "country-specific owned access changes domestic geometry while preserving final model quantity");
    auto changed=std::make_shared<NativeWorldTradeSnapshot>(*trade);
    auto other=std::make_shared<NativeDomesticSources>(*sources);
    other->straitAccess=std::map<uint32_t,std::vector<uint32_t>>{{5,{}},{9,{0x1000001}}};changed->domestic=other;
    Check(!NativeTradeEquivalent(*trade,*changed),"country access change invalidates cached trade facts");
    input.nativeTrade=changed;auto reversed=BuildNativeDomesticModel(input);
    Check(reversed && !reversed->edges[0].complete && reversed->edges[1].complete &&
          reversed->allocation.shipments[0].quantity==1000,"opposite country access refreshes geometry, not model quantity");
    other->straitAccess=std::map<uint32_t,std::vector<uint32_t>>{{5,{0x1000001}}};
    Check(!BuildNativeDomesticModel(input),"missing current country access is not an implicit permit");
    other->straitAccess=std::map<uint32_t,std::vector<uint32_t>>{{5,{0x2000001}},{9,{}}};
    Check(!BuildNativeDomesticModel(input),"stale strait handle cannot authorize a current edge");
    auto boundSources=std::make_shared<NativeDomesticSources>(*sources);
    boundSources->shipping.lanes[1].country=5;
    NativeLaneAccessScope scope{input.world,input.revision,7};NativeLaneAccessBatch batch;batch.scope=scope;
    for(const auto& current:boundSources->shipping.lanes){
      NativeStraitClassification access;
      (current.id==1?access.allowed:access.denied).push_back(0x1000001);
      batch.records.push_back({current.id,{current.country,current.fromState,current.toState,
          current.travelDistanceFixed,current.provinces},std::move(access)});
    }
    boundSources->laneStraitAccess=BindNativeLaneAccess(batch,scope,boundSources->shipping,{0x1000001});
    Check(boundSources->laneStraitAccess.has_value(),"current original lane batch binds to copied domestic roster");
    auto boundTrade=std::make_shared<NativeWorldTradeSnapshot>(*trade);boundTrade->domestic=boundSources;
    input.nativeTrade=boundTrade;auto boundFacts=BuildNativeDomesticModel(input);
    Check(boundFacts && boundFacts->edges[0].complete && !boundFacts->edges[1].complete &&
          boundFacts->allocation.shipments.size()==1 && boundFacts->allocation.shipments[0].quantity==1000,
          "same-country per-lane access overrides legacy country permission without changing model quantity");
    auto swapped=std::make_shared<NativeDomesticSources>(*boundSources);
    swapped->laneStraitAccess=std::map<uint32_t,std::vector<uint32_t>>{{1,{}},{2,{0x1000001}}};
    auto swappedTrade=std::make_shared<NativeWorldTradeSnapshot>(*boundTrade);swappedTrade->domestic=swapped;
    Check(!NativeTradeEquivalent(*boundTrade,*swappedTrade),"lane-specific permission changes invalidate cached facts");
    input.nativeTrade=swappedTrade;auto swappedFacts=BuildNativeDomesticModel(input);
    Check(swappedFacts && !swappedFacts->edges[0].complete && swappedFacts->edges[1].complete &&
          swappedFacts->allocation.shipments.size()==1 && swappedFacts->allocation.shipments[0].quantity==1000,
          "lane-specific geometry refresh preserves model quantity");
    swapped->laneStraitAccess->erase(2);
    Check(!BuildNativeDomesticModel(input),"missing bound lane must not fall back to country or registered straits");
    swapped->laneStraitAccess->clear();
    Check(!BuildNativeDomesticModel(input),"engaged empty lane access cannot implicitly permit nonempty lanes");
  }
  {
    EconomySnapshot input;input.world=1;input.revision=1;input.goods={{1,"grain","staple",1,false}};
    auto trade=std::make_shared<NativeWorldTradeSnapshot>();trade->states={{0,UINT32_MAX,7},{9,UINT32_MAX,7},{20,UINT32_MAX,8}};
    NativeSplineNetwork network;network.width=100;network.height=100;
    network.points={{100,{1,1}},{200,{4,1}},{300,{4,5}},{400,{7,1}},{500,{10,5}}};
    constexpr uint64_t a=(uint64_t(1)<<40)|1,b=a+64,c=a+128,d=a+192;
    constexpr uint64_t k1=(uint64_t(200)<<35)|(uint64_t(100)<<6)|1,
        k2=(uint64_t(300)<<35)|(uint64_t(100)<<6)|1,k3=(uint64_t(400)<<35)|(uint64_t(200)<<6)|1,
        k4=(uint64_t(500)<<35)|(uint64_t(400)<<6)|1;
    network.strips={{a,{100,200}},{b,{200,300}},{c,{200,400}},{d,{400,500}}};
    network.connections={{k1,{a}},{k2,{a,b}},{k3,{c}},{k4,{d}}};
    NativeDomesticSources sources;sources.builtRails={{1,0,0,4,k1,true},{2,0,9,4,k2,true},
        {3,9,0,4,k1,false},{4,9,20,4,k3,true},{5,20,20,4,k4,true}};
    trade->geometry=std::make_shared<const NativeSplineNetwork>(network);
    trade->seaGeography=std::make_shared<const NativeSeaGeography>();
    trade->domestic=std::make_shared<const NativeDomesticSources>(sources);input.nativeTrade=trade;
    FreightFilter filter;filter.market=7;auto facts=BuildNativeTradeFacts(input);Check(bool(facts),"rail-only owned snapshot accepted");
    auto view=BuildNativeTradeView(input,*facts,filter);Check(bool(view),"rail-only market view accepted");
    auto doc=BuildLogisticsDocument(input,*view,filter);
    Check(doc.builtRailLength==7,"unique built physical rail length includes intra-state, excludes unused/cross-market, no shipment needed");
    Check(doc.railMapUnits==7 && !doc.railKilometres && FormatLaidTrack(&doc)=="7.00 MU",
        "formal rail statistic is explicitly map units and never invented kilometres");
    auto scoped=filter;scoped.kind=FreightViewKind::State;scoped.state=9;scoped.hoverGood=1;scoped.restrictGoods=true;
    auto stateView=BuildNativeTradeView(input,*facts,scoped);
    Check(stateView && stateView->builtRailMapLength==7 && stateView->selectionQuantity==0,
        "state, hover and empty goods filter cannot change market infrastructure length");
    auto other=filter;other.market=8;auto otherView=BuildNativeTradeView(input,*facts,other);
    Check(otherView && otherView->builtRailMapLength==5,"another market has only its own internal unique built strips");
    FreightEngine cached({});Check(cached.SetSnapshot(input),"rail snapshot enters production cache");auto original=cached.Build(filter);
    auto changed=input;auto source=std::make_shared<NativeWorldTradeSnapshot>(*trade);
    std::reverse(sources.builtRails.begin(),sources.builtRails.end());source->domestic=std::make_shared<const NativeDomesticSources>(sources);changed.nativeTrade=source;
    Check(NativeTradeEquivalent(*trade,*source) && cached.SetSnapshot(changed) && cached.Build(filter)->nativeFacts==original->nativeFacts,
        "rail registry permutation preserves exact content and cached facts");
    sources.builtRails.erase(std::remove_if(sources.builtRails.begin(),sources.builtRails.end(),[](const auto& r){return r.id==2;}),sources.builtRails.end());
    source=std::make_shared<NativeWorldTradeSnapshot>(*trade);source->domestic=std::make_shared<const NativeDomesticSources>(sources);changed.nativeTrade=source;
    Check(!NativeTradeEquivalent(*trade,*source) && cached.SetSnapshot(changed),"same-revision current built rail change invalidates identity");
    auto fewer=cached.Build(filter);Check(fewer && fewer->nativeView->builtRailMapLength==3 && fewer->nativeFacts!=original->nativeFacts,
        "rail removal refreshes physical length without any goods quantity change");
    auto empty=sources;empty.builtRails.clear();source=std::make_shared<NativeWorldTradeSnapshot>(*trade);
    source->domestic=std::make_shared<const NativeDomesticSources>(empty);changed.nativeTrade=source;
    auto emptyFacts=BuildNativeTradeFacts(changed);auto emptyView=BuildNativeTradeView(changed,*emptyFacts,filter);
    Check(emptyView && emptyView->builtRailMapLength==0,"known no built rail is zero despite authored rail splines");
    auto zeroDoc=BuildLogisticsDocument(changed,*emptyView,filter);
    Check(FormatLaidTrack(&zeroDoc)=="0.00 MU","known zero railway length is distinct from missing native sources");
    const auto reject=[&](auto change,const char* why){
      auto s=std::make_shared<NativeWorldTradeSnapshot>(*trade);auto n=network;auto r=*trade->domestic;change(n,r);
      s->geometry=std::make_shared<const NativeSplineNetwork>(n);s->domestic=std::make_shared<const NativeDomesticSources>(r);
      auto bad=input;bad.nativeTrade=s;Check(!BuildNativeTradeFacts(bad),why);
    };
    reject([&](auto&,auto& r){r.builtRails[0].source=99;},"unknown current rail state cannot fabricate zero");
    reject([&](auto&,auto& r){r.builtRails[0].type=3;},"unbuilt category cannot become physical built infrastructure");
    reject([&](auto& n,auto&){n.connections.erase(k1);},"missing actual built rail binding refused");
    reject([&](auto& n,auto&){n.strips.at(b)={400,300};},"disconnected current built rail refused");
    reject([&](auto& n,auto&){n.points.at(200).x=std::numeric_limits<float>::quiet_NaN();},"nonfinite rail geometry refused");
    reject([&](auto&,auto& r){r.builtRails.push_back(r.builtRails[0]);},"duplicate current runtime rail handle refused");
    auto edited=network;edited.points.at(300).z=9;source=std::make_shared<NativeWorldTradeSnapshot>(*trade);
    source->geometry=std::make_shared<const NativeSplineNetwork>(edited);changed.nativeTrade=source;
    Check(cached.SetSnapshot(changed),"same-key current rail geometry update accepted");
    Check(cached.Build(filter)->nativeView->builtRailMapLength==11,"same-key new geometry uses current length and invalidates old cache");
    auto invalid=doc;invalid.railMapUnits=-1;Check(FormatLaidTrack(&invalid)=="--","negative map length never published");
    invalid.railMapUnits=std::numeric_limits<double>::infinity();Check(FormatLaidTrack(&invalid)=="--","nonfinite map length never published");
    invalid=doc;invalid.synthetic=true;Check(FormatLaidTrack(&invalid)=="--","synthetic length never enters formal card");
  }
  {
    EconomySnapshot input;input.world=1;input.revision=1;input.goods={{1,"grain","staple",1,false}};
    auto trade=std::make_shared<NativeWorldTradeSnapshot>();trade->states={{0,UINT32_MAX,7},{9,UINT32_MAX,7},{10,UINT32_MAX,7}};
    NativeSplineNetwork network;network.width=100;network.height=100;
    network.points={{100,{1,1}},{200,{2,1}},{300,{1,2}},{400,{1.5f,1}}};
    network.strips={{256,{100,200}},{512,{100,300}},{769,{100,400,200}}};
    constexpr uint64_t first=(uint64_t(200)<<35)|(uint64_t(100)<<6),second=(uint64_t(300)<<35)|(uint64_t(100)<<6);
    network.connections={{first,{256}},{second,{512}},{first|1,{769}}};
    NativeDomesticSources domestic;
    domestic.orders={{0,UINT32_MAX,7,1,1000,0},{9,UINT32_MAX,7,1,0,1000},{10,UINT32_MAX,7,1,0,1000}};
    domestic.land={{1,0,9,2,first,true},{2,0,10,2,second,true},{3,0,9,2,first|1,true}};
    trade->geometry=std::make_shared<const NativeSplineNetwork>(network);
    trade->seaGeography=std::make_shared<const NativeSeaGeography>();
    trade->domestic=std::make_shared<const NativeDomesticSources>(domestic);input.nativeTrade=trade;
    auto original=BuildNativeDomesticModel(input);
    Check(original && original->allocation.shipments.size()==1,"scarce domestic supply has one final shipment");
    const auto& expected=original->allocation.shipments[0];
    Check(expected.source==0 && expected.destination==9 && expected.quantity==1000 &&
        original->edges.at(expected.route.at(0).id).strips==std::vector<NativeDirectedStrip>{{256,true}},
        "equal-cost domestic allocation has a stable full-state and physical-connection tie order");
    FreightFilter selection;selection.market=7;selection.kind=FreightViewKind::State;selection.state=9;
    FreightEngine cached({});Check(cached.SetSnapshot(input),"permutation fixture enters the production engine");
    auto baseline=cached.Build(selection);
    for(unsigned permutation=1;permutation<8;++permutation){
      auto shuffled=std::make_shared<NativeWorldTradeSnapshot>(*trade);auto sources=domestic;
      if(permutation&1)std::reverse(shuffled->states.begin(),shuffled->states.end());
      if(permutation&2)std::reverse(sources.land.begin(),sources.land.end());
      if(permutation&4)std::reverse(sources.orders.begin(),sources.orders.end());
      shuffled->domestic=std::make_shared<const NativeDomesticSources>(sources);auto changed=input;changed.nativeTrade=shuffled;
      Check(NativeTradeEquivalent(*trade,*shuffled),"domestic enumeration permutations have identical content identity");
      auto model=BuildNativeDomesticModel(changed);
      Check(model && model->allocation.shipments.size()==1,"permuted domestic graph retains one final shipment");
      const auto& actual=model->allocation.shipments[0];
      Check(actual.source==expected.source && actual.destination==expected.destination && actual.market==expected.market &&
          actual.good==expected.good && actual.quantity==expected.quantity && actual.route.size()==expected.route.size() &&
          model->edges.at(actual.route[0].id).strips==original->edges.at(expected.route[0].id).strips,
          "equivalent enumeration cannot change domestic allocation or its selected physical strips");
      FreightEngine fresh({});Check(fresh.SetSnapshot(changed) && cached.SetSnapshot(changed),"permuted domestic source accepted");
      auto cold=fresh.Build(selection);auto warm=cached.Build(selection);
      Check(cold && cold->error.empty() && cold->nativeView && cold->nativeView->scopeQuantity==100000 && cold->ribbons.size()==1 &&
          warm->nativeFacts==baseline->nativeFacts && warm->nativeView==baseline->nativeView &&
          std::equal(cold->ribbons[0]->points.begin(),cold->ribbons[0]->points.end(),
              baseline->ribbons[0]->points.begin(),baseline->ribbons[0]->points.end(),
              [](const auto& a,const auto& b){return a.x==b.x && a.y==b.y && a.z==b.z;}),
          "cold replay, cached state quantity and displayed geometry agree after enumeration changes");
    }
  }
  auto snapshot=Snapshot();std::string error;auto facts=BuildNativeTradeFacts(snapshot,{},&error);
  Check(facts && facts->bindings.size()==4 && facts->shapes.size()==2,"original route shapes cached by native source/destination rather than recomputed per good");
  FreightFilter filter;filter.market=7;
  auto view=BuildNativeTradeView(snapshot,*facts,filter,{},&error);
  Check(view && view->marketQuantity==700012 && view->scopeQuantity==700012 && view->scopeDrawable==700012 &&
      view->selectionQuantity==700012 && view->filteredQuantity==700012,"cross-market native imports and exports counted once, without model production/orders/weights");
  Check(Good(*view,1)==200002 && Good(*view,2)==500010 && Good(*view,0)==0,"full original catalog includes known zero without requiring legacy orders");
  Check(view->segments.size()==2 && view->heatReference==700012,"one contribution per full native physical strip with all-market heat reference");
  for(const auto& segment:view->segments)Check(segment.quantity==700012 && std::abs(segment.netQuantity)==100004,
      "native net direction and total width quantities remain independent");
  auto ribbons=BuildNativeTradeRibbons(*facts,*view);
  Check(ribbons && ribbons->size()==2,"native geometry uses owned current controls without embedded map or model solver");
  for(const auto& ribbon:*ribbons){
    Check(ribbon->points.size()==5 && ribbon->points[0].z==1 && ribbon->points[1].z==1 && ribbon->points[2].z==4,
        "original native controls receive endpoint padding and exactly one effective native coordinate transform");
  }
  auto precise=snapshot;auto preciseSource=std::make_shared<NativeWorldTradeSnapshot>(*snapshot.nativeTrade);
  auto preciseNetwork=*preciseSource->geometry;preciseNetwork.points.at(0x800064).z=.00001f;
  preciseSource->geometry=std::make_shared<const NativeSplineNetwork>(preciseNetwork);precise.nativeTrade=preciseSource;
  auto preciseFacts=BuildNativeTradeFacts(precise);auto preciseView=BuildNativeTradeView(precise,*preciseFacts,filter);
  auto preciseRibbons=BuildNativeTradeRibbons(*preciseFacts,*preciseView);bool exactEndpoint=false;
  for(const auto& ribbon:*preciseRibbons)for(const auto& point:ribbon->points)
    exactEndpoint|=point.x==0 && point.z==.00001f;
  Check(exactEndpoint,"already-native coordinates must not lose small control values through two map-height reflections");
  auto document=BuildLogisticsDocument(snapshot,*view,filter);
  Check(document.nativeTrade && document.allFreight==0 && !document.intermediaryDemand && !document.railKilometres &&
      !document.railMapUnits && FormatLaidTrack(&document)=="--" &&
      FormatFreightWork(&document)=="7.00012" && FormatFreightDemand(&document)=="-- / -- / --",
      "native quantities are separate from model work/Freight demand/unknown rail calibration");
  auto rows=FormatFreightGoods(&document);
  Check(Variable(rows,"ironroad_good_work_grain")=="2" && Variable(rows,"ironroad_good_share_grain")=="28.6%" &&
      Variable(rows,"ironroad_good_work_unused")=="0","native rows compact the display while facts retain original1e-5 values and fixed market denominator");
  auto hovered=filter;hovered.hoverGood=1;
  auto hover=BuildNativeTradeView(snapshot,*facts,hovered);
  Check(hover && hover->selectionQuantity==700012 && hover->filteredQuantity==200002 && hover->marketQuantity==700012 &&
      hover->heatReference==view->heatReference,"hover changes map contribution only, never card/market share or heat denominator");
  for(const auto& segment:hover->segments)Check(segment.quantity==200002 && segment.netQuantity==0,"equal opposing flows retain both known directions");
  auto balanced=BuildNativeTradeRibbons(*facts,*hover);
  Check(balanced && balanced->size()==2,"opposing native flows aggregate once per physical ribbon");
  for(const auto& ribbon:*balanced)Check(ribbon->style.find("BalancedW0")!=std::string::npos,"net-zero original traffic cannot invent a one-way glyph");
  auto goodsMode=filter;goodsMode.colorMode=FreightColorMode::Goods;
  auto unselected=BuildNativeTradeView(snapshot,*facts,goodsMode);
  Check(unselected && unselected->segments.empty() && unselected->filteredQuantity==0 &&
      unselected->selectionQuantity==view->selectionQuantity && unselected->scopeQuantity==view->scopeQuantity,
      "single-good color mode waits for a good without changing cards or quantities");
  goodsMode.hoverGood=1;auto highlighted=BuildNativeTradeView(snapshot,*facts,goodsMode);
  auto highlightRibbons=BuildNativeTradeRibbons(*facts,*highlighted);
  Check(highlighted && highlightRibbons && highlightRibbons->size()==balanced->size() && highlighted->filteredQuantity==hover->filteredQuantity,
      "single-good mode extracts the same final goods contributions");
  for(const auto& ribbon:*highlightRibbons)Check(ribbon->style=="ironroadTrafficLimeBalancedW0",
      "good ID determines stable existing palette and preserves width/net-zero glyph policy");
  auto nativeColor=hovered;nativeColor.colorMode=FreightColorMode::Native;
  auto nativeColored=BuildNativeTradeView(snapshot,*facts,nativeColor);auto nativeRibbons=BuildNativeTradeRibbons(*facts,*nativeColored);
  Check(nativeRibbons && nativeRibbons->size()==balanced->size(),"native appearance retains current exact geometry");
  for(const auto& ribbon:*nativeRibbons)Check(ribbon->style=="ironroadBuildingOutputBalancedW0",
      "native appearance is explicitly the already verified building green, not arbitrary selected tint");
  auto invalidColor=filter;invalidColor.colorMode=FreightColorMode(99);
  Check(!BuildNativeTradeView(snapshot,*facts,invalidColor),"invalid color mode does not silently choose an appearance");
  auto restricted=filter;restricted.restrictGoods=true;restricted.allowedGoods={2};restricted.search="not-an-English-key";
  auto selected=BuildNativeTradeView(snapshot,*facts,restricted);
  Check(selected && selected->selectionQuantity==500010 && selected->marketQuantity==700012 && Good(*selected,1)==200002,
      "original matched row IDs remain authoritative for localized filters");
  restricted.allowedGoods.clear();auto empty=BuildNativeTradeView(snapshot,*facts,restricted);
  Check(empty && empty->selectionQuantity==0 && empty->segments.empty() && empty->scopeQuantity==700012,
      "known empty native filter has zero selected quantity and retains full scope statistics");
  auto other=filter;other.market=8;other.kind=FreightViewKind::State;other.state=200;
  auto state=BuildNativeTradeView(snapshot,*facts,other);
  Check(state && state->marketQuantity==1600023 && state->scopeQuantity==1300016 && state->scopeDrawable==400005 &&
      Good(*state,1)==1100013 && Good(*state,2)==200003,"state counts exact original incoming/outgoing records once and excludes another state's trade");
  auto stateDoc=BuildLogisticsDocument(snapshot,*state,other);
  Check(Variable(FormatStateFreightGoods(&stateDoc,200),"ironroad_state_work_200_grain")=="11" &&
      FormatStateFreightGoods(&stateDoc,300).empty(),"native state variable publication requires its exact full state scope");
  auto incoming=other;incoming.mapDirection=1;
  auto imports=BuildNativeTradeView(snapshot,*facts,incoming);
  Check(imports && imports->filteredQuantity==300004 && imports->scopeQuantity==state->scopeQuantity &&
      imports->selectionQuantity==state->selectionQuantity && Good(*imports,1)==Good(*state,1),
      "state imports map filter retains complete state rows and market denominator");
  for(const auto& segment:imports->segments)Check(segment.direction==1,"imports cannot retain exported ribbons");
  auto outgoing=other;outgoing.mapDirection=-1;
  auto exports=BuildNativeTradeView(snapshot,*facts,outgoing);
  Check(exports && exports->filteredQuantity==1000012 && exports->scopeDrawable==state->scopeDrawable,
      "exports retain known quantities even when original geometry is missing");
  for(const auto& segment:exports->segments)Check(segment.direction==-1,"exports cannot retain imported ribbons");
  auto landOnly=other;landOnly.mapTransport=FreightTransport::Land;
  auto noSea=BuildNativeTradeView(snapshot,*facts,landOnly);
  Check(noSea && noSea->filteredQuantity==0 && noSea->segments.empty() && noSea->scopeQuantity==state->scopeQuantity,
      "original sea trade cannot appear as land or erase known state quantities");
  auto invalidFilter=other;invalidFilter.mapDirection=2;
  Check(!BuildNativeTradeView(snapshot,*facts,invalidFilter),"invalid map direction is rejected");
  invalidFilter=other;invalidFilter.mapTransport=FreightTransport(99);
  Check(!BuildNativeTradeView(snapshot,*facts,invalidFilter),"invalid map transport is rejected");
  auto zero=filter;zero.kind=FreightViewKind::State;zero.state=400;
  auto zeroView=BuildNativeTradeView(snapshot,*facts,zero);
  Check(zeroView && zeroView->scopeQuantity==0 && zeroView->segments.empty(),"known zero state exists without legacy order rows or a current trade center");
  auto roster=CopyNativeStateRoster(std::make_shared<const EconomySnapshot>(snapshot));
  Check(roster.markets.size()==4 && roster.markets.at(400)==7,"native state roster comes from verified original states, not legacy orders");
  auto bad=filter;bad.market=999;Check(!BuildNativeTradeView(snapshot,*facts,bad),"unknown market remains unavailable instead of plausible zero");
  bad=other;bad.state=100;Check(!BuildNativeTradeView(snapshot,*facts,bad),"state from another market rejected");
  bad=filter;bad.restrictGoods=true;bad.allowedGoods={999};Check(!BuildNativeTradeView(snapshot,*facts,bad),"unknown native matched ID rejected");
  bad=filter;bad.hoverGood=0x100000001ll;Check(!BuildNativeTradeView(snapshot,*facts,bad),"high hover bits cannot impersonate known native good");
  Check(!BuildNativeTradeFacts(snapshot,[]{return true;}) && !BuildNativeTradeView(snapshot,*facts,filter,[]{return true;}) &&
      !BuildNativeTradeRibbons(*facts,*view,1,0,[]{return true;}),"cancellation withdraws every native worker stage");
  auto stale=snapshot;++stale.world;Check(!BuildNativeTradeView(stale,*facts,filter),"old native facts cannot be relabelled as a new world");
  stale=snapshot;++stale.revision;Check(!BuildNativeTradeView(stale,*facts,filter),"old native facts cannot be relabelled as a newer revision");
  auto staleView=*view;++staleView.world;Check(!BuildNativeTradeRibbons(*facts,staleView),"new view identity cannot authorize old native geometry");
  auto missing=snapshot;auto data=std::make_shared<NativeWorldTradeSnapshot>(*snapshot.nativeTrade);
  auto sea=*data->seaGeography;sea.stateHubs.at(100)=false;data->seaGeography=std::make_shared<const NativeSeaGeography>(sea);missing.nativeTrade=data;
  auto incomplete=BuildNativeTradeFacts(missing);auto without=BuildNativeTradeView(missing,*incomplete,filter);
  Check(incomplete && without && without->scopeQuantity==700012 && without->scopeDrawable==0 && without->segments.empty(),
      "missing original geometry preserves known quantity and cannot fabricate transported route or model fallback");
  auto overflow=snapshot;data=std::make_shared<NativeWorldTradeSnapshot>(*snapshot.nativeTrade);
  data->statePairs[0].goods[0].valueFixed=INT64_MAX;data->groupPairs[0].goods[0].valueFixed=INT64_MAX;overflow.nativeTrade=data;
  auto large=BuildNativeTradeFacts(overflow);Check(large && !BuildNativeTradeView(overflow,*large,filter),"scope integer overflow cannot wrap native totals into zero");
  FreightEngine engine({});Check(engine.SetSnapshot(snapshot),"native engine accepts copied source without embedded graph");
  auto frame=engine.Build(filter);
  Check(frame && frame->error.empty() && frame->nativeFacts && frame->nativeView && !frame->allocation && !frame->view &&
      frame->ribbons.size()==2,"formal native engine branch never constructs legacy allocations or model views");
  auto hoverFrame=engine.Build(hovered);auto cached=engine.Build(filter);
  Check(hoverFrame->nativeFacts==frame->nativeFacts && cached->nativeView==frame->nativeView && cached->viewReused &&
      engine.Stats().allocations==1,"native facts and view caches remain warm across goods hover/reopen");
  auto highlightedFrame=engine.Build(goodsMode);auto nativeColorFrame=engine.Build(nativeColor);
  Check(highlightedFrame->nativeView!=hoverFrame->nativeView && nativeColorFrame->nativeView!=highlightedFrame->nativeView &&
      highlightedFrame->nativeFacts==frame->nativeFacts && engine.Build(goodsMode)->nativeView==highlightedFrame->nativeView &&
      engine.Stats().allocations==1,"color modes use separate view/style caches without rebuilding allocation or current facts");
  auto allState=engine.Build(other),importState=engine.Build(incoming),exportState=engine.Build(outgoing),landState=engine.Build(landOnly);
  Check(allState->nativeView!=importState->nativeView && importState->nativeView!=exportState->nativeView &&
      landState->ribbons.empty() && engine.Build(incoming)->nativeView==importState->nativeView &&
      engine.Stats().allocations==1,"map direction and transport are distinct cached views of the same immutable native facts");
  auto legacyChanged=snapshot;legacyChanged.orders={{999,123,456,1,999999,0}};legacyChanged.builtRailEdges={123};
  Check(engine.SetSnapshot(legacyChanged),"unrelated legacy diagnostic fields accepted");
  auto stillNative=engine.Build(filter);
  Check(stillNative->nativeFacts==frame->nativeFacts && stillNative->nativeView==frame->nativeView,
      "legacy model orders/rail policy cannot rebuild unchanged original trade facts or view");
  LogisticsSession session({});session.SetSnapshot(std::make_shared<const EconomySnapshot>(snapshot));
  LogisticsSelection selection;selection.market=7;selection.explicitMarket=true;
  session.SetSelection(kOwnerNativePanel,kOwnerNativePanel,selection);
  auto nativeDoc=Await(session);auto current=session.Frame();auto status=session.Status();
  Check(nativeDoc && nativeDoc->nativeTrade && FormatFreightWork(nativeDoc.get())=="7.00012" &&
      current && current->nativeFacts && session.FrameIsCurrent(current,status.applied),"owned native worker reply reaches current formal document and render frame");
  ++legacyChanged.revision;
  Check(session.HasEquivalentSnapshot(legacyChanged) && session.FrameIsCurrent(current,status.applied),
      "periodic legacy-order changes cannot blank an unchanged original trade display");
  selection.hoverGood=1;session.SetSelection(kOwnerHover,kOwnerHover,selection);
  Check(session.StatisticsAreCurrent(current) && !session.FrameIsCurrent(current,status.applied),"pending native hover preserves valid statistics while retiring old map frame");
  auto hoverDoc=Await(session);Check(hoverDoc && FormatFreightWork(hoverDoc.get())=="7.00012" &&
      FormatFreightGoods(hoverDoc.get())==FormatFreightGoods(nativeDoc.get()),"settled native hover keeps card/rows unchanged");
  session.Close(kOwnerHover);Check(Await(session)!=nullptr,"native base owner restores after hover closes");
  session.CloseAll();Check(!session.Frame() && !session.FrameIsCurrent(current,status.applied),"native close immediately withdraws submitted/pending frame");
  {
    LogisticsSession scoped({});auto copied=std::make_shared<const EconomySnapshot>(snapshot);
    scoped.SetSnapshot(copied);NativeStateOwner owner;auto stateRoster=CopyNativeStateRoster(copied);
    NativeStatePanelState panel;panel.available=panel.ingame=panel.stateOpen=true;panel.state=100;panel.tab="local_goods";
    owner.Update(scoped,panel,stateRoster,true);auto doc=Await(scoped);auto full=scoped.Frame();auto applied=scoped.Status().applied;
    const auto context=owner.Context();const auto keys=owner.FilterKeys();
    Check(doc && keys.size()==4 && context!="ironroad-state-inactive","state controls receive an owned current scope");
    GuiVariableProbe vars;vars.ok=true;vars.entries={{0,keys[0],context+":grain"},{0,keys[1],context+":imports"},{0,keys[2],context+":sea"}};
    Check(owner.UpdateFilters(scoped,vars,{{"grain",1},{"iron",2}}) && scoped.StatisticsAreCurrent(full) &&
        !scoped.FrameIsCurrent(full,applied) && owner.CanPublish(scoped,*doc,full,applied),
        "pending state map filters retire only map frame while complete rows stay publishable");
    auto selectedDoc=Await(scoped);auto selectedFrame=scoped.Frame();
    Check(selectedDoc && selectedFrame->filter.hoverGood==1 && selectedFrame->filter.mapDirection==1 &&
        selectedFrame->filter.mapTransport==FreightTransport::Sea && selectedFrame->nativeView->filteredQuantity==100001 &&
        FormatStateFreightGoods(doc.get(),100)==FormatStateFreightGoods(selectedDoc.get(),100) &&
        selectedFrame->nativeFacts==full->nativeFacts,"goods/direction/transport combine without reallocating or changing state row quantities");
    vars.entries.push_back({0,keys[3],context+":native"});
    Check(owner.UpdateFilters(scoped,vars,{{"grain",1}}) && scoped.StatisticsAreCurrent(selectedFrame),
        "pending state color change preserves scope statistics");
    auto coloredDoc=Await(scoped);
    Check(coloredDoc && scoped.Frame()->filter.colorMode==FreightColorMode::Native &&
        FormatStateFreightGoods(coloredDoc.get(),100)==FormatStateFreightGoods(doc.get(),100),
        "state color selection reaches worker and preserves complete goods rows");
    auto generation=scoped.Status().generation;
    Check(!owner.UpdateFilters(scoped,vars,{{"grain",1}}) && scoped.Status().generation==generation,
        "unchanged state controls do not replace settled worker requests");
    auto invalid=vars;invalid.entries[0].value=context+":unknown-mod-good";
    Check(!owner.UpdateFilters(scoped,invalid,{{"grain",1}}),"unknown goods key cannot impersonate first catalog entry");
    invalid=vars;invalid.entries[1].value=context+":Imports";
    Check(!owner.UpdateFilters(scoped,invalid,{{"grain",1}}),"malformed direction cannot silently choose another direction");
    invalid=vars;invalid.entries.push_back(invalid.entries[1]);
    Check(!owner.UpdateFilters(scoped,invalid,{{"grain",1}}),"ambiguous duplicate state variables are refused");
    invalid=vars;invalid.ok=false;
    Check(!owner.UpdateFilters(scoped,invalid,{{"grain",1}}),"unreadable control probe cannot submit a new selection");
    panel.state=400;owner.Update(scoped,panel,stateRoster,true);
    Check(owner.Context()!=context && !owner.UpdateFilters(scoped,vars,{{"grain",1}}) &&
        !owner.CanPublish(scoped,*doc,full,applied),"old state controls and queued rows cannot authorize a new state");
    auto switched=Await(scoped);Check(switched && scoped.Frame()->filter.hoverGood==-1 &&
        scoped.Frame()->filter.mapDirection==0 && scoped.Frame()->filter.mapTransport==FreightTransport::All,
        "switching states resets all map filters");
    const auto beforeClose=owner.Context();panel.tab="default";owner.Update(scoped,panel,stateRoster,true);
    Check(owner.FilterKeys().empty() && !scoped.Frame(),"closing state tab withdraws controls and map");
    panel.tab="local_goods";owner.Update(scoped,panel,stateRoster,true);
    Check(owner.Context()!=beforeClose && Await(scoped)!=nullptr,"reopening identical state has a fresh control generation");
  }
  {
    LogisticsSession scoped({});scoped.SetSnapshot(std::make_shared<const EconomySnapshot>(snapshot));NativeMarketOwner owner;
    NativeMarketPanelState panel;panel.available=panel.ingame=panel.marketOpen=true;panel.market=7;
    panel.tab="ironroad_logistics";panel.visibleGoods=std::vector<uint32_t>{1,2};owner.Update(scoped,panel,{7},true);
    auto base=Await(scoped);const auto context=owner.Context();
    GuiVariableProbe vars;vars.ok=true;vars.entries={{0,"ironroad_market_color_v1",context+":goods"}};
    Check(base && owner.UpdateColor(scoped,vars),"current native market color control accepted");
    auto waiting=Await(scoped);Check(waiting && scoped.Frame()->ribbons.empty() &&
        FormatFreightGoods(waiting.get())==FormatFreightGoods(base.get()),"market single-good mode waits while retaining complete card and rows");
    vars.entries.push_back({0,"ironroad_market_hover_grain",context});
    Check(owner.UpdateHover(scoped,vars,{{"grain",1}}),"single-good market hover accepted with current context");
    auto highlight=Await(scoped);auto prior=scoped.Frame();
    Check(highlight && prior->filter.colorMode==FreightColorMode::Goods && prior->ribbons.size()==2,
        "market hover inherits selected color mode");
    vars.entries[0].value=context+":native";
    Check(owner.UpdateColor(scoped,vars) && scoped.StatisticsAreCurrent(prior),"changing color updates both market base and active hover owner");
    auto native=Await(scoped);Check(native && scoped.Frame()->filter.colorMode==FreightColorMode::Native &&
        FormatFreightGoods(native.get())==FormatFreightGoods(base.get()),"active hover cannot keep the previous color after a switch");
    vars.entries.pop_back();owner.UpdateHover(scoped,vars,{{"grain",1}});auto restored=Await(scoped);
    Check(restored && scoped.Frame()->filter.colorMode==FreightColorMode::Native && scoped.Frame()->filter.hoverGood==-1,
        "leaving hover restores base filters with current color");
    auto invalid=vars;invalid.entries[0].value=context+":unknown";Check(!owner.UpdateColor(scoped,invalid),"unknown market color cannot choose first mode");
    panel.marketOpen=false;owner.Update(scoped,panel,{7},true);panel.marketOpen=true;owner.Update(scoped,panel,{7},true);
    Check(!owner.UpdateColor(scoped,vars) && owner.Context()!=context,"old market color context cannot cross reopening");
    auto reopened=Await(scoped);Check(reopened && scoped.Frame()->filter.colorMode==FreightColorMode::Business,
        "market reopening resets the business palette");
  }
  {
    auto domesticSnapshot=Snapshot();auto source=std::make_shared<NativeWorldTradeSnapshot>(*domesticSnapshot.nativeTrade);
    auto originalNetwork=*source->geometry;
    constexpr uint64_t landKey=(uint64_t(901)<<35)|(uint64_t(900)<<6),landStrip=0x300000000;
    originalNetwork.points.emplace(900,NativeSplinePoint{0,2});originalNetwork.points.emplace(901,NativeSplinePoint{20,2});
    originalNetwork.strips.emplace(landStrip,std::vector<uint32_t>{900,901});originalNetwork.connections.emplace(landKey,std::vector<uint64_t>{landStrip});
    auto inputs=std::make_shared<NativeDomesticSources>();
    inputs->orders={{100,UINT32_MAX,7,1,1000000,0},{400,UINT32_MAX,7,1,0,500000}};
    inputs->land={{77,100,400,2,landKey,true}};
    source->domestic=inputs;source->geometry=std::make_shared<const NativeSplineNetwork>(originalNetwork);domesticSnapshot.nativeTrade=source;
    auto domesticFacts=BuildNativeTradeFacts(domesticSnapshot,{},&error);
    if(!domesticFacts)std::printf("domestic error: %s\n",error.c_str());
    auto domesticView=domesticFacts?BuildNativeTradeView(domesticSnapshot,*domesticFacts,filter):std::nullopt;
    Check(domesticFacts && domesticFacts->domestic && domesticView && domesticView->domesticMarketQuantity==50000000 &&
        domesticView->marketQuantity==50700012 && domesticView->domesticAllocated==500000 && domesticView->domesticUnmet==0,
        "domestic logistics allocates known demand on current land links while preserving independent original trade");
    Check(domesticFacts->domestic->allocation.shipments.size()==1 &&
        domesticFacts->domestic->allocation.shipments[0].source==100 && domesticFacts->domestic->allocation.shipments[0].destination==400 &&
        domesticFacts->domestic->allocation.shipments[0].quantity==500000,"domestic trace retains source, destination, good and final milli-order allocation");
    auto domesticRibbons=BuildNativeTradeRibbons(*domesticFacts,*domesticView);
    Check(domesticRibbons && domesticRibbons->size()==3,"current land geometry is drawn alongside original sea trade");
    auto domesticDocument=BuildLogisticsDocument(domesticSnapshot,*domesticView,filter);
    Check(Variable(FormatFreightGoods(&domesticDocument),"ironroad_good_demand_grain")=="500.00 / 500.00 / 0.00" &&
        Variable(FormatFreightGoods(&domesticDocument),"ironroad_good_demand_unused")=="0.00 / 0.00 / 0.00",
        "native market row publishes per-good demand and explicit zero through the existing variable writer");
    Check(domesticDocument.nativeTrade->domesticScopeQuantity==50000000 &&
        domesticDocument.nativeTrade->scopeQuantity-domesticDocument.nativeTrade->domesticScopeQuantity==700012 &&
        FormatFreightDemand(&domesticDocument)=="500.00 / 500.00 / 0.00",
        "formal document separates original quantity, domestic model quantity and Freight target/fulfilled/unmet");
    const auto grainRow=std::find_if(domesticDocument.goods.begin(),domesticDocument.goods.end(),
        [](const LogisticsGood& row){return row.id==1;});
    Check(grainRow!=domesticDocument.goods.end() && grainRow->intermediaryDemand &&
        grainRow->intermediaryDemand->target==domesticDocument.intermediaryDemand->target &&
        grainRow->intermediaryDemand->fulfilled==domesticDocument.intermediaryDemand->fulfilled &&
        grainRow->intermediaryDemand->unmet==domesticDocument.intermediaryDemand->unmet,
        "native goods rows carry the per-good Freight demand contribution the ledger totals sum");
    Check(std::any_of(domesticDocument.goods.begin(),domesticDocument.goods.end(),
        [](const LogisticsGood& row){return row.id!=1 && row.intermediaryDemand &&
            row.intermediaryDemand->target==0 && row.intermediaryDemand->fulfilled==0 &&
            row.intermediaryDemand->unmet==0;}),
        "catalog goods without domestic balances keep an explicit zero contribution");
    auto selection=filter;selection.hoverGood=2;
    auto noGrain=BuildNativeTradeView(domesticSnapshot,*domesticFacts,selection);
    Check(noGrain && noGrain->segments.size()==2 && noGrain->marketQuantity==domesticView->marketQuantity &&
        noGrain->selectionQuantity==domesticView->selectionQuantity && noGrain->domesticAllocated==500000,
        "hover extracts domestic goods without changing allocation, card, demand or share denominator");
    auto stateFilter=filter;stateFilter.kind=FreightViewKind::State;stateFilter.state=400;
    auto domesticState=BuildNativeTradeView(domesticSnapshot,*domesticFacts,stateFilter);
    Check(domesticState && domesticState->scopeQuantity==50000000 && domesticState->domesticTarget==500000 &&
        domesticState->segments.size()==1 && domesticState->segments[0].direction==1,"domestic state counts its final imports once with incoming direction");
    auto stateDocument=BuildLogisticsDocument(domesticSnapshot,*domesticState,stateFilter);
    Check(Variable(FormatStateFreightGoods(&stateDocument,400),"ironroad_state_demand_400_grain")=="500.00 / 500.00 / 0.00" &&
        FormatStateFreightGoods(&stateDocument,100).empty(),
        "native state demand variables require the current exact state scope");
    const auto stateGrain=std::find_if(stateDocument.goods.begin(),stateDocument.goods.end(),
        [](const LogisticsGood& row){return row.id==1;});
    Check(stateGrain!=stateDocument.goods.end() && stateGrain->intermediaryDemand &&
        stateGrain->intermediaryDemand->target==stateDocument.intermediaryDemand->target &&
        stateGrain->intermediaryDemand->fulfilled==stateDocument.intermediaryDemand->fulfilled &&
        stateGrain->intermediaryDemand->unmet==stateDocument.intermediaryDemand->unmet,
        "per-good contribution follows the same state scope as the ledger totals");
    auto disconnected=std::make_shared<NativeDomesticSources>(*inputs);disconnected->land.clear();source->domestic=disconnected;
    {
      auto multiSnapshot=domesticSnapshot;
      auto multiSource=std::make_shared<NativeWorldTradeSnapshot>(*source);
      auto multiInputs=std::make_shared<NativeDomesticSources>(*inputs);
      multiInputs->orders.insert(multiInputs->orders.end(),{{100,UINT32_MAX,7,2,100000,0},
          {400,UINT32_MAX,7,2,0,250000},{200,UINT32_MAX,8,2,0,900000}});
      multiSource->statePairs.clear();multiSource->groupPairs.clear();multiSource->domestic=multiInputs;
      multiSnapshot.nativeTrade=multiSource;
      auto facts=BuildNativeTradeFacts(multiSnapshot);
      auto view=facts?BuildNativeTradeView(multiSnapshot,*facts,filter):std::nullopt;
      Check(view.has_value(),"two-good native domestic fixture is valid");
      auto doc=BuildLogisticsDocument(multiSnapshot,*view,filter);
      const auto rows=FormatFreightGoods(&doc);
      Check(FormatFreightDemand(&doc)=="750.00 / 600.00 / 150.00" &&
          Variable(rows,"ironroad_good_demand_grain")=="500.00 / 500.00 / 0.00" &&
          Variable(rows,"ironroad_good_demand_iron")=="250.00 / 100.00 / 150.00",
          "two goods sum to the market ledger while insufficient supply retains unmet demand");
      auto selected=filter;selected.search="grain";selected.hoverGood=2;
      auto filtered=BuildNativeTradeView(multiSnapshot,*facts,selected);
      auto filteredDoc=BuildLogisticsDocument(multiSnapshot,*filtered,selected);
      Check(FormatFreightGoods(&filteredDoc)==rows && FormatFreightDemand(&filteredDoc)==FormatFreightDemand(&doc),
          "search and hover never change per-good demand or its full-market total");
      Check(FormatFreightDemandLedger(&doc)=="total=750.00/600.00/150.00 grain:500.00/500.00/0.00 iron:250.00/100.00/150.00",
          "base-scope ledger payload lists the total and every nonzero per-good demand");
      auto scoped=filter;scoped.kind=FreightViewKind::State;scoped.state=100;
      auto stateView=BuildNativeTradeView(multiSnapshot,*facts,scoped);
      auto stateDoc=BuildLogisticsDocument(multiSnapshot,*stateView,scoped);
      Check(FormatFreightDemand(&stateDoc)=="0.00 / 0.00 / 0.00" &&
          Variable(FormatStateFreightGoods(&stateDoc,100),"ironroad_state_demand_100_iron")=="0.00 / 0.00 / 0.00",
          "exporter demand is not inferred from its shipped quantity");
      scoped.state=400;stateView=BuildNativeTradeView(multiSnapshot,*facts,scoped);
      stateDoc=BuildLogisticsDocument(multiSnapshot,*stateView,scoped);
      Check(FormatFreightDemand(&stateDoc)==FormatFreightDemand(&doc) &&
          Variable(FormatStateFreightGoods(&stateDoc,400),"ironroad_state_demand_400_iron")=="250.00 / 100.00 / 150.00",
          "switching states publishes the current importing state's full demand contribution");
      scoped.kind=FreightViewKind::Market;scoped.market=8;
      stateView=BuildNativeTradeView(multiSnapshot,*facts,scoped);stateDoc=BuildLogisticsDocument(multiSnapshot,*stateView,scoped);
      Check(FormatFreightDemand(&stateDoc)=="900.00 / 0.00 / 900.00" &&
          Variable(FormatFreightGoods(&stateDoc),"ironroad_good_demand_grain")=="0.00 / 0.00 / 0.00",
          "another market cannot borrow the first market's goods or fulfillment");
      multiInputs->land.clear();facts=BuildNativeTradeFacts(multiSnapshot);view=BuildNativeTradeView(multiSnapshot,*facts,filter);
      doc=BuildLogisticsDocument(multiSnapshot,*view,filter);
      Check(FormatFreightDemand(&doc)=="750.00 / 0.00 / 750.00" &&
          Variable(FormatFreightGoods(&doc),"ironroad_good_demand_iron")=="250.00 / 0.00 / 250.00",
          "disconnected goods retain their original targets as unmet instead of disappearing");
    }
    auto disconnectedFacts=BuildNativeTradeFacts(domesticSnapshot);auto disconnectedView=BuildNativeTradeView(domesticSnapshot,*disconnectedFacts,filter);
    Check(disconnectedView && disconnectedView->domesticMarketQuantity==0 && disconnectedView->domesticTarget==500000 &&
        disconnectedView->domesticUnmet==500000 && disconnectedView->marketQuantity==700012,
        "disconnected domestic network retains unmet demand with no invented movement, width or placeholder connection");
    auto seaNetwork=originalNetwork;seaNetwork.points.emplace(0x8001f4,NativeSplinePoint{20,1});
    constexpr uint64_t portStrip=0x400000003;
    seaNetwork.strips.emplace(portStrip,std::vector<uint32_t>{0x8001f4,72,0x8493e0});
    seaNetwork.connections.emplace(NativePortSplineKeys(3000,5)[0],std::vector<uint64_t>{portStrip});
    source->geometry=std::make_shared<const NativeSplineNetwork>(seaNetwork);
    auto sea=*source->seaGeography;sea.stateHubs.at(400)=true;source->seaGeography=std::make_shared<const NativeSeaGeography>(sea);
    auto ports=std::make_shared<NativeDomesticSources>(*disconnected);NativeShippingLane lane;lane.fromState=100;lane.toState=400;lane.provinces={{10,10}};
    ports->shipping.lanes.push_back(lane);source->domestic=ports;
    auto portFacts=BuildNativeTradeFacts(domesticSnapshot,{},&error);
    Check(portFacts && portFacts->domestic->seaConnections==1 && portFacts->domestic->allocation.shipments.size()==1,
        "domestic sea quantity is allocated on original port-lane geometry without inventing a sea path");
    Check(portFacts->domestic->allocation.shipments[0].quantity==500000 && portFacts->domestic->allocation.shipments[0].distance==0,
        "valid zero original within-region sea distance never erases positive final allocated quantity");
    auto parallelPorts=std::make_shared<NativeDomesticSources>(*ports);auto longerLane=lane;longerLane.id=4;longerLane.travelDistanceFixed=100000;
    parallelPorts->shipping.lanes.push_back(longerLane);source->domestic=parallelPorts;
    auto orderedPorts=BuildNativeDomesticModel(domesticSnapshot);
    std::reverse(parallelPorts->shipping.lanes.begin(),parallelPorts->shipping.lanes.end());
    auto reversedPorts=BuildNativeDomesticModel(domesticSnapshot);
    Check(orderedPorts && reversedPorts && orderedPorts->allocation.shipments.size()==1 && reversedPorts->allocation.shipments.size()==1 &&
        orderedPorts->allocation.shipments[0].quantity==reversedPorts->allocation.shipments[0].quantity &&
        orderedPorts->allocation.shipments[0].distance==reversedPorts->allocation.shipments[0].distance &&
        orderedPorts->allocation.shipments[0].route[0].id==reversedPorts->allocation.shipments[0].route[0].id &&
        orderedPorts->edges[0].strips==reversedPorts->edges[0].strips,
        "original port-lane enumeration preserves modeled quantity, selected edge identity and physical geometry");
    source->domestic=ports;
    auto portView=BuildNativeTradeView(domesticSnapshot,*portFacts,filter);auto portRibbons=BuildNativeTradeRibbons(*portFacts,*portView);
    Check(portView && portView->domesticMarketQuantity==50000000 && portRibbons && portRibbons->size()==3,
        "domestic sea contributions and international trade share exact original physical strips");
    {
      // The native lane can be regenerated with another physical port while
      // local orders and the market remain unchanged (initial-load retarget).
      auto old=std::make_shared<NativeWorldTradeSnapshot>(*source);
      old->states.push_back({600,UINT32_MAX,7});old->centers.emplace(600,UINT32_MAX);
      auto network=seaNetwork;constexpr uint64_t newPort=0x500000003;
      network.points.emplace(0x800258,NativeSplinePoint{25,1});
      network.strips.emplace(newPort,std::vector<uint32_t>{0x800258,72,0x8493e0});
      network.connections.emplace(NativePortSplineKeys(3000,6)[0],std::vector<uint64_t>{newPort});
      constexpr uint64_t newAccess=(uint64_t(0x800258)<<35)|(uint64_t(900)<<6),accessStrip=0x600000000;
      network.strips.emplace(accessStrip,std::vector<uint32_t>{900,0x800258});
      network.connections.emplace(newAccess,std::vector<uint64_t>{accessStrip});
      old->geometry=std::make_shared<const NativeSplineNetwork>(network);
      auto geography=sea;geography.states.emplace(600,NativeSeaRegion{6,6});geography.stateHubs.emplace(600,true);
      old->seaGeography=std::make_shared<const NativeSeaGeography>(geography);
      auto initial=std::make_shared<NativeDomesticSources>(*ports);
      initial->land={{88,600,400,2,landKey,true}};initial->localLand={{89,600,600,2,newAccess,true}};old->domestic=initial;
      auto before=domesticSnapshot;before.nativeTrade=old;
      FreightEngine cache({});Check(cache.SetSnapshot(before),"initial port snapshot accepted");
      auto oldFrame=cache.Build(filter);Check(oldFrame && oldFrame->error.empty(),"initial port frame built");
      Check(oldFrame->nativeFacts->domestic->edges[1].complete &&
          oldFrame->nativeFacts->domestic->edges[1].strips.back().id==portStrip &&
          std::any_of(oldFrame->nativeView->segments.begin(),oldFrame->nativeView->segments.end(),
              [&](const auto& segment){return segment.strip==portStrip;}),
          "initial frame actually contains the old physical port before regeneration");
      auto changed=std::make_shared<NativeWorldTradeSnapshot>(*old);
      auto regenerated=std::make_shared<NativeDomesticSources>(*initial);
      regenerated->shipping.lanes[0].id=0x1000000;
      regenerated->shipping.lanes[0].toState=600;changed->domestic=regenerated;
      auto after=before;after.nativeTrade=changed;
      Check(!NativeTradeEquivalent(*old,*changed) && cache.SetSnapshot(after),"native lane generation and port change invalidate unchanged-revision content");
      auto fresh=cache.Build(filter);
      Check(fresh && fresh->error.empty() && fresh->nativeFacts!=oldFrame->nativeFacts &&
          fresh->nativeView->domesticMarketQuantity==oldFrame->nativeView->domesticMarketQuantity,
          "regenerated port rebuilds facts while preserving the same final shipment quantity");
      const auto& edge=fresh->nativeFacts->domestic->edges[1];
      Check(edge.complete && edge.strips.back().id==newPort &&
          std::none_of(fresh->nativeView->segments.begin(),fresh->nativeView->segments.end(),
              [&](const auto& segment){return segment.strip==portStrip;}),
          "retargeted native lane ends at its new physical port and removes the old port contribution");
      LogisticsSession session({});session.SetSnapshot(std::make_shared<const EconomySnapshot>(before));
      LogisticsSelection chosen;chosen.market=7;chosen.explicitMarket=true;
      session.SetSelection(kOwnerNativePanel,kOwnerNativePanel,chosen);
      Check(bool(Await(session)),"initial port document published");
      auto prior=session.Frame();auto applied=session.Status().applied;
      Check(!session.HasEquivalentSnapshot(after),"same-orders new native port cannot disappear behind session equivalence");
      session.SetSnapshot(std::make_shared<const EconomySnapshot>(after));
      Check(!session.FrameIsCurrent(prior,applied),"old port frame retires before refreshed publication");
      Check(bool(Await(session)) && session.Frame()->nativeFacts->domestic->edges[1].strips.back().id==newPort,
          "formal worker publishes the regenerated port instead of reviving the initial endpoint");
    }
    {
      auto mixed=std::make_shared<NativeWorldTradeSnapshot>(*source);mixed->states.push_back({600,UINT32_MAX,7});
      mixed->centers.emplace(600,UINT32_MAX);
      auto inputs=std::make_shared<NativeDomesticSources>(*ports);
      inputs->orders={{100,UINT32_MAX,7,1,1000000,0},{600,UINT32_MAX,7,1,0,500000}};
      inputs->land={{88,400,600,2,landKey,true}};mixed->domestic=inputs;
      auto mixedSnapshot=domesticSnapshot;mixedSnapshot.nativeTrade=mixed;
      auto blockedMixed=BuildNativeTradeFacts(mixedSnapshot,{},&error);
      Check(blockedMixed && blockedMixed->domestic->allocation.shipments.empty() &&
          blockedMixed->domestic->allocation.balances[1].allocatedImport==0,
          "mixed transport cannot use an absent physical handoff as allocated movement");
      auto connectedNetwork=seaNetwork;
      constexpr uint64_t localAccess=(uint64_t(0x8001f4)<<35)|(uint64_t(900)<<6),accessStrip=0x600000000;
      connectedNetwork.strips.emplace(accessStrip,std::vector<uint32_t>{900,0x8001f4});
      connectedNetwork.connections.emplace(localAccess,std::vector<uint64_t>{accessStrip});
      mixed->geometry=std::make_shared<const NativeSplineNetwork>(connectedNetwork);
      inputs->localLand={{89,400,400,2,localAccess,true}};
      auto mixedFacts=BuildNativeTradeFacts(mixedSnapshot,{},&error);
      Check(mixedFacts && mixedFacts->domestic->allocation.shipments.size()==1 &&
          mixedFacts->domestic->allocation.shipments[0].route.size()==3 &&
          mixedFacts->domestic->edges[mixedFacts->domestic->allocation.shipments[0].route[1].id].complete,
          "mixed transport includes its actual local handoff before allocation");
      auto scope=filter;scope.kind=FreightViewKind::State;scope.state=600;
      auto whole=BuildNativeTradeView(mixedSnapshot,*mixedFacts,scope);
      scope.mapTransport=FreightTransport::Land;auto land=BuildNativeTradeView(mixedSnapshot,*mixedFacts,scope);
      scope.mapTransport=FreightTransport::Sea;auto sea=BuildNativeTradeView(mixedSnapshot,*mixedFacts,scope);
      Check(whole && land && sea && whole->segments.size()==4 && land->segments.size()==2 && sea->segments.size()==2 &&
          land->segments[0].strip==landStrip && land->filteredQuantity==50000000 && sea->filteredQuantity==50000000 &&
          land->scopeQuantity==whole->scopeQuantity && sea->domesticAllocated==whole->domesticAllocated &&
          land->heatReference==whole->heatReference,"mixed route mode filters paint only selected connection segments, count quantity once, preserve allocation and heat");
      scope.mapDirection=-1;auto none=BuildNativeTradeView(mixedSnapshot,*mixedFacts,scope);
      Check(none && none->segments.empty() && none->filteredQuantity==0 && none->scopeQuantity==50000000,
          "direction and transport intersection can be empty without erasing known state quantities");
    }
    auto missingPort=sea;missingPort.stateHubs.at(400)=false;source->seaGeography=std::make_shared<const NativeSeaGeography>(missingPort);
    auto missingPortFacts=BuildNativeTradeFacts(domesticSnapshot);auto missingPortView=BuildNativeTradeView(domesticSnapshot,*missingPortFacts,filter);
    Check(missingPortFacts->domestic->seaConnections==1 && missingPortFacts->domestic->partialSea==1 &&
        missingPortView->domesticMarketQuantity==50000000 && missingPortView->domesticUnmet==0 && missingPortView->scopeDrawable==700012 &&
        missingPortView->scopePartial==50000000 && missingPortView->scopeMissing==0,
        "missing visual port retains original connectivity and modeled quantity, while fully drawable quantity stays separate");
    const auto& partial=missingPortFacts->domestic->edges.at(0);
    Check(!partial.complete && partial.strips==std::vector<NativeDirectedStrip>{{0x100000003,true}},
        "partial port lane draws only the exact witnessed source-to-sea strip, never a fabricated destination bridge");
    auto noPorts=missingPort;noPorts.stateHubs.at(100)=false;source->seaGeography=std::make_shared<const NativeSeaGeography>(noPorts);
    auto invisibleFacts=BuildNativeTradeFacts(domesticSnapshot);auto invisibleView=BuildNativeTradeView(domesticSnapshot,*invisibleFacts,filter);
    Check(invisibleFacts->domestic->unavailableSea==1 && invisibleFacts->domestic->edges[0].strips.empty() &&
        invisibleView->domesticMarketQuantity==50000000 && invisibleView->scopeDrawable==0 && invisibleView->segments.empty() &&
        invisibleView->scopePartial==0 && invisibleView->scopeMissing==50700012,
        "known original connection can allocate without drawable endpoints, without guessing map direction or geometry");
    auto noPath=std::make_shared<NativeDomesticSources>(*ports);noPath->shipping.lanes[0].provinces.clear();source->domestic=noPath;
    auto noPathFacts=BuildNativeTradeFacts(domesticSnapshot);auto noPathView=BuildNativeTradeView(domesticSnapshot,*noPathFacts,filter);
    Check(noPathFacts->domestic->seaConnections==0 && noPathView->domesticMarketQuantity==0 && noPathView->domesticUnmet==500000,
        "known empty original path grants no domestic connectivity and retains genuine unmet demand");
    source->domestic=ports;
    auto distanceChange=std::make_shared<NativeDomesticSources>(*ports);distanceChange->shipping.lanes[0].travelDistanceFixed=-1;source->domestic=distanceChange;
    Check(!BuildNativeTradeFacts(domesticSnapshot),"negative original shipping distance is not a model fallback cost");
    source->domestic=ports;
    source->seaGeography=std::make_shared<const NativeSeaGeography>(sea);
    source->domestic=inputs;
    auto reduced=std::make_shared<NativeWorldTradeSnapshot>(*source);
    auto sparse=std::make_shared<NativeDomesticSources>(*inputs);
    sparse->orders={{100,UINT32_MAX,7,1,100000,0},{400,UINT32_MAX,7,1,0,100000}};reduced->domestic=sparse;
    reduced->statePairs={{100,200,{{1,4000000}}}};reduced->groupPairs=reduced->statePairs;
    auto residualSnapshot=domesticSnapshot;residualSnapshot.nativeTrade=reduced;
    auto residualFacts=BuildNativeTradeFacts(residualSnapshot);auto residualView=BuildNativeTradeView(residualSnapshot,*residualFacts,filter);
    Check(residualView && residualView->domesticMarketQuantity==6000000 && residualView->domesticUnmet==40000 &&
        residualView->marketQuantity==10000000,"already exported native goods reduce domestic supply and cannot be allocated a second time");
    sparse=std::make_shared<NativeDomesticSources>(*sparse);sparse->orders={{100,UINT32_MAX,7,1,0,0},{400,UINT32_MAX,7,1,0,100000}};
    reduced->domestic=sparse;reduced->statePairs={{200,100,{{1,4000000}}}};reduced->groupPairs=reduced->statePairs;
    auto importedFacts=BuildNativeTradeFacts(residualSnapshot);auto importedView=BuildNativeTradeView(residualSnapshot,*importedFacts,filter);
    Check(importedView && importedView->domesticMarketQuantity==4000000 && importedView->domesticUnmet==60000,
        "native imports can supply downstream domestic demand without changing original trade records");
    FreightEngine domesticEngine({});Check(domesticEngine.SetSnapshot(domesticSnapshot),"domestic snapshot enters native worker branch");
    auto initial=domesticEngine.Build(filter);
    auto changed=domesticSnapshot;auto newSource=std::make_shared<NativeWorldTradeSnapshot>(*source);auto newInputs=std::make_shared<NativeDomesticSources>(*inputs);
    newInputs->orders[1].consumption=400000;newSource->domestic=newInputs;changed.nativeTrade=newSource;
    Check(domesticEngine.SetSnapshot(changed),"same revision changed domestic order accepted");auto rebuilt=domesticEngine.Build(filter);
    Check(rebuilt->nativeFacts!=initial->nativeFacts && rebuilt->nativeView->domesticMarketQuantity==40000000,
        "domestic quantities participate in content identity and cannot reuse stale original-only cache");
    LogisticsSession domesticSession({});domesticSession.SetSnapshot(std::make_shared<const EconomySnapshot>(domesticSnapshot));
    Check(!domesticSession.HasEquivalentSnapshot(changed),"periodic domestic change is not hidden by native trade equivalence");
  }
  {
    // Wave B: RerouteTransit monotonicity, transit sea-gate loss, unverified isolation,
    // single-endpoint conservation, !tradeable filtering, and R311 quote/shadow integration.
    auto makeBase=[&](int64_t transitCapFixed,bool landDetour,bool seaDetour,bool reenter=false){
      auto input=Snapshot();
      input.goods={{0,"transportation","luxury",1,true},{1,"grain","staple",50,false},{2,"local_dummy","staple",50,false}};
      input.goods[0].localOnly=true;
      input.goods[1].basePriceFixed=2000000;
      input.goods[1].freightPerOrder=1;
      input.goods[2].tradeable=false;
      auto trade=std::make_shared<NativeWorldTradeSnapshot>();input.nativeTrade=trade;
      trade->states={{100,1,7},{200,2,7},{300,3,7},{400,4,7}};
      trade->capacityParams.k1=10;trade->capacityParams.beta=1;
      trade->stateCapacities={
        {.state=100,.world=1,.grossInfrastructureFixed=1000000,.seaAccessFactorFixed=20000,.hasSeaAccess=true,.localTransPriceFixed=100000},
        {.state=200,.world=1,.grossInfrastructureFixed=1000000,.seaAccessFactorFixed=100000,.hasSeaAccess=true,.localTransPriceFixed=100000},
        {.state=300,.world=1,.grossInfrastructureFixed=transitCapFixed,.seaAccessFactorFixed=0,.hasSeaAccess=false,.localTransPriceFixed=100000},
        {.state=400,.world=1,.grossInfrastructureFixed=1000000,.seaAccessFactorFixed=0,.hasSeaAccess=false,.localTransPriceFixed=100000}
      };
      auto network=std::make_shared<NativeSplineNetwork>();trade->geometry=network;
      network->width=8192;network->height=3616;
      network->points={{100,{1,1}},{101,{2,1}},{200,{9,1}},{300,{5,6}},{400,{5,8}},{401,{6,8}}};
      auto sea=std::make_shared<NativeSeaGeography>();trade->seaGeography=sea;
      auto dom=std::make_shared<NativeDomesticSources>();trade->domestic=dom;
      dom->orders={{100,UINT32_MAX,7,1,100000,0},{200,UINT32_MAX,7,1,0,100000}};
      dom->landHubs={{100,{101}},{200,{200}}};
      dom->portAccess={{9,100,{101,100},{{{200000,100000},{100000,100000}}},100000}};
      auto link=[&](uint32_t from,uint32_t to,bool rail,uint32_t srcState=0,uint32_t dstState=0){
        const uint64_t key=(uint64_t(to)<<35)|(uint64_t(from)<<6)|rail;
        network->connections[key]={key};network->strips[key]={from,to};
        dom->land.push_back({uint32_t(network->connections.size()),srcState?srcState:from,dstState?dstState:to,rail?4u:2u,key,true});
        if(rail)dom->builtRails.push_back(dom->land.back());
      };
      link(100,300,true);
      if(reenter){
        network->points[102]={7,1};network->points[103]={8,1};
        dom->portAccess.push_back({10,100,{102,103},{{{700000,100000},{800000,100000}}},100000});
        link(300,102,true,300,100);link(103,200,false,100,200);
        link(100,400,false);link(400,102,false,400,100);
        trade->stateCapacities[0].seaAccessFactorFixed=50000;
        trade->stateCapacities[3].grossInfrastructureFixed=100000;
      }else link(300,200,true);
      if(landDetour)link(101,200,false,100,200);
      if(seaDetour){link(100,400,false);link(400,200,false);}
      return input;
    };
    auto checkConservation=[&](const LogisticsCapacityReport& r){
      for(const auto& [id,st]:r.states){
        Check(std::abs(st.TargetTotal()-st.FulfilledTotal()-st.unmet.Total())<1e-8,
              "five-cause capacity conservation holds for every state");
      }
      for(const auto& f:r.flows){
        Check(f.allocated<=f.requested,"flow allocation never exceeds requested demand");
      }
    };
    // (a) Monotonicity: C=19 vs C=20 with land detour (100 both) and shared-port sea detour (20 both).
    for(bool seaDetour:{false,true}){
      double prevCarried=-1;
      for(int64_t cap:{190000LL,200000LL}){
        auto input=makeBase(cap,!seaDetour,seaDetour);
        auto facts=BuildNativeTradeFacts(input);
        Check(facts && facts->capacity && facts->capacity->flows.size()==1,"monotonicity fixture solved");
        checkConservation(*facts->capacity);
        const double got=facts->capacity->flows[0].allocated;
        const double expected=seaDetour?20.0:100.0;
        Check(std::abs(got-expected)<1e-8,"reroute monotonicity preserves carried volume across C=19 and C=20");
        Check(prevCarried<0 || got+1e-8>=prevCarried,"increasing transit capacity never lowers total carried volume");
        prevCarried=got;
      }
    }
    {
      auto facts=BuildNativeTradeFacts(makeBase(200000,false,false,true));
      Check(facts && facts->capacity && facts->capacity->flows.size()==1,"two separate ports in the source state");
      const auto& f=facts->capacity->flows.front();
      Check(facts->capacity->states.at(100).seaCarried==30 && f.allocated==30 &&
            f.lostSeaAccess==50 && f.lostTransitCapacity==20,"re-entering the same state charges one sea gate per path");
    }
    // (b) Transit sea-gate detour shortfall is attributed to seaAccessCap.
    {
      auto input=makeBase(200000,false,false);
      auto trade=std::const_pointer_cast<NativeWorldTradeSnapshot>(input.nativeTrade);
      auto network=std::const_pointer_cast<NativeSplineNetwork>(trade->geometry);
      auto dom=std::const_pointer_cast<NativeDomesticSources>(trade->domestic);
      trade->stateCapacities[0].seaAccessFactorFixed=100000;
      trade->stateCapacities[3].seaAccessFactorFixed=10000;
      trade->stateCapacities[3].hasSeaAccess=true;
      dom->portAccess.push_back({10,400,{401,400},{{{600000,800000},{500000,800000}}},100000});
      auto link=[&](uint32_t from,uint32_t to,uint32_t srcState=0,uint32_t dstState=0){
        const uint64_t key=(uint64_t(to)<<35)|(uint64_t(from)<<6);
        network->connections[key]={key};network->strips[key]={from,to};
        dom->land.push_back({uint32_t(network->connections.size()),srcState?srcState:from,dstState?dstState:to,2u,key,true});
      };
      link(101,401,100,400);link(400,200);
      auto facts=BuildNativeTradeFacts(input);
      Check(facts && facts->capacity && facts->capacity->flows.size()==1,"transit sea gate fixture solved");
      checkConservation(*facts->capacity);
      const auto& f=facts->capacity->flows[0];
      Check(std::abs(f.allocated-30.0)<1e-8 && std::abs(f.lostSeaAccess-70.0)<1e-8 &&
            std::abs(facts->capacity->states.at(100).unmet.seaAccessCap-70.0)<1e-8,
            "saturated transit sea gate attributes remaining shortfall to seaAccessCap");
    }
    // (c) Unverified trip cannot leak detour capacity while reliable sibling trip still detours.
    {
      auto input=makeBase(200000,false,false);
      auto trade=std::const_pointer_cast<NativeWorldTradeSnapshot>(input.nativeTrade);
      auto network=std::const_pointer_cast<NativeSplineNetwork>(trade->geometry);
      auto dom=std::const_pointer_cast<NativeDomesticSources>(trade->domestic);
      trade->states.push_back({500,5,7});
      trade->states.push_back({600,6,7});
      trade->stateCapacities.push_back({.state=500,.world=1,.grossInfrastructureFixed=1000000,.localTransPriceFixed=100000});
      trade->stateCapacities.push_back({.state=600,.world=1,.grossInfrastructureFixed=1000000,.localTransPriceFixed=100000});
      trade->stateCapacities[2].capacityUnreliable=true;
      trade->stateCapacities[3].grossInfrastructureFixed=200000;
      network->points[300]={7,2};
      network->points[400]={5,2};
      network->points[500]={5,8};
      network->points[600]={13,1};
      dom->landHubs={{100,{100}},{200,{200}},{600,{600}}};
      dom->portAccess.clear();
      dom->land.clear();dom->builtRails.clear();
      network->connections.clear();network->strips.clear();
      auto link=[&](uint32_t from,uint32_t to,bool rail){
        const uint64_t key=(uint64_t(to)<<35)|(uint64_t(from)<<6)|rail;
        network->connections[key]={key};network->strips[key]={from,to};
        dom->land.push_back({uint32_t(network->connections.size()),from,to,rail?4u:2u,key,true});
        if(rail)dom->builtRails.push_back(dom->land.back());
      };
      link(100,300,true);link(300,600,true);
      link(100,400,true);link(400,200,true);
      link(100,500,false);link(500,600,false);link(500,200,false);
      dom->orders={{100,UINT32_MAX,7,1,100000,0},{600,UINT32_MAX,7,1,0,100000},
                   {100,UINT32_MAX,7,2,100000,0},{200,UINT32_MAX,7,2,0,100000}};
      input.goods[2].tradeable=true;
      trade->stateCapacities[0].seaAccessFactorFixed=0;trade->stateCapacities[0].hasSeaAccess=false;
      trade->stateCapacities[1].seaAccessFactorFixed=0;trade->stateCapacities[1].hasSeaAccess=false;
      std::string err;
      auto facts=BuildNativeTradeFacts(input,{},&err);
      if(!facts)std::printf("ERR(c): %s\n",err.c_str());
      Check(facts && facts->capacity,"mixed verified/unverified fixture solved");
      Check(facts->domesticCarriage.size()==2,"two shipments recorded");
      size_t cleared=0,detoured=0;
      for(const auto& row:facts->domesticCarriage){
        if(!row.flow){Check(row.detour.empty() && row.primaryFreight==0 && row.detourFreight==0,"cleared unreliable row is empty");++cleared;}
        else{++detoured;Check(std::abs(row.detourFreight-80.0)<1e-8,"reliable trip still detours");}
      }
      Check(cleared==1 && detoured==1 && std::abs(facts->capacity->states.at(500).transitCarried-80.0)<1e-8,
            "unverified trip never leaks detour capacity alongside a reliable trip");
    }
    // (e) Single-endpoint missing capacity preserves five-cause conservation on known endpoint.
    {
      auto input=makeBase(1000000,true,false);
      auto trade=std::const_pointer_cast<NativeWorldTradeSnapshot>(input.nativeTrade);
      trade->stateCapacities.resize(1); // keep only state 100
      auto facts=BuildNativeTradeFacts(input);
      Check(facts && facts->capacity && facts->capacity->states.count(100),"single known endpoint evaluated");
      checkConservation(*facts->capacity);
      Check(facts->capacity->states.at(100).targetOut==0,"routed shipment with missing destination is excluded from known endpoint targetOut");
    }
    // (f) Non-tradeable non-local good is filtered from capacity demand and flows.
    {
      auto input=makeBase(1000000,true,false);
      auto trade=std::const_pointer_cast<NativeWorldTradeSnapshot>(input.nativeTrade);
      auto dom=std::const_pointer_cast<NativeDomesticSources>(trade->domestic);
      dom->orders={{100,UINT32_MAX,7,2,100000,0},{200,UINT32_MAX,7,2,0,100000}};
      auto facts=BuildNativeTradeFacts(input);
      Check(facts && facts->capacity && facts->capacity->flows.empty() &&
            facts->capacity->states.at(100).targetOut==0,
            "non-tradeable non-local goods produce zero capacity demand and flows");
    }
    // (g) R311 Wave A+B: mixed statePairs + pure component, fractional sibling isolation, shadow & timing.
    {
      auto input=Snapshot();
      input.goods={{0,"transportation","luxury",1,true},{1,"grain","staple",50,false}};
      input.goods[0].localOnly=true;
      input.goods[1].basePriceFixed=2000000;
      input.goods[1].freightPerOrder=1;
      auto trade=std::make_shared<NativeWorldTradeSnapshot>();input.nativeTrade=trade;
      trade->states={{100,1,7},{200,2,7},{300,3,8},{400,4,8},{900,9,9}};
      trade->capacityParams.k1=10;trade->capacityParams.beta=1;
      for(const auto& s:trade->states)
        trade->stateCapacities.push_back({.state=s.id,.world=1,.grossInfrastructureFixed=1000000,.localTransPriceFixed=100000});
      trade->statePairs={{100,900,{{1,4000017}}}};
      trade->groupPairs=trade->statePairs;
      trade->centers={{100,100},{900,900}};
      auto network=std::make_shared<NativeSplineNetwork>();trade->geometry=network;
      network->width=8192;network->height=3616;
      network->points={{100,{1,1}},{200,{5,1}},{300,{1,5}},{400,{5,5}}};
      auto sea=std::make_shared<NativeSeaGeography>();trade->seaGeography=sea;
      auto dom=std::make_shared<NativeDomesticSources>();trade->domestic=dom;
      dom->orders={{100,UINT32_MAX,7,1,100000,0},{200,UINT32_MAX,7,1,0,50000},
                   {300,UINT32_MAX,8,1,100000,0},{400,UINT32_MAX,8,1,0,50000}};
      dom->landHubs={{100,{100}},{200,{200}},{300,{300}},{400,{400}}};
      auto link=[&](uint32_t from,uint32_t to){
        const uint64_t key=(uint64_t(to)<<35)|(uint64_t(from)<<6);
        network->connections[key]={key};network->strips[key]={from,to};
        dom->land.push_back({uint32_t(network->connections.size()),from,to,2u,key,true});
      };
      link(100,200);link(300,400);
      std::string err;
      auto facts=BuildNativeTradeFacts(input,{},&err);
      if(!facts)std::printf("ERR(g): %s\n",err.c_str());
      Check(facts && facts->domestic && facts->capacity,"R311 mixed/pure fixture solved");
      Check(facts->domestic->externalRemainders.at({100,1})[1]==17,
            "externalRemainders preserves sub-milli-order remainder from statePairs");
      Check(facts->shadowValuation.entries.at({200,1}).originPriceFixed==DomesticPriceFixed(2000000,9000017,10000000),
            "the mixed origin price includes the precise export remainder");
      Check(facts->domestic->mixedGoods.count({7,{100,200}})==1 &&
            facts->domestic->mixedGoods.count({8,{300,400}})==0 &&
            facts->domestic->buyerShares.count({8,{300,400}})==1 &&
            facts->domestic->buyerShares.count({7,{100,200}})==0,
            "mixed component keeps trial share read-only without contaminating pure component");
      Check(facts->domesticQuoteSummary.quoted==2 && facts->domesticQuoteSummary.mixedCount==1 &&
            facts->domesticQuoteSummary.estimatedCount==1,"domesticQuoteSummary tracks mixed and estimated counts");
      FreightFilter f7;f7.market=7;
      auto v7=BuildNativeTradeView(input,*facts,f7);
      FreightFilter f8;f8.market=8;
      auto v8=BuildNativeTradeView(input,*facts,f8);
      Check(v7 && v8 && v7->domesticQuotes[1].mixedCount==1 && v7->domesticQuotes[1].estimatedCount==1 &&
            v8->domesticQuotes[1].mixedCount==0 && v8->domesticQuotes[1].estimatedCount==0,
            "BuildNativeTradeView propagates mixed and estimated counters per market");
      Check(facts->timing.totalUs>=facts->timing.domesticModelUs+facts->timing.capacityUs,
            "NativeTradeTiming records stage durations consistently");
      Check(facts->shadowValuation.readOnly && facts->shadowValuation.AllAccountingIdentitiesHold() &&
            facts->shadowValuation.carrierRevenueByBuildingFixed.empty() &&
            facts->shadowValuation.lots.size()==2 &&
            !facts->shadowValuation.simulatedRevenueByStateFixed.empty() &&
            facts->shadowValuation.lots[0].schemes.dynamicC.feasible &&
            facts->shadowValuation.lots[0].schemes.buyerPaysAllA.feasible &&
            facts->shadowValuation.lots[0].schemes.fixed75_25.feasible,
            "read-only shadow valuation holds accounting identities with simulated state revenue only");
      for(bool importing:{false,true}){
        trade->statePairs={{importing?900u:100u,importing?100u:900u,{{1,4000000}}}};
        trade->groupPairs=trade->statePairs;
        dom->orders[0].production=importing?20000:100000;
        dom->orders[1].consumption=60000;
        auto adjusted=BuildNativeTradeFacts(input);
        Check(adjusted && adjusted->shadowValuation.entries.contains({200,1}) &&
              adjusted->shadowValuation.entries.at({200,1}).originPriceFixed==2000000 &&
              adjusted->shadowValuation.entries.at({200,1}).deliveredMilli==60000 &&
              adjusted->shadowValuation.entries.at({200,1}).mixedWithInternational,
              "balanced origin quotes include external orders once without billing international freight");
      }
      // Fractional sibling lot must not poison confirmed sibling buyer at same origin.
      auto fracDom=std::make_shared<NativeDomesticSources>(*dom);
      fracDom->orders={{100,UINT32_MAX,7,1,100001,0},{200,UINT32_MAX,7,1,0,100000},{201,UINT32_MAX,7,1,0,1}};
      network->points[201]={5,2};
      fracDom->landHubs[201]={201};
      trade->states.push_back({201,2,7});
      trade->stateCapacities.push_back({.state=201,.world=1,.grossInfrastructureFixed=1000000,.localTransPriceFixed=100000});
      trade->stateCapacities[0].grossInfrastructureFixed=500000; // cap=50
      trade->statePairs.clear();
      trade->groupPairs.clear();
      fracDom->land.clear();
      network->connections.clear();network->strips.clear();
      for(uint32_t dst:{200u,201u}){
        const uint64_t key=(uint64_t(dst)<<35)|(uint64_t(100)<<6);
        network->connections[key]={key};network->strips[key]={100,dst};
        fracDom->land.push_back({uint32_t(network->connections.size()),100,dst,2u,key,true});
      }
      trade->domestic=fracDom;
      auto fracFacts=BuildNativeTradeFacts(input);
      Check(fracFacts && fracFacts->capacity,"fractional sibling fixture solved");
      Check(fracFacts->domesticQuoteSummary.quoted==1 &&
            fracFacts->domesticQuoteSummary.skippedFractional==1 &&
            fracFacts->domesticQuoteSummary.remainderMilli>0.9,
            "fractional sibling lot skips only itself without poisoning the origin price");
      auto fracView=BuildNativeTradeView(input,*fracFacts,f7);
      Check(fracView && fracView->domesticQuotes[1].quoted==1 &&
            fracView->domesticQuotes[1].skippedFractional==1 &&
            fracView->domesticQuotes[1].estimatedCount==1 &&
            std::abs(fracView->domesticQuotes[1].remainderMilli-fracFacts->domesticQuoteSummary.remainderMilli)<1e-9,
            "BuildNativeTradeView matches domesticQuoteSummary skippedFractional and remainderMilli");
    }
    // (h) #62 P0 #1: coastal capacityUnreliable with sea flow must not fail whole map,
    // and 100%-blockaded shipping.lanes state (hasSeaAccess=true, seaFactor=0) solves with seaAccessMin=0.10.
    {
      auto input=makeBase(1000000,false,false);
      auto trade=std::const_pointer_cast<NativeWorldTradeSnapshot>(input.nativeTrade);
      trade->stateCapacities[0].capacityUnreliable=true;
      trade->stateCapacities[0].hasSeaAccess=false;
      std::string err;
      auto facts=BuildNativeTradeFacts(input,{},&err);
      if(!facts)std::printf("ERR(h1): %s\n",err.c_str());
      Check(facts && facts->capacity,"coastal capacityUnreliable with sea flow does not fail whole map");
      checkConservation(*facts->capacity);
      Check(facts->domesticCarriage.size()==1 && !facts->domesticCarriage[0].flow &&
            facts->domesticCarriage[0].detour.empty(),
            "unreliable coastal trip is cleared and cannot allocate detour capacity");
    }
    {
      auto input=Snapshot();
      input.goods={{0,"transportation","luxury",1,true},{1,"grain","staple",50,false}};
      input.goods[0].localOnly=true;
      input.goods[1].freightPerOrder=1;
      auto trade=std::make_shared<NativeWorldTradeSnapshot>();input.nativeTrade=trade;
      trade->states={{100,1,7},{200,2,7}};
      trade->capacityParams.k1=10;trade->capacityParams.beta=1;
      trade->stateCapacities={
        {.state=100,.world=1,.grossInfrastructureFixed=1000000,.seaAccessFactorFixed=0,.hasSeaAccess=true,.localTransPriceFixed=100000},
        {.state=200,.world=1,.grossInfrastructureFixed=1000000,.seaAccessFactorFixed=100000,.hasSeaAccess=true,.localTransPriceFixed=100000}
      };
      auto network=std::make_shared<NativeSplineNetwork>();trade->geometry=network;
      network->width=8192;network->height=3616;
      auto sea=std::make_shared<NativeSeaGeography>();trade->seaGeography=sea;
      sea->definitions={{0,{10,10}}};
      sea->provinces={{10,{{310,3000},{}}}};
      sea->states={{100,{1,1}},{200,{2,2}}};
      sea->stateHubs={{100,true},{200,true}};
      auto dom=std::make_shared<NativeDomesticSources>();trade->domestic=dom;
      dom->orders={{100,UINT32_MAX,7,1,100000,0},{200,UINT32_MAX,7,1,0,100000}};
      NativeShippingLane lane;
      lane.id=1;lane.country=1;lane.kind=0;lane.fromState=100;lane.toState=200;
      lane.travelDistanceFixed=100000;lane.provinces={{10,10}};
      dom->shipping.lanes={lane};
      std::string err;
      auto facts=BuildNativeTradeFacts(input,{},&err);
      if(!facts)std::printf("ERR(h2): %s\n",err.c_str());
      Check(facts && facts->capacity && facts->capacity->flows.size()==1,
            "100% blockaded coastal shipping.lanes state solves cleanly");
      checkConservation(*facts->capacity);
      Check(facts->capacity->states.at(100).seaCapacity &&
            std::abs(*facts->capacity->states.at(100).seaCapacity-10.0)<1e-8 &&
            std::abs(facts->capacity->flows[0].allocated-10.0)<1e-8 &&
            std::abs(facts->capacity->states.at(100).unmet.seaAccessCap-90.0)<1e-8,
            "100% blockaded shipping.lanes state enforces seaAccessMin=0.10");
    }
    // (i) #62 P2 #8: unrelated P2 transit sea detour through state 100 must not alter
    // flow A's P1 endpoint seaAccessCap / transitCapacityCap attribution at state 100.
    {
      auto input=Snapshot();
      input.goods={{0,"transportation","luxury",1,true},{1,"grain","staple",50,false},{2,"iron","industrial",70,false}};
      input.goods[0].localOnly=true;
      input.goods[1].freightPerOrder=1;input.goods[2].freightPerOrder=1;
      auto trade=std::make_shared<NativeWorldTradeSnapshot>();input.nativeTrade=trade;
      trade->states={{100,1,7},{200,2,7},{300,3,7},{400,4,7},{500,5,7},{600,6,7}};
      trade->capacityParams.k1=10;trade->capacityParams.beta=1;
      trade->stateCapacities={
        {.state=100,.world=1,.grossInfrastructureFixed=1000000,.seaAccessFactorFixed=50000,.hasSeaAccess=true,.localTransPriceFixed=100000},
        {.state=200,.world=1,.grossInfrastructureFixed=1000000,.seaAccessFactorFixed=100000,.hasSeaAccess=true,.localTransPriceFixed=100000},
        {.state=300,.world=1,.grossInfrastructureFixed=1000000,.seaAccessFactorFixed=100000,.hasSeaAccess=true,.localTransPriceFixed=100000},
        {.state=400,.world=1,.grossInfrastructureFixed=1000000,.seaAccessFactorFixed=100000,.hasSeaAccess=true,.localTransPriceFixed=100000},
        {.state=500,.world=1,.grossInfrastructureFixed=200000,.seaAccessFactorFixed=0,.hasSeaAccess=false,.localTransPriceFixed=100000},
        {.state=600,.world=1,.grossInfrastructureFixed=200000,.seaAccessFactorFixed=0,.hasSeaAccess=false,.localTransPriceFixed=100000}
      };
      auto network=std::make_shared<NativeSplineNetwork>();trade->geometry=network;
      network->width=8192;network->height=3616;
      network->points={{100,{1,1}},{101,{2,1}},{200,{9,1}},{500,{5,2}},
                       {300,{1,9}},{400,{9,9}},{600,{5,8}}};
      auto sea=std::make_shared<NativeSeaGeography>();trade->seaGeography=sea;
      auto dom=std::make_shared<NativeDomesticSources>();trade->domestic=dom;
      dom->orders={{100,UINT32_MAX,7,1,100000,0},{200,UINT32_MAX,7,1,0,100000},
                   {300,UINT32_MAX,7,2,100000,0},{400,UINT32_MAX,7,2,0,100000}};
      dom->landHubs={{100,{101}},{200,{200}},{300,{300}},{400,{400}}};
      dom->portAccess={{9,100,{101,100},{{{200000,100000},{100000,100000}}},100000}};
      auto link=[&](uint32_t from,uint32_t to,bool rail,uint32_t srcState=0,uint32_t dstState=0){
        const uint64_t key=(uint64_t(to)<<35)|(uint64_t(from)<<6)|rail;
        network->connections[key]={key};network->strips[key]={from,to};
        dom->land.push_back({uint32_t(network->connections.size()),srcState?srcState:from,dstState?dstState:to,rail?4u:2u,key,true});
        if(rail)dom->builtRails.push_back(dom->land.back());
      };
      // Flow A: 101->100(port,sea)->500(cap=20)->200 (no detour for A).
      link(100,500,true);link(500,200,true);
      // Flow B: 300->600(cap=20)->400, detours via 300->101->100(transit sea)->400.
      link(300,600,true);link(600,400,true);
      link(300,101,false,300,100);link(100,400,false,100,400);
      std::string err;
      auto facts=BuildNativeTradeFacts(input,{},&err);
      if(!facts)std::printf("ERR(i): %s\n",err.c_str());
      Check(facts && facts->capacity && facts->capacity->flows.size()==2,"P2 #8 fixture solved");
      checkConservation(*facts->capacity);
      const FlowCapacityOutcome* flowA=nullptr;
      for(const auto& f:facts->capacity->flows)if(f.good==1)flowA=&f;
      Check(flowA && std::abs(flowA->allocated-20.0)<1e-8 &&
            std::abs(flowA->lostSeaAccess-50.0)<1e-8 &&
            std::abs(flowA->lostTransitCapacity-30.0)<1e-8,
            "unrelated P2 transit sea detour does not alter flow A's P1 endpoint seaAccess/transit attribution");
    }
    // (j) #62 P2 #10: multi-origin shadow valuation entry computes quantity-weighted originPriceFixed & buyerShareFixed.
    {
      auto input=Snapshot();
      input.goods={{0,"transportation","luxury",1,true},{1,"grain","staple",50,false}};
      input.goods[0].localOnly=true;
      input.goods[1].basePriceFixed=2000000;
      input.goods[1].freightPerOrder=1;
      auto trade=std::make_shared<NativeWorldTradeSnapshot>();input.nativeTrade=trade;
      trade->states={{100,1,7},{200,2,7},{300,3,7}};
      trade->capacityParams.k1=10;trade->capacityParams.beta=1;
      for(const auto& s:trade->states)
        trade->stateCapacities.push_back({.state=s.id,.world=1,.grossInfrastructureFixed=1000000,.localTransPriceFixed=100000});
      auto network=std::make_shared<NativeSplineNetwork>();trade->geometry=network;
      network->width=8192;network->height=3616;
      network->points={{100,{1,1}},{200,{5,1}},{300,{9,1}}};
      auto sea=std::make_shared<NativeSeaGeography>();trade->seaGeography=sea;
      auto dom=std::make_shared<NativeDomesticSources>();trade->domestic=dom;
      // 100 exports 10 (prod=100, cons=90 -> sales=10 -> full balance=100/100 -> base price),
      // 300 exports 30 (prod=100, cons=0 -> sales=30 -> 30/100 -> lower price).
      dom->orders={{100,UINT32_MAX,7,1,100000,90000},{300,UINT32_MAX,7,1,100000,0},{200,UINT32_MAX,7,1,0,40000}};
      dom->landHubs={{100,{100}},{200,{200}},{300,{300}}};
      for(uint32_t src:{100u,300u}){
        const uint64_t key=(uint64_t(200)<<35)|(uint64_t(src)<<6);
        network->connections[key]={key};network->strips[key]={src,200};
        dom->land.push_back({uint32_t(network->connections.size()),src,200,2u,key,true});
      }
      auto facts=BuildNativeTradeFacts(input);
      Check(facts && facts->shadowValuation.lots.size()==2 &&
            facts->shadowValuation.AllAccountingIdentitiesHold(),"multi-origin shadow fixture solved");
      const auto& lots=facts->shadowValuation.lots;
      Check(lots[0].originPriceFixed!=lots[1].originPriceFixed,"origins have distinct prices");
      __int128 sumP=0,sumS=0,sumQ=0;
      for(const auto& l:lots){
        sumP+=__int128(l.originPriceFixed)*l.carriedMilli;
        sumS+=__int128(l.dynamicBuyerShareFixed)*l.carriedMilli;
        sumQ+=l.carriedMilli;
      }
      const auto& entry=facts->shadowValuation.entries.at({200,1});
      Check(entry.deliveredMilli==int64_t(sumQ) &&
            entry.originPriceFixed==int64_t((sumP+sumQ/2)/sumQ) &&
            entry.buyerShareFixed==int64_t((sumS+sumQ/2)/sumQ),
            "multi-origin shadow entry weights originPriceFixed and buyerShareFixed by delivered quantity");
    }
  }
  std::puts("PASS: original native quantities, scope/share/filter/hover, exact precision, geometry/directions, caches and formal worker/document handoff");
}

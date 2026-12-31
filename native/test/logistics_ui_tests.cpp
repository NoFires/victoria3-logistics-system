#include "logistics_ui.h"
#include "logistics_panel.h"
#include "native_trade_view.h"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
using namespace v3;
void Check(bool ok,const char* message) {if(!ok){std::printf("FAIL: %s\n",message);std::exit(1);}}
int main() {
  LogisticsSelection state;state.market=7;state.search="g";
  state.SetCategory(GoodsCategory::Staple);
  Check(state.categories==1 && state.search=="g","category selection preserves search");
  state.SetCategory(GoodsCategory::Industrial);
  Check(state.categories==3,"categories can be combined");
  state.OpenGood(1);state.hoverGood=2;
  Check(state.Filter().hoverGood==2,"hover temporarily overrides persistent good");
  state.hoverGood=-1;Check(state.Filter().hoverGood==1,"leaving hover restores persistent detail");
  state.flowsVisible=false;state.Back();
  Check(!state.flowsVisible && state.categories==3 && state.search=="g","back and hide preserve active filters");
  state.Search("Grain");Check(state.selectedGood==-1,"search returns to filtered goods list");
  state.SetCategory(GoodsCategory::Staple);state.SetCategory(GoodsCategory::Industrial);
  Check(state.categories==0 && state.Filter().restrictCategories && state.Filter().categories.empty(),"no categories selected means no goods, not all goods");
  state.AllCategories();Check(!state.Filter().restrictCategories,"All restores all goods");
  LogisticsGood row;row.id=1;row.key="grain";row.name="Wheat";row.category="staple";
  state.Search("WHEAT");Check(state.Matches(row),"localized display name search is case insensitive");
  state.OpenGood(1);state.SelectMarket(8);
  Check(state.selectedGood==-1 && state.state==0 && state.search=="WHEAT","market switch clears stale identities but keeps search");

  EconomySnapshot snapshot;snapshot.world=1;snapshot.revision=4;
  snapshot.goods={{1,"grain","staple",1,false,"Wheat"},{2,"tools","industrial",1,false,"Tools"}};
  snapshot.orders={{10,1,7,1,5000,0},{20,2,7,1,0,9000},{10,1,7,2,2000,0},{20,2,7,2,0,2000},{30,3,8,1,1000,0}};
  SplineGraph graph;graph.nodes={{100,0,0},{200,10,0},{300,20,0}};
  graph.byId={{100,0},{200,1},{300,2}};graph.edges={{0,0,1,0,0,2,10}};
  const auto allocated=AllocateFreight(snapshot,graph,{});
  Check(allocated.complete,allocated.error.c_str());
  FreightFilter filter;filter.market=7;
  const std::vector<LogisticsQuote> quotes={{7,1,30.,20.},{7,2,{},{}},{8,1,999.,20.}};
  auto document=BuildLogisticsDocument(snapshot,allocated,filter,quotes,{{7,"Test market"}},{{10,7,"North"},{20,7,"South"}});
  Check(FormatFreightWork(&document)=="70.00","native freight work must show 7 orders over 10 map units as 70, without a second milli-order conversion");
  auto expensivePolicy=FreightPolicy{};expensivePolicy.costPerDistance[0]=3;
  auto expensive=AllocateFreight(snapshot,graph,expensivePolicy);
  double expensiveCost=0;
  for(const auto& shipment:expensive.shipments)expensiveCost+=shipment.cost;
  const auto expensiveDocument=BuildLogisticsDocument(snapshot,expensive,filter);
  Check(expensive.complete && std::abs(expensiveCost-210)<1.e-6 && FormatFreightWork(&expensiveDocument)=="70.00",
        "tariffs change cost independently of physical freight work");
  auto weightedSnapshot=snapshot;weightedSnapshot.goods[0].weight=2;
  const auto weighted=AllocateFreight(weightedSnapshot,graph,{});
  const auto weightedDocument=BuildLogisticsDocument(weightedSnapshot,weighted,filter);
  Check(weighted.complete && FormatFreightWork(&weightedDocument)=="120.00" &&
        weightedDocument.intermediaryDemand->target==11 && weightedDocument.intermediaryDemand->fulfilled==7,
        "configured weight affects work independently of intermediary Freight demand");
  Check(FormatFreightWork(nullptr)=="--","missing freight work remains unavailable");
  auto invalidWork=document;invalidWork.world=0;
  Check(FormatFreightWork(&invalidWork)=="--","uninitialized document cannot publish zero freight work");
  invalidWork=document;invalidWork.synthetic=true;
  Check(FormatFreightWork(&invalidWork)=="--","synthetic freight work cannot enter native variables");
  for(double invalid:{-1.,double(INFINITY),double(NAN)}){
    invalidWork=document;invalidWork.allFreight=invalid;
    Check(FormatFreightWork(&invalidWork)=="--","invalid freight work remains unavailable");
  }
  invalidWork=document;invalidWork.allFreight=invalidWork.selectionFreight=0;
  Check(FormatFreightWork(&invalidWork)=="0.00","known zero freight work differs from unavailable");
  for(double invalid:{-1.,double(INFINITY),double(NAN),71.}){
    invalidWork=document;invalidWork.selectionFreight=invalid;
    Check(FormatFreightWork(&invalidWork)=="--","invalid selection work cannot masquerade as a valid card");
  }
  Check(document.world==1 && document.markets.size()==2 && document.states.size()==3,"complete selector roster survives selected market filter");
  Check(document.goods.size()==2 && document.goods[0].id==1,"goods sorted by freight with stable IDs");
  const auto& wheat=document.goods[0];
  Check(wheat.name=="Wheat" && wheat.price==30. && wheat.priceDeviation==.5,"market-specific price and base deviation");
  Check(wheat.sellOrders==5 && wheat.buyOrders==9,"details preserve buy/sell targets, distinct from actual allocation");
  Check(wheat.sellers[0].name=="North" && wheat.buyers[0].name=="South","detail order breakdown has copied state names");
  Check(!document.goods[1].price && !document.goods[1].priceDeviation && !document.railKilometres,"unknown prices and rail calibration never fabricate zero readings");
  Check(document.intermediaryDemand && document.freightDemandRevision==kFreightDemandRevision &&
        document.intermediaryDemand->target==11 && document.intermediaryDemand->fulfilled==7 &&
        document.intermediaryDemand->unmet==4,"copied document keeps Freight intermediary target/fulfilled/unmet distinct");
  Check(wheat.intermediaryDemand && wheat.intermediaryDemand->target==9 &&
        wheat.intermediaryDemand->fulfilled==5 && wheat.intermediaryDemand->unmet==4,
        "per-good document exposes the source contribution to Freight demand");
  LogisticsSelection selection;selection.market=7;selection.SetCategory(GoodsCategory::Staple);
  auto selected=BuildLogisticsDocument(snapshot,allocated,selection.Filter(),quotes);
  Check(FormatFreightWork(&selected)=="50.00" && selected.allFreight==70,
        "reference card follows goods filters while the share denominator stays all-market");
  auto hovering=selection;hovering.hoverGood=2;
  auto hoverDocument=BuildLogisticsDocument(snapshot,allocated,hovering.Filter(),quotes);
  Check(FormatFreightWork(&hoverDocument)=="50.00" && hoverDocument.filteredFreight==0 &&
        hoverDocument.goods[0].share==5./7,
        "hover affects only map contributions, never the selected-filter card or shares");
  const auto nativeGoods=FormatFreightGoods(&document);
  const auto variable=[](const auto& values,const std::string& key){
    const auto found=std::find_if(values.begin(),values.end(),[&](const auto& row){return row.first==key;});
    return found==values.end()?std::string{}:found->second;
  };
  Check(nativeGoods.size()==6 && variable(nativeGoods,"ironroad_good_work_grain")=="50" &&
        variable(nativeGoods,"ironroad_good_share_grain")=="71.4%",
        "native row variables use weighted order-distance and a whole-market percentage");
  auto stateFilter=filter;stateFilter.kind=FreightViewKind::State;stateFilter.state=10;
  auto stateDocument=BuildLogisticsDocument(snapshot,allocated,stateFilter);
  const auto stateRows=FormatStateFreightGoods(&stateDocument,10);
  Check(stateDocument.kind==FreightViewKind::State && stateDocument.state==10 && stateRows.size()==4 &&
        variable(stateRows,"ironroad_state_work_10_grain")=="50" &&
        variable(stateRows,"ironroad_state_work_10_tools")=="20",
        "native state rows publish final input/output work under state and good identity");
  {
    auto input=snapshot;
    auto trade=std::make_shared<NativeWorldTradeSnapshot>();trade->states={{10,1,7}};input.nativeTrade=trade;
    NativeTradeView view;view.world=input.world;view.revision=input.revision;
    view.domesticDemand=view.domesticGoodDemand[1]={9,5,4};
    view.domesticQuotes[1]={100000,275000000,301400000,257400000,2,1};
    const auto market=BuildLogisticsDocument(input,view,filter);
    const auto rows=FormatFreightGoods(&market);
    Check(variable(rows,"ironroad_good_quote_grain")=="£30.14 / £25.74 / £4.40 · 2/3" &&
          variable(rows,"ironroad_good_quote_tools")=="--" &&
          variable(rows,"ironroad_good_demand_grain")=="9.00 / 5.00 / 4.00" && !market.goods.front().price,
          "quoted units weight landed, net and freight prices without replacing demand or market price");
    view.domesticQuotes[1]={2500,7500000,7500000,7500000,1,0};
    view.domesticQuotes[2].skipped=2;
    const auto local=BuildLogisticsDocument(input,view,stateFilter);
    const auto localRows=FormatStateFreightGoods(&local,10);
    Check(variable(localRows,"ironroad_state_quote_10_grain")=="£30.00 / £30.00 / £0.00 · 1/1" &&
          variable(localRows,"ironroad_state_quote_10_tools")=="-- · 0/2" &&
          FormatStateFreightGoods(&local,20).empty(),"state quotes distinguish free freight from skipped lots");
    view.domesticQuotes[1].quantityMilli=0;
    view.domesticQuotes[2]={1000,3000000,3000001,3000000,1,0};
    const auto invalid=BuildLogisticsDocument(input,view,filter);
    const auto refreshed=FormatFreightGoods(&invalid);
    Check(variable(refreshed,"ironroad_good_quote_grain")=="--" &&
          variable(refreshed,"ironroad_good_quote_tools")=="£30.00 / £30.00 / <£0.01 · 1/1",
          "missing quantities clear stale estimates and small fees stay distinct from zero");
  }
  {
    LogisticsCapacityParams params;params.beta=1;
    // Proportional allocation of a pure shortage can leave the state one ULP short.
    const double shortage=16435.0*(15949.0/16435.0);
    const StateEndpointDemand demand{10,1,15949,0,shortage};
    StateCapacityInput local{10,10.0};
    const auto first=EvaluateLogisticsCapacity(params,{local},{demand},{});
    Check(first && first->states.at(10).rawLa==1 && first->states.at(10).finalPriceImpact==1,
          "15949 of 16435 unmatched orders must not collapse access or price impact");
    local.previousLa=.5;
    auto report=EvaluateLogisticsCapacity(params,{local},{demand},{});
    Check(report && report->states.at(10).dampedLa==.6,"an unmatched state still smooths its own access");
    auto input=snapshot;
    auto trade=std::make_shared<NativeWorldTradeSnapshot>();trade->states={{10,1,7}};input.nativeTrade=trade;
    NativeTradeView view;view.world=input.world;view.revision=input.revision;
    view.capacity=std::make_shared<const LogisticsCapacityReport>(std::move(*report));
    const auto market=BuildLogisticsDocument(input,view,filter);
    const auto rows=FormatFreightGoods(&market);
    Check(variable(rows,"ironroad_access_v1")=="100.0%" &&
          variable(rows,"ironroad_access_tip_en_v1").find("Price impact")==std::string::npos,
          "roundoff gives a shortage-only state no market weight or weighted price");
    const auto blocked=EvaluateLogisticsCapacity(params,{local},{{10,1,15949.001,0,15949,0,.001}},{});
    Check(blocked && blocked->states.at(10).rawLa==0,"one disconnected milli-order still counts");
  }
  {
    auto access=stateDocument;
    auto& cap=access.scopeCapacity.emplace();cap.stateCount=1;
    cap.targetTotal=100;cap.fulfilledTotal=65;cap.rawLa=.65;cap.dampedLa=.75;
    cap.unmet={2,3,4,5,21};cap.baseCapacity=40;cap.railCapacity=60;cap.seaCapacity=0;
    cap.estimatedTransportDemand=8;cap.settledTransportDemand=2;cap.scheme3ACount=1;
    const auto rows=FormatStateFreightGoods(&access,10);
    const auto en=variable(rows,"ironroad_state_access_tip_en_v1");
    const auto zh=variable(rows,"ironroad_state_access_tip_v1");
    Check(!en.empty() && !zh.empty() && en!=zh && variable(rows,"ironroad_state_access_v1")=="75.0% (LA)",
          "state access publishes the smoothed badge with separate English and Chinese tips");
    Check(en.find("Transit 21")!=std::string::npos && en.find("transit states")!=std::string::npos &&
          zh.find("过境拥堵 21")!=std::string::npos && zh.find("沿途州")!=std::string::npos &&
          en.find("planned 2")!=std::string::npos && zh.find("计划 2")!=std::string::npos,
          "access names the binding constraint and recommends action at the affected location");
    Check(en.find("0 / 0")!=std::string::npos && en.size()<1024 && zh.size()<1024 &&
          std::all_of(en.begin(),en.end(),[](unsigned char c){return c<128;}),
          "known zero sea capacity differs from unknown and English text is independent of the Chinese font");
    for(double invalid:{-1.,1.1,double(NAN),double(INFINITY)}){
      cap.dampedLa=invalid;
      const auto invalidRows=FormatStateFreightGoods(&access,10);
      Check(invalidRows==stateRows,"invalid access suppresses the complete tip without hiding valid goods");
    }
    cap.dampedLa=.75;
    cap.settledTransportDemand=9;
    Check(FormatStateFreightGoods(&access,10)==stateRows,"a plan cannot exceed its estimated demand");
    cap.settledTransportDemand=2;
    cap.seaCapacity=NAN;
    Check(FormatStateFreightGoods(&access,10)==stateRows,"invalid capacity cannot reach the tooltip as NaN");
  }
  {
    auto access=stateDocument;
    auto& cap=access.scopeCapacity.emplace();cap.stateCount=1;
    cap.targetTotal=100;cap.fulfilledTotal=40;cap.rawLa=cap.dampedLa=.4;
    cap.baseCapacity=200;cap.baseCarried=cap.endpointCarried=40;cap.unmet.landCapacityCap=60;
    const auto rows=FormatStateFreightGoods(&access,10);
    const auto en=variable(rows,"ironroad_state_access_tip_en_v1");
    const auto zh=variable(rows,"ironroad_state_access_tip_v1");
    Check(en.find("Endpoint limit 60")!=std::string::npos && en.find("both ends")!=std::string::npos &&
          zh.find("收发端受限 60")!=std::string::npos && zh.find("收发两端")!=std::string::npos,
          "a state with spare capacity must also check the other endpoint before expanding railways");
    auto market=document;
    auto& summary=market.scopeCapacity.emplace();summary.stateCount=2;
    summary.targetTotal=summary.unmet.upstreamShortage=60;
    const auto unmatched=FormatFreightGoods(&market);
    Check(variable(unmatched,"ironroad_access_tip_en_v1").find("buyers for surpluses")!=std::string::npos &&
          variable(unmatched,"ironroad_access_tip_v1").find("积压时寻找买家")!=std::string::npos,
          "unmatched demand includes surplus exports without buyers");
    summary.targetTotal=summary.unmet.upstreamShortage=0;
    const auto idle=FormatFreightGoods(&market);
    Check(variable(idle,"ironroad_access_tip_en_v1").find("No unmet demand")!=std::string::npos &&
          variable(idle,"ironroad_access_tip_v1").find("当前无缺口")!=std::string::npos,
          "a balanced market needs no expansion or trading advice");
  }
  Check(variable(nativeGoods,"ironroad_good_demand_grain")=="9.00 / 5.00 / 4.00" &&
        variable(nativeGoods,"ironroad_good_demand_tools")=="2.00 / 2.00 / 0.00" &&
        variable(stateRows,"ironroad_state_demand_10_grain")=="0.00 / 0.00 / 0.00",
        "goods demand variables retain target, fulfilled and unmet at market or state scope");
  auto missingDemand=document;missingDemand.goods[0].intermediaryDemand.reset();
  Check(variable(FormatFreightGoods(&missingDemand),"ironroad_good_demand_grain")=="-- / -- / --",
        "missing per-good demand is unavailable rather than a fabricated zero");
  missingDemand=document;missingDemand.freightDemandRevision=0;
  Check(variable(FormatFreightGoods(&missingDemand),"ironroad_good_demand_grain")=="-- / -- / --",
        "unverified demand revision cannot publish per-good values");
  for(double invalid:{-1.,double(INFINITY),double(NAN)}){
    auto invalidDemand=document;invalidDemand.goods[0].intermediaryDemand->fulfilled=invalid;
    Check(variable(FormatFreightGoods(&invalidDemand),"ironroad_good_demand_grain")=="-- / -- / --",
        "per-good demand shares the total ledger validation");
  }
  Check(FormatNativeTradeQuantity(100000000,true)=="1k" &&
        FormatNativeTradeQuantity(123456000,true)=="1.23k" &&
        FormatNativeTradeQuantity(100000000000LL,true)=="1M" &&
        FormatNativeTradeQuantity(99999999999LL,true)=="1M" &&
        FormatNativeTradeQuantity(99999000,true)=="999.99" &&
        FormatNativeTradeQuantity(0,true)=="0" && FormatNativeTradeQuantity(-1,true)=="--" &&
        FormatNativeTradeQuantity(1,true)=="0.00001" && FormatNativeTradeQuantity(123456000)=="1234.56",
        "compact row quantities use k/M, trim padding, promote rounded suffixes and retain precise facts");
  auto largeWork=stateDocument;largeWork.allFreight=2000000;
  largeWork.goods[0].freight=1234.56;largeWork.goods[1].freight=1000000;
  const auto compactRows=FormatStateFreightGoods(&largeWork,10);
  Check(variable(compactRows,"ironroad_state_work_10_grain")=="1.23k" &&
        variable(compactRows,"ironroad_state_work_10_tools")=="1M" &&
        variable(FormatFreightGoods(&largeWork),"ironroad_good_work_grain")=="1.23k",
        "market and state lists use the same compact display without changing model values");
  Check(FormatStateFreightGoods(&document,10).empty() && FormatStateFreightGoods(&stateDocument,20).empty(),
        "market totals and another state cannot enter the state column");
  stateFilter.hoverGood=2;
  auto stateHover=BuildLogisticsDocument(snapshot,allocated,stateFilter);
  Check(FormatStateFreightGoods(&stateHover,10)==stateRows,"state hover never changes row work");
  auto invalidState=stateDocument;invalidState.states.clear();
  Check(FormatStateFreightGoods(&invalidState,10).empty(),"unknown state cannot fabricate zero rows");
  invalidState=stateDocument;invalidState.states.push_back(invalidState.states[0]);
  Check(FormatStateFreightGoods(&invalidState,10).empty(),"ambiguous state roster is refused");
  invalidState=stateDocument;invalidState.market=8;
  Check(FormatStateFreightGoods(&invalidState,10).empty(),"state must belong to document market");
  invalidState=stateDocument;invalidState.synthetic=true;
  Check(FormatStateFreightGoods(&invalidState,10).empty(),"synthetic state work stays out of native rows");
  invalidState=stateDocument;invalidState.revision=0;
  Check(FormatStateFreightGoods(&invalidState,10).empty(),"unversioned state rows remain unavailable");
  invalidState=stateDocument;invalidState.allFreight=0;
  for(auto& good:invalidState.goods)good.freight=0;
  Check(variable(FormatStateFreightGoods(&invalidState,10),"ironroad_state_work_10_grain")=="0",
        "known zero state work stays distinct from unavailable");
  auto zeroState=snapshot;for(auto& orders:zeroState.orders)if(orders.state==10)orders.state=0;
  auto zeroStateResult=AllocateFreight(zeroState,graph,{});stateFilter.hoverGood=-1;stateFilter.state=0;
  auto zeroStateDocument=BuildLogisticsDocument(zeroState,zeroStateResult,stateFilter);
  Check(variable(FormatStateFreightGoods(&zeroStateDocument,0),"ironroad_state_work_0_grain")=="50",
        "explicit state zero has its own canonical keys");
  for(auto& orders:zeroState.orders)if(orders.state==0)orders.state=0x80000011;
  zeroStateResult=AllocateFreight(zeroState,graph,{});stateFilter.state=0x80000011;
  zeroStateDocument=BuildLogisticsDocument(zeroState,zeroStateResult,stateFilter);
  Check(variable(FormatStateFreightGoods(&zeroStateDocument,0x80000011),"ironroad_state_work_-2147483631_grain")=="50",
        "state keys match native GetIDString signed decimal formatting for high-bit IDs");
  Check(FormatFreightGoods(&selected)==nativeGoods && FormatFreightGoods(&hoverDocument)==nativeGoods,
        "native goods values and shares stay fixed across category selection and temporary hover");
  auto reordered=document;std::reverse(reordered.goods.begin(),reordered.goods.end());
  Check(FormatFreightGoods(&reordered)==nativeGoods,"sorting goods cannot trigger a different native variable payload");
  Check(FormatFreightGoods(nullptr).empty(),"missing native goods input clears rather than fabricates rows");
  auto invalidGoods=document;invalidGoods.synthetic=true;
  Check(FormatFreightGoods(&invalidGoods).empty(),"synthetic rows cannot be published as native game data");
  invalidGoods=document;invalidGoods.goods.push_back(invalidGoods.goods[0]);
  Check(FormatFreightGoods(&invalidGoods).empty(),"ambiguous duplicate keys never select a first goods row");
  invalidGoods=document;invalidGoods.goods[0].key="grain')";
  Check(FormatFreightGoods(&invalidGoods).empty(),"invalid native variable goods keys are rejected");
  invalidGoods=document;invalidGoods.goods[0].freight=INFINITY;
  Check(variable(FormatFreightGoods(&invalidGoods),"ironroad_good_work_grain")=="--" &&
        variable(FormatFreightGoods(&invalidGoods),"ironroad_good_share_grain")=="--",
        "invalid goods work produces unavailable cells, never NaN or a fake zero");
  invalidGoods=document;invalidGoods.allFreight=0;
  for(auto& good:invalidGoods.goods)good.freight=0;
  const auto zeroGoods=FormatFreightGoods(&invalidGoods);
  Check(variable(zeroGoods,"ironroad_good_work_grain")=="0" && variable(zeroGoods,"ironroad_good_share_grain")=="--",
        "known zero work differs from an undefined zero-market percentage");
  Check(selected.intermediaryDemand->target==document.intermediaryDemand->target,
        "presentation filters cannot change Freight intermediary demand");
  Check(FormatFreightDemand(&document)=="11.00 / 7.00 / 4.00",
        "native variable displays intermediary units, not order-distance work");
  Check(FormatFreightDemand(nullptr)=="-- / -- / --","missing native document stays unavailable");
  auto hiddenDemand=document;hiddenDemand.synthetic=true;
  Check(FormatFreightDemand(&hiddenDemand)=="-- / -- / --","synthetic Freight cannot enter native variables");
  hiddenDemand=document;hiddenDemand.intermediaryDemand.reset();
  Check(FormatFreightDemand(&hiddenDemand)=="-- / -- / --","legacy documents cannot fabricate zero demand");
  hiddenDemand=document;hiddenDemand.intermediaryDemand=FreightDemand{};
  Check(FormatFreightDemand(&hiddenDemand)=="0.00 / 0.00 / 0.00","known zero demand remains distinguishable from missing");
  hiddenDemand=document;hiddenDemand.intermediaryDemand->fulfilled=INFINITY;
  Check(FormatFreightDemand(&hiddenDemand)=="-- / -- / --","invalid demand is not shown as live data");
  Check(std::abs(selected.allFreight-70)<1.e-6 && std::abs(selected.filteredFreight-50)<1.e-6 &&
        std::abs(selected.goods[0].share-5./7)<1.e-6,"category freight updates while share denominator remains all market freight");
  selection.SetCategory(GoodsCategory::Industrial);
  Check(BuildFreightView(snapshot,allocated,selection.Filter()).segments.size()==1,"combined categories retain shared physical edge");
  auto stale=snapshot;stale.world=2;
  Check(BuildLogisticsDocument(stale,allocated,filter).world==0,"world changes reject stale UI data");
  filter.search="wheat";
  Check(BuildFreightView(snapshot,allocated,filter).filteredFreight==50,"map filter and list use the same localized search");

  ImGui::CreateContext();auto& io=ImGui::GetIO();io.IniFilename=nullptr;
  io.DisplaySize=ImVec2(760,1100);io.DeltaTime=1.f/60;
  unsigned char* pixels;int w,h;io.Fonts->GetTexDataAsRGBA32(&pixels,&w,&h);
  LogisticsPanel panel;
  auto frame=[&](const LogisticsDocument* doc) {
    ImGui::NewFrame();ImGui::SetNextWindowSize(ImVec2(730,1050));ImGui::SetNextWindowPos(ImVec2(5,5));
    ImGui::Begin("UI verification");panel.Draw(doc,FreightViewKind::Market);ImGui::End();ImGui::Render();
    Check(ImGui::GetDrawData()->TotalVtxCount>0,"actual ImGui panel generates draw data");
  };
  frame(nullptr);frame(&document);panel.RequestGood(1);frame(&document);
  Check(panel.Selection().selectedGood==1,"details open by stable goods ID");
  std::reverse(document.goods.begin(),document.goods.end());frame(&document);
  Check(panel.Selection().selectedGood==1,"sorting/refresh cannot select a different good by row index");
  document.world=2;frame(&document);Check(panel.Selection().selectedGood==-1,"world replacement closes stale detail");
  ImGui::DestroyContext();
  {
    // Wave B UI: FormatDomesticQuote [mix]/[est] tags, priceImpactUnreliable exclusion,
    // landlocked seaCapacity=nullopt, and laSmoothed tooltip wording.
    auto input=snapshot;
    auto trade=std::make_shared<NativeWorldTradeSnapshot>();
    trade->states={{10,1,7},{20,2,7}};
    input.nativeTrade=trade;
    NativeTradeView view;view.world=input.world;view.revision=input.revision;
    view.domesticQuotes[1]={100000,200000000,220000000,190000000,2,0,1,1};
    view.domesticQuotes[2]={100000,200000000,220000000,190000000,2,0,0,2};
    auto tagged=BuildLogisticsDocument(input,view,filter);
    auto taggedRows=FormatFreightGoods(&tagged);
    Check(variable(taggedRows,"ironroad_good_quote_grain").ends_with(" [mix:1] [est:1]"),
          "mixed and estimated quote rows show both [mix:N] and [est:M] tags");
    Check(variable(taggedRows,"ironroad_good_quote_tools").ends_with(" [est:2]"),
          "estimated non-mixed quote rows show [est:N] tag");
    view.domesticQuotes[2]={100000,200000000,220000000,190000000,2,0,2,0};
    auto mixOnly=BuildLogisticsDocument(input,view,filter);
    auto mixOnlyRows=FormatFreightGoods(&mixOnly);
    Check(variable(mixOnlyRows,"ironroad_good_quote_tools").ends_with(" [mix:2]"),
          "mixed-only quote rows show [mix:N] without [est]");
    view.domesticQuotes[1]={100000,200000000,220000000,190000000,2,0,0,0};
    auto untagged=BuildLogisticsDocument(input,view,filter);
    auto untaggedRows=FormatFreightGoods(&untagged);
    Check(variable(untaggedRows,"ironroad_good_quote_grain").find('[')==std::string::npos,
          "exact unmixed quote rows omit tags");

    LogisticsCapacityReport rep;
    StateCapacityOutcome s10;
    s10.state=10;s10.totalCapacity=100;s10.baseCapacity=100;s10.seaCapacity=std::nullopt;
    s10.targetOut=100;s10.fulfilledOut=60;s10.unmet.landCapacityCap=40;
    s10.rawLa=0.6;s10.dampedLa=0.6;s10.priceImpactUnreliable=true;
    s10.finalPriceImpact=0.75;s10.priceDelta=0.75;s10.effectivePriceWeight=0.75;
    rep.states[10]=s10;
    view.capacity=std::make_shared<const LogisticsCapacityReport>(rep);
    FreightFilter uiStateFilter=filter;uiStateFilter.kind=FreightViewKind::State;uiStateFilter.state=10;
    const auto unreliableDoc=BuildLogisticsDocument(input,view,uiStateFilter);
    Check(unreliableDoc.scopeCapacity && !unreliableDoc.scopeCapacity->priceImpactKnown &&
          !unreliableDoc.scopeCapacity->laSmoothed && !unreliableDoc.scopeCapacity->seaCapacity,
          "single unreliable landlocked state marks priceImpactKnown=false, laSmoothed=false, seaCapacity=nullopt");
    const auto uRows=FormatStateFreightGoods(&unreliableDoc,10);
    const auto uEn=variable(uRows,"ironroad_state_access_tip_en_v1");
    const auto uZh=variable(uRows,"ironroad_state_access_tip_v1");
    Check(uEn.find("Price impact -- | Weight --")!=std::string::npos &&
          uZh.find("价格影响 -- | 权重 --")!=std::string::npos &&
          uEn.find("(smoothed)")==std::string::npos &&
          uZh.find("（平滑后）")==std::string::npos &&
          uEn.find("Of which by sea (used / limit)  --")!=std::string::npos &&
          uZh.find("其中海运（已用 / 上限）  --")!=std::string::npos,
          "unreliable unsmoothed landlocked tooltip hides smoothed label and prints -- placeholders");

    StateCapacityOutcome s20;
    s20.state=20;s20.totalCapacity=100;s20.baseCapacity=100;s20.seaCapacity=40.0;
    s20.targetOut=100;s20.fulfilledOut=80;s20.unmet.landCapacityCap=20;
    s20.rawLa=0.8;s20.dampedLa=0.7;s20.priceImpactUnreliable=false;
    s20.finalPriceImpact=0.4;s20.priceDelta=0.2;s20.effectivePriceWeight=0.8;
    trade->previousLa[20]=0.5;
    rep.states[20]=s20;
    view.capacity=std::make_shared<const LogisticsCapacityReport>(rep);
    const auto mixedDoc=BuildLogisticsDocument(input,view,filter);
    Check(mixedDoc.scopeCapacity && mixedDoc.scopeCapacity->priceImpactKnown &&
          mixedDoc.scopeCapacity->laSmoothed &&
          mixedDoc.scopeCapacity->seaCapacity && std::abs(*mixedDoc.scopeCapacity->seaCapacity-40.0)<1e-9 &&
          std::abs(mixedDoc.scopeCapacity->finalPriceImpact-0.4)<1e-9 &&
          std::abs(mixedDoc.scopeCapacity->priceDelta-0.2)<1e-9 &&
          std::abs(mixedDoc.scopeCapacity->effectivePriceWeight-0.8)<1e-9,
          "mixed market excludes unreliable state placeholder and landlocked state from sea and price aggregates");
    const auto mRows=FormatFreightGoods(&mixedDoc);
    Check(variable(mRows,"ironroad_access_tip_en_v1").find("(smoothed)")!=std::string::npos &&
          variable(mRows,"ironroad_access_tip_v1").find("（平滑后）")!=std::string::npos,
          "smoothed LA tooltip includes smoothed label when previousLa exists");
  }
  std::puts("PASS: logistics categories/search/show-hide/back/hover, copied prices/orders/shares, unknown/stale data and actual ImGui list/detail rendering");
}

#include "native_domestic.h"
#include <cstdio>
#include <cstdlib>
using namespace v3;
void Check(bool value,const char* why){if(!value){std::printf("FAIL: %s\n",why);std::exit(1);}}
struct Memory {
  std::map<uint64_t,uint8_t> bytes;bool current=true,mutate=false;unsigned reads=0;
  template<class T>void Put(uint64_t at,T value){for(size_t i=0;i<sizeof(value);++i)bytes[at+i]=((uint8_t*)&value)[i];}
  void Zero(uint64_t at,size_t n){for(size_t i=0;i<n;++i)bytes[at+i]=0;}
  bool Read(uint64_t at,void* out,size_t n){
    for(size_t i=0;i<n;++i){auto p=bytes.find(at+i);if(p==bytes.end())return false;((uint8_t*)out)[i]=p->second;}
    if(at==0x10000000+ProfileValue(0x05c3ef90,0x05c70d70) && mutate)Put<uint64_t>(at,0);
    return true;
  }
};
int main(){
  constexpr uint64_t base=0x10000000,root=0x200000,machine=0x210000,world=0x220000,
      db=0x300000,entries=0x310000,s0=0x320000,s1=0x330000,
      provinceTable=0x360000,p0=0x380000,p1=0x381000,
      landNodes=0x3b0000,landConns=0x3c0000,navalConns=0x3e0000,
      ndefA=0x430000,ndefB=0x430100,cdef=0x440000,crow=0x450000,
      nndefA=0x470000,nndefB=0x470100,ncdef=0x480000,ncrow=0x490000,
      key=(uint64_t(200)<<35)|(uint64_t(100)<<6),nkey=(uint64_t(0x8493e0)<<35)|(uint64_t(0x800064)<<6)|3,
      strip=0x100000000,nstrip=0x100000001;
  constexpr uint32_t first=0xab000001,second=0xcd000002;
  Memory good;
  good.Put<uint64_t>(base+ProfileValue(0x05c0dcb8,0x05c3fa90),db);good.Put<uint64_t>(db+0x20,entries);good.Put<uint32_t>(db+0x2c,3);
  good.Zero(entries,48);good.Put<uint64_t>(entries+24,s0);good.Put<uint64_t>(entries+40,s1);
  for(auto [object,id]:{std::pair{s0,first},std::pair{s1,second}}){
    good.Put<uint64_t>(object,base+ProfileValue(0x046e3868,0x0470d468));good.Put<uint32_t>(object+8,id);
    good.Zero(object+0x80,0x30);good.Zero(object+0xd0,0x30);
  }
  good.Put<uint64_t>(s0+0xd8,0x340000);good.Put<uint32_t>(s0+0xe0,2);good.Put<uint32_t>(s0+0xe4,2);
  good.Put<uint64_t>(s0+0xf0,1);good.Put<int64_t>(0x340000,1234500);good.Put<int64_t>(0x340008,-100);
  // Empty but valid shipping database: no lanes.
  good.Put<uint64_t>(base+ProfileValue(0x05c79f50,0x05cac018),0x350000);good.Put<uint64_t>(0x350000,base+ProfileValue(0x0473f300,0x04758b30));
  good.Put<uint64_t>(0x350020,0x351000);good.Put<uint32_t>(0x35002c,0);good.Put<uint32_t>(0x35003c,0);
  good.Put<uint64_t>(base+ProfileValue(0x05c3ef90,0x05c70d70),root);good.Put<uint64_t>(root,base+ProfileValue(0x04689518,0x046b16e8));
  good.Put<uint64_t>(root+0x608,machine);good.Put<uint64_t>(machine,base+ProfileValue(0x04756690,0x0476fd80));
  good.Put<uint64_t>(machine+0x120,world);good.Put<uint64_t>(world,base+ProfileValue(0x046b7e30,0x046e1030));
  good.Put<uint64_t>(machine+0xb0,provinceTable);good.Put<uint32_t>(machine+0xb8,3);good.Put<uint32_t>(machine+0xbc,3);
  good.Put<uint64_t>(provinceTable+8,p0);good.Put<uint64_t>(provinceTable+16,p1);
  good.Zero(p0,0x28);good.Zero(p1,0x28);
  good.Put<uint64_t>(p0,base+ProfileValue(0x046d4610,0x046fd0d0));good.Put<uint32_t>(p0+0x18,first);
  good.Put<uint64_t>(p1,base+ProfileValue(0x046d4610,0x046fd0d0));good.Put<uint32_t>(p1+0x18,second);
  // NTravelNetwork manager and its land/naval containers.
  good.Put<uint64_t>(world+0x5028,base+ProfileValue(0x046da8c0,0x046ff330));
  good.Put<uint64_t>(world+0x5028+0x10,landNodes);good.Put<uint32_t>(world+0x5028+0x18,2);good.Put<uint32_t>(world+0x5028+0x1c,0);
  good.Put<uint64_t>(world+0x5028+0x28,crow);good.Put<uint32_t>(world+0x5028+0x30,1);good.Put<uint32_t>(world+0x5028+0x34,1);
  good.Put<uint64_t>(world+0x5028+0x58,ncrow);good.Put<uint32_t>(world+0x5028+0x60,1);good.Put<uint32_t>(world+0x5028+0x64,1);
  good.Put<uint64_t>(world+0x5028+0x20,1);good.Put<uint64_t>(world+0x5028+0x38,1);good.Put<uint64_t>(world+0x5028+0x68,1);
  good.Zero(landNodes,0x60);good.Zero(crow,0x40);good.Zero(ncrow,0x40);
  good.Zero(cdef,0x28);good.Zero(ncdef,0x28);
  good.Zero(ndefA,0x38);good.Zero(ndefB,0x38);good.Zero(nndefA,0x38);good.Zero(nndefB,0x38);
  // Node definitions: anchors, provinces and (for land) the primary hub bit.
  good.Put<uint32_t>(ndefA+4,1);good.Put<uint32_t>(ndefA+8,100);good.Put<uint16_t>(ndefA+0xc,1);good.Put<uint16_t>(ndefA+0xe,0xffff);
  good.Put<uint32_t>(ndefB+8,200);good.Put<uint16_t>(ndefB+0xc,2);good.Put<uint16_t>(ndefB+0xe,0xffff);
  good.Put<uint32_t>(cdef+4,1);good.Put<uint64_t>(cdef+8,ndefA);good.Put<uint64_t>(cdef+0x10,ndefB);good.Put<uint64_t>(cdef+0x20,key);
  good.Put<uint32_t>(crow,0x1000);good.Put<uint64_t>(crow+8,cdef);
  good.Put<uint64_t>(landNodes+8,ndefA);good.Put<uint64_t>(landNodes+0x30+8,ndefB);
  // Naval port-access connection: type 5, spline key type 3, linked land province 2.
  good.Put<uint32_t>(nndefA+4,0x200);good.Put<uint32_t>(nndefA+8,0x800064);good.Put<uint16_t>(nndefA+0xc,1);good.Put<uint16_t>(nndefA+0xe,2);
  good.Put<uint32_t>(nndefB+4,0x80);good.Put<uint32_t>(nndefB+8,0x8493e0);good.Put<uint16_t>(nndefB+0xc,1);good.Put<uint16_t>(nndefB+0xe,0xffff);
  good.Put<uint32_t>(ncdef+4,5);good.Put<uint64_t>(ncdef+8,nndefA);good.Put<uint64_t>(ncdef+0x10,nndefB);good.Put<uint64_t>(ncdef+0x20,nkey);
  good.Put<uint32_t>(ncrow,0x2000);good.Put<uint64_t>(ncrow+8,ncdef);
  NativeSplineNetwork network;network.width=999;network.height=777;
  network.points={{100,{2.2f,3.4f}},{200,{5.1f,6.9f}},{0x800064,{7.0f,8.0f}},{0x8493e0,{9.0f,10.0f}}};
  network.strips={{strip,{100,200}},{nstrip,{0x800064,0x8493e0}}};
  network.connections={{key,{strip}},{nkey,{nstrip}}};
  std::vector<NativeStateEconomy> states={{first,UINT32_MAX,7},{second,UINT32_MAX,7}};std::string error;
  auto run=[&](Memory& memory){return DecodeNativeDomesticSources(
      [&](auto a,auto p,auto n){return memory.Read(a,p,n);},base,states,2,network,[&]{return memory.current;},&error);};
  auto copy=run(good);
  {
    int headers=0;
    auto measured=[&](uint64_t a,void* p,size_t n){
      if(a>=world+0x5028+0x28 && a<world+0x5028+0x40)++headers;
      return good.Read(a,p,n);
    };
    Check(DecodeNativeDomesticSources(measured,base,states,2,network,[]{return true;}) && headers==2,
          "read the complete land array header once and recheck it once");
    headers=0;
    EconomyReadWindow batch(measured);
    const EconomyReadWindow::Section section{batch};
    Check(DecodeNativeDomesticSources(section,base,states,2,network,[]{return true;}) &&
          batch.Unchanged() && headers==2,"combined snapshot rechecks pure domestic values only once");
    good.bytes[world+0x5028+0x3f]^=1;
    Check(!batch.Unchanged(),"outer validation covers the final byte of the header");
    good.bytes[world+0x5028+0x3f]^=1;
  }
  if(!copy)std::printf("reason: %s\n",error.c_str());
  Check(copy && copy->orders.size()==1 && copy->orders[0].state==first && copy->orders[0].production==12345 &&
      copy->orders[0].region==UINT32_MAX,"current local orders preserve full states and explicit scale without derived map");
  Check(copy && copy->land.size()==1 && copy->land[0].source==first && copy->land[0].destination==second &&
      copy->land[0].spline==key && copy->land[0].type==2,"current original province/state endpoints bind full native spline key");
  Check(copy && copy->portTransfers.size()==1 && copy->portTransfers[0].state==second &&
      copy->portTransfers[0].anchors==std::array<uint32_t,2>{0x800064,0x8493e0} &&
      copy->portTransfers[0].spline==nkey,"port access binds the linked land province and both current anchors");
  Check(copy && copy->landHubs==std::map<uint32_t,std::vector<uint32_t>>{{first,{100}}},
      "primary land hub uses the current node role bit and exact control");
  {
    constexpr uint64_t lane=0x500000,countryDb=0x510000,countries=0x511000,country=0x520000,
        ports=0x530000,straitDb=0x540000,straits=0x541000,strait=0x550000,definition=0x560000;
    constexpr uint32_t laneId=0xab000000,countryId=0x12000000,straitId=0x34000000;
    auto sea=good;
    sea.Put<uint32_t>(0x35002c,1);sea.Put<uint32_t>(0x35003c,1);sea.Zero(0x351000,16);
    sea.Put(0x351004,laneId);sea.Put(0x351008,lane);sea.Zero(lane,0x68);
    sea.Put(lane,base+ProfileValue(0x0469dee0,0x046c6038));sea.Put(lane+8,laneId);
    sea.Put(lane+0x10,base+ProfileValue(0x04689f88,0x046b21b8));sea.Put(lane+0x18,countryId);
    sea.Put(lane+0x48,first);sea.Put(lane+0x4c,second);
    sea.Put(base+ProfileValue(0x05c0c460,0x05c3e220),countryDb);
    sea.Put(countryDb+0x20,countries);sea.Put<uint32_t>(countryDb+0x2c,1);sea.Put(countries+8,country);
    sea.Put(country,base+ProfileValue(0x046b8c80,0x046e1f80));sea.Put(country+0x18,countryId);
    sea.Zero(country+0x3a0,0x18);sea.Put(country+0x3a0,ports);sea.Put(ports,laneId);
    sea.Put<uint32_t>(country+0x3a8,1);sea.Put<uint32_t>(country+0x3ac,1);
    auto local=run(sea);
    Check(local && local->shipping.lanes.size()==1 && local->shipping.lanes[0].id==laneId,
        "a domestic shipping lane must be present in the current country's port roster");
    auto stale=sea;stale.Put<uint32_t>(ports,0);
    Check(!run(stale),"matching slot with obsolete lane generation rejected");
    sea.Put(base+ProfileValue(0x05c7a300,0x05cac3d0),straitDb);
    sea.Put(straitDb,base+ProfileValue(0x0474f3f8,0x04768ae8));sea.Put(straitDb+0x20,straits);
    sea.Put<uint32_t>(straitDb+0x2c,1);sea.Put(straits+8,strait);
    sea.Put(strait,base+ProfileValue(0x046f4288,0x0471cea8));sea.Put(strait+8,straitId);
    sea.Put(strait+0x120,definition);sea.Put(strait+0x128,std::array<uint8_t,4>{1,0,0,1});
    sea.Put(definition,base+ProfileValue(0x047ac5e8,0x047d5408));sea.Put<uint32_t>(definition+0x10,5);
    sea.Put(definition+0x44,std::array<uint16_t,2>{10,20});sea.Put<uint8_t>(definition+0x4b,1);
    NativeWorldTradeSnapshot trade;
    trade.straits.push_back({straitId,{10,20},{},5,{1,0,0,1},1});
    int calls=0;
    auto access=[&](bool stable){calls=0;return DecodeDomesticStraitAccess(
        [&](auto a,auto p,auto n){return sea.Read(a,p,n);},base,*local,trade,[&]{return sea.current;},
        [&](uint64_t s,uint64_t c)->std::optional<bool>{
          Check(s==strait && c==country,"only the current strait and country reach the callback");
          return ++calls==1 || stable;
        });};
    auto allowed=access(true);
    Check(allowed && allowed->at(countryId)==std::vector<uint32_t>{straitId} && calls==2,
        "passage check uses the same 1.15 strait layout as world trade");
    Check(!access(false) && calls==2,"a changed passage decision rejects the copy");
    sea.Put<uint8_t>(strait+0x128,0);
    Check(!access(true) && !calls,"stale controls rejected before the passage callback");
  }
  {
    auto direct=good;
    direct.Put<uint64_t>(cdef+0x20,UINT64_MAX);direct.Put<int64_t>(cdef+0x18,700000);
    direct.Put<uint32_t>(crow,0);direct.Put<uint8_t>(crow+4,2);
    direct.Put<uint64_t>(crow+0x28,0x4c0000);direct.Put<uint32_t>(crow+0x30,1);
    direct.Put<uint32_t>(crow+0x34,1);direct.Put<uint32_t>(0x4c0000,9);
    direct.Put<uint32_t>(world+0x5028+0x1c,2);
    direct.Put<uint32_t>(ndefB,1);direct.Put<uint32_t>(ndefB+8,0x1fffffff);
    direct.Put<std::array<int64_t,2>>(ndefA+0x10,{200000,300000});
    direct.Put<std::array<int64_t,2>>(ndefB+0x10,{500000,600000});
    direct.Put<uint16_t>(landNodes+6,1);direct.Put<uint64_t>(landNodes+8,ndefA);
    direct.Put<uint32_t>(landNodes+0x30,1);direct.Put<uint16_t>(landNodes+0x36,2);
    direct.Put<uint64_t>(landNodes+0x38,ndefB);
    direct.Put<uint64_t>(crow+0x10,landNodes);direct.Put<uint64_t>(crow+0x18,landNodes+0x30);
    auto owned=run(direct);
    Check(owned && owned->land.size()==1 && owned->land[0].spline==UINT64_MAX,
        "original keyless ground connection remains part of current domestic connectivity");
    Check(owned->land[0].direct && owned->land[0].direct->anchors==std::array<uint64_t,2>{100,kNativeAnonymousLandNode|1} &&
        owned->land[0].direct->distanceFixed==700000 &&
        owned->land[0].direct->positions[1]==std::array<int64_t,2>{500000,600000},
        "anonymous waypoint keeps its current node identity and exact original position/distance");
    auto unreferenced=direct;unreferenced.Put<uint32_t>(crow+0x34,0);
    auto restricted=run(unreferenced);
    Check(restricted && restricted->land.empty(),"endpoint-area-only native connection cannot grant unrestricted transit");
    auto bad=[&](auto change){auto value=direct;change(value);return !run(value);};
    Check(bad([&](auto& m){m.template Put<uint32_t>(crow+0x30,0);}),"corridor reference bounds rejected");
    Check(bad([&](auto& m){m.template Put<uint64_t>(crow+0x28,0);}),"missing corridor reference buffer rejected");
    Check(bad([&](auto& m){m.template Put<uint64_t>(crow+0x18,landNodes);}),"anonymous node must match its current runtime array slot");
    Check(bad([&](auto& m){m.template Put<int64_t>(cdef+0x18,-1);}),"negative original ground distance rejected");
    auto anonymous=direct;anonymous.Put<uint32_t>(ndefA+8,0x1fffffff);
    auto skipped=run(anonymous);
    Check(skipped && skipped->land.size()==1 && skipped->landHubs.empty(),
        "anonymous role-1 waypoints are not injection points; the corridor itself stays modeled");
    auto strait=direct;strait.Put<uint8_t>(cdef+4,8);auto excluded=run(strait);
    Check(excluded && excluded->land.empty(),"a registered keyless strait is not an unrestricted ground road");
  }
  {
    auto access=good;
    constexpr uint64_t navalNode=0x4a0000,accessDef=0x4b0000;
    access.Put<uint32_t>(world+0x5028+0x1c,2);
    access.Put<uint64_t>(world+0x5028+0x40,navalNode);
    access.Put<uint32_t>(world+0x5028+0x48,1);access.Put<uint32_t>(world+0x5028+0x4c,1);
    access.Put<uint64_t>(world+0x5028+0x50,1);access.Put<uint32_t>(world+0x5028+0x60,2);
    access.Put<uint32_t>(world+0x5028+0x64,2);
    access.Zero(navalNode,0x30);access.Zero(ncrow+0x40,0x40);access.Zero(accessDef,0x28);
    access.Put<uint32_t>(ndefB,1);access.Put<uint16_t>(ndefB+4,2);
    access.Put<std::array<int64_t,2>>(ndefB+0x10,{500000,600000});
    access.Put<std::array<int64_t,2>>(nndefA+0x10,{700000,800000});
    access.Put<uint32_t>(landNodes+0x30,1);access.Put<uint16_t>(landNodes+0x36,2);
    access.Put<uint64_t>(landNodes+0x38,ndefB);
    access.Put<uint16_t>(navalNode+6,1);access.Put<uint64_t>(navalNode+8,nndefA);
    access.Put<uint32_t>(accessDef,1);access.Put<uint8_t>(accessDef+4,6);
    access.Put<uint64_t>(accessDef+8,ndefB);access.Put<uint64_t>(accessDef+0x10,nndefA);
    access.Put<int64_t>(accessDef+0x18,700000);access.Put<uint64_t>(accessDef+0x20,UINT64_MAX);
    access.Put<uint32_t>(ncrow+0x40,1);access.Put<uint8_t>(ncrow+0x44,5);
    access.Put<uint64_t>(ncrow+0x48,accessDef);
    access.Put<uint64_t>(ncrow+0x50,landNodes+0x30);access.Put<uint64_t>(ncrow+0x58,navalNode);
    auto owned=run(access);
    Check(owned && owned->portAccess.size()==1 && owned->portAccess[0].state==second &&
        owned->portAccess[0].anchors==std::array<uint32_t,2>{200,0x800064} &&
        owned->portAccess[0].positions[0]==std::array<int64_t,2>{500000,600000} &&
        owned->portAccess[0].distanceFixed==700000,
        "keyless access copies the actual physical port, naval endpoint and original distance");
    auto hubAccess=access;hubAccess.Put<uint16_t>(ndefB+4,1);
    auto hubOwned=run(hubAccess);
    Check(hubOwned && hubOwned->portAccess.size()==1 &&
        hubOwned->portAccess[0].anchors==std::array<uint32_t,2>{200,0x800064},
        "the state's own primary hub is a witnessed landing role");
    auto standalone=access;
    constexpr uint64_t soloDef=0x4c0000;
    for(size_t i=0;i<0x38;++i)standalone.bytes[soloDef+i]=standalone.bytes[ndefB+i];
    standalone.Put<uint32_t>(world+0x5028+0x18,3);standalone.Put<uint32_t>(world+0x5028+0x1c,3);
    standalone.Zero(landNodes+0x60,0x30);
    standalone.Put<uint32_t>(soloDef,2);standalone.Put<uint16_t>(soloDef+4,1);standalone.Put<uint32_t>(soloDef+8,300);
    standalone.Put<uint32_t>(landNodes+0x60,2);standalone.Put<uint16_t>(landNodes+0x66,2);standalone.Put<uint64_t>(landNodes+0x68,soloDef);
    standalone.Put<uint64_t>(accessDef+8,soloDef);standalone.Put<uint64_t>(ncrow+0x50,landNodes+0x60);
    auto standaloneCopy=run(standalone);
    Check(bool(standaloneCopy),"isolated role1 is a valid current node");
    Check(standaloneCopy->landHubs.count(second) && standaloneCopy->landHubs.at(second)==std::vector<uint32_t>{300},
        "a standalone witnessed landing hub registers its own supply/demand injection point");
    auto anonymousHub=standalone;anonymousHub.Put<uint32_t>(nndefA+8,0x1fffffff);
    anonymousHub.Put<uint8_t>(ncdef+4,0); // anonymous naval node has no authored port spline
    auto anonymousCopy=run(anonymousHub);
    Check(anonymousCopy && anonymousCopy->portAccess.empty() && anonymousCopy->orders==owned->orders,
        "current anonymous naval landing nodes do not reject unrelated quantity data");
    auto building=access;building.Put<uint16_t>(ndefB+4,64);
    auto buildingOwned=run(building);
    Check(buildingOwned && buildingOwned->portAccess.empty() && buildingOwned->portTransfers.size()==1,
        "non-port non-hub landing roles stay out of the port model");
    auto bad=[&](auto change){auto value=access;change(value);return !run(value);};
    Check(bad([&](auto& m){m.template Put<uint64_t>(ncrow+0x50,navalNode);}),
        "access cannot substitute a node from the other current array");
    Check(bad([&](auto& m){m.template Put<uint64_t>(landNodes+0x38,ndefA);}),
        "access runtime definition must match its referenced definition");
    Check(bad([&](auto& m){m.template Put<uint32_t>(ndefB,2);}),
        "out-of-bounds current access node rejected");
    Check(bad([&](auto& m){m.template Put<int64_t>(accessDef+0x18,-1);}),
        "negative original access distance rejected");
    // Live role-1 rows carry flag bits 0x401/0xc01 (R245 evidence); the model
    // masks the low bits, so every variant is the state's own landing point.
    for(uint16_t hubRole:{uint16_t(1),uint16_t(0x401),uint16_t(0xc01)}){
      auto hub=access;hub.Put<uint16_t>(ndefB+4,hubRole);
      auto hubOwned=run(hub);
      Check(hubOwned && hubOwned->portAccess.size()==1 &&
          hubOwned->portAccess[0].anchors==std::array<uint32_t,2>{200,0x800064},
          "the state's own primary hub is a witnessed landing role");
    }
    for(uint16_t role:{0x404,0xc04,0x408,0xc08,0x410,0xc10,0x420,0x440,0xc40}){
      auto other=access;other.Put<uint16_t>(ndefB+4,role);
      auto filtered=run(other);
      Check(filtered && filtered->portAccess.empty() && filtered->portTransfers.size()==1 &&
          filtered->land.size()==1 && filtered->orders==owned->orders,
          "actual non-port land/sea connections cannot reject unrelated current port and goods data");
    }
    auto reversed=access;
    reversed.Put<uint64_t>(accessDef+8,nndefA);reversed.Put<uint64_t>(accessDef+0x10,ndefB);
    reversed.Put<uint64_t>(ncrow+0x50,navalNode);reversed.Put<uint64_t>(ncrow+0x58,landNodes+0x30);
    auto reverseCopy=run(reversed);
    Check(reverseCopy && reverseCopy->portAccess==owned->portAccess,
        "current port access roles bind the actual land endpoint in either array order");
    Check(bad([&](auto& m){m.template Put<uint16_t>(nndefA+4,0x80);}),
        "sea-region node cannot impersonate the linked naval endpoint");
    Check(bad([&](auto& m){m.template Put<uint64_t>(accessDef+0x20,key);}),
        "keyless access cannot silently replace an authored connection");
  }
  {
    auto rail=good;rail.Put<uint32_t>(cdef+4,2);rail.Put<uint64_t>(cdef+0x20,(uint64_t(200)<<35)|(uint64_t(100)<<6)|1);
    auto unbuilt=run(rail);Check(unbuilt && unbuilt->land.empty() && unbuilt->builtRails.empty(),
        "unbuilt rail row is not admitted as a road or built rail");
    rail.Put<uint16_t>(crow+4,4);
    auto built=run(rail);Check(built && built->builtRails.size()==1 && built->land.size()==1 && built->land[0].type==4,
        "row flag 4 is the current built-rail marker");
  }
  {
    auto reversed=good;reversed.Put<uint32_t>(ndefA+8,200);reversed.Put<uint32_t>(ndefB+8,100);
    auto owned=run(reversed);
    Check(owned && owned->land.size()==1 && !owned->land[0].forward &&
        owned->landHubs.at(first)==std::vector<uint32_t>{200},
        "land direction follows the spline key when the definition endpoints are reversed");
    reversed.bytes.clear();Check(owned->land[0].spline==key && owned->landHubs.at(first)==std::vector<uint32_t>{200},
        "owned land and hub copies survive engine source destruction");
  }
  {
    // Two role-1 hubs of one state (province-swap worlds) both register and
    // sort by anchor instead of refusing the whole snapshot.
    auto twin=good;twin.Put<uint32_t>(ndefB+4,1);twin.Put<uint16_t>(ndefB+0xc,1);
    auto twinCopy=run(twin);
    Check(twinCopy && twinCopy->landHubs==std::map<uint32_t,std::vector<uint32_t>>{{first,{100,200}}},
        "several witnessed primary hubs of one state all register in ascending order");
  }
  auto rejected=[&](auto change,const char* why){auto m=good;change(m);Check(!run(m),why);};
  rejected([&](auto& m){m.template Put<uint32_t>(provinceTable+16,0);},"unknown province endpoint rejected");
  rejected([&](auto& m){m.template Put<uint32_t>(p1+0x18,0x999);},"province state outside roster rejected");
  rejected([&](auto& m){m.template Put<uint64_t>(cdef+0x20,(uint64_t(200)<<35)|(uint64_t(101)<<6));},
      "spline key endpoints must match the current node anchors");
  rejected([&](auto& m){m.template Put<uint32_t>(ncdef+4,5);m.template Put<uint64_t>(ncdef+0x20,key);},
      "port access key type must be the current naval category");
  rejected([&](auto& m){m.template Put<uint16_t>(nndefB+0xe,1);},"two linked land provinces are ambiguous");
  rejected([&](auto& m){m.template Put<uint32_t>(world+0x5028,base);},"unknown travel manager rejected");
  auto retired=good;retired.current=false;Check(!run(retired),"retired sources rejected");
  auto mutated=good;mutated.mutate=true;Check(!run(mutated),"input mutation during copy rejected");
  std::printf("PASS: 1.15 domestic sources — counters, land/rail rows, hubs, port access and fail-closed bounds\n");
  return 0;
}

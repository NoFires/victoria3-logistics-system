#pragma once
#include "native_economy.h"
#include "profile.h"
#include "native_shipping.h"
#include "native_state_capacity.h"
#include <algorithm>
#include <map>
#include <set>

namespace v3 {
inline constexpr uint32_t kRvaTradeStraitDatabase=ProfileValue(0x05c7a300,0x05cac3d0);
inline constexpr uint32_t kRvaTradeStraitDatabaseVtable=ProfileValue(0x0474f3f8,0x04768ae8);
inline constexpr uint32_t kRvaTradeStraitVtable=ProfileValue(0x046f4288,0x0471cea8);
inline constexpr uint32_t kRvaTradeStraitDefinitionVtable=ProfileValue(0x047ac5e8,0x047d5408);
struct NativeTradePath {
  std::vector<NativeProvinceRange> provinces;
  std::vector<uint32_t> straits;
  int64_t distanceFixed=0;
};
struct NativeTradeDestination {
  uint32_t state=0;
  // Alternatives are NOT current shipments. The native selector must choose
  // one in the verified adapter scope before a formal view can consume it.
  std::vector<NativeTradePath> candidates;
  std::optional<uint32_t> selected;
};
struct NativeTradeGroup {
  uint32_t anchor=0;
  std::vector<uint32_t> states;
  std::vector<NativeTradeDestination> destinations;
};
inline constexpr int64_t kNativeTradeQuantityScale=100000;
struct NativeTradeAmount {uint32_t good=0;int64_t valueFixed=0;};
struct NativeStateTradePair {
  uint32_t source=0,destination=0;
  // Original exports tooltip 01962ED0 queries source+18 with destination's
  // primary handle (+8). Table owner exports to its peer, not the reverse.
  // Preserve 1e5 quantities; totals/merchant marine/treaty terms are not these
  // detailed records. No assumption about the common subobject's +8 ID.
  std::vector<NativeTradeAmount> goods;
  std::optional<uint32_t> selectedPath; // 1.15.3 route choice belongs to the trading peer
};
struct NativeTradeStrait {
  uint32_t id=0;
  std::array<uint16_t,2> seaProvinces{};
  std::array<uint8_t,2> tariffModes{}; // not canal-open flags
  uint32_t definition=UINT32_MAX; // definition ID is not this runtime handle
  std::array<uint8_t,4> accessControls{}; // raw original +A8..AB, not per-country permission
  uint8_t canalDefinition=0; // raw original definition +4B
};
struct NativeSplineNetwork;
struct NativeSeaGeography;
inline constexpr uint64_t kNativeAnonymousLandNode=uint64_t(1)<<32;
struct NativeDirectLandLeg {
  std::array<uint64_t,2> anchors{}; // authored control or tagged current land-node index
  std::array<std::array<int64_t,2>,2> positions{}; // original definition, fixed1e5
  int64_t distanceFixed=0;
  bool operator==(const NativeDirectLandLeg&)const=default;
};
struct NativeLandConnection {
  uint32_t id=0,source=0,destination=0,type=0;
  uint64_t spline=0; // current definition's full native connection key
  bool forward=true; // definition origin follows the native connection key
  std::optional<NativeDirectLandLeg> direct; // original keyless leg with current corridor references
  bool operator==(const NativeLandConnection&)const=default;
};
struct NativePortTransfer {
  uint32_t id=0,state=0;
  std::array<uint32_t,2> anchors{}; // original definition from/to, not guessed port suffixes
  // 1.15.0 original port-access connections carry a real spline key; the old
  // keyless cumulative path is gone. Geometry is resolved from the current
  // spline network by this key.
  uint64_t spline=0;
  bool forward=true;
  bool operator==(const NativePortTransfer&)const=default;
};
struct NativePortAccess {
  uint32_t id=0,state=0;
  std::array<uint32_t,2> anchors{}; // witnessed land port or primary hub -> naval port
  std::array<std::array<int64_t,2>,2> positions{}; // original definition, fixed1e5
  int64_t distanceFixed=0;
  bool operator==(const NativePortAccess&)const=default;
};
struct NativeDomesticSources {
  std::vector<StateOrders> orders; // copied local counters, milli-orders; region unused
  NativeShippingSnapshot shipping;
  std::vector<NativeLandConnection> land;
  std::vector<NativeLandConnection> localLand; // current usable intra-state links, not self shipments
  std::map<uint32_t,std::vector<uint32_t>> landHubs; // full owning state -> witnessed primary land controls, ascending
  std::vector<NativePortTransfer> portTransfers; // current original port-access splines
  std::vector<NativePortAccess> portAccess; // current original keyless kind6 cross-network legs
  std::vector<NativeLandConnection> builtRails; // current built rail rows (1.15 row flag 4)
  // Optional owned original per-country passage results, using full handles.
  // No engine pointers escape the capture window.
  std::optional<std::map<uint32_t,std::vector<uint32_t>>> straitAccess;
  // BindNativeLaneAccess output, keyed by full lane handle, not country. The
  // capture producer is not enabled yet; an engaged empty map is known empty.
  std::optional<std::map<uint32_t,std::vector<uint32_t>>> laneStraitAccess;
};
// (Market, sorted connected states) -> good -> buyer share in 1e5 units.
using NativeBuyerShares=std::map<std::pair<uint32_t,std::vector<uint32_t>>,std::map<uint32_t,int64_t>>;
struct NativeWorldTradeSnapshot {
  std::vector<NativeStateEconomy> states;
  // Current CMarketArea+48, exactly as01221F180/013C4E70 use it. UINT32_MAX
  // means no current area/center. Cached group representatives can be stale.
  std::map<uint32_t,uint32_t> centers;
  std::vector<NativeTradeGroup> groups;
  std::vector<NativeStateTradePair> statePairs;
  // Independent counters on 1.15.1 only. Preserve raw peer handles even
  // when the route cache has no matching representative.
  std::vector<NativeStateTradePair> groupPairs;
  bool hasGroupedExports=true; // CState +0x8c0 was repurposed in 1.15.3
  std::vector<NativeTradeStrait> straits;
  std::shared_ptr<const NativeSplineNetwork> geometry;
  std::shared_ptr<const NativeSeaGeography> seaGeography;
  std::shared_ptr<const NativeDomesticSources> domestic;
  std::vector<NativeStateCapacitySnapshot> stateCapacities;
  LogisticsCapacityParams capacityParams;
  std::map<uint32_t,double> previousLa;
  NativeBuyerShares previousShares;
};

using NativeTradeSelector=std::function<uint64_t(uint64_t,uint32_t,uint32_t,uint64_t)>;

// Exact 1.15.x cached world-market paths and detailed state trade records.
// Caller owns the verified native access scope. No allocation solver or
// geometry inference runs here. Optional adapter-only callbacks invoke the
// verified original full path getter and per-state hub getter while the caller
// still owns the scope; their results are range-checked before publication.
// Without them, multiple alternatives remain explicitly unselected and trade
// centers fall back to the copied group roster.
template<class Reader,class Current>
std::optional<NativeWorldTradeSnapshot> DecodeNativeWorldTrade(const Reader& reader,uint64_t module,
    const std::vector<NativeStateEconomy>& states,uint32_t goodCount,const Current& current,
    const NativeTradeSelector& select={},std::string* error=nullptr,
    const std::function<std::optional<uint32_t>(uint64_t)>& selectHub={}) {
  auto fail=[&](const char* why)->std::optional<NativeWorldTradeSnapshot>{if(error)*error=why;return {};};
  if(!current() || !module || module>UINT64_MAX-ProfileValue(0x05c7bf40,0x05cadda8) || states.empty() ||
     states.size()>65536 || !goodCount || goodCount>128)return fail("missing current world trade identity");
  EconomyReadWindow window(reader);
  GoodsMemoryReader read=[&](uint64_t a,void* p,size_t n){return window.Read(a,p,n);};
  auto field=[&](uint64_t p,uint64_t off,auto& value){return p && off<=UINT64_MAX-p && read(p+off,&value,sizeof(value));};
  auto u64=[](const auto& bytes,size_t at){uint64_t n=0;std::memcpy(&n,bytes.data()+at,8);return n;};
  auto u32=[](const auto& bytes,size_t at){uint32_t n=0;std::memcpy(&n,bytes.data()+at,4);return n;};
  auto u16=[](const auto& bytes,size_t at){uint16_t n=0;std::memcpy(&n,bytes.data()+at,2);return n;};
  std::unordered_map<uint32_t,uint64_t> objects;
  for(const auto& state:states){
    const auto object=ReadNativeStateObject(read,module,state.id);
    if(!object || object>UINT64_MAX-0x8c0 || !objects.emplace(state.id,object).second)return fail("invalid world trade state roster");
  }
  constexpr size_t groupStride=ProfileValue(0x48,0x70);
  constexpr bool perCountry=ProfileValue(0,1);
  NativeWorldTradeSnapshot result;
  result.hasGroupedExports=!perCountry;
  result.states=states;
  if(selectHub){
    // Original per-state current world-market hub, not the market area's old
    // scalar center. DA2500 checks the area's active hub list first, then the
    // state's selected and nearest cache entries, then its native fallback.
    uint64_t areaDb=0,areaEntries=0;uint32_t areaSlots=0;
    if(!field(module,ProfileValue(0x05c7bf40,0x05cadda8),areaDb) || !field(areaDb,0x20,areaEntries) ||
       !field(areaDb,0x2c,areaSlots) || areaSlots>65536)return fail("invalid current trade area database");
    std::map<uint32_t,std::vector<uint32_t>> areaHubs;
    for(const auto& state:states){
      uint32_t areaId=UINT32_MAX,center=UINT32_MAX;
      if(!field(objects.at(state.id),ProfileValue(0xb78,0xb50),areaId))return fail("unreadable current state trade area");
      if(areaId!=UINT32_MAX){
        auto found=areaHubs.find(areaId);
        if(found==areaHubs.end()){
          uint64_t area=0,type=0;uint32_t id=UINT32_MAX,generation=0;
          if((areaId&0xffffff)>=areaSlots || !field(areaEntries,uint64_t(areaId&0xffffff)*16+8,area) ||
             !field(areaEntries,uint64_t(areaId&0xffffff)*16+4,generation) || generation!=(areaId&0xff000000) ||
             !field(area,0,type) || type!=module+ProfileValue(0x046a01d8,0x046c8390) || !field(area,8,id) || id!=areaId ||
             area>UINT64_MAX-0x78)return fail("invalid current trade area identity");
          std::array<uint8_t,0x18> header{};
          if(!read(area+0x60,header.data(),header.size()) || u32(header,12)>u32(header,8) || u32(header,8)>65536)
            return fail("invalid current active world hub bounds");
          std::vector<uint32_t> hubs(u32(header,12));std::set<uint32_t> unique;
          if(!hubs.empty() && !read(u64(header,0),hubs.data(),hubs.size()*4))return fail("unreadable current active world hubs");
          for(uint32_t hub:hubs)if(!objects.count(hub) || !unique.insert(hub).second)
            return fail("invalid current active world hub handle");
          found=areaHubs.emplace(areaId,std::move(hubs)).first;
        }
        const auto& hubs=found->second;
        auto active=[&](uint32_t hub){return std::find(hubs.begin(),hubs.end(),hub)!=hubs.end();};
        uint32_t selected=UINT32_MAX,nearest=UINT32_MAX,cached=UINT32_MAX;
        if(!hubs.empty()){
          if(!field(objects.at(state.id),ProfileValue(0xf48,0xf20),selected) || !field(objects.at(state.id),ProfileValue(0xb7c,0xb54),nearest))
            return fail("unreadable current per-state world hubs");
          if(active(selected))cached=selected;
          else if(active(nearest))cached=nearest;
        }
        if(!current())return fail("retired world hub selection");
        const auto chosen=selectHub(objects.at(state.id));
        if(!chosen)return fail("original current world hub unavailable");
        center=*chosen;
        if(cached!=UINT32_MAX && center!=cached)return fail("original world hub differs from current cache branch");
        if((center==UINT32_MAX)!=hubs.empty() || (center!=UINT32_MAX && !active(center)))
          return fail("selected world hub is not currently active");
      }else{
        if(!current())return fail("retired world hub selection");
        const auto chosen=selectHub(objects.at(state.id));
        if(!chosen || *chosen!=UINT32_MAX)return fail("world hub without a current trade area");
      }
      result.centers.emplace(state.id,center);
    }
  }
  // Without the hub getter the trade group anchor is the representative state
  // the old center pointed at; the copied roster remains the diagnostic source.
  uint64_t db=0,type=0,entries=0;uint32_t slots=0,active=0;
  if(!field(module,kRvaTradeStraitDatabase,db) || !field(db,0,type) || type!=module+kRvaTradeStraitDatabaseVtable ||
     !field(db,0x20,entries) || !field(db,0x2c,slots) || !field(db,0x3c,active) ||
     slots>4096 || active>slots)return fail("invalid current strait database");
  std::vector<uint64_t> straitRoster(size_t(slots)*2);
  if(slots && !read(entries,straitRoster.data(),straitRoster.size()*8))return fail("unreadable current strait roster");
  std::unordered_set<uint32_t> straitIds;std::unordered_set<uint64_t> seenObjects;
  for(uint32_t slot=0;slot<slots;++slot){
    const uint64_t object=straitRoster[size_t(slot)*2+1];if(!object)continue;
    std::array<uint8_t,0x130> row{};std::array<uint8_t,0x4c> definition{};
    if(!seenObjects.insert(object).second || !read(object,row.data(),row.size()) ||
       u64(row,0)!=module+kRvaTradeStraitVtable || u32(row,8)==UINT32_MAX || (u32(row,8)&0xffffff)!=slot ||
       !read(u64(row,0x120),definition.data(),definition.size()) || u64(definition,0)!=module+kRvaTradeStraitDefinitionVtable || u32(definition,0x10)==UINT32_MAX ||
       !u16(definition,0x44) || u16(definition,0x44)==UINT16_MAX || !u16(definition,0x46) ||
       u16(definition,0x46)==UINT16_MAX || u16(definition,0x44)==u16(definition,0x46) || row[0x12c]>3 || row[0x12d]>3)
      return fail("invalid current strait type, handle or endpoints");
    straitIds.insert(u32(row,8));
    result.straits.push_back({u32(row,8),{u16(definition,0x44),u16(definition,0x46)},{row[0x12c],row[0x12d]},u32(definition,0x10),
        {row[0x128],row[0x129],row[0x12a],row[0x12b]},definition[0x4b]});
  }
  if(result.straits.size()!=active)return fail("current strait active count mismatch");
  uint64_t root=0,machine=0,world=0;
  if(!field(module,ProfileValue(0x05c3ef90,0x05c70d70),root) || !field(root,0x608,machine) || !field(machine,0x120,world) ||
     !world || world>UINT64_MAX-0x8b0)return fail("current world trade source unavailable");
  // Read only live buckets. Native empty maps may use shared sentinel storage;
  // a known zero count does not authorize reading unused bucket pointers.
  auto buckets=[&](uint64_t address,size_t stride,std::vector<uint8_t>& bytes,uint64_t& table){
    std::array<uint8_t,0x28> header{};
    if(!read(address,header.data(),header.size()))return false;
    const uint32_t count=u32(header,0x10),mask=u32(header,0x14);
    if(!count){bytes.clear();table=0;return true;}
    if(mask>65535 || ((mask+1)&mask) || count>mask+1 || header[0x18]==255)return false;
    bytes.resize((size_t(mask)+header[0x18]+1)*stride);
    table=u64(header,8);
    if(!read(table,bytes.data(),bytes.size()))return false;
    size_t found=0;
    for(size_t i=0;i<bytes.size();i+=stride){if(bytes[i+4]==255)return false;if(bytes[i+4])++found;}
    return found==count;
  };
  std::array<uint8_t,0x18> groupHeader{};
  if(!read(world+0x870,groupHeader.data(),groupHeader.size()) || u32(groupHeader,12)>u32(groupHeader,8) ||
     u32(groupHeader,8)>4096)return fail("invalid world trade group bounds");
  std::vector<std::array<uint8_t,groupStride>> groups(u32(groupHeader,12));
  if(!groups.empty() && !read(u64(groupHeader,0),groups.data(),groups.size()*groupStride))return fail("unreadable world trade groups");
  std::unordered_set<uint32_t> anchors,members;
  for(const auto& row:groups){
    NativeTradeGroup group;group.anchor=u32(row,0);
    const uint32_t cap=u32(row,0x10),count=u32(row,0x14);
    if(!objects.count(group.anchor) || !anchors.insert(group.anchor).second || !count || count>cap || cap>65536)
      return fail("invalid world trade group membership bounds");
    group.states.resize(count);
    if(!read(u64(row,8),group.states.data(),group.states.size()*4))return fail("unreadable world trade group members");
    for(uint32_t id:group.states){
      if(!objects.count(id) || !members.insert(id).second)return fail("unknown or duplicate world trade group member");
    }
    // Original013BF640 uses the representative and member roster separately.
    // A trade center may represent a group without belonging to its members.
    result.groups.push_back(std::move(group));
  }
  for(const auto& group:result.groups)
    for(uint32_t member:group.states)result.centers.emplace(member,group.anchor);
  for(const auto& state:states)result.centers.emplace(state.id,UINT32_MAX);
  // Original013C4E70 reaches groups through the current lookup table, not by a
  // member's nearest port or old representative. Verify the current lookup is
  // exactly the copied group roster before using owned representative->index
  // lookup.
  std::vector<uint8_t> lookup;uint64_t lookupTable=0;
  if(!buckets(world+0x7d8,0x18,lookup,lookupTable))return fail("invalid current trade group lookup");
  std::set<uint32_t> indexed;
  for(size_t i=0;i<lookup.size();i+=0x18)if(lookup[i+4]){
    const uint64_t pointer=u64(lookup,i+0x10),begin=u64(groupHeader,0);
    const uint32_t key=u32(lookup,i+8);
    if(pointer<begin || (pointer-begin)%groupStride || (pointer-begin)/groupStride>=groups.size() ||
       result.groups[(pointer-begin)/groupStride].anchor!=key || !indexed.insert(key).second)
      return fail("current trade group lookup differs from copied roster");
  }
  if(indexed.size()!=groups.size())return fail("incomplete current trade group lookup");
  // Pointers stay inside the capture scope. Only the validated path index leaves it.
  struct Alternatives { uint64_t begin; uint32_t count; };
  std::map<std::pair<uint32_t,uint32_t>,Alternatives> alternatives;
  for(size_t i=0;i<groups.size();++i){
    std::vector<uint8_t> rows;uint64_t table=0;
    const uint64_t address=u64(groupHeader,0)+i*groupStride+0x20;
    if(!buckets(address,0x28,rows,table))return fail("invalid world trade destination table");
    std::unordered_set<uint32_t> destinations;
    for(size_t j=0;j<rows.size();j+=0x28){
      if(!rows[j+4])continue;
      NativeTradeDestination dest;dest.state=u32(rows,j+8);
      if(!anchors.count(dest.state) || dest.state==result.groups[i].anchor || !destinations.insert(dest.state).second)
        return fail("unknown or duplicate world trade destination");
      const uint32_t cap=u32(rows,j+0x18),count=u32(rows,j+0x1c);
      if(count>cap || cap>256)return fail("invalid native path alternatives bounds");
      std::vector<std::array<uint8_t,0x38>> paths(count);
      if(count && !read(u64(rows,j+0x10),paths.data(),paths.size()*0x38))return fail("unreadable native path alternatives");
      for(const auto& path:paths){
        NativeTradePath copy;std::memcpy(&copy.distanceFixed,path.data()+0x30,8);
        const uint32_t rangeCap=u32(path,8),rangeCount=u32(path,12),straitCap=u32(path,0x20),straitCount=u32(path,0x24);
        if(copy.distanceFixed<0 || rangeCount>rangeCap || rangeCap>65534 || straitCount>straitCap || straitCap>1024)
          return fail("invalid native path distance or set bounds");
        std::vector<std::array<uint16_t,2>> ranges(rangeCount);
        if(rangeCount && !read(u64(path,0),ranges.data(),ranges.size()*4))return fail("unreadable native path province set");
        uint32_t previous=0;
        for(const auto& range:ranges){
          const uint32_t first=range[0],last=first+range[1];
          if(!first || last>=UINT16_MAX || first<=previous)return fail("invalid native path province range");
          copy.provinces.push_back({uint16_t(first),uint16_t(last)});previous=last;
        }
        copy.straits.resize(straitCount);
        if(straitCount && !read(u64(path,0x18),copy.straits.data(),copy.straits.size()*4))return fail("unreadable native path straits");
        for(uint32_t id:copy.straits)if(!straitIds.count(id))return fail("native path references an unavailable strait");
        dest.candidates.push_back(std::move(copy));
      }
      // The original selector returns the sole path directly, and uses its
      // current native cost comparison only when there are alternatives.
      if(count==1)dest.selected=0;
      else if(count && select && perCountry){
        alternatives.emplace(std::pair{result.groups[i].anchor,dest.state},Alternatives{u64(rows,j+0x10),count});
      }else if(count && select){
        if(!current())return fail("retired before native path selection");
        // Original full getter: (current world object, source anchor, destination).
        // It performs the current group/candidate lookup and original cost rules.
        const uint64_t begin=u64(rows,j+0x10);
        const uint64_t chosen=select(world+0x4e0,result.groups[i].anchor,dest.state,0);
        if(chosen<begin || (chosen-begin)%0x38 || (chosen-begin)/0x38>=count)
          return fail("native selector returned a path outside its current alternatives");
        dest.selected=uint32_t((chosen-begin)/0x38);
      }
      result.groups[i].destinations.push_back(std::move(dest));
    }
  }
  for(const auto& state:states)for(unsigned grouped=0;grouped<(perCountry?1:2);++grouped){
    std::vector<uint8_t> rows;uint64_t table=0;
    if(!buckets(objects.at(state.id)+(grouped?0x8c0:0x898),0x60,rows,table))return fail("invalid state trade table");
    std::unordered_set<uint32_t> peers;
    for(size_t j=0;j<rows.size();j+=0x60){
      if(!rows[j+4])continue;
      NativeStateTradePair pair;pair.source=state.id;pair.destination=u32(rows,j+8);
      if(!objects.count(pair.destination) || !peers.insert(pair.destination).second)
        return fail("unknown or duplicate state trade peer");
      const uint64_t data=u64(rows,j+0x18),mask0=u64(rows,j+0x30),mask1=u64(rows,j+0x38);
      const uint32_t cap=u32(rows,j+0x20),count=u32(rows,j+0x24);
      if(u64(rows,j+0x10)!=module+ProfileValue(0x046859f0,0x046adbb8) || count>cap || cap>128 || (count && count!=goodCount))
        return fail("invalid state trade goods counter");
      const std::array<uint64_t,2> masks{{mask0,mask1}};
      for(uint32_t good=goodCount;good<128;++good)if(masks[good/64]&(uint64_t(1)<<(good%64)))
        return fail("state trade good outside catalog");
      if(!count && (mask0 || mask1))return fail("state trade mask without quantities");
      std::vector<int64_t> values(count);
      if(count && !read(data,values.data(),values.size()*8))return fail("unreadable state trade quantities");
      for(uint32_t good=0;good<count;++good)if(masks[good/64]&(uint64_t(1)<<(good%64))){
        if(values[good]<0)return fail("negative state trade quantity");
        if(values[good])pair.goods.push_back({good,values[good]});
      }
      (grouped?result.groupPairs:result.statePairs).push_back(std::move(pair));
    }
  }
  if(!alternatives.empty()){
    uint64_t countryDb=0,countryEntries=0;
    uint32_t slots=0;
    if(!field(module,0x05c3e220,countryDb) || !field(countryDb,0x20,countryEntries) ||
       !field(countryDb,0x2c,slots) || !countryEntries || slots>1000000)
      return fail("invalid current trading country database");
    std::map<std::tuple<uint32_t,uint32_t,uint32_t>,uint32_t> choices;
    for(auto& pair:result.statePairs){
      if(pair.goods.empty())continue;
      const auto from=result.centers.at(pair.source),to=result.centers.at(pair.destination);
      auto found=alternatives.find({from,to});
      if(found==alternatives.end())continue;
      uint32_t owner=UINT32_MAX,generation=0,actual=UINT32_MAX;
      uint64_t country=0,type=0;
      if(!field(objects.at(pair.destination),0xeb0,owner) || owner==UINT32_MAX || (owner&0xffffff)>=slots)
        return fail("unavailable trade peer owner");
      const uint64_t offset=uint64_t(owner&0xffffff)*16;
      if(!field(countryEntries,offset+4,generation) || generation!=(owner&0xff000000) ||
         !field(countryEntries,offset+8,country) || !field(country,0,type) || type!=module+0x046e1f80 ||
         !field(country,0x18,actual) || actual!=owner || !current())return fail("stale trading country");
      auto [choice,added]=choices.try_emplace({from,to,owner},0);
      if(added){
        const auto [begin,count]=found->second;
        const uint64_t chosen=select(world+0x4e0,from,to,country);
        if(chosen<begin || (chosen-begin)%0x38 || (chosen-begin)/0x38>=count)
          return fail("country path outside its current alternatives");
        choice->second=uint32_t((chosen-begin)/0x38);
      }
      pair.selectedPath=choice->second;
    }
  }
  if(!window.Unchanged())return fail("world trade changed during copy");
  if(!current())return fail("retired world trade snapshot");
  if(error)error->clear();return result;
}
} // namespace v3

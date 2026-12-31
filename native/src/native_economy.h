#pragma once
#include "profile.h"
#include "freight.h"
#include "state_market.h"
#include "state_region.h"
#include <algorithm>
#include <map>
#include <unordered_map>

namespace v3 {
// One candidate may use several decoders. Recheck their combined observations
// after metadata, orders and rail have all been copied, not just each separately.
class EconomyReadWindow {
 public:
  explicit EconomyReadWindow(GoodsMemoryReader reader):m_reader(std::move(reader)){}
  // Pure decoders can join one capture. The owner must recheck all observations
  // before publishing anything or passing decoded values to a native selector.
  struct Section { EconomyReadWindow& owner; };
  explicit EconomyReadWindow(Section part):m_owner(&part.owner){}
  bool FinishSection() const {return m_owner || Unchanged();}
  bool Read(uint64_t address,void* out,size_t size) {
    if(m_owner)return m_owner->Read(address,out,size);
    if(!m_reader || !address || !size || size>UINT64_MAX-address || size>kLimit-m_bytes.size() ||
       m_extents.size()>=kLimit/sizeof(Extent) || !m_reader(address,out,size))return false;
    const auto* bytes=static_cast<const uint8_t*>(out);
    const uint64_t end=address+size;
    struct PendingGap {uint64_t address;uint32_t srcOffset,size;};
    std::vector<PendingGap> gaps;
    auto it=m_extents.lower_bound(address);
    if(it!=m_extents.begin())--it;
    uint64_t cur=address;
    while(it!=m_extents.end() && it->first<end){
      const uint64_t extStart=it->first;
      const uint64_t extEnd=extStart+it->second.size;
      if(extEnd<=cur){++it;continue;}
      if(cur<extStart)gaps.push_back({cur,uint32_t(cur-address),uint32_t(extStart-cur)});
      const uint64_t ovStart=std::max(cur,extStart);
      const uint64_t ovEnd=std::min(end,extEnd);
      const uint64_t ovSize=ovEnd-ovStart;
      if(std::memcmp(bytes+(ovStart-address),m_bytes.data()+it->second.offset+(ovStart-extStart),size_t(ovSize))!=0)
        m_conflict=true;
      cur=ovEnd;
      ++it;
    }
    if(cur<end)gaps.push_back({cur,uint32_t(cur-address),uint32_t(end-cur)});
    for(const auto& gap:gaps){
      if(gap.size>kLimit-m_bytes.size() || m_extents.size()>=kLimit/sizeof(Extent))return false;
      const auto offset=uint32_t(m_bytes.size());
      m_bytes.insert(m_bytes.end(),bytes+gap.srcOffset,bytes+gap.srcOffset+gap.size);
      // Merge directly into an immediately preceding extent whose bytes are adjacent in m_bytes.
      auto prev=m_extents.lower_bound(gap.address);
      if(prev!=m_extents.begin()){
        --prev;
        if(prev->first+prev->second.size==gap.address && prev->second.offset+prev->second.size==offset){
          prev->second.size+=gap.size;
          continue;
        }
      }
      m_extents.emplace(gap.address,Extent{offset,gap.size});
    }
    return true;
  }
  bool Unchanged() const {
    if(m_extents.empty())return false;
    std::vector<uint8_t> after;
    for(auto it=m_extents.begin();it!=m_extents.end();){
      const uint64_t address=it->first;
      uint64_t end=address+it->second.size;
      auto next=std::next(it);
      // Reread only contiguous observed bytes; never span across an unobserved gap.
      while(next!=m_extents.end() && next->first<=end){
        end=std::max(end,next->first+next->second.size);
        ++next;
      }
      after.resize(size_t(end-address));
      if(!m_reader(address,after.data(),after.size()))return false;
      for(;it!=next;++it){
        if(std::memcmp(after.data()+(it->first-address),m_bytes.data()+it->second.offset,it->second.size))
          return false;
      }
    }
    return !m_conflict;
  }
  size_t TrackedRangeCount() const {return m_owner?m_owner->TrackedRangeCount():m_extents.size();}
  size_t TrackedByteCount() const {return m_owner?m_owner->TrackedByteCount():m_bytes.size();}
 private:
  struct Extent {uint32_t offset,size;};
  static constexpr size_t kLimit=64*1024*1024; // Separate bounds for observed bytes and range metadata.
  EconomyReadWindow* m_owner=nullptr;
  GoodsMemoryReader m_reader;
  std::map<uint64_t,Extent> m_extents;
  std::vector<uint8_t> m_bytes;
  bool m_conflict=false;
};
// Exact typed lookup used by State.Get*. No native call or lifetime guarantee:
// the address is local to the adapter's access window, never a worker input.
inline uint64_t ReadNativeStateObject(const GoodsMemoryReader& read,uint64_t module,uint32_t id) {
  if(!read || !module || module>UINT64_MAX-ProfileValue(0x05c7a700,0x05cadda8) || id==UINT32_MAX)return 0;
  auto field=[&](uint64_t p,uint64_t off,auto& value){
    return p && off<=UINT64_MAX-p && sizeof(value)<=UINT64_MAX-(p+off) &&
        read(p+off,&value,sizeof(value));
  };
  uint64_t db=0,entries=0,object=0,type=0;uint32_t slots=0,actual=UINT32_MAX;
  if(!field(module,kRvaStateDb,db) || !field(db,0x20,entries) || !field(db,0x2c,slots) ||
     slots>65536 || (id&0xffffff)>=slots ||
     !field(entries,8+uint64_t(id&0xffffff)*16,object) ||
     !field(object,0,type) || type!=module+kRvaStateVtable || !field(object,8,actual) || actual!=id)return 0;
  return object;
}
// region is a legacy derived-map index, never an engine definition/geo ID.
// The native trade roster leaves it UINT32_MAX; current definitions and geo
// anchors are copied separately into NativeSeaGeography::states.
struct NativeStateEconomy {uint32_t id=0,region=0,market=0;};
inline std::optional<std::vector<NativeStateEconomy>> DecodeNativeTradeStates(
    const GoodsMemoryReader& reader,uint64_t module,const std::function<bool()>& current,
    std::string* error=nullptr) {
  auto fail=[&](const char* why)->std::optional<std::vector<NativeStateEconomy>>{if(error)*error=why;return {};};
  if(!reader || !module || module>UINT64_MAX-ProfileValue(0x05c7a700,0x05cadda8) || !current || !current())
    return fail("missing native state roster identity");
  EconomyReadWindow window(reader);
  GoodsMemoryReader read=[&](uint64_t a,void* p,size_t n){return window.Read(a,p,n);};
  uint64_t db=0,entries=0;uint32_t slots=0;
  if(!read(module+kRvaStateDb,&db,8) || !db || db>UINT64_MAX-0x30 ||
     !read(db+0x20,&entries,8) || !read(db+0x2c,&slots,4) || !slots || slots>65536)
    return fail("invalid native state roster bounds");
  std::vector<uint64_t> roster(size_t(slots)*2);
  if(!read(entries,roster.data(),roster.size()*8))return fail("unreadable native state roster");
  std::vector<NativeStateEconomy> result;std::unordered_set<uint64_t> objects;
  for(uint32_t slot=0;slot<slots;++slot){
    if(!current())return fail("native state roster retired");
    const uint64_t object=roster[size_t(slot)*2+1];if(!object)continue;
    uint32_t id=UINT32_MAX;
    if(object>UINT64_MAX-0xc || !objects.insert(object).second || !read(object+8,&id,4) ||
       id==UINT32_MAX || (id&0xffffff)!=slot || ReadNativeStateObject(read,module,id)!=object)
      return fail("invalid native state type or full handle");
    auto market=DecodeNativeStateMarket(read,module,object,id);
    if(!market){
      // 1.15.0 live: an unowned state (R197: STATE_TEXAS) has no owner market
      // and no special market area, so the getter has no result. Such a state
      // takes part in no market trade and is skipped, not given a fake market.
      // Every other failure still rejects the whole roster.
      uint8_t special=0;uint32_t specialId=UINT32_MAX,owner=UINT32_MAX;
      if(!read(object+kStateOffSpecialMarket,&special,1) || special>1 || !read(object+kStateOffMarketArea,&specialId,4) ||
         !read(object+kStateOffOwner,&owner,4) || (special && specialId!=UINT32_MAX) || owner!=UINT32_MAX)
        return fail("native state market unavailable");
      if(!current())return fail("native state roster retired");
      continue;
    }
    result.push_back({id,UINT32_MAX,*market});
  }
  if(result.empty())return fail("empty native state roster");
  if(!window.Unchanged())return fail("native state roster changed during copy");
  if(!current())return fail("native state roster retired");
  if(error)error->clear();return result;
}
struct NativeEconomyCopy {
  std::vector<NativeStateEconomy> states;
  std::vector<StateOrders> orders;
};
// Safe, bounded owned copies. A stable reread rejects observed mutations; it is
// not proof of an atomic simulation epoch or permission to use another thread.
inline std::optional<NativeEconomyCopy> DecodeNativeEconomy(const GoodsMemoryReader& reader,
    uint64_t module,const std::unordered_map<std::string,uint32_t>& regions,uint32_t goodCount,
    const std::function<bool()>& current,std::string* error=nullptr) {
  auto fail=[&](const char* text)->std::optional<NativeEconomyCopy>{if(error)*error=text;return {};};
  if(!reader || !module || module>UINT64_MAX-ProfileValue(0x05c7a700,0x05cadda8) || regions.empty() ||
     !goodCount || goodCount>128 || !current || !current())return fail("missing economy identity");
  struct Copy {uint64_t address;std::vector<uint8_t> bytes;};
  std::vector<Copy> copies;size_t total=0;
  GoodsMemoryReader read=[&](uint64_t address,void* out,size_t size){
    if(!address || !size || size>UINT64_MAX-address || size>16*1024*1024-total ||
       !reader(address,out,size))return false;
    total+=size;copies.push_back({address,{(uint8_t*)out,(uint8_t*)out+size}});return true;
  };
  auto field=[&](uint64_t p,uint64_t off,auto& value){
    return p && off<=UINT64_MAX-p && read(p+off,&value,sizeof(value));
  };
  auto u64=[](const auto& bytes,size_t at){uint64_t n=0;std::memcpy(&n,bytes.data()+at,8);return n;};
  auto u32=[](const auto& bytes,size_t at){uint32_t n=0;std::memcpy(&n,bytes.data()+at,4);return n;};
  uint64_t db=0,entries=0;uint32_t slots=0;
  if(!field(module,kRvaStateDb,db) || !field(db,0x20,entries) || !field(db,0x2c,slots) ||
     !slots || slots>65536)return fail("invalid state database bounds");
  std::vector<uint64_t> roster(size_t(slots)*2);
  if(!read(entries,roster.data(),roster.size()*8))return fail("unreadable state roster");
  NativeEconomyCopy result;
  std::unordered_set<uint64_t> objects;
  auto counter=[&](uint64_t object,uint64_t offset,std::vector<int64_t>& values){
    std::array<uint8_t,0x30> header{};
    if(offset>UINT64_MAX-object || !read(object+offset,header.data(),header.size()))return false;
    const uint64_t data=u64(header,8);const uint32_t cap=u32(header,0x10),count=u32(header,0x14);
    const std::array<uint64_t,2> masks{{u64(header,0x20),u64(header,0x28)}};
    if(count>cap || cap>128 || (count && count!=goodCount))return false;
    for(uint32_t g=goodCount;g<128;++g)if(masks[g/64]&(uint64_t(1)<<(g%64)))return false;
    values.assign(goodCount,0);
    if(!count)return !masks[0] && !masks[1];
    if(!read(data,values.data(),values.size()*8))return false;
    for(uint32_t g=0;g<goodCount;++g){
      if(!(masks[g/64]&(uint64_t(1)<<(g%64))))values[g]=0;
      else if(values[g]<0)return false;
    }
    return true;
  };
  for(uint32_t slot=0;slot<slots;++slot){
    const uint64_t object=roster[size_t(slot)*2+1];if(!object)continue;
    uint32_t id=UINT32_MAX;
    if(!objects.insert(object).second || !field(object,8,id) || id==UINT32_MAX ||
       (id&0xffffff)!=slot || ReadNativeStateObject(read,module,id)!=object)
      return fail("invalid state type or full handle");
    auto key=DecodeNativeStateRegionKey(read,module,object,id);
    auto market=DecodeNativeStateMarket(read,module,object,id);
    if(!key || !regions.count(*key) || !market)return fail("state region or market unavailable");
    const uint32_t region=regions.at(*key);result.states.push_back({id,region,*market});
    std::vector<int64_t> production,consumption;
    if(!counter(object,0xd0,production) || !counter(object,0x80,consumption))
      return fail("invalid goods counter bounds, mask or quantity");
    for(uint32_t g=0;g<goodCount;++g)if(production[g] || consumption[g])
      result.orders.push_back({id,region,*market,g,production[g]/100,consumption[g]/100});
  }
  if(result.states.empty())return fail("empty live state roster");
  if(!current())return fail("economy request retired");
  for(const auto& copy:copies){std::vector<uint8_t> after(copy.bytes.size());
    if(!reader(copy.address,after.data(),after.size()) || after!=copy.bytes)
      return fail("economy changed during copy");
  }
  if(!current())return fail("economy request retired");
  if(error)error->clear();return result;
}
} // namespace v3

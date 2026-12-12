#pragma once
#include "goods_catalog.h"
#include "offsets.h"
#include <algorithm>
#include <optional>
namespace v3 {
struct NativeGoodsFilter {
  std::optional<std::vector<uint32_t>> goods; // null=unavailable, empty=known no matches
  std::string error;
};
// Keep one byte buffer per copy pass instead of allocating one per field.
class NativeMarketCopy {
  struct Range {uint64_t address;size_t size;};
  const GoodsMemoryReader& reader;
  std::vector<Range> ranges;
  std::vector<uint8_t> bytes;
 public:
  explicit NativeMarketCopy(const GoodsMemoryReader& source):reader(source){}
  bool operator()(uint64_t address,void* out,size_t size){
    if(!address || !size || size>UINT64_MAX-address || !reader(address,out,size))return false;
    const auto* first=static_cast<const uint8_t*>(out);
    ranges.push_back({address,size});
    bytes.insert(bytes.end(),first,first+size);
    return true;
  }
  bool Stable()const{
    std::vector<uint8_t> after;size_t offset=0;
    for(const auto& r:ranges){
      after.resize(r.size);
      if(!reader(r.address,after.data(),r.size) || std::memcmp(bytes.data()+offset,after.data(),r.size))return false;
      offset+=r.size;
    }
    return true;
  }
};
// Read the SAME cached row IDs returned by Market.AccessMarketGoods, after its
// original localization/search/category filtering. No getter/lock/write is used.
// Raw pointers stay local to this UI-thread copy. Rereads reject observed change,
// but do not establish atomicity or all native cache lifetimes.
inline NativeGoodsFilter DecodeNativeGoodsFilter(const GoodsMemoryReader& reader,uint64_t module,
    uint32_t market,const std::string& query,const std::vector<uint8_t>& exclusions) {
  auto fail=[](const char* why){return NativeGoodsFilter{std::nullopt,why};};
  if(!reader || !module || module>UINT64_MAX-kRvaGuiMarketRegistry-8 || market==UINT32_MAX)
    return fail("native goods context unavailable");
  NativeMarketCopy read(reader);
  auto field=[&](uint64_t a,uint64_t off,auto& out){return a && a<=UINT64_MAX-off && read(a+off,&out,sizeof(out));};
  uint64_t registry=0,entries=0;int32_t count=0,capacity=0;uint32_t lock=0;
  if(!field(module,kRvaGuiMarketRegistry,registry) || !field(registry,0x18,lock) || (lock&1) ||
     !field(registry,0,entries) || !field(registry,8,capacity) || !field(registry,12,count) ||
     count<0 || count>2048 || capacity<count)return fail("native market registry unavailable or busy");
  uint64_t match=0;
  for(int32_t i=0;i<count;++i){
    uint64_t object=0,vt=0;uint32_t id=0;
    if(!field(entries,uint64_t(i)*8,object) || !field(object,0,vt) || vt!=module+kRvaGuiMarketVtable ||
       !field(object,0x10,id))return fail("invalid native market entry");
    if(id==market){if(match)return fail("ambiguous native market identity");match=object;}
  }
  if(!match)return fail("native market rows not created yet");
  // AccessMarketGoods locks the cache at +0x7c in 1.15.3. Its generation
  // pair follows the lock, with the goods array immediately after the pair.
  constexpr auto cache=ProfileValue(0x54,0x7c),rowsOffset=ProfileValue(0x60,0x88);
  constexpr auto queryOffset=ProfileValue(0x328,0x350);
  uint32_t cacheLock=0;uint8_t dirty=1;
  if(!field(match,cache,cacheLock) || (cacheLock&1) || !field(match,ProfileValue(0x320,0x348),dirty) || dirty)
    return fail("native goods rows pending refresh");
  // Copy its current invalidation entry; never call the getter or take its lock.
  uint64_t root=0,machine=0,type=0,epochs=0;
  uint32_t initialized=0,phase=0,key=0,generation=0,epochCount=0,liveGeneration=1;
  if(!field(module,ProfileValue(0x054368a8,0x054658c8),initialized) || !initialized ||
     !field(module,ProfileValue(0x05c3ef90,0x05c70d70),root) || !field(root,0,type) ||
     type!=module+ProfileValue(0x04689518,0x046b16e8) ||
     !field(root,0x588,phase) || phase!=4 || !field(root,0x608,machine) ||
     !field(match,cache+4,key) || !field(match,cache+8,generation) || !field(machine,0x114,epochCount))
    return fail("native goods cache generation unavailable");
  if(key<epochCount && (!field(machine,0x108,epochs) || !field(epochs,uint64_t(key)*4,liveGeneration)))
    return fail("native goods cache invalidation entry unavailable");
  if(generation!=liveGeneration)return fail("native goods cache generation expired");
  std::array<uint8_t,32> text{};
  if(match>UINT64_MAX-queryOffset || !read(match+queryOffset,text.data(),text.size()))return fail("native goods query unavailable");
  uint64_t size=0,cap=0;std::memcpy(&size,text.data()+16,8);std::memcpy(&cap,text.data()+24,8);
  if(size>4096 || size>cap || (cap<16 && cap!=15))return fail("invalid native goods query");
  std::string cached(size+1,'\0');
  if(cap<16)std::memcpy(cached.data(),text.data(),cached.size());
  else {uint64_t p=0;std::memcpy(&p,text.data(),8);if(!read(p,cached.data(),cached.size()))return fail("unreadable native goods query");}
  if(cached.back()!=0)return fail("unterminated native goods query");
  cached.pop_back();if(cached.find('\0')!=std::string::npos || cached!=query)return fail("native goods query not settled");
  uint64_t rows=0;int32_t rowCount=0,rowCapacity=0;
  if(!field(match,rowsOffset,rows) || !field(match,rowsOffset+8,rowCapacity) || !field(match,rowsOffset+12,rowCount) ||
     rowCount<0 || rowCount>128 || rowCapacity<rowCount)return fail("invalid native goods row count");
  // Copy just the populated slots and adjacent verified fields. In particular
  // the row bytes at +8 and the gaps in the definition are never sampled.
  std::array<uint64_t,128> pointers;
  if(rowCount && !read(rows,pointers.data(),rowCount*sizeof(uint64_t)))return fail("invalid native goods row identity");
  struct Identity {uint64_t definition;uint32_t state,market;};
  struct Tags {uint8_t flags,category;};
  static_assert(sizeof(Identity)==16 && sizeof(Tags)==2);
  std::vector<uint32_t> goods;goods.reserve(rowCount);
  for(int32_t i=0;i<rowCount;++i){
    const auto row=pointers[i];uint64_t vt=0;uint32_t id=0;Identity item{};Tags tags{};
    if(!field(row,0,vt) || vt!=module+kRvaGuiGoodsVtable ||
       !field(row,0x10,item) || item.state!=UINT32_MAX || item.market!=market ||
       !field(item.definition,0,vt) || vt!=module+kRvaGoodVtable ||
       !field(item.definition,0x10,id) || id>=128 || !field(item.definition,0x40,tags) || tags.category>=4 ||
       (tags.flags&1) || !(tags.flags&2))return fail("invalid native goods row identity");
    if(std::find(exclusions.begin(),exclusions.end(),tags.category)!=exclusions.end())
      return fail("native category rows not settled");
    goods.push_back(id);
  }
  std::sort(goods.begin(),goods.end());
  if(std::adjacent_find(goods.begin(),goods.end())!=goods.end())return fail("duplicate native goods row");
  if(!read.Stable())return fail("native goods rows changed during copy");
  return {std::move(goods),{}};
}
} // namespace v3

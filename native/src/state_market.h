#pragma once
#include "profile.h"
#include "goods_catalog.h"
#include <optional>

namespace v3 {
inline constexpr uint32_t kRvaStateDb=ProfileValue(0x05c0dcb8,0x05c3fa90);
inline constexpr uint32_t kRvaStateVtable=ProfileValue(0x046e3868,0x0470d468);
inline constexpr uint32_t kStateOffSpecialMarket=ProfileValue(0x1258,0x1230);
inline constexpr uint32_t kStateOffMarketArea=ProfileValue(0xb78,0xb50);
inline constexpr uint32_t kStateOffOwner=ProfileValue(0xed8,0xeb0);

// State.GetMarket: use its owner or explicit market-area branch,
// resolve the native market ID, then validate that typed market object. The
// state+0x48 grouping is unrelated to this getter and must not select a market.
inline std::optional<uint32_t> DecodeNativeStateMarket(const GoodsMemoryReader& reader,
    uint64_t module,uint64_t state,uint32_t expectedId) {
  if(!reader || !module || module>UINT64_MAX-kRvaStateDb || !state || expectedId==UINT32_MAX)return {};
  struct Copy {uint64_t address;std::vector<uint8_t> bytes;};
  std::vector<Copy> copies;
  auto read=[&](uint64_t address,void* out,size_t size){
    if(!address || size>UINT64_MAX-address || !reader(address,out,size))return false;
    copies.push_back({address,std::vector<uint8_t>((uint8_t*)out,(uint8_t*)out+size)});return true;
  };
  auto field=[&](uint64_t object,uint64_t offset,auto& value){
    return object && offset<=UINT64_MAX-object && read(object+offset,&value,sizeof(value));
  };
  auto type=[&](uint64_t object,uint32_t rva){uint64_t vt=0;return field(object,0,vt) && vt==module+rva;};
  auto lookup=[&](uint32_t global,uint32_t id,uint32_t idOffset,uint32_t vtable)->uint64_t{
    uint64_t db=0,entries=0,object=0;uint32_t capacity=0,actual=UINT32_MAX;
    if(id==UINT32_MAX || !field(module,global,db) || !field(db,0x20,entries) ||
       !field(db,0x2c,capacity) || capacity>1000000 || (id&0xffffff)>=capacity ||
       !field(entries,8+uint64_t(id&0xffffff)*0x10,object) || !type(object,vtable) ||
       !field(object,idOffset,actual) || actual!=id)return 0;
    return object;
  };
  uint32_t id=UINT32_MAX,specialId=UINT32_MAX,market=UINT32_MAX;uint8_t special=0;
  if(!type(state,kRvaStateVtable) || !field(state,8,id) || id!=expectedId ||
     !field(state,kStateOffSpecialMarket,special) || special>1 || !field(state,kStateOffMarketArea,specialId))return {};
  if(special && specialId!=UINT32_MAX){
    const auto area=lookup(ProfileValue(0x05c7bf40,0x05cadda8),specialId,8,ProfileValue(0x046a01d8,0x046c8390));
    if(!area || !field(area,0x10,market))return {};
  }else{
    uint32_t owner=UINT32_MAX;
    if(!field(state,kStateOffOwner,owner))return {};
    const auto country=lookup(ProfileValue(0x05c0c460,0x05c3e220),owner,0x18,ProfileValue(0x046b8c80,0x046e1f80));
    if(!country || !field(country,ProfileValue(0xaf4,0xb1c),market))return {};
  }
  if(!lookup(ProfileValue(0x05c7a6e0,0x05cac7b8),market,8,ProfileValue(0x046fbcf8,0x04724b18)))return {};
  // Reject ownership/database/handle changes observed during this bounded copy.
  for(const auto& copy:copies){std::vector<uint8_t> after(copy.bytes.size());
    if(!reader(copy.address,after.data(),after.size()) || after!=copy.bytes)return {};}
  return market;
}
} // namespace v3

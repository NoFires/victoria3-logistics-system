#include "profile.h"
#include "state_market.h"
#include <cstdio>
#include <cstdlib>
#include <map>
using namespace v3;
void Check(bool ok,const char* why){if(!ok){std::printf("FAIL: %s\n",why);std::exit(1);}}
struct Fixture {
 static constexpr uint64_t module=0x140000000,state=0x10000,country=0x20000,market=0x30000,area=0x40000;
 std::map<uint64_t,uint8_t> bytes;
 template<class T>void Put(uint64_t a,T value){for(size_t i=0;i<sizeof(value);++i)bytes[a+i]=((uint8_t*)&value)[i];}
 void Database(uint32_t global,uint64_t db,uint64_t object,uint32_t id,uint32_t idOffset,uint32_t type){
  Put(module+global,db);Put(db+0x20,db+0x100);Put(db+0x2c,uint32_t((id&0xffffff)+1));
  Put(db+0x108+uint64_t(id&0xffffff)*0x10,object);Put(object,module+type);Put(object+idOffset,id);
 }
 Fixture(){
  Put(state,module+ProfileValue(0x046e3868,0x0470d468));Put(state+8,uint32_t(433));Put(state+0x48,uint32_t(111));
  Put(state+ProfileValue(0x1258,0x1230),uint8_t(0));Put(state+ProfileValue(0xb78,0xb50),uint32_t(UINT32_MAX));Put(state+ProfileValue(0xed8,0xeb0),uint32_t(1));
  Database(ProfileValue(0x05c0c460,0x05c3e220),0x50000,country,1,0x18,ProfileValue(0x046b8c80,0x046e1f80));Put(country+ProfileValue(0xaf4,0xb1c),uint32_t(0));
  Database(ProfileValue(0x05c7a6e0,0x05cac7b8),0x60000,market,0,8,ProfileValue(0x046fbcf8,0x04724b18));
  Database(ProfileValue(0x05c7bf40,0x05cadda8),0x70000,area,4,8,ProfileValue(0x046a01d8,0x046c8390));Put(area+0x10,uint32_t(0));
 }
 bool Read(uint64_t a,void* p,size_t n)const{
  for(size_t i=0;i<n;++i){auto it=bytes.find(a+i);if(it==bytes.end())return false;((uint8_t*)p)[i]=it->second;}return true;
 }
 auto Decode(){return DecodeNativeStateMarket([&](auto a,auto p,auto n){return Read(a,p,n);},module,state,433);}
};
int main(){
 Fixture f;Check(f.Decode()==0,"runtime state433 resolves owner market0, not field48=111");
 auto original=f.bytes;
 f.Put(Fixture::state+ProfileValue(0x1258,0x1230),uint8_t(1));f.Put(Fixture::state+ProfileValue(0xb78,0xb50),uint32_t(4));
 Check(f.Decode()==0,"explicit market-area branch matches the vanilla getter");
 f.Put(Fixture::country+ProfileValue(0xaf4,0xb1c),uint32_t(9));Check(f.Decode()==0,"explicit area never falls back to country market");
 f.Put(Fixture::area+0x10,uint32_t(UINT32_MAX));Check(!f.Decode(),"unknown explicit area market refuses fallback");
 f.bytes=original;f.Put(Fixture::state+ProfileValue(0x1258,0x1230),uint8_t(1));Check(f.Decode()==0,"sentinel area ID follows owner branch");
 f.bytes=original;f.Put(Fixture::state+8,uint32_t(434));Check(!f.Decode(),"state identity mismatch rejected");
 f.bytes=original;f.Put(Fixture::country+0x18,uint32_t(0x01000001));Check(!f.Decode(),"recycled country handle generation rejected");
 f.bytes=original;f.Put(Fixture::market+8,uint32_t(0x01000000));Check(!f.Decode(),"recycled market handle generation rejected");
 for(auto object:{Fixture::state,Fixture::country,Fixture::market}){
  f.bytes=original;f.Put(object,uint64_t(1));Check(!f.Decode(),"wrong native object type rejected");
 }
 f.bytes=original;f.Put(Fixture::state+ProfileValue(0x1258,0x1230),uint8_t(2));Check(!f.Decode(),"invalid branch flag rejected");
 f.bytes=original;f.Put(Fixture::state+ProfileValue(0xed8,0xeb0),uint32_t(UINT32_MAX));Check(!f.Decode(),"unknown owner is unavailable, not zero");
 f.bytes=original;f.Put(uint64_t(0x50000+0x2c),uint32_t(1));Check(!f.Decode(),"out-of-capacity owner ID rejected");
 f.bytes=original;f.Put(uint64_t(0x60000+0x20),uint64_t(UINT64_MAX-1));Check(!f.Decode(),"database slot arithmetic overflow rejected");
 f.bytes=original;f.bytes.erase(Fixture::country+ProfileValue(0xaf4,0xb1c));Check(!f.Decode(),"unreadable market stays unavailable");
 f.bytes=original;unsigned reads=0;
 auto changed=DecodeNativeStateMarket([&](auto a,auto p,auto n){
  if(a==Fixture::country+ProfileValue(0xaf4,0xb1c) && ++reads==2)f.Put(a,uint32_t(1));return f.Read(a,p,n);
 },Fixture::module,Fixture::state,433);
 Check(!changed,"owner market changing during copy rejected");
 Check(!DecodeNativeStateMarket({},Fixture::module,Fixture::state,433),"missing reader rejected");
 Check(!DecodeNativeStateMarket([&](auto a,auto p,auto n){return f.Read(a,p,n);},UINT64_MAX,Fixture::state,433),"invalid module rejected");
 std::puts("PASS native state market: owner/area branches, explicit zero, types, generations, missing data and copy mutation");
}

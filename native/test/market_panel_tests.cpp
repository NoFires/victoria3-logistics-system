#include "market_panel.h"
#include <cstdio>
#include <cstdlib>
using namespace v3;
void Check(bool ok,const char* why){if(!ok){std::printf("FAIL: %s\n",why);std::exit(1);}}
struct Fixture {
  static constexpr uint64_t module=0x140000000,root=0x10000,gfx=0x11000,machine=0x12000,
      handler=0x13000,panels=0x14000,panel=0x15000,history=0x16000,key=0x17000,
      registry=0x18000,entries=0x19000,marketWrapper=0x1a000,rows=0x1b000,row=0x1c000,definition=0x1d000,exclusions=0x1e000,
      gameRoot=0x1f000,epochs=0x1f800;
  static constexpr uint64_t cacheLock=marketWrapper+ProfileValue(0x54,0x7c),
      cacheKey=marketWrapper+ProfileValue(0x58,0x80),generation=marketWrapper+ProfileValue(0x5c,0x84),
      goodsRows=marketWrapper+ProfileValue(0x60,0x88),dirty=marketWrapper+ProfileValue(0x320,0x348);
  static constexpr uint32_t queryOffset=ProfileValue(0x328,0x350);
  std::array<uint8_t,0x10000> bytes{};
  uint64_t global=root;
  uint64_t registryGlobal=registry;
  uint64_t gameGlobal=gameRoot;
  uint32_t initialized=1;
  template<class T>void Put(uint64_t a,T value){std::memcpy(bytes.data()+a-root,&value,sizeof(value));}
  void Text(uint64_t object,uint64_t offset,const char* value){
    uint64_t n=std::strlen(value);Put(object+offset+16,n);Put(object+offset+24,uint64_t(n<16?15:31));
    if(n<16)std::memcpy(bytes.data()+object+offset-root,value,n+1);
    else{Put(object+offset,key);std::memcpy(bytes.data()+key-root,value,n+1);}
  }
  Fixture(){
    Put(root,module+kRvaInterfaceIdlerVtable);Put(root+0x18,machine);Put(machine+0x588,int32_t(4));
    Put(root+0x10,gfx);Put(gfx,module+kRvaInterfaceGfxVtable);Put(gfx+0x20,handler);
    Put(handler,module+kRvaInterfaceHandlerVtable);Put(handler+0xe8,handler+0xe8);
    Put(handler+0xf0,panels);Put(handler+0xfc,int32_t(56));Put(panels+9*8,panel);
    Put(panel,module+kRvaMarketPanelVtable);Text(panel,8,"market_panel");Text(panel,0x30,"default");
    Put(panel+0x70,uint32_t(UINT32_MAX));Put(handler+0xe8+0x40,uint8_t(1));
    Put(handler+0xe8+0x20,history);
    Text(panel,0x260,"");Put(panel+0x2e8,exclusions);
    Put(registry,entries);Put(registry+8,int32_t(1));Put(registry+12,int32_t(1));Put(entries,marketWrapper);
    Put(marketWrapper,module+kRvaGuiMarketVtable);Put(marketWrapper+0x10,uint32_t(79));
    Text(marketWrapper,queryOffset,"");Put(goodsRows,rows);
    Put(goodsRows+8,int32_t(1));Put(goodsRows+12,int32_t(1));Put(rows,row);
    Put(row,module+kRvaGuiGoodsVtable);Put(row+0x10,definition);Put(row+0x18,uint32_t(UINT32_MAX));Put(row+0x1c,uint32_t(79));
    Put(definition,module+kRvaGoodVtable);Put(definition+0x10,uint32_t(7));Put(definition+0x40,uint8_t(2));Put(definition+0x41,uint8_t(1));
    Put(gameRoot,module+ProfileValue(0x04689518,0x046b16e8));Put(gameRoot+0x588,uint32_t(4));Put(gameRoot+0x608,machine);
    Put(machine+0x108,epochs);Put(machine+0x114,uint32_t(3));Put(epochs+8,uint32_t(7));
    Put(cacheKey,uint32_t(2));Put(generation,uint32_t(7));
  }
  void Open(uint32_t market=79){
    Put(panel+0x70,market);Text(panel,0x30,"ironroad_logistics");
    Put(handler+0xe8+0x40,uint8_t(0));Put(handler+0xe8+0x2c,int32_t(2));
    Put(history,int32_t(3));Put(history+0x30,int32_t(9));
  }
  bool Read(uint64_t a,void* out,size_t n)const{
    if(a==module+kRvaInterfaceIdlerGlobal && n==8){std::memcpy(out,&global,8);return true;}
    if(a==module+kRvaGuiMarketRegistry && n==8){std::memcpy(out,&registryGlobal,8);return true;}
    if(a==module+ProfileValue(0x05c3ef90,0x05c70d70) && n==8){std::memcpy(out,&gameGlobal,8);return true;}
    if(a==module+ProfileValue(0x054368a8,0x054658c8) && n==4){std::memcpy(out,&initialized,4);return true;}
    if(a<root || a-root>bytes.size() || n>bytes.size()-(a-root))return false;
    std::memcpy(out,bytes.data()+a-root,n);return true;
  }
  auto Decode()const{return DecodeNativeMarketPanel([&](auto a,auto p,auto n){return Read(a,p,n);},module);}
};
void CheckMarketRows(){
  Fixture f;f.Open();
  constexpr int count=41; // R299 paused vanilla market
  f.Put(Fixture::goodsRows+8,int32_t(count));f.Put(Fixture::goodsRows+12,int32_t(count));
  for(int i=0;i<count;++i){
    auto row=Fixture::row+0x20*i,definition=Fixture::definition+0x50*i;
    f.Put(Fixture::rows+8*i,row);f.Put(row,Fixture::module+kRvaGuiGoodsVtable);
    f.Put(row+0x10,definition);f.Put(row+0x18,UINT32_MAX);f.Put(row+0x1c,uint32_t(79));
    f.Put(definition,Fixture::module+kRvaGoodVtable);f.Put(definition+0x10,uint32_t(count-1-i));
    f.Put(definition+0x40,uint8_t(2));f.Put(definition+0x41,uint8_t(1));
  }
  int calls=0;
  const auto result=DecodeNativeGoodsFilter([&](uint64_t a,void* p,size_t n){
    ++calls;
    if(a>=Fixture::rows && a<Fixture::row)Check(a+n<=Fixture::rows+8*count,"never read unused row slots");
    if(a>=Fixture::row && a<Fixture::definition){
      const auto off=(a-Fixture::row)%0x20;
      Check(off+n<=8 || (off>=0x10 && off+n<=0x20),"skip unverified row bytes");
    }
    if(a>=Fixture::definition && a<Fixture::exclusions){
      const auto off=(a-Fixture::definition)%0x50;
      Check(off+n<=8 || (off>=0x10 && off+n<=0x14) || (off>=0x40 && off+n<=0x42),"skip unverified goods bytes");
    }
    return f.Read(a,p,n);
  },Fixture::module,79,"",{});
  Check(result.goods && result.goods->size()==count && result.goods->front()==0 && result.goods->back()==40,
        "all 41 row identities survive the copy in sorted order");
  std::printf("native filter 41 rows: %d reads (previously 786)\n",calls);
  Check(calls<=460,"two passes use at most five reads per row plus table and cache");
  for(uint64_t target:{Fixture::rows+8*40,Fixture::row+0x10,Fixture::row+0x18,Fixture::row+0x1c,
                       Fixture::definition+0x40,Fixture::definition+0x41}){
    int reads=0;
    const auto changed=DecodeNativeMarketPanel([&](uint64_t a,void* p,size_t n){
      if(target>=a && target-a<n && ++reads==2)f.bytes[target-Fixture::root]^=1;
      return f.Read(a,p,n);
    },Fixture::module);
    Check(reads==2 && !changed.visibleGoods,"mutation in a grouped field rejects copied membership");
    f.bytes[target-Fixture::root]^=1;
  }
  f.Put(Fixture::goodsRows,UINT64_MAX-8);
  Check(!f.Decode().visibleGoods,"row table address overflow rejected");
  f.Put(Fixture::goodsRows,Fixture::rows);
  f.Put(Fixture::goodsRows+12,int32_t(count+1));
  Check(!f.Decode().visibleGoods,"row count above capacity rejected");
  f.Put(Fixture::goodsRows+8,int32_t(129));f.Put(Fixture::goodsRows+12,int32_t(129));
  Check(!f.Decode().visibleGoods,"oversized row table rejected before copying");
}
int main(){
  CheckMarketRows();
  Fixture f;auto s=f.Decode();Check(s.available && s.ingame && !s.marketOpen && s.market==UINT32_MAX && s.tab=="default","never-opened market is a known closed state");
  f.Open();s=f.Decode();Check(s.available && s.marketOpen && s.market==79 && s.tab=="ironroad_logistics","last native history entry identifies open market and heap tab key");
  Check(s.visibleGoods && *s.visibleGoods==std::vector<uint32_t>{7},"exact native cached row IDs reach copied UI state");
  f.Put(Fixture::marketWrapper+0x374,uint32_t(42));
  Check(f.Decode().simulationMarket==ProfileValue(42,UINT32_MAX),"1.15.3 never interprets string storage as a market id");
  f.Put(Fixture::epochs+8,uint32_t(8));Check(!f.Decode().visibleGoods,"clean rows with a retired original cache generation are unavailable");
  f.Put(Fixture::goodsRows+12,int32_t(0));Check(!f.Decode().visibleGoods,"stale empty cache cannot masquerade as a known empty filter");
  f=Fixture();f.Open();f.Put(Fixture::cacheKey,UINT32_MAX);f.Put(Fixture::generation,uint32_t(1));
  Check(f.Decode().visibleGoods.has_value(),"original out-of-range cache key uses generation one");
  f.Put(Fixture::generation,uint32_t(7));Check(!f.Decode().visibleGoods,"out-of-range cache key rejects another generation");
  f=Fixture();f.Open();f.Put(Fixture::machine+0x114,uint32_t(0));f.Put(Fixture::machine+0x108,uint64_t(0));f.Put(Fixture::generation,uint32_t(1));
  Check(f.Decode().visibleGoods.has_value(),"empty original invalidation table does not require an unused data pointer");
  f=Fixture();f.Open();f.initialized=0;Check(!f.Decode().visibleGoods,"uninitialized native epoch service is not invoked");
  f=Fixture();f.Open();f.Put(Fixture::gameRoot,uint64_t(0));Check(!f.Decode().visibleGoods,"wrong current game root cannot validate cached rows");
  f=Fixture();f.Open();f.Put(Fixture::gameRoot+0x588,uint32_t(1));Check(!f.Decode().visibleGoods,"non-ingame invalidation service cannot validate cached rows");
  f=Fixture();f.Open();f.Put(Fixture::epochs+8,uint32_t(0));f.Put(Fixture::generation,uint32_t(0));
  Check(f.Decode().visibleGoods.has_value(),"zero is a valid matching original generation");
  f=Fixture();f.Open();f.Put(Fixture::machine+0x108,UINT64_MAX-3);Check(!f.Decode().visibleGoods,"invalidation entry pointer overflow rejected");
  for(uint64_t address:{Fixture::epochs+8,Fixture::cacheKey,Fixture::generation,Fixture::machine+0x108,Fixture::machine+0x114}){
    f=Fixture();f.Open();int reads=0;
    s=DecodeNativeMarketPanel([&](auto a,auto p,auto n){
      if(a==address && ++reads==2)f.Put(address,uint32_t(9));
      return f.Read(a,p,n);
    },Fixture::module);
    Check(!s.visibleGoods,"native epoch or cache marker changes during copy reject rows");
  }
  f=Fixture();f.Open();
  f.Text(Fixture::panel,0x260,"谷物");f.Text(Fixture::marketWrapper,Fixture::queryOffset,"谷物");s=f.Decode();
  Check(s.visibleGoods && *s.visibleGoods==std::vector<uint32_t>{7},"localized query uses native results without English-key rematching");
  f.Text(Fixture::panel,0x260,"煤");Check(!f.Decode().visibleGoods,"new query cannot reuse old native search rows");
  f=Fixture();f.Open();f.Put(Fixture::dirty,uint8_t(1));Check(!f.Decode().visibleGoods,"dirty cache is unavailable, not a known empty filter");
  f=Fixture();f.Open();f.Put(Fixture::cacheLock,uint32_t(1));Check(!f.Decode().visibleGoods,"cache writer is never waited on");
  f=Fixture();f.Open();f.Put(Fixture::goodsRows+12,int32_t(0));s=f.Decode();Check(s.visibleGoods && s.visibleGoods->empty(),"clean zero rows means a known empty match set");
  f=Fixture();f.Open();f.Put(Fixture::panel+0x2f0,int32_t(1));f.Put(Fixture::panel+0x2f4,int32_t(1));f.Put(Fixture::exclusions,uint8_t(1));
  Check(!f.Decode().visibleGoods,"excluded category still in cache means pending native refresh");
  f.Put(Fixture::goodsRows+12,int32_t(0));s=f.Decode();Check(s.visibleGoods && s.visibleGoods->empty(),"native exclusions are not inverted into selected categories");
  f=Fixture();f.Open();f.Put(Fixture::row+0x1c,uint32_t(80));Check(!f.Decode().visibleGoods,"cached rows must belong to current panel market");
  f=Fixture();f.Open();f.Put(Fixture::registry+8,int32_t(2));f.Put(Fixture::registry+12,int32_t(2));f.Put(Fixture::entries+8,uint64_t(Fixture::marketWrapper));
  Check(!f.Decode().visibleGoods,"ambiguous native registry entry has no first-match fallback");
  f=Fixture();f.Open();int cacheReads=0;
  s=DecodeNativeMarketPanel([&](auto a,auto p,auto n){
    if(a==Fixture::dirty && ++cacheReads==2)f.Put(Fixture::dirty,uint8_t(1));
    return f.Read(a,p,n);
  },Fixture::module);
  Check(!s.visibleGoods,"cache mutation rejects copied membership");
  f=Fixture();f.Open();
  f.Put(Fixture::history+0x30,int32_t(3));s=f.Decode();Check(s.available && !s.marketOpen,"earlier cached market state cannot override another active panel");
  f.Open();f.Put(Fixture::handler+0xe8+0x40,uint8_t(1));Check(!f.Decode().marketOpen,"closed flag wins over retained history and selected tab");
  f.Open();f.Text(Fixture::panel,0x30,"default");s=f.Decode();Check(s.marketOpen && s.tab=="default","market open differs from selected logistics tab");
  for(const char* tab:{"states","straits"}){
    f.Text(Fixture::panel,0x30,tab);s=f.Decode();
    Check(s.marketOpen && s.tab==tab && !s.visibleGoods,"vanilla tabs do not activate logistics");
  }
  f=Fixture();f.Put(Fixture::machine+0x588,int32_t(1));s=f.Decode();Check(s.available && !s.ingame && !s.marketOpen,"non-ingame phase does not follow stale panel pointers");
  f=Fixture();f.Put(Fixture::handler,uint64_t(123));Check(!f.Decode().available,"wrong handler type rejected");
  f=Fixture();f.Put(Fixture::handler+0xe8,uint64_t(0));Check(!f.Decode().available,"bar ownership identity verified");
  f=Fixture();f.Put(Fixture::panels+9*8,uint64_t(UINT64_MAX-3));Check(!f.Decode().available,"bad panel pointer fails safely");
  f=Fixture();f.Open();f.Put(Fixture::panel+0x70,uint32_t(UINT32_MAX));Check(!f.Decode().available,"open panel without market cannot select a guessed market");
  f=Fixture();f.Put(Fixture::handler+0xe8+0x2c,int32_t(-1));Check(!f.Decode().available,"negative history count rejected");
  f=Fixture();f.Text(Fixture::panel,8,"goods_panel");Check(!f.Decode().available,"matching vtable alone cannot replace panel name");
  f=Fixture();int repeats=0;
  s=DecodeNativeMarketPanel([&](auto a,auto p,auto n){
    if(a==Fixture::module+kRvaInterfaceIdlerGlobal && ++repeats==2)f.global=0;
    return f.Read(a,p,n);
  },Fixture::module);
  Check(!s.available,"idler replacement during copy rejects mixed state");
  f=Fixture();f.Open();repeats=0;
  s=DecodeNativeMarketPanel([&](auto a,auto p,auto n){
    if(a==Fixture::key && ++repeats==2)f.bytes[Fixture::key-Fixture::root]='x';
    return f.Read(a,p,n);
  },Fixture::module);
  Check(!s.available,"selected tab heap mutation rejected");
  std::puts("PASS native market panel state, cached native search/category IDs, localized queries, empty/unavailable distinction and mutation rejection");
}

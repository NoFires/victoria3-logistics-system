#include "arrow_lease.h"
#include "ribbon_cache.h"
#include "profile.h"
#include <cstdio>
#include <cstdlib>
#include <memory>

void require(bool value,const char* message){if(!value){std::printf("FAIL: %s\n",message);std::exit(1);}}
constexpr auto graphicsRva=v3::ProfileValue(0x05c3f428,0x05c71210);
struct Memory {
  std::map<uint64_t,uint8_t> bytes;
  bool current=true,mutate=false;int graphicsReads=0;
  template<class T>void Put(uint64_t address,T value){
    auto* p=(uint8_t*)&value;for(size_t i=0;i<sizeof(value);++i)bytes[address+i]=p[i];
  }
  void Zero(uint64_t address,size_t size){for(size_t i=0;i<size;++i)bytes[address+i]=0;}
  bool Read(uint64_t address,void* out,size_t size){
    for(size_t i=0;i<size;++i){auto it=bytes.find(address+i);if(it==bytes.end())return false;((uint8_t*)out)[i]=it->second;}
    if(address==0x10000000+graphicsRva && ++graphicsReads==1 && mutate)Put<uint64_t>(address,0x9999);
    return true;
  }
};
int main(){
  using namespace v3;
  {
    struct Slot { bool arrow=true; std::shared_ptr<int> path=std::make_shared<int>(1); };
    RetiredArrowSlots<Slot> retired;
    RibbonCache cache;
    const auto ribbon=MakeRibbon("ironroad",{{0,0,0},{0,0,0},{1,0,0},{1,0,0}});
    cache.Request({ribbon});
    cache.Pump(1,[](size_t,const auto&){return true;},[]{return 0.0;});
    require(cache.Active().size()==1,"old device uploaded a visible ribbon");
    std::vector<std::unique_ptr<Slot>> active(2);
    active[1]=std::make_unique<Slot>();
    std::weak_ptr<int> retained=active[1]->path;
    auto* stable=&active[1]->path;
    retired.Retire(active,cache);
    cache.Request({ribbon});
    require(cache.Active().empty() && cache.Pending()==1,"same ribbon on a new device must upload again");
    require(active.empty() && !retained.expired() && retained.lock()==*stable,
        "device reset preserves the registered path address without an active slot");
    active.push_back(std::make_unique<Slot>());
    retired.Retire(active,cache);
    require(!retained.expired() && retired.CanUse(8189) && !retired.CanUse(8190),
        "retired registrations count against the lifetime pool cap across resets");
  }
  const uint64_t base=0x10000000,type=0x10000,arrow=0x20000,path=0x30000;
  const auto map=base+ProfileValue(0x0541f648,0x0544e658),allocator=base+ProfileValue(0x0540adc0,0x05439dc0);
  NativeArrowLease lease{"ironroadBuildingInputW0",arrow,type,path,0x40000,0x50000,0x60000};
  Memory good;
  good.Put<uint64_t>(base+graphicsRva,0x70000);
  good.Put<uint8_t>(base+ProfileValue(0x0541f698,0x0544e6a8),1);
  good.Put<uint64_t>(map+0x30,0x80000);
  good.Put<uint32_t>(map+0x3c,1);
  good.Put<uint8_t>(map+0x40,0);
  good.Zero(0x80000,3*0x30);good.Put<uint8_t>(0x80004,1);
  good.Put<uint64_t>(0x80008,0x90000);good.Put<uint64_t>(0x80018,lease.style.size());
  good.Put<uint64_t>(0x80020,31);good.Put<uint64_t>(0x80028,type);
  for(size_t i=0;i<=lease.style.size();++i)good.Put<uint8_t>(0x90000+i,i==lease.style.size()?0:lease.style[i]);
  good.Put<uint64_t>(type,base+ProfileValue(0x04acd9b0,0x04af8498));good.Put<uint64_t>(type+0x38,0xa0000);
  good.Put<uint32_t>(type+0x40,1);good.Put<uint32_t>(type+0x44,1);
  good.Put<uint64_t>(type+0x48,allocator);good.Zero(0xa0000,0x48);good.Put<uint64_t>(0xa0000,arrow);
  good.Put<uint64_t>(arrow,base+ProfileValue(0x048fec70,0x04929670));good.Put<uint64_t>(arrow+0x50,type);
  good.Put<uint64_t>(arrow+0x60,lease.constant);good.Put<uint64_t>(arrow+0x68,lease.vertex);
  good.Put<uint64_t>(arrow+0x70,path);good.Put<uint64_t>(path+0x10,lease.points);
  good.Put<uint32_t>(path+0x18,4096);good.Put<uint32_t>(path+0x1c,4);
  good.Put<uint64_t>(path+0x20,allocator);
  auto check=[&](Memory& memory,const std::vector<NativeArrowLease>& leases){
    std::string error;
    return ValidateNativeArrowLeases([&](auto a,auto b,auto c){return memory.Read(a,b,c);},
      base,0x70000,leases,[&]{return memory.current;},&error);
  };
  require(check(good,{lease}),"retained pool with current asset registration recovers");
  auto test=[&](auto change,const char* message){auto memory=good;change(memory);require(!check(memory,{lease}),message);};
  test([&](auto& m){m.template Put<uint64_t>(0x80028,type+0x100);},"replaced asset type rejected");
  test([&](auto& m){m.template Put<uint8_t>(0x80004,0);},"removed asset rejected");
  test([&](auto& m){m.template Put<uint64_t>(0xa0000,arrow+8);},"unregistered object rejected");
  test([&](auto& m){m.template Put<uint64_t>(arrow,base+0x046588f0);},"wrong arrow type rejected");
  test([&](auto& m){m.template Put<uint64_t>(arrow,base+ProfileValue(0x04929670,0x048fec70));},"arrow from other build rejected");
  test([&](auto& m){m.template Put<uint64_t>(type,base+ProfileValue(0x04af8498,0x04acd9b0));},"asset from other build rejected");
  test([&](auto& m){m.template Put<uint8_t>(map+0x50,0);},"uninitialized asset map rejected");
  test([&](auto& m){m.template Put<uint64_t>(arrow+0x70,path+8);},"retained path replaced rejected");
  test([&](auto& m){m.template Put<uint64_t>(arrow+0x68,lease.vertex+8);},"replaced VB rejected");
  test([&](auto& m){m.template Put<uint64_t>(arrow+0x60,lease.constant+8);},"replaced CB rejected");
  test([&](auto& m){m.template Put<uint64_t>(path+0x10,lease.points+8);},"retained points replaced rejected");
  test([&](auto& m){m.template Put<uint32_t>(path+0x1c,4097);},"invalid path count rejected");
  test([&](auto& m){m.template Put<uint64_t>(type+0x48,base);},"unknown registry allocator rejected");
  test([&](auto& m){m.template Put<uint32_t>(type+0x44,8193);},"registration count bound enforced");
  test([&](auto& m){m.template Put<uint32_t>(map+0x3c,65536);},"asset map bound enforced");
  test([&](auto& m){m.template Put<uint64_t>(map+0x30,UINT64_MAX-16);},"asset entry pointer overflow rejected");
  test([&](auto& m){m.template Put<uint64_t>(base+graphicsRva,0x70001);},"changed graphics device rejected");
  test([&](auto& m){m.bytes.erase(path+0x10);},"unreadable retained state rejected");
  test([&](auto& m){m.mutate=true;m.graphicsReads=0;},"changes during recovery copy rejected");
  test([&](auto& m){m.current=false;},"retired request rejected");
  auto duplicate=good;require(!check(duplicate,{lease,lease}),"duplicate native slot rejected");
  auto stale=good;int checks=0;std::string error;
  require(!ValidateNativeArrowLeases([&](auto a,auto b,auto c){return stale.Read(a,b,c);},
    base,0x70000,{lease},[&]{return ++checks==1;},&error),"world replaced before commit cannot recover");
  auto empty=good;require(check(empty,{}),"unused pool can enter a fresh world with unchanged graphics");

  // Extended Wave-1 coverage:
  // 1) Multi-reset permanent retirement until the entire 8,192 lifetime cap is exhausted,
  //    ensuring retired &slot.path storage stays alive/unoverwritten, empty/unregistered slots
  //    do not consume lifetime quota, and remaining quota 0 degrades gracefully with zero uploads.
  {
    struct Slot {
      bool arrow = false;
      std::shared_ptr<int> path = std::make_shared<int>(42);
    };
    RetiredArrowSlots<Slot> retired;
    RibbonCache cache;
    std::vector<std::weak_ptr<int>> retained;
    std::vector<const std::shared_ptr<int>*> stableAddresses;

    // Null slots and arrow==false slots must NOT consume any of the 8,192 lifetime quota.
    {
      std::vector<std::unique_ptr<Slot>> inert(5);
      inert[0] = std::make_unique<Slot>();  // arrow == false
      inert[2] = std::make_unique<Slot>();  // arrow == false
      retired.Retire(inert, cache);
      require(inert.empty() && retired.CanUse(8191) && !retired.CanUse(8192),
              "empty or unregistered slots do not consume 8192 lifetime quota");
    }

    // Retire 8,192 registered slots across 4 device resets (2,048 per reset).
    for (int reset = 0; reset < 4; ++reset) {
      std::vector<std::unique_ptr<Slot>> active;
      active.reserve(2048);
      for (int i = 0; i < 2048; ++i) {
        auto s = std::make_unique<Slot>();
        s->arrow = true;
        *s->path = reset * 10000 + i;
        retained.push_back(s->path);
        stableAddresses.push_back(&s->path);
        active.push_back(std::move(s));
      }
      retired.Retire(active, cache);
      require(active.empty(), "Retire drains active vector on every device reset");
      const size_t expectedRemaining = 8192u - size_t(reset + 1) * 2048u;
      if (expectedRemaining > 0) {
        require(retired.CanUse(expectedRemaining - 1) && !retired.CanUse(expectedRemaining),
                "remaining quota decreases permanently by exact retired slot count");
      } else {
        require(!retired.CanUse(0), "8192 retired slots completely exhaust lifetime quota");
      }
    }

    // All 8,192 retired slots remain permanently alive at their original stable addresses.
    require(retained.size() == 8192 && stableAddresses.size() == 8192,
            "tracked all 8192 retired slots");
    for (size_t i = 0; i < retained.size(); ++i) {
      auto locked = retained[i].lock();
      require(locked && locked == *stableAddresses[i],
              "every retired slot preserves stable &path lifetime across full exhaustion");
    }

    // With 0 remaining quota, RibbonCache gracefully drops new geometry at 16/frame without uploads.
    RibbonBatch postExhaust;
    for (int i = 0; i < 20; ++i) {
      postExhaust.push_back(MakeRibbon("ironroadBuildingOutput",
          {{float(i),0,0},{float(i),0,0},{float(i+1),0,1},{float(i+1),0,1}}));
    }
    cache.Request(PrepareRibbonBatch(postExhaust));
    unsigned uploads = 0;
    cache.Pump(1, [&](size_t, const auto&) { ++uploads; return true; }, [] { return 0.0; });
    require(uploads == 0 && cache.Active().empty() && cache.Dropped() == 16 && cache.Pending() == 4,
            "exhausted quota drops 16/frame cleanly with zero uploads");
    cache.Pump(2, [&](size_t, const auto&) { ++uploads; return true; }, [] { return 0.0; });
    require(uploads == 0 && cache.Active().empty() && cache.Dropped() == 20 && cache.Pending() == 0,
            "exhausted quota finishes dropping remaining entries on next frame");
  }

  // 2) Multi-style cross-save validation covering BOTH SSO short key (<16 chars) and heap key (>=16 chars),
  //    plus negative checks for non-ironroad prefix, ambiguous style mapping, and missing secondary asset.
  {
    const uint64_t type2 = 0x11000, arrow2 = 0x21000, path2 = 0x31000;
    NativeArrowLease ssoLease{"ironroadRed", arrow2, type2, path2, 0x41000, 0x51000, 0x61000};
    Memory multi = good;
    // Place second style ("ironroadRed", length 11, SSO capacity 15) in asset table slot 1.
    const uint64_t slot1 = 0x80000 + 0x30;
    multi.Put<uint8_t>(slot1 + 0x04, 1);
    for (size_t i = 0; i <= ssoLease.style.size(); ++i) {
      multi.Put<uint8_t>(slot1 + 0x08 + i, i == ssoLease.style.size() ? 0 : ssoLease.style[i]);
    }
    multi.Put<uint64_t>(slot1 + 0x18, ssoLease.style.size());
    multi.Put<uint64_t>(slot1 + 0x20, 15);
    multi.Put<uint64_t>(slot1 + 0x28, type2);

    multi.Put<uint64_t>(type2, base + ProfileValue(0x04acd9b0, 0x04af8498));
    multi.Put<uint64_t>(type2 + 0x38, 0xa1000);
    multi.Put<uint32_t>(type2 + 0x40, 1);
    multi.Put<uint32_t>(type2 + 0x44, 1);
    multi.Put<uint64_t>(type2 + 0x48, allocator);
    multi.Zero(0xa1000, 0x48);
    multi.Put<uint64_t>(0xa1000, arrow2);

    multi.Put<uint64_t>(arrow2, base + ProfileValue(0x048fec70, 0x04929670));
    multi.Put<uint64_t>(arrow2 + 0x50, type2);
    multi.Put<uint64_t>(arrow2 + 0x60, ssoLease.constant);
    multi.Put<uint64_t>(arrow2 + 0x68, ssoLease.vertex);
    multi.Put<uint64_t>(arrow2 + 0x70, path2);
    multi.Put<uint64_t>(path2 + 0x10, ssoLease.points);
    multi.Put<uint32_t>(path2 + 0x18, 4096);
    multi.Put<uint32_t>(path2 + 0x1c, 4);
    multi.Put<uint64_t>(path2 + 0x20, allocator);

    require(check(multi, {lease, ssoLease}),
            "multi-style pool with both heap key and SSO key validates cleanly");

    // Non-ironroad style prefix must be rejected.
    NativeArrowLease badPrefix = ssoLease;
    badPrefix.style = "supplyRouteArrow";
    require(!check(multi, {lease, badPrefix}), "non-ironroad style lease rejected");

    // Ambiguous style mapping (same style pointing to two different type addresses) rejected.
    NativeArrowLease ambiguous = ssoLease;
    ambiguous.style = lease.style;
    require(!check(multi, {lease, ambiguous}), "ambiguous style-to-type mapping rejected");

    // Removing the SSO asset entry fails multi-style validation.
    Memory missingSecond = multi;
    missingSecond.Put<uint8_t>(slot1 + 0x04, 0);
    require(!check(missingSecond, {lease, ssoLease}),
            "removal of secondary style asset rejects entire pool recovery");
  }

  std::puts("PASS: current native asset membership, retained pool resources, bounds, mutation, stale-world recovery, 8192 exhaustion, and multi-style SSO/heap validation");
}

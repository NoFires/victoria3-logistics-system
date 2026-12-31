// Exercise the production private map decoder without invoking a game getter.
// Including the implementation keeps this raw-layout test seam out of the API.
#ifndef V3_GUI_PROBE_SOURCE
#define V3_GUI_PROBE_SOURCE "../src/variable_probe.cpp"
#endif
#include V3_GUI_PROBE_SOURCE
#include <array>
#include <chrono>
#include <cstdlib>
using namespace v3;
void Check(bool ok,const char* why){if(!ok){std::printf("FAIL: %s\n",why);std::exit(1);}}
int main(){
  constexpr size_t count=4096;
  std::vector<std::string> names,values;names.reserve(count);values.reserve(count);
  for(size_t i=0;i<count;++i){names.push_back("unrelated_gui_variable_"+std::to_string(i));values.push_back("unrelated_gui_value_"+std::to_string(i));}
  names[5]="ironroad_market_hover_grain";names[50]="ironroad_market_hover_clothes";
  values[5]=values[50]="ironroad-hover-1-9-0";
  std::vector<std::array<uint8_t,0x48>> entries(count);
  std::array<uint8_t,0x28> header{};
  auto put=[](auto& data,size_t offset,auto value){std::memcpy(data.data()+offset,&value,sizeof(value));};
  auto stringAt=[&](size_t index,size_t offset,const std::string& text){
    MsvcStringStorage s{};
    if(text.size()<16)InitSso(&s,text);
    else {const auto p=text.data();std::memcpy(s.data,&p,sizeof(p));s.size=s.capacity=text.size();}
    std::memcpy(entries[index].data()+offset,&s,sizeof(s));
  };
  for(size_t i=0;i<count;++i){
    put(entries[i],0,Murmur3(names[i].data(),names[i].size()));entries[i][4]=1;
    stringAt(i,8,names[i]);stringAt(i,0x28,values[i]);
  }
  put(header,8,entries.data());put(header,0x10,int32_t(count));put(header,0x14,uint32_t(count-1));
  put(header,0x1c,float(.75));
  // Distinct full keys can share a stored hash. Only hash-prefiltering is unsafe.
  put(entries[17],0,Murmur3(names[5].data(),names[5].size()));
  const std::vector<std::string> wanted{names[5],names[50]};
  auto filtered=[&](const std::vector<std::string>& keys){
    GuiVariableProbe p;
#ifdef V3_LEGACY_FULL_GUI_PROBE
    ReadMapObject(header.data(),&p);
#else
    ReadMapObject(header.data(),&p,&keys);
#endif
    return p;
  };
  GuiVariableProbe full;Check(ReadMapObject(header.data(),&full) && full.entries.size()==count,"full diagnostic enumeration retained");
  auto result=filtered(wanted);
  std::printf("GUI probe copied full=%zu selected=%zu\n",full.entries.size(),result.entries.size());
  Check(result.ok && result.count==int32_t(count) && result.mask==count-1 && result.entries.size()==2,
        "formal poll copies only requested exact keys instead of every unrelated variable");
  Check(result.entries[0].key==names[5] && result.entries[1].key==names[50] && result.entries[0].value==values[5],
        "bucket order, complete values and distinct colliding keys preserved");
  Check(filtered({names[5],names[5]}).entries.size()==1,"duplicate requests do not duplicate ambiguous hover rows");
  Check(filtered({}).ok && filtered({}).entries.empty(),"empty request is known empty, not full enumeration");
  Check(filtered({"ironroad_hide_flows"}).ok && filtered({"ironroad_hide_flows"}).entries.empty(),"missing key is known absent");
  Check(!filtered({""}).ok && !filtered({std::string(257,'x')}).ok && !filtered(std::vector<std::string>(4097,"x")).ok,
        "invalid or unbounded requested keys rejected");
  const auto original=entries[5];
  put(entries[5],0x40,uint64_t(0x10001));
  Check(filtered(wanted).entries.size()==1,"unreadable/invalid matching value cannot become a live hover");entries[5]=original;
  std::string longKey(257,'x');stringAt(5,8,longKey);put(entries[5],0,Murmur3(longKey.data(),256));
  Check(filtered({longKey.substr(0,256)}).entries.empty(),"truncated diagnostic key cannot impersonate an exact requested key");entries[5]=original;
  values[5]="short";stringAt(5,0x28,values[5]);
  Check(filtered(wanted).entries[0].value=="short","SSO values use the same verified layout");
  auto invalid=header;
  put(header,0x10,int32_t(-1));Check(!filtered(wanted).ok,"negative map count rejected");header=invalid;
  put(header,0x14,uint32_t(100001));Check(!filtered(wanted).ok,"excess bucket range rejected");header=invalid;
  put(header,8,uintptr_t(1));Check(!filtered(wanted).ok,"unreadable entry array rejected");header=invalid;
#ifndef V3_LEGACY_FULL_GUI_PROBE
  Check(!ProbeGuiVariableKeys(nullptr,wanted).ok,"missing game base does not invoke a getter");
#endif
  const auto beforeHeader=header;
  const auto beforeEntries=entries;
  auto start=std::chrono::steady_clock::now();
  for(unsigned i=0;i<20;++i){GuiVariableProbe p;Check(ReadMapObject(header.data(),&p),"full benchmark decoder");}
  const double fullMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()/20;
  start=std::chrono::steady_clock::now();
  for(unsigned i=0;i<100;++i)Check(filtered(wanted).entries.size()==2,"filtered benchmark remains exact");
  const double selectedMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()/100;
  Check(header==beforeHeader && entries==beforeEntries,"read-only probe leaves source bytes unchanged");
  std::printf("GUI probe 4096-entry fixture full=%.4f ms filtered=%.4f ms (diagnostic benchmark, not game FPS)\n",fullMs,selectedMs);
  {
    // True Paradox Robin-Hood table layout (tail-extended and wrapping), collisions,
    // long-key guard, FindEntry O(maxProbe) hit/miss, and empty count==0 fast path.
    auto buildRh=[&](size_t cap,size_t tail,bool wrap,const std::vector<std::pair<std::string,std::string>>& items,
                     std::vector<std::array<uint8_t,0x48>>& outEntries,
                     std::vector<std::string>& keyStore,std::vector<std::string>& valStore,
                     std::array<uint8_t,0x28>& outHdr){
      outEntries.assign(cap+tail,{});
      keyStore.clear();valStore.clear();
      keyStore.reserve(items.size());valStore.reserve(items.size());
      uint8_t maxProbe=0;
      const uint32_t mask=uint32_t(cap-1);
      auto storeStr=[&](std::array<uint8_t,0x48>& e,size_t off,const std::string& text,std::vector<std::string>& store){
        MsvcStringStorage s{};
        if(text.size()<16)InitSso(&s,text);
        else{store.push_back(text);const char* p=store.back().c_str();std::memcpy(s.data,&p,sizeof(p));s.size=s.capacity=text.size();}
        std::memcpy(e.data()+off,&s,sizeof(s));
      };
      for(const auto& [k,v]:items){
        std::array<uint8_t,0x48> cur{};
        uint32_t h=Murmur3(k.data(),k.size());
        put(cur,0,h);cur[4]=1;
        storeStr(cur,8,k,keyStore);storeStr(cur,0x28,v,valStore);
        size_t pos=size_t(h&mask);
        while(true){
          Check(wrap || pos<outEntries.size(),"tail fixture large enough");
          const size_t idx=wrap?(pos&mask):pos;
          if(outEntries[idx][4]==0){
            outEntries[idx]=cur;
            if(cur[4]>0 && cur[4]-1>maxProbe)maxProbe=uint8_t(cur[4]-1);
            break;
          }
          if(outEntries[idx][4]<cur[4]){
            std::swap(outEntries[idx],cur);
            if(outEntries[idx][4]-1>maxProbe)maxProbe=uint8_t(outEntries[idx][4]-1);
          }
          ++pos;++cur[4];
        }
      }
      outHdr={};
      put(outHdr,8,outEntries.data());
      put(outHdr,0x10,int32_t(items.size()));
      put(outHdr,0x14,mask);
      outHdr[0x18]=maxProbe;
      put(outHdr,0x1c,float(.75));
      return maxProbe;
    };
    std::vector<std::pair<std::string,std::string>> rhItems;
    rhItems.reserve(3002);
    for(size_t i=0;i<2950;++i)rhItems.emplace_back("var_bg_"+std::to_string(i),"val_"+std::to_string(i));
    for(size_t i=0;i<50;++i)rhItems.emplace_back("ironroad_market_hover_good_"+std::to_string(i),"ctx-"+std::to_string(i));
    // Ensure at least one genuine tail spill at bucket 4096 so wrap-vs-tail is provably tail-extended.
    int tailAdded=0;
    for(int i=0;i<50000 && tailAdded<2;++i){
      std::string cand="tail_spill_"+std::to_string(i);
      if((Murmur3(cand.data(),cand.size())&4095u)==4095u){
        rhItems.emplace_back(std::move(cand),"tv_"+std::to_string(tailAdded++));
      }
    }
    Check(tailAdded==2,"found two tail-spilling keys for bucket 4095");
    std::vector<std::array<uint8_t,0x48>> rhEntries;
    std::vector<std::string> kStore,vStore;
    std::array<uint8_t,0x28> rhHdr{};
    const uint8_t maxProbe=buildRh(4096,32,false,rhItems,rhEntries,kStore,vStore,rhHdr);
    RegionCache rc;
    const auto layout=InspectRobinHoodLayout(reinterpret_cast<const uint8_t*>(rhEntries.data()),int32_t(rhItems.size()),4095,maxProbe,rc);
    Check(layout.valid && !layout.wrap,"tail-extended Robin-Hood layout validated");
    std::vector<std::string> rhWanted;
    for(size_t i=0;i<50;++i)rhWanted.push_back("ironroad_market_hover_good_"+std::to_string(i));
    rhWanted.push_back("ironroad_missing_key");
    GuiVariableProbe rhFull,rhSel;
    Check(ReadMapObject(rhHdr.data(),&rhFull) && rhFull.entries.size()==rhItems.size(),"Robin-Hood full scan matches item count");
    Check(ReadMapObject(rhHdr.data(),&rhSel,&rhWanted) && rhSel.entries.size()==50,"Robin-Hood keyed lookup finds all 50 keys");
    std::vector<std::string> expectedOrder;
    for(const auto& e:rhFull.entries)if(std::find(rhWanted.begin(),rhWanted.end(),e.key)!=rhWanted.end())expectedOrder.push_back(e.key);
    Check(expectedOrder.size()==50,"expected bucket order built");
    for(size_t i=0;i<50;++i)Check(rhSel.entries[i].key==expectedOrder[i],"Robin-Hood preserves exact bucket order");
    auto* foundVal=FindEntry(rhHdr.data(),Murmur3("ironroad_market_hover_good_7",28),"ironroad_market_hover_good_7");
    Check(foundVal && foundVal->size==5,"FindEntry hits in Robin-Hood map");
    Check(!FindEntry(rhHdr.data(),Murmur3("ironroad_missing_key",20),"ironroad_missing_key"),"FindEntry misses cleanly in Robin-Hood map");
    // Ensure a real tail key is also found by keyed lookup and FindEntry.
    const std::string& tailKey=rhItems.back().first;
    GuiVariableProbe tailProbe;
    const std::vector<std::string> tailWanted{tailKey};
    Check(ReadMapObject(rhHdr.data(),&tailProbe,&tailWanted) && tailProbe.entries.size()==1 && tailProbe.entries[0].key==tailKey,
          "tail-extended Robin-Hood lookup finds spilled tail key");
    auto* tailFound=FindEntry(rhHdr.data(),Murmur3(tailKey.data(),tailKey.size()),tailKey);
    Check(tailFound && std::string(tailFound->data,tailFound->size)==rhItems.back().second,
          "FindEntry finds spilled tail key");
    // Empty count==0 succeeds without touching entries.
    std::array<uint8_t,0x28> emptyHdr{};
    put(emptyHdr,0x14,uint32_t(4095));
    GuiVariableProbe emptyProbe;
    Check(ReadMapObject(emptyHdr.data(),&emptyProbe,&rhWanted) && emptyProbe.entries.empty(),"count==0 empty map short-circuits safely");
    Check(!FindEntry(emptyHdr.data(),0,"missing"),"FindEntry returns nullptr for count==0");
    // Wrapping Robin-Hood mode check.
    std::vector<std::pair<std::string,std::string>> wrapItems;
    for(size_t i=0;i<24;++i)wrapItems.emplace_back("wrap_key_"+std::to_string(i),"wv_"+std::to_string(i));
    std::vector<std::array<uint8_t,0x48>> wrapEntries;
    std::vector<std::string> wk,wv;std::array<uint8_t,0x28> wrapHdr{};
    const uint8_t wProbe=buildRh(32,0,true,wrapItems,wrapEntries,wk,wv,wrapHdr);
    RegionCache wrc;
    const auto wLayout=InspectRobinHoodLayout(reinterpret_cast<const uint8_t*>(wrapEntries.data()),int32_t(wrapItems.size()),31,wProbe,wrc);
    if(wLayout.valid){
      GuiVariableProbe wp;
      const std::vector<std::string> wrapWanted{"wrap_key_3","wrap_key_19","nope"};
      Check(ReadMapObject(wrapHdr.data(),&wp,&wrapWanted) && wp.entries.size()==2,
            "wrapping Robin-Hood lookup matches exact keys");
    }
    // Regression (#61 P1 #4): wrapping table with maxProbe > 0 and readable adjacent
    // memory past `buckets` holding a fake sentinel entry. Even when sparse sampling
    // misses the wrap slot, probing must never read past `buckets` and must find the
    // wrapped key.
    {
      constexpr size_t cap = 64;
      const uint32_t mask = uint32_t(cap - 1);
      std::vector<std::array<uint8_t, 0x48>> ambEntries(cap + 8);
      std::vector<std::string> ak, av;
      auto putEntry = [&](size_t idx, const std::string& key, const std::string& val, uint8_t psl) {
        std::array<uint8_t, 0x48> cur{};
        put(cur, 0, Murmur3(key.data(), key.size()));
        cur[4] = psl;
        MsvcStringStorage ks{}, vs{};
        if (key.size() < 16) InitSso(&ks, key);
        else { ak.push_back(key); const char* p = ak.back().c_str(); std::memcpy(ks.data, &p, sizeof(p)); ks.size = ks.capacity = key.size(); }
        if (val.size() < 16) InitSso(&vs, val);
        else { av.push_back(val); const char* p = av.back().c_str(); std::memcpy(vs.data, &p, sizeof(p)); vs.size = vs.capacity = val.size(); }
        std::memcpy(cur.data() + 0x08, &ks, sizeof(ks));
        std::memcpy(cur.data() + 0x28, &vs, sizeof(vs));
        ambEntries[idx] = cur;
      };
      // Find two keys that hash to bucket cap-1 and one decoy that hashes to bucket 10.
      std::string kHome, kWrap, kMid;
      for (int i = 0; i < 20000 && (kHome.empty() || kWrap.empty() || kMid.empty()); ++i) {
        std::string cand = "amb_k_" + std::to_string(i);
        const size_t h = size_t(Murmur3(cand.data(), cand.size()) & mask);
        if (h == cap - 1 && kHome.empty()) kHome = cand;
        else if (h == cap - 1 && kWrap.empty()) kWrap = cand;
        else if (h == 10 && kMid.empty()) kMid = cand;
      }
      Check(!kHome.empty() && !kWrap.empty() && !kMid.empty(), "found wrap test keys");
      putEntry(10, kMid, "mid_val", 1);
      putEntry(cap - 1, kHome, "home_val", 1);
      // Wrapped slot sits at index 0 (home=63 -> slot=0, psl=2).
      putEntry(0, kWrap, "wrap_val", 2);
      // Place fake sentinel bytes in readable adjacent memory at index `cap` (out of table bounds).
      putEntry(cap, kWrap, "BAD_OOB_TAIL", 2);
      std::array<uint8_t, 0x28> ambHdr{};
      put(ambHdr, 8, ambEntries.data());
      put(ambHdr, 0x10, int32_t(3));
      put(ambHdr, 0x14, mask);
      ambHdr[0x18] = uint8_t(1);
      put(ambHdr, 0x1c, float(.5));
      GuiVariableProbe ambProbe;
      const std::vector<std::string> ambWanted{kWrap, "absent_key"};
      Check(ReadMapObject(ambHdr.data(), &ambProbe, &ambWanted) &&
                ambProbe.entries.size() == 1 && ambProbe.entries[0].value == "wrap_val",
            "wrap boundary check prevents OOB tail read and finds wrapped key");
      auto* ambFound = FindEntry(ambHdr.data(), Murmur3(kWrap.data(), kWrap.size()), kWrap);
      Check(ambFound && std::string(ambFound->data, ambFound->size) == "wrap_val",
            "FindEntry finds wrapped key without touching OOB sentinel");
      // Also test unproven layout (maxProbe > 0, no wrap and no tail): must not probe past buckets.
      std::vector<std::array<uint8_t, 0x48>> unpEntries(cap + 8);
      std::string kColl1, kColl2;
      for (int i = 0; i < 20000 && (kColl1.empty() || kColl2.empty()); ++i) {
        std::string cand = "unp_k_" + std::to_string(i);
        if ((Murmur3(cand.data(), cand.size()) & mask) == 20) {
          if (kColl1.empty()) kColl1 = cand; else kColl2 = cand;
        }
      }
      Check(!kColl1.empty() && !kColl2.empty(), "found unproven collision keys");
      // Reuse lambda via temp swap
      ambEntries.swap(unpEntries);
      putEntry(20, kColl1, "c1", 1);
      putEntry(21, kColl2, "c2", 2);
      // Put a bogus non-matching entry at cap to simulate unrelated heap memory.
      put(ambEntries[cap], 0, uint32_t(0x12345678));
      ambEntries[cap][4] = 2;
      std::array<uint8_t, 0x28> unpHdr{};
      put(unpHdr, 8, ambEntries.data());
      put(unpHdr, 0x10, int32_t(2));
      put(unpHdr, 0x14, mask);
      unpHdr[0x18] = uint8_t(1);
      RegionCache urc;
      const auto uLayout = InspectRobinHoodLayout(reinterpret_cast<const uint8_t*>(ambEntries.data()), 2, mask, 1, urc);
      Check(!uLayout.valid, "unproven maxProbe>0 layout without wrap or verified tail falls back safely");
      GuiVariableProbe uProbe;
      const std::vector<std::string> uWanted{kColl1, kColl2};
      Check(ReadMapObject(unpHdr.data(), &uProbe, &uWanted) && uProbe.entries.size() == 2,
            "linear fallback still finds all valid keys in unproven layout");
      ambEntries.swap(unpEntries);
    }
    // Performance comparison: Robin-Hood 50-key probe vs full scan.
    start=std::chrono::steady_clock::now();
    for(unsigned i=0;i<20;++i){GuiVariableProbe p;Check(ReadMapObject(rhHdr.data(),&p),"RH full bench");}
    const double rhFullMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()/20;
    start=std::chrono::steady_clock::now();
    for(unsigned i=0;i<200;++i){GuiVariableProbe p;Check(ReadMapObject(rhHdr.data(),&p,&rhWanted) && p.entries.size()==50,"RH probe bench");}
    const double rhProbeMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()/200;
    std::printf("RH 4096-bucket (3000 entries, 50 keys, maxProbe=%u) full=%.4f ms probe=%.4f ms\n",unsigned(maxProbe),rhFullMs,rhProbeMs);
  }
  std::puts("PASS: exact GUI key selection, hash collisions, order, missing/SSO/truncated/invalid keys and read-only bounds");
}

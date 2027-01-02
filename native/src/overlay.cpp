#include "overlay.h"
#include "native_trade_view.h"
#include "shadow_session.h"
#include "state_market.h"
#include "native_rail.h"
#include "native_economy.h"
#include "native_access.h"
#include "native_strait_probe.h"
#include "native_path_probe.h"
#include "native_port_approach.h"
#include "native_sea_cache.h"
#include "frame_timing.h"
#include "desktop_test_input.h"
#include "readback_format.h"
#include "native_logistics_sort.h"

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include "hook_backend.h"
#include "v3mf_plugin.h"
#include "../third_party/v3mf/v3mf_gfx.h"
#ifdef FREIGHT_V3MF_PLUGIN
#include "../third_party/v3mf/v3mf.h"
#endif
#include <dxgi1_2.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <set>
#include <tuple>
#include <unordered_set>

#include "log.h"
#include "offsets.h"
#include "arrow_geometry.h"
#include "dev_snapshot.h"
#include "variable_probe.h"
#include "goods_snapshot.h"
#include <intrin.h>
#include "embedded_assets.h"
#include "util.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam,
                                                             LPARAM lParam);

namespace v3 {
namespace {

using FnPresent = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
using FnPresent1 = HRESULT(WINAPI*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using FnResizeBuffers = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
uint64_t NowQpcUs() {
  static const uint64_t freq = []() -> uint64_t {
    LARGE_INTEGER f{};
    return QueryPerformanceFrequency(&f) && f.QuadPart > 0 ? uint64_t(f.QuadPart) : 0;
  }();
  if (!freq) return 0;
  LARGE_INTEGER now{};
  if (!QueryPerformanceCounter(&now) || now.QuadPart <= 0) return 0;
  const uint64_t ticks = uint64_t(now.QuadPart);
  return (ticks / freq) * 1000000ULL + ((ticks % freq) * 1000000ULL) / freq;
}
std::string TrimAscii(std::string s) {
  auto isWs = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
  while (!s.empty() && isWs(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
  while (!s.empty() && isWs(static_cast<unsigned char>(s.back()))) s.pop_back();
  return s;
}
using FnD3D11CreateDeviceAndSwapChain = HRESULT(WINAPI*)(
    IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
    const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*,
    ID3D11DeviceContext**);
FnD3D11CreateDeviceAndSwapChain ResolveD3D11CreateDeviceAndSwapChain() {
  static const FnD3D11CreateDeviceAndSwapChain s_fn = []() -> FnD3D11CreateDeviceAndSwapChain {
    static HMODULE s_mod = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!s_mod) return nullptr;
    return reinterpret_cast<FnD3D11CreateDeviceAndSwapChain>(
        reinterpret_cast<void*>(GetProcAddress(s_mod, "D3D11CreateDeviceAndSwapChain")));
  }();
  return s_fn;
}
// Persistent trampoline slots passed directly to hook_raw so callbacks never read unset pointers.
v3::map_overlay::PersistentRawHookSlot g_origStateUpdateAccessAndImpactSlot;
v3::map_overlay::PersistentRawHookSlot g_origStateRebuildOrdersSlot;
v3::map_overlay::PersistentRawHookSlot g_origAccessScopeEndSlot;
v3::map_overlay::PersistentRawHookSlot g_origDestroyNativeWorldSlot;
v3::map_overlay::PersistentRawHookSlot g_origPresentSlot;
v3::map_overlay::PersistentRawHookSlot g_origPresent1Slot;
v3::map_overlay::PersistentRawHookSlot g_origResizeBuffersSlot;

bool IsValidGfxServiceTable(const V3MF_API* api, const void** outSvc) {
  if (outSvc) *outSvc = nullptr;
  if (!api || !V3MF_HAS(api, get_service)) return false;
  const auto* svc = static_cast<const V3MF_Gfx*>(api->get_service(v3::gfx::kV3mfGfxServiceName));
  if (!v3mf_gfx_valid(svc)) return false;
  if (outSvc) *outSvc = svc;
  return true;
}

std::string NormalizeGfxHostMode(std::string value, bool* outValid) {
  if (outValid) *outValid = true;
  value = TrimAscii(std::move(value));
  for (char& ch : value) {
    if (ch >= 'A' && ch <= 'Z') ch = char(ch + ('a' - 'A'));
  }
  if (value.empty() || value == "auto") return "auto";
  if (value == "on" || value == "1" || value == "true") return "on";
  if (value == "off" || value == "0" || value == "false") return "off";
  if (outValid) *outValid = false;
  return "auto";
}

uint8_t EncodeGfxHostMode(const std::string& mode) noexcept {
  if (mode == "on") return 1u;
  if (mode == "off") return 2u;
  return 0u;
}

const char* DecodeGfxHostMode(uint8_t encoded) noexcept {
  switch (encoded) {
    case 1u: return "on";
    case 2u: return "off";
    default: return "auto";
  }
}

const char* PanelAdapterStateName(PanelAdapterState state) noexcept {
  switch (state) {
    case PanelAdapterState::Attached: return "attached";
    case PanelAdapterState::Unavailable: return "unavailable";
    default: return "detached";
  }
}

bool HasExclusiveHostRawHook(const V3MF_API* api, void* target) noexcept {
#ifdef FREIGHT_V3MF_PLUGIN
  if (!api || !target || !V3MF_HAS(api, query_hook)) return false;
  V3MF_HookInfo info{};
  info.struct_size = uint32_t(sizeof(info));
  return api->query_hook(target, &info) == V3MF_OK &&
         info.kind == V3MF_HOOK_RAW && info.state != 0;
#else
  (void)api;
  (void)target;
  return false;
#endif
}

v3::map_overlay::RawHookInstallerOps MakeRawHookInstallerOps() {
  v3::map_overlay::RawHookInstallerOps ops{};
  ops.installRaw = [](const char* name, void* target, void* detour, void** outOriginalSlot,
                      std::string* error) {
    return v3::hooks::Install(name, target, detour, outOriginalSlot, v3::hooks::Kind::Raw, error);
  };
  ops.unhook = [](void* target, std::string* error) {
    return v3::hooks::Disable(target, error);
  };
  return ops;
}
#ifndef FREIGHT_V3MF_PLUGIN
std::wstring DetectChainDllName() {
  const std::wstring exeDir = DirectoryOf(ModulePath(nullptr));
  if (!exeDir.empty()) {
    std::vector<uint8_t> bytes;
    if (ReadFileBytes(exeDir + L"\\V3Performance\\chain_dll.txt", &bytes) && !bytes.empty()) {
      std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
      if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
      text = TrimAscii(std::move(text));
      if (!text.empty() && text.size() < 256 &&
          text.find_first_of("\\/:*?\"<>|") == std::string::npos &&
          text.find("..") == std::string::npos) {
        std::wstring wide(text.size(), L'\0');
        const int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                            text.data(), int(text.size()), wide.data(), int(wide.size()));
        if (len > 0) {
          wide.resize(size_t(len));
          return wide;
        }
      }
    }
  }
  return L"version_orig.dll";
}
#endif
thread_local unsigned g_frameTimingDepth=0;
using FnSetPath = void(__fastcall*)(void*, void*);
using FnAppend = void(__fastcall*)(void*, void*);
using FnEconomyCallback = void(__fastcall*)(void*, void*, void*);
FnEconomyCallback g_origEconomyCallback = nullptr;
using FnPartialDailyTick = void(__fastcall*)(void*);
FnPartialDailyTick g_origPartialDailyTick = nullptr;
std::atomic<unsigned> g_accessSamples{0};
void __fastcall PartialDailyTickThunk(void* command) {
  const unsigned sample=g_accessSamples.fetch_add(1);
  const auto observe=[] {
    const GoodsMemoryReader read=[](uint64_t address,void* out,size_t size){
      SIZE_T copied=0;
      return address && size<=UINT64_MAX-address &&
          ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),
                            out,size,&copied) && copied==size;
    };
    return ObserveNativeAccess(read,reinterpret_cast<uint64_t>(Game::Instance().Base()),
                               __readgsqword(0x58));
  };
  const auto before=sample<16?observe():std::optional<NativeAccessObservation>{};
  g_origPartialDailyTick(command);
  if(sample>=16)return;
  const auto after=observe();
  if(!before || !after){V3_WARN("native access tick probe sample=%u unreadable",sample);return;}
  V3_INFO("native access tick probe sample=%u thread=%lu access=%u/%u hidden=%u/%u owns=%u/%u context=%u/%u date=%u/%u machine=%llx/%llx world=%llx/%llx db=%llx/%llx",
      sample,GetCurrentThreadId(),before->access,after->access,before->hidden,after->hidden,
      unsigned(before->owns),unsigned(after->owns),before->context,after->context,before->date,after->date,
      (unsigned long long)before->machine,(unsigned long long)after->machine,
      (unsigned long long)before->world,(unsigned long long)after->world,
      (unsigned long long)before->stateDb,(unsigned long long)after->stateDb);
  // No GUI effect, selection, database scan, worker request, engine-owned
  // pointer retention or economic write is performed from this observation.
}
// Permission observer only: no query request originates from this hook.
using FnStraitPermission = uint8_t(__fastcall*)(void*, void*, uint8_t);
FnStraitPermission g_origStraitPermission = nullptr;
std::atomic<unsigned> g_straitPermissionSamples{0};
std::mutex g_straitCoverageMutex;
unsigned g_straitCoverageEvents=0;
std::set<std::tuple<uint32_t,uint32_t,uint8_t,uint8_t>> g_straitCoverage;
struct StraitClassificationTrace {
  uint32_t country=UINT32_MAX;
  uint8_t mode=0;
  bool invalid=false;
  NativeStraitClassification observed;
};
thread_local StraitClassificationTrace* g_straitClassificationTrace=nullptr;
struct DomesticLaneBuildTrace {
  uint32_t country=UINT32_MAX;
  unsigned generation=0,classifications=0;
  bool invalid=false;
  std::optional<NativeStraitClassification> access;
  std::vector<std::pair<uint32_t,NativeLaneSelection>> lanes;
};
thread_local DomesticLaneBuildTrace* g_domesticLaneBuildTrace=nullptr;
struct TradeSearchTrace {
  uint32_t country=UINT32_MAX;
  unsigned classifications=0;
  bool invalid=false;
  std::optional<NativeStraitClassification> rawAccess;
};
thread_local TradeSearchTrace* g_tradeSearchTrace=nullptr;
struct PortSearchTrace {
  uint32_t country=UINT32_MAX;
  unsigned searches=0,query=0;
  bool invalid=false;
  std::optional<NativeTradeSearchResult> path;
  bool defaultOptions=false;
  std::optional<NativeAccessObservation> queryScope;
  std::optional<NativeTradeBufferObservation> queryBuffer;
  std::optional<NativeThreadAllocatorObservation> queryAllocator;
};
thread_local PortSearchTrace* g_portSearchTrace=nullptr;
uint8_t __fastcall StraitPermissionProbe(void* strait, void* country, uint8_t mode) {
  const auto base=reinterpret_cast<uint64_t>(Game::Instance().Base());
  const auto caller=reinterpret_cast<uint64_t>(__builtin_return_address(0))-base;
  const unsigned sample=g_straitPermissionSamples.fetch_add(1);
  const GoodsMemoryReader read=[](uint64_t address,void* out,size_t size){
    SIZE_T copied=0;return address && size<=UINT64_MAX-address &&
      ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),out,size,&copied) && copied==size;
  };
  uint32_t sid=UINT32_MAX,cid=UINT32_MAX;uint64_t definition=0;uint8_t marker=255;
  std::array<uint8_t,4> controls{};
  const auto sp=reinterpret_cast<uint64_t>(strait),cp=reinterpret_cast<uint64_t>(country);
  const auto before=sample<32?ObserveNativeAccess(read,base,__readgsqword(0x58)):std::optional<NativeAccessObservation>{};
  const bool fields=sample<32 && sp && cp && read(sp+8,&sid,4) && read(cp+0x18,&cid,4) &&
      read(sp+0xa0,&definition,8) && definition && read(definition+0x4b,&marker,1) && read(sp+0xa8,controls.data(),4);
  const uint8_t result=g_origStraitPermission(strait,country,mode);
  if(auto* trace=g_straitClassificationTrace) {
    uint32_t actualCountry=UINT32_MAX,actualStrait=UINT32_MAX;
    if(!sp || !cp || cp>UINT64_MAX-0x1c || sp>UINT64_MAX-0xc ||
       !read(cp+0x18,&actualCountry,4) || !read(sp+8,&actualStrait,4) ||
       actualCountry!=trace->country || mode!=trace->mode ||
       trace->observed.allowed.size()+trace->observed.denied.size()>=4096)trace->invalid=true;
    else try {
      (result?trace->observed.allowed:trace->observed.denied).push_back(actualStrait);
    } catch(...) {trace->invalid=true;}
  }
  if(sample<32){
    const auto after=ObserveNativeAccess(read,base,__readgsqword(0x58));
    V3_INFO("native strait probe sample=%u thread=%lu caller=%llx mode=%u result=%u fields=%u country=%u strait=%u marker=%u controls=%u,%u,%u,%u observation=%u/%u access=%u/%u owns=%u/%u context=%u/%u phase=%u/%u world=%llx/%llx date=%u/%u",
      sample,GetCurrentThreadId(),(unsigned long long)caller,unsigned(mode),unsigned(result),unsigned(fields),cid,sid,unsigned(marker),
      unsigned(controls[0]),unsigned(controls[1]),unsigned(controls[2]),unsigned(controls[3]),unsigned(bool(before)),unsigned(bool(after)),
      before?before->access:999,after?after->access:999,before?unsigned(before->owns):999,after?unsigned(after->owns):999,
      before?before->context:999,after?after->context:999,before?before->phase:999,after?after->phase:999,
      before?(unsigned long long)before->world:0,after?(unsigned long long)after->world:0,before?before->date:0,after?after->date:0);
  }
  // Bounded diagnostic coverage only; never publish these potentially stale
  // observations to a snapshot. A busy observer drops samples rather than wait.
  if(sample<150000 && sp && cp && mode==1 && (fields || (read(sp+8,&sid,4) && read(cp+0x18,&cid,4)))) {
    bool first=false;
    try {
      std::unique_lock<std::mutex> lock(g_straitCoverageMutex,std::try_to_lock);
      if(lock.owns_lock() && g_straitCoverage.size()<4096 && g_straitCoverageEvents<8192) {
        first=g_straitCoverage.emplace(cid,sid,mode,result).second;
        if(first) {
          g_straitCoverage.erase({cid,sid,mode,uint8_t(result?0:1)});
          ++g_straitCoverageEvents;
        }
      }
    } catch(...) {}
    if(first) V3_INFO("native strait coverage sample=%u country=%u strait=%u mode=%u result=%u",sample,cid,sid,unsigned(mode),unsigned(result));
  }
  return result;
}
using FnStraitClassification = void(__fastcall*)(void*,uint8_t,void*,void*);
FnStraitClassification g_origStraitClassification=nullptr;
std::atomic<unsigned> g_straitClassificationSamples{0},g_straitClassificationFailures{0};
std::mutex g_straitClassificationMutex;
unsigned g_straitClassificationEvents=0;
std::map<std::pair<uint32_t,uint8_t>,NativeStraitClassification> g_straitClassifications;
void __fastcall StraitClassificationProbe(void* country,uint8_t mode,void* allowed,void* denied) {
  const unsigned sample=g_straitClassificationSamples.fetch_add(1);
  if(sample>=20000){
    if(g_domesticLaneBuildTrace)g_domesticLaneBuildTrace->invalid=true;
    if(g_tradeSearchTrace)g_tradeSearchTrace->invalid=true;
    g_origStraitClassification(country,mode,allowed,denied);return;
  }
  const auto base=reinterpret_cast<uint64_t>(Game::Instance().Base());
  const auto caller=reinterpret_cast<uint64_t>(__builtin_return_address(0))-base;
  const auto cp=reinterpret_cast<uint64_t>(country),ap=reinterpret_cast<uint64_t>(allowed),dp=reinterpret_cast<uint64_t>(denied);
  const GoodsMemoryReader read=[](uint64_t a,void* p,size_t n){SIZE_T copied=0;
    return a && n<=UINT64_MAX-a && ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(a),p,n,&copied) && copied==n;};
  StraitClassificationTrace trace;trace.mode=mode;
  std::optional<NativeAccessObservation> before;
  std::optional<NativeStraitOutputHeader> a,d;
  bool prepared=false;
  try {
    before=ObserveNativeAccess(read,base,__readgsqword(0x58));
    a=ReadNativeStraitOutputHeader(read,ap);d=ReadNativeStraitOutputHeader(read,dp);
    prepared=before && a && d && cp && cp<=UINT64_MAX-0x1c &&
        read(cp+0x18,&trace.country,4) && trace.country!=UINT32_MAX;
  } catch(...) {}
  {
    struct RestoreTrace {
      StraitClassificationTrace* previous;
      ~RestoreTrace(){g_straitClassificationTrace=previous;}
    } restore{g_straitClassificationTrace};
    g_straitClassificationTrace=prepared?&trace:nullptr;
    g_origStraitClassification(country,mode,allowed,denied);
  }
  try {
    const auto after=ObserveNativeAccess(read,base,__readgsqword(0x58));
    auto output=prepared?CopyNativeStraitClassification(read,ap,dp,a->count,d->count):std::optional<NativeStraitClassification>{};
    uint32_t actualCountry=UINT32_MAX;
    const bool same=before && after && before->world==after->world && before->machine==after->machine &&
        before->stateDb==after->stateDb && before->date==after->date && before->phase==after->phase &&
        before->access==after->access && before->hidden==after->hidden &&
        before->owns==after->owns && before->context==after->context &&
        cp && cp<=UINT64_MAX-0x1c && read(cp+0x18,&actualCountry,4) && actualCountry==trace.country;
    if(!same || !output || trace.invalid || *output!=trace.observed) {
      if(g_domesticLaneBuildTrace)g_domesticLaneBuildTrace->invalid=true;
      if(g_tradeSearchTrace)g_tradeSearchTrace->invalid=true;
      if(g_straitClassificationFailures.fetch_add(1)<32)
        V3_WARN("native strait classification refused sample=%u country=%u prepared=%u scope=%u copied=%u trace=%u",sample,trace.country,unsigned(prepared),unsigned(same),unsigned(bool(output)),unsigned(!trace.invalid));
      return;
    }
    if(auto* search=g_tradeSearchTrace){
      if(mode!=1 || trace.country!=search->country || search->classifications)search->invalid=true;
      else {search->rawAccess=*output;++search->classifications;}
    }
    if(auto* build=g_domesticLaneBuildTrace) {
      if(mode!=1 || trace.country!=build->country || (build->access && *build->access!=*output))build->invalid=true;
      else {build->access=*output;++build->classifications;}
    }
    bool changed=false;
    {
      std::unique_lock<std::mutex> lock(g_straitClassificationMutex,std::try_to_lock);
      if(lock.owns_lock() && g_straitClassifications.size()<512 && g_straitClassificationEvents<1024) {
        const auto key=std::make_pair(trace.country,mode);auto found=g_straitClassifications.find(key);
        if(found==g_straitClassifications.end() || found->second!=*output) {
          g_straitClassifications[key]=*output;++g_straitClassificationEvents;changed=true;
        }
      }
    }
    if(changed) {
      auto list=[](const auto& values){std::string s;for(auto id:values){if(!s.empty())s+=',';s+=std::to_string(id);}return s;};
      const auto yes=list(output->allowed),no=list(output->denied);
      V3_INFO("native strait classification sample=%u thread=%lu caller=%llx country=%u mode=%u world=%llx date=%u access=%u owns=%u context=%u prefixes=%u/%u matched=1 allowed=[%s] denied=[%s]",
          sample,GetCurrentThreadId(),(unsigned long long)caller,trace.country,unsigned(mode),
          (unsigned long long)after->world,after->date,after->access,unsigned(after->owns),after->context,a->count,d->count,yes.c_str(),no.c_str());
    }
  } catch(...) {
    if(g_domesticLaneBuildTrace)g_domesticLaneBuildTrace->invalid=true;
    if(g_tradeSearchTrace)g_tradeSearchTrace->invalid=true;
  }
  // Diagnostic only: no result or borrowed pointer is handed to the worker.
}
bool ReadProbeMemory(uint64_t a,void* p,size_t n) {
  SIZE_T copied=0;return a && n<=UINT64_MAX-a &&
      ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(a),p,n,&copied) && copied==n;
}
using FnNativeTradeSearch=void*(__fastcall*)(void*,void*,void*,void*,uint32_t,uint64_t,void*);
FnNativeTradeSearch g_origNativeTradeSearch=nullptr;
std::atomic<unsigned> g_nativeTradeSearchSamples{0},g_nativeTradeSearchOtherSamples{0},g_nativeTradeSearchDomesticSamples{0};
std::atomic<unsigned> g_nativeTradeSearchCopies{0},g_nativeDomesticTradeSearchCopies{0};
std::atomic<unsigned> g_nativeTradeReplayAttempts{0},g_nativeTradeReplayMatches{0};
std::atomic<bool> g_nativeTradeReplayFailed{false};
struct IndependentTradeQuery {
  std::optional<NativeTradeSearchResult> path;
  bool allocated=false,freed=false,independent=false;
};
// Adapter-only: the caller retains the verified original request/access window.
// Own only the output buffer; borrowed inputs never escape this invocation.
IndependentTradeQuery QueryIndependentTrade(uint64_t base,void* manager,void* sources,void* targets,
    uint32_t country,uint64_t scratch,void* options,const NativeTradeSearchInputs& input,uint64_t originalData) {
  IndependentTradeQuery out;
  constexpr std::array<uint8_t,14> signature={0x48,0x85,0xd2,0x74,0x08,0x48,0x8b,0xca,0xe9,0xb3,0x19,0xb6,0x03,0xc3};
  std::array<uint8_t,14> actual{};
  if(!g_origNativeTradeSearch || !ReadProbeMemory(base+0x0061be90,actual.data(),actual.size()) || actual!=signature)return out;
  std::array<uint64_t,5> raw{};
  {
    struct ReleaseResult {
      std::array<uint64_t,5>& raw;uint64_t base,originalData;bool& freed;
      ~ReleaseResult(){
        if(raw[0] && raw[0]!=originalData && raw[2]==base+0x0512cdc0){
          using Free=void(__fastcall*)(void*,void*);
          reinterpret_cast<Free>(base+0x0061be90)(reinterpret_cast<void*>(raw[2]),reinterpret_cast<void*>(raw[0]));
          raw[0]=0;freed=true;
        }
      }
    } release{raw,base,originalData,out.freed};
    void* returned=nullptr;
    {
      struct RestoreTrace {
        DomesticLaneBuildTrace* build;PortSearchTrace* port;TradeSearchTrace* search;
        ~RestoreTrace(){g_domesticLaneBuildTrace=build;g_portSearchTrace=port;g_tradeSearchTrace=search;}
      } restore{g_domesticLaneBuildTrace,g_portSearchTrace,g_tradeSearchTrace};
      g_domesticLaneBuildTrace=nullptr;g_portSearchTrace=nullptr;g_tradeSearchTrace=nullptr;
      returned=g_origNativeTradeSearch(manager,raw.data(),sources,targets,country,scratch,options);
    }
    out.allocated=raw[0]!=0;out.independent=!out.allocated || raw[0]!=originalData;
    if(returned==raw.data() && raw[2]==base+0x0512cdc0 && out.independent)
      out.path=CopyNativeTradeSearchResult(ReadProbeMemory,reinterpret_cast<uint64_t>(raw.data()),input.sources,input.targets);
  }
  return out;
}
void* __fastcall NativeTradeSearchProbe(void* manager,void* result,void* sources,void* targets,
    uint32_t country,uint64_t scratch,void* options) {
  const unsigned sample=g_nativeTradeSearchSamples.fetch_add(1);
  auto* port=g_portSearchTrace;
  if(port && (++port->searches!=1 || port->country!=country))port->invalid=true;
  const bool domestic=g_domesticLaneBuildTrace!=nullptr;
  const unsigned ordinal=(domestic?g_nativeTradeSearchDomesticSamples:g_nativeTradeSearchOtherSamples).fetch_add(1);
  if(ordinal>=(domestic?512u:8192u)){
    if(port)port->invalid=true;
    return g_origNativeTradeSearch(manager,result,sources,targets,country,scratch,options);
  }
  const auto base=reinterpret_cast<uint64_t>(Game::Instance().Base());
  const auto caller=reinterpret_cast<uint64_t>(__builtin_return_address(0))-base;
  const auto mp=reinterpret_cast<uint64_t>(manager),rp=reinterpret_cast<uint64_t>(result),
      sp=reinterpret_cast<uint64_t>(sources),tp=reinterpret_cast<uint64_t>(targets),op=reinterpret_cast<uint64_t>(options);
  const GoodsMemoryReader read=ReadProbeMemory;
  std::optional<NativeAccessObservation> before;
  std::optional<NativeTradeSearchInputs> input;
  std::optional<NativeThreadAllocatorObservation> allocatorBefore;
  TradeSearchTrace trace;trace.country=country;bool prepared=false;
  const unsigned build=g_domesticLaneBuildTrace?g_domesticLaneBuildTrace->generation:0;
  try {
    before=ObserveNativeAccess(read,base,__readgsqword(0x58));
    input=CopyNativeTradeSearchInputs(read,sp,tp,op);
    if(port)allocatorBefore=ObserveNativeThreadAllocator(read,base,__readgsqword(0x58));
    uint64_t currentManager=0;
    prepared=country!=UINT32_MAX && before && input && before->world<=UINT64_MAX-0x4508 &&
        read(before->world+0x4500,&currentManager,8) && currentManager==mp;
  } catch(...) {}
  void* returned=nullptr;
  {
    struct RestoreSearchTrace {
      TradeSearchTrace* previous;
      ~RestoreSearchTrace(){g_tradeSearchTrace=previous;}
    } restore{g_tradeSearchTrace};
    g_tradeSearchTrace=prepared?&trace:nullptr;
    // Preserve all seven machine argument slots, including the original unused
    // scratch slot. The gated replay below uses the same live borrowed inputs.
    returned=g_origNativeTradeSearch(manager,result,sources,targets,country,scratch,options);
  }
  try {
    const auto after=ObserveNativeAccess(read,base,__readgsqword(0x58));
    const auto actual=input?CopyNativeTradeSearchInputs(read,sp,tp,op):std::optional<NativeTradeSearchInputs>{};
    uint64_t currentManager=0,allocator=0;
    const bool same=prepared && after && before->world==after->world && before->machine==after->machine &&
        before->stateDb==after->stateDb && before->date==after->date && before->phase==after->phase &&
        before->access==after->access && before->hidden==after->hidden && before->owns==after->owns &&
        before->context==after->context && after->world<=UINT64_MAX-0x4508 &&
        read(after->world+0x4500,&currentManager,8) && currentManager==mp && actual==input;
    auto output=same && returned==result && !trace.invalid && trace.rawAccess && trace.classifications==1?
        CopyNativeTradeSearchResult(read,rp,input->sources,input->targets):std::optional<NativeTradeSearchResult>{};
    if(!output || output->provinces.size()>256 || !read(rp+0x10,&allocator,8)){
      if(port)port->invalid=true;
      if(ordinal<16)V3_INFO("native trade search skipped sample=%u caller=%llx build=%u prepared=%u scope=%u classifications=%u result=%u trace=%u",
          sample,(unsigned long long)caller,build,unsigned(prepared),unsigned(same),trace.classifications,unsigned(bool(output)),unsigned(!trace.invalid));
      return returned;
    }
    if(port && !port->invalid){
      port->path=*output;port->query=sample;port->queryScope=*after;
      port->defaultOptions=input->forcedStraits.empty() && input->blockedPairs.empty() && input->selector==UINT16_MAX;
      const auto buffer=ObserveNativeTradeBuffer(read,rp);
      const auto heap=ObserveNativeThreadAllocator(read,base,__readgsqword(0x58));
      if(buffer && buffer->allocator==base+0x0512cdc0 && buffer->array.count==output->provinces.size() &&
         CopyNativeTradeSearchResult(read,rp,input->sources,input->targets)==output)port->queryBuffer=buffer;
      if(allocatorBefore && heap==allocatorBefore)port->queryAllocator=heap;
    }
    // The original wrapper still owns these exact borrowed parameters. This
    // bounded opt-in replay is not a different request or a snapshot producer.
    if(port && !port->invalid && port->queryBuffer && port->queryAllocator &&
       caller==0x014502b1 && after->phase==4 && after->access==2 && !after->hidden &&
       after->owns==1 && after->context==1 && !g_nativeTradeReplayFailed.load() &&
       g_nativeTradeReplayAttempts.fetch_add(1)<128) {
      bool matched=false,freed=false,allocated=false,independent=false;
      std::optional<NativeTradeSearchResult> replay;
      try {
        auto repeated=QueryIndependentTrade(base,manager,sources,targets,country,scratch,options,*input,port->queryBuffer->array.data);
        replay=std::move(repeated.path);allocated=repeated.allocated;freed=repeated.freed;independent=repeated.independent;
        const auto scope=ObserveNativeAccess(read,base,__readgsqword(0x58));
        matched=replay==output && (!allocated || freed) && scope && scope->world==after->world &&
            scope->machine==after->machine && scope->stateDb==after->stateDb && scope->date==after->date &&
            scope->phase==after->phase && scope->access==after->access && scope->hidden==after->hidden &&
            scope->owns==after->owns && scope->context==after->context && scope->paused==after->paused &&
            ObserveNativeThreadAllocator(read,base,__readgsqword(0x58))==port->queryAllocator &&
            CopyNativeTradeSearchInputs(read,sp,tp,op)==input &&
            CopyNativeTradeSearchResult(read,rp,input->sources,input->targets)==output;
      } catch(...) {}
      if(matched)g_nativeTradeReplayMatches.fetch_add(1);else g_nativeTradeReplayFailed.store(true);
      V3_INFO("native trade replay query=%u thread=%lu build=%u country=%u matched=%u independent=%u allocated=%u freed=%u from=%u to=%u distance=%lld count=%zu",
          sample,GetCurrentThreadId(),build,country,unsigned(matched),unsigned(independent),unsigned(allocated),unsigned(freed),
          replay?unsigned(replay->fromProvince):UINT16_MAX,replay?unsigned(replay->toProvince):UINT16_MAX,
          replay?(long long)replay->distance:0,replay?replay->provinces.size():0);
    }
    if((domestic?g_nativeDomesticTradeSearchCopies:g_nativeTradeSearchCopies).fetch_add(1)>=(domestic?256u:4096u))return returned;
    auto list=[](const auto& values){std::string s;for(auto id:values){if(!s.empty())s+=',';s+=std::to_string(id);}return s;};
    const auto from=list(input->sources),to=list(input->targets),forced=list(input->forcedStraits),
        allowed=list(trace.rawAccess->allowed),denied=list(trace.rawAccess->denied);
    std::string pairs,ranges;
    for(const auto& pair:input->blockedPairs){if(!pairs.empty())pairs+=',';pairs+=std::to_string(pair[0])+':'+std::to_string(pair[1]);}
    for(const auto& range:output->provinces){if(!ranges.empty())ranges+=',';ranges+=std::to_string(range.first)+':'+std::to_string(range.last);}
    V3_INFO("native trade search sample=%u thread=%lu caller=%llx build=%u country=%u from=%u to=%u distance=%lld count=%zu selector=%u allocator=%llx world=%llx date=%u phase=%u access=%u owns=%u context=%u sources=[%s] targets=[%s] forced=[%s] pairs=[%s] raw_allowed=[%s] raw_denied=[%s] provinces=[%s]",
        sample,GetCurrentThreadId(),(unsigned long long)caller,build,country,unsigned(output->fromProvince),unsigned(output->toProvince),
        (long long)output->distance,output->provinces.size(),unsigned(input->selector),(unsigned long long)(allocator-base),
        (unsigned long long)after->world,after->date,after->phase,after->access,unsigned(after->owns),after->context,
        from.c_str(),to.c_str(),forced.c_str(),pairs.c_str(),allowed.c_str(),denied.c_str(),ranges.c_str());
  } catch(...) {if(port)port->invalid=true;}
  // Raw classification is not effective permission when options add limits.
  // This observation never publishes a formal route, permission or worker job.
  return returned;
}
using FnNativePortSearch=void(__fastcall*)(void*,uint16_t*,uint16_t*,uint32_t*,uint32_t*,int64_t*,const void*,const void*,uint32_t);
FnNativePortSearch g_origNativePortSearch=nullptr;
std::atomic<unsigned> g_nativePortSearchSamples{0},g_nativePortSearchCopies{0};
std::atomic<unsigned> g_nativePortApproachAttempts{0},g_nativePortApproachCopies{0};
std::atomic<bool> g_nativePortApproachFailed{false};
void __fastcall NativePortSearchProbe(void* provinces,uint16_t* fromProvince,uint16_t* toProvince,
    uint32_t* fromState,uint32_t* toState,int64_t* distance,const void* sources,const void* targets,uint32_t country) {
  auto* build=g_domesticLaneBuildTrace;
  if(!build){g_origNativePortSearch(provinces,fromProvince,toProvince,fromState,toState,distance,sources,targets,country);return;}
  const unsigned sample=g_nativePortSearchSamples.fetch_add(1);
  if(sample>=512){g_origNativePortSearch(provinces,fromProvince,toProvince,fromState,toState,distance,sources,targets,country);return;}
  const auto base=reinterpret_cast<uint64_t>(Game::Instance().Base());
  const auto caller=reinterpret_cast<uint64_t>(__builtin_return_address(0))-base;
  const auto sp=reinterpret_cast<uint64_t>(sources),tp=reinterpret_cast<uint64_t>(targets);
  const GoodsMemoryReader read=ReadProbeMemory;
  std::optional<NativeAccessObservation> before;std::optional<NativePortSearchInputs> input;
  std::optional<NativeTradeBufferObservation> bufferBefore;
  std::optional<NativeThreadAllocatorObservation> allocatorBefore;
  PortSearchTrace trace;trace.country=country;bool prepared=false;
  try {
    before=ObserveNativeAccess(read,base,__readgsqword(0x58));input=CopyNativePortSearchInputs(read,sp,tp);
    prepared=before && input && country!=UINT32_MAX && country==build->country;
    if(prepared){
      bufferBefore=ObserveNativeTradeBuffer(read,reinterpret_cast<uint64_t>(provinces));
      allocatorBefore=ObserveNativeThreadAllocator(read,base,__readgsqword(0x58));
    }
  } catch(...) {}
  {
    struct RestorePortTrace {
      PortSearchTrace* previous;
      ~RestorePortTrace(){g_portSearchTrace=previous;}
    } restore{g_portSearchTrace};
    g_portSearchTrace=prepared?&trace:nullptr;
    // Original nine-slot void ABI. Outputs/candidate arrays remain borrowed
    // until this wrapper returns to the original caller; never free or retain.
    g_origNativePortSearch(provinces,fromProvince,toProvince,fromState,toState,distance,sources,targets,country);
  }
  try {
    const auto after=ObserveNativeAccess(read,base,__readgsqword(0x58));
    const auto actual=input?CopyNativePortSearchInputs(read,sp,tp):std::optional<NativePortSearchInputs>{};
    const auto same=[](const NativeAccessObservation& a,const NativeAccessObservation& b){
      return a.world==b.world && a.machine==b.machine && a.stateDb==b.stateDb && a.date==b.date &&
          a.phase==b.phase && a.access==b.access && a.hidden==b.hidden && a.owns==b.owns &&
          a.context==b.context && a.paused==b.paused;
    };
    const bool valid=prepared && after && trace.queryScope && same(*before,*after) && same(*before,*trace.queryScope) &&
        actual==input && !trace.invalid && trace.searches==1 && trace.path;
    auto output=valid?CopyNativePortSearchSelection(read,reinterpret_cast<uint64_t>(provinces),
        reinterpret_cast<uint64_t>(fromProvince),reinterpret_cast<uint64_t>(toProvince),
        reinterpret_cast<uint64_t>(fromState),reinterpret_cast<uint64_t>(toState),reinterpret_cast<uint64_t>(distance),
        *input,*trace.path):std::optional<NativePortSearchSelection>{};
    if(output && !output->path.provinces.empty() &&
       (!ReadNativeStateObject(read,base,output->fromState) || !ReadNativeStateObject(read,base,output->toState)))output.reset();
    if(!output){
      if(sample<32)V3_INFO("native port selection skipped sample=%u build=%u country=%u prepared=%u searches=%u valid=%u",
          sample,build->generation,country,unsigned(prepared),trace.searches,unsigned(valid));
      return;
    }
    if(g_nativePortSearchCopies.fetch_add(1)>=256)return;
    const auto bufferAfter=ObserveNativeTradeBuffer(read,reinterpret_cast<uint64_t>(provinces));
    const auto allocatorAfter=ObserveNativeThreadAllocator(read,base,__readgsqword(0x58));
    const bool ready=allocatorBefore && trace.queryAllocator==allocatorBefore && allocatorAfter==allocatorBefore &&
        bufferBefore && trace.queryBuffer && bufferAfter && bufferAfter->array.count==output->path.provinces.size();
    const bool sameAllocator=ready && bufferBefore->allocator==trace.queryBuffer->allocator &&
        bufferAfter->allocator==trace.queryBuffer->allocator;
    const bool moved=sameAllocator && trace.queryBuffer->array.data &&
        trace.queryBuffer->array.count && *bufferAfter==*trace.queryBuffer;
    V3_INFO("native port ownership sample=%u query=%u thread=%lu build=%u country=%u ready=%u same_allocator=%u moved=%u previous_data=%llx query_data=%llx final_data=%llx query_capacity=%u final_capacity=%u count=%u tls_index=%u tls=%llx heap=%llx teb=%llx",
        sample,trace.query,GetCurrentThreadId(),build->generation,country,unsigned(ready),unsigned(sameAllocator),unsigned(moved),
        bufferBefore?(unsigned long long)bufferBefore->array.data:0,trace.queryBuffer?(unsigned long long)trace.queryBuffer->array.data:0,
        bufferAfter?(unsigned long long)bufferAfter->array.data:0,trace.queryBuffer?trace.queryBuffer->array.capacity:0,
        bufferAfter?bufferAfter->array.capacity:0,bufferAfter?bufferAfter->array.count:0,
        allocatorAfter?allocatorAfter->index:UINT32_MAX,allocatorAfter?(unsigned long long)allocatorAfter->tls:0,
        allocatorAfter?(unsigned long long)allocatorAfter->heap:0,(unsigned long long)__readgsqword(0x30));
    auto list=[](const auto& values){std::string s;for(auto id:values){if(!s.empty())s+=',';s+=std::to_string(id);}return s;};
    const auto from=list(input->sources),to=list(input->targets);std::string ranges;
    for(const auto& range:output->path.provinces){if(!ranges.empty())ranges+=',';ranges+=std::to_string(range.first)+':'+std::to_string(range.last);}
    V3_INFO("native port selection sample=%u query=%u thread=%lu caller=%llx build=%u country=%u from=%u to=%u from_province=%u to_province=%u distance=%lld world=%llx date=%u phase=%u access=%u owns=%u context=%u sources=[%s] targets=[%s] provinces=[%s]",
        sample,trace.query,GetCurrentThreadId(),(unsigned long long)caller,build->generation,country,output->fromState,output->toState,
        unsigned(output->path.fromProvince),unsigned(output->path.toProvince),(long long)output->path.distance,
        (unsigned long long)after->world,after->date,after->phase,after->access,unsigned(after->owns),after->context,
        from.c_str(),to.c_str(),ranges.c_str());
    if(!ready || !sameAllocator || !trace.defaultOptions || output->path.provinces.empty() ||
       after->phase!=4 || after->access!=2 || after->hidden || after->owns!=1 || after->context!=1 ||
       g_nativeTradeReplayFailed.load() || g_nativePortApproachFailed.load())return;
    const auto current=[&]{
      const auto scope=ObserveNativeAccess(read,base,__readgsqword(0x58));
      return scope && same(*after,*scope) && ObserveNativeThreadAllocator(read,base,__readgsqword(0x58))==allocatorAfter;
    };
    for(unsigned side=0;side<2;++side){
      const auto state=side?output->toState:output->fromState;
      const auto logical=side?output->path.toProvince:output->path.fromProvince;
      std::string why;
      const auto ports=DecodeNativePortApproaches(read,base,state,logical,current,&why);
      V3_INFO("native port approaches query=%u country=%u side=%u state=%u valid=%u eligible=%u foreign=%u requests=%zu reason=%s",
          trace.query,country,side,state,unsigned(bool(ports)),ports?ports->eligibleShores:0,
          ports?ports->foreignMarketShores:0,ports?ports->queries.size():0,why.c_str());
      if(!ports)continue;
      for(const auto& candidate:ports->queries){
        if(g_nativePortApproachFailed.load() || g_nativePortApproachAttempts.fetch_add(1)>=128)return;
        uint16_t source=side?candidate.logicalProvince:candidate.physicalProvince,
            target=side?candidate.physicalProvince:candidate.logicalProvince;
        // Require both endpoints in the current original pathfinder index. The
        // cached route content is never used as a result or permission fallback.
        const auto registered=DecodeNativeSeaCacheRoute(read,base,source,target,current,&why);
        uint64_t manager=0;
        if(!registered || !read(after->world+0x4500,&manager,8) || !manager || !current()){
          g_nativePortApproachFailed.store(true);
          V3_INFO("native port approach skipped query=%u country=%u state=%u reason=%s",trace.query,country,state,why.c_str());
          return;
        }
        struct Array {uint16_t* data;uint32_t capacity,count;uint64_t allocator;};
        static_assert(sizeof(Array)==24);
        const uint64_t allocator=base+0x0512cdc0;
        Array fromArray{&source,1,1,allocator},toArray{&target,1,1,allocator};
        alignas(8) std::array<uint8_t,56> options{};
        const uint16_t selector=UINT16_MAX;
        std::memcpy(options.data()+16,&allocator,8);std::memcpy(options.data()+40,&allocator,8);
        std::memcpy(options.data()+48,&selector,2);
        const auto fromAddress=reinterpret_cast<uint64_t>(&fromArray),toAddress=reinterpret_cast<uint64_t>(&toArray),
            optionsAddress=reinterpret_cast<uint64_t>(options.data());
        const auto request=CopyNativeTradeSearchInputs(read,fromAddress,toAddress,optionsAddress);
        if(!request || request->sources!=std::vector<uint16_t>{source} || request->targets!=std::vector<uint16_t>{target}){
          g_nativePortApproachFailed.store(true);return;
        }
        const auto result=QueryIndependentTrade(base,reinterpret_cast<void*>(manager),&fromArray,&toArray,country,0,
            options.data(),*request,bufferAfter->array.data);
        const auto selection=CopyNativePortSearchSelection(read,reinterpret_cast<uint64_t>(provinces),
            reinterpret_cast<uint64_t>(fromProvince),reinterpret_cast<uint64_t>(toProvince),
            reinterpret_cast<uint64_t>(fromState),reinterpret_cast<uint64_t>(toState),reinterpret_cast<uint64_t>(distance),
            *input,*trace.path);
        uint64_t managerAfter=0;
        const bool unchanged=result.path && result.independent && (!result.allocated || result.freed) && current() &&
            read(after->world+0x4500,&managerAfter,8) && managerAfter==manager &&
            CopyNativeTradeSearchInputs(read,fromAddress,toAddress,optionsAddress)==request &&
            DecodeNativePortApproaches(read,base,state,logical,current)==ports &&
            CopyNativePortSearchInputs(read,sp,tp)==input && selection && selection->fromState==output->fromState &&
            selection->toState==output->toState && selection->path==output->path;
        std::string route;
        if(result.path)for(const auto& range:result.path->provinces){if(!route.empty())route+=',';route+=std::to_string(range.first)+':'+std::to_string(range.last);}
        if(unchanged)g_nativePortApproachCopies.fetch_add(1);else g_nativePortApproachFailed.store(true);
        V3_INFO("native port approach query=%u thread=%lu build=%u country=%u side=%u state=%u owner=%u market=%u connection=%u key=%llu state_anchor=%u sea_anchor=%u from=%u to=%u valid=%u independent=%u allocated=%u freed=%u distance=%lld count=%zu world=%llx provinces=[%s]",
            trace.query,GetCurrentThreadId(),build->generation,country,side,state,candidate.ownerState,candidate.market,
            candidate.connection,(unsigned long long)candidate.spline,candidate.stateAnchor,candidate.seaAnchor,
            unsigned(source),unsigned(target),unsigned(unchanged),unsigned(result.independent),unsigned(result.allocated),unsigned(result.freed),
            result.path?(long long)result.path->distance:0,result.path?result.path->provinces.size():0,
            (unsigned long long)after->world,route.c_str());
      }
    }
  } catch(...) {g_nativePortApproachFailed.store(true);}
  // Diagnostic selections and independent queries, no formal publication.
}
using FnNativePathSearch=uint64_t(__fastcall*)(void*,void*);
FnNativePathSearch g_origNativePathSearch=nullptr;
std::atomic<unsigned> g_nativePathSearchSamples{0},g_nativePathSearchCopies{0};
uint64_t __fastcall NativePathSearchProbe(void* finder,void* request) {
  const unsigned sample=g_nativePathSearchSamples.fetch_add(1);
  if(sample>=1024)return g_origNativePathSearch(finder,request);
  const auto base=reinterpret_cast<uint64_t>(Game::Instance().Base());
  const auto caller=reinterpret_cast<uint64_t>(__builtin_return_address(0))-base;
  const auto fp=reinterpret_cast<uint64_t>(finder),rp=reinterpret_cast<uint64_t>(request);
  const GoodsMemoryReader read=ReadProbeMemory;
  std::optional<NativeAccessObservation> before;
  std::optional<NativeFleetPathRequest> input;
  bool empty=false;
  try {
    before=ObserveNativeAccess(read,base,__readgsqword(0x58));
    input=ObserveNativeFleetPathRequest(read,base,fp,rp);
    uint32_t count=UINT32_MAX;std::array<int64_t,2> totals{};
    empty=rp && rp<=UINT64_MAX-0x68 && read(rp+0x4c,&count,4) && !count &&
        read(rp+0x58,totals.data(),16) && !totals[0] && !totals[1];
  } catch(...) {}
  // Forward the game's natural search exactly once. Borrowed result/finder
  // storage stays on this caller's stack; no extra search or getter is issued.
  const uint64_t result=g_origNativePathSearch(finder,request);
  try {
    const auto after=ObserveNativeAccess(read,base,__readgsqword(0x58));
    const auto actual=input?ObserveNativeFleetPathRequest(read,base,fp,rp):std::optional<NativeFleetPathRequest>{};
    const bool same=before && after && before->world==after->world && before->machine==after->machine &&
        before->stateDb==after->stateDb && before->date==after->date && before->phase==after->phase &&
        before->access==after->access && before->hidden==after->hidden &&
        before->owns==after->owns && before->context==after->context;
    std::string why;
    auto output=result==1 && empty && same && input && actual==input?
        CopyNativePathResult(read,rp,input->from,input->to,&why):std::optional<NativePathResult>{};
    if(!output || output->steps.size()>512){
      if(sample<32)V3_INFO("native path probe skipped sample=%u caller=%llx result=%llu request=%u empty=%u scope=%u reason=%s",
          sample,(unsigned long long)caller,(unsigned long long)result,unsigned(bool(input)),unsigned(empty),unsigned(same),why.c_str());
      return result;
    }
    if(g_nativePathSearchCopies.fetch_add(1)>=64)return result;
    std::string steps;
    for(const auto& step:output->steps){
      if(!steps.empty())steps+=',';
      steps+=std::to_string(step.connection)+':'+std::to_string(step.from.node)+':'+std::to_string(step.to.node)+':'+
          std::to_string(step.distance)+':'+std::to_string(step.cost)+':'+
          std::to_string(step.from.position[0])+':'+std::to_string(step.from.position[1])+':'+
          std::to_string(step.to.position[0])+':'+std::to_string(step.to.position[1]);
    }
    V3_INFO("native path result sample=%u thread=%lu caller=%llx result=%llu country=%u traversal=%u from=%u to=%u distance=%lld cost=%lld count=%zu world=%llx date=%u access=%u owns=%u context=%u steps=[%s]",
        sample,GetCurrentThreadId(),(unsigned long long)caller,(unsigned long long)result,input->country,input->traversal,
        input->from.node,input->to.node,(long long)output->distance,(long long)output->cost,output->steps.size(),
        (unsigned long long)after->world,after->date,after->access,unsigned(after->owns),after->context,steps.c_str());
  } catch(...) {}
  // Diagnostic only. No pointer/result is published to formal routing or a
  // worker. Matching observations do not prove a native scope or trade rights.
  return result;
}
using FnShippingConstructor=void*(__fastcall*)(void*,void*,void*,void*,void*,void*,void*,void*,void*);
FnShippingConstructor g_origShippingConstructor=nullptr;
void* __fastcall ShippingConstructorProbe(void* db,void* kind,void* country,void* treaty,
    void* from,void* to,void* provinces,void* extra,void* distance) {
  auto* build=g_domesticLaneBuildTrace;
  if(!build)return g_origShippingConstructor(db,kind,country,treaty,from,to,provinces,extra,distance);
  const GoodsMemoryReader read=ReadProbeMemory;
  std::optional<NativeLaneSelection> input;uint32_t category=UINT32_MAX;
  try {
    if(!read(reinterpret_cast<uint64_t>(kind),&category,4))build->invalid=true;
    else if(category==0)
      input=CopyNativeLaneSelection(read,reinterpret_cast<uint64_t>(country),reinterpret_cast<uint64_t>(from),
          reinterpret_cast<uint64_t>(to),reinterpret_cast<uint64_t>(provinces),reinterpret_cast<uint64_t>(distance));
    if(category==0 && (!input || input->country!=build->country || !build->access || build->lanes.size()>=512))build->invalid=true;
  } catch(...) {build->invalid=true;}
  void* result=g_origShippingConstructor(db,kind,country,treaty,from,to,provinces,extra,distance);
  if(category!=0 || build->lanes.size()>=512)return result;
  try {
    const auto base=reinterpret_cast<uint64_t>(Game::Instance().Base()),object=reinterpret_cast<uint64_t>(result);
    uint64_t type=0,secondary=0;uint32_t id=UINT32_MAX,actualKind=UINT32_MAX;
    auto output=input && object && object<=UINT64_MAX-0x68 && read(object,&type,8) && type==base+0x04427d98 &&
        read(object+0x10,&secondary,8) && secondary==base+0x04427d60 && read(object+8,&id,4) && id!=UINT32_MAX &&
        read(object+0x1c,&actualKind,4) && actualKind==0?
        CopyNativeLaneSelection(read,object+0x18,object+0x48,object+0x4c,object+0x30,object+0x60):std::optional<NativeLaneSelection>{};
    if(!output || *output!=*input)build->invalid=true;
    else build->lanes.emplace_back(id,std::move(*output));
  } catch(...) {build->invalid=true;}
  return result;
}
using FnDomesticLaneBuild=void(__fastcall*)(void*,void*);
FnDomesticLaneBuild g_origDomesticLaneBuild=nullptr;
std::atomic<unsigned> g_domesticLaneBuildSamples{0},g_domesticLaneBuildEvents{0};
void __fastcall DomesticLaneBuildProbe(void* manager,void* country) {
  const unsigned sample=g_domesticLaneBuildSamples.fetch_add(1);
  if(sample>=512){g_origDomesticLaneBuild(manager,country);return;}
  const auto base=reinterpret_cast<uint64_t>(Game::Instance().Base()),cp=reinterpret_cast<uint64_t>(country);
  const auto caller=reinterpret_cast<uint64_t>(__builtin_return_address(0))-base;
  const GoodsMemoryReader read=ReadProbeMemory;
  DomesticLaneBuildTrace trace;trace.generation=sample+1;
  std::optional<NativeAccessObservation> before;
  std::array<void*,24> frames{};USHORT depth=0;
  bool prepared=false;
  try {
    before=ObserveNativeAccess(read,base,__readgsqword(0x58));
    prepared=before && cp && cp<=UINT64_MAX-0x1c && read(cp+0x18,&trace.country,4) && trace.country!=UINT32_MAX;
    // Capture before entering the trampoline, whose relocated prologue has no
    // original unwind record. Return PCs are diagnostics, never an access lease.
    if(prepared)depth=CaptureStackBackTrace(0,USHORT(frames.size()),frames.data(),nullptr);
  } catch(...) {}
  {
    struct RestoreBuildTrace {
      DomesticLaneBuildTrace* previous;
      ~RestoreBuildTrace(){g_domesticLaneBuildTrace=previous;}
    } restore{g_domesticLaneBuildTrace};
    g_domesticLaneBuildTrace=prepared?&trace:nullptr;
    g_origDomesticLaneBuild(manager,country);
  }
  if(!prepared || trace.lanes.empty())return;
  try {
    const auto after=ObserveNativeAccess(read,base,__readgsqword(0x58));
    bool valid=!trace.invalid && trace.access && trace.classifications && after &&
        before->world==after->world && before->machine==after->machine && before->stateDb==after->stateDb &&
        before->date==after->date && before->phase==after->phase && before->access==after->access &&
        before->hidden==after->hidden && before->owns==after->owns && before->context==after->context;
    uint64_t db=0,type=0,entries=0;uint32_t slots=0,actualCountry=UINT32_MAX;
    valid=valid && read(cp+0x18,&actualCountry,4) && actualCountry==trace.country &&
        read(base+0x05966760,&db,8) && db && db<=UINT64_MAX-0x30 && read(db,&type,8) && type==base+0x04439410 &&
        read(db+0x20,&entries,8) && read(db+0x2c,&slots,4) && slots<=131072;
    for(const auto& [id,selected]:trace.lanes) {
      uint64_t object=0,secondary=0;uint32_t actual=UINT32_MAX,kind=UINT32_MAX;
      valid=valid && (id&0xffffff)<slots && entries && entries<=UINT64_MAX-uint64_t(slots)*16 &&
          read(entries+uint64_t(id&0xffffff)*16+8,&object,8) && object && object<=UINT64_MAX-0x68 &&
          read(object+8,&actual,4) && actual==id && read(object,&type,8) && type==base+0x04427d98 &&
          read(object+0x10,&secondary,8) && secondary==base+0x04427d60 && read(object+0x1c,&kind,4) && kind==0;
      auto current=valid?CopyNativeLaneSelection(read,object+0x18,object+0x48,object+0x4c,object+0x30,object+0x60):std::optional<NativeLaneSelection>{};
      if(!current || *current!=selected){valid=false;break;}
    }
    if(!valid){V3_WARN("native domestic lane binding refused generation=%u country=%u lanes=%zu classifications=%u",trace.generation,trace.country,trace.lanes.size(),trace.classifications);return;}
    std::string pcs;
    for(USHORT i=0;i<depth;++i){
      char value[24];std::snprintf(value,sizeof(value),"%llx",(unsigned long long)reinterpret_cast<uint64_t>(frames[i]));
      if(!pcs.empty())pcs+=',';pcs+=value;
    }
    V3_INFO("native domestic caller generation=%u thread=%lu country=%u caller=%llx base=%llx world=%llx date=%u access=%u owns=%u context=%u depth=%u pcs=[%s]",
        trace.generation,GetCurrentThreadId(),trace.country,(unsigned long long)caller,(unsigned long long)base,
        (unsigned long long)after->world,after->date,after->access,unsigned(after->owns),after->context,unsigned(depth),pcs.c_str());
    auto ids=[](const auto& values){std::string s;for(auto id:values){if(!s.empty())s+=',';s+=std::to_string(id);}return s;};
    const auto allowed=ids(trace.access->allowed),denied=ids(trace.access->denied);
    for(const auto& [id,selected]:trace.lanes)if(g_domesticLaneBuildEvents.fetch_add(1)<256) {
      std::string ranges;
      for(const auto& r:selected.provinces){if(!ranges.empty())ranges+=',';ranges+=std::to_string(r.first)+':'+std::to_string(r.last);}
      V3_INFO("native domestic lane binding generation=%u thread=%lu world=%llx date=%u country=%u lane=%u from=%u to=%u distance=%lld classifications=%u matched=1 allowed=[%s] denied=[%s] provinces=[%s]",
          trace.generation,GetCurrentThreadId(),(unsigned long long)after->world,after->date,trace.country,id,
          selected.fromState,selected.toState,(long long)selected.distance,trace.classifications,allowed.c_str(),denied.c_str(),ranges.c_str());
    }
  } catch(...) {}
  // All results remain diagnostic, owned and confined to this natural call.
}
std::atomic<uint64_t> g_economyCallbackCalls{0};
using FnContainerRead = void*(__fastcall*)(void*, void*, void*);
FnContainerRead g_origContainerKeyed = nullptr;
FnContainerRead g_origContainerIndexed = nullptr;
std::atomic<uint64_t> g_containerCalls{0};
using FnProductionReader = void*(__fastcall*)(void*, void*);
FnProductionReader g_origProductionReader = nullptr;
std::atomic<uint64_t> g_productionReaderCalls{0};
using FnScriptRegister = void(__fastcall*)(const char*, uintptr_t, void*, uintptr_t);
FnScriptRegister g_origScriptRegister = nullptr;
using FnPanelMarket = void*(__fastcall*)(void*, void*);
FnPanelMarket g_origPanelMarket = nullptr;
std::atomic<unsigned> g_panelMarketSamples{0};
void* __fastcall PanelMarketThunk(void* panel, void* out) {
  // The caller owns the returned reference. Forward exactly once and preserve
  // both the output buffer and RAX; never retain/release the wrapper ourselves.
  void* result = g_origPanelMarket(panel, out);
  if (g_panelMarketSamples.fetch_add(1) >= 16) return result;
  uint32_t panelId = UINT32_MAX;
  void* wrapper = nullptr;
  std::array<uint8_t, 24> bytes{};
  SIZE_T copied = 0;
  bool ok = panel && out && result == out &&
      ReadProcessMemory(GetCurrentProcess(), static_cast<uint8_t*>(panel) + 0x70,
                        &panelId, sizeof(panelId), &copied) && copied == sizeof(panelId) &&
      ReadProcessMemory(GetCurrentProcess(), out, &wrapper, sizeof(wrapper), &copied) &&
      copied == sizeof(wrapper) && wrapper &&
      ReadProcessMemory(GetCurrentProcess(), wrapper, bytes.data(), bytes.size(), &copied) &&
      copied == bytes.size();
  uintptr_t vtable = 0;
  uint32_t wrapperId = UINT32_MAX;
  if (ok) {
    std::memcpy(&vtable, bytes.data(), sizeof(vtable));
    std::memcpy(&wrapperId, bytes.data() + 0x10, sizeof(wrapperId));
    ok = vtable == reinterpret_cast<uintptr_t>(Game::Instance().Base()) + 0x045850B0 &&
         wrapperId == panelId && panelId != UINT32_MAX;
  }
  V3_INFO("panel market probe thread=%lu panelId=%u wrapperId=%u match=%d",
          GetCurrentThreadId(), panelId, wrapperId, int(ok));
  // Diagnostic only: no selection change, GUI effect, database scan or worker
  // request is performed from this callback.
  return result;
}
bool PointerReadable(const void* p, size_t bytes) {
  MEMORY_BASIC_INFORMATION mbi{};
  if (VirtualQuery(p, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
  if (mbi.State != MEM_COMMIT) return false;
  const auto start = reinterpret_cast<uintptr_t>(p);
  const auto end = start + bytes;
  return end <= reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
}
void __fastcall ScriptRegisterThunk(const char* name, uintptr_t flags, void* callback,
                                    uintptr_t extra) {
  if (name && PointerReadable(name, 4)) {
    char text[96]{};
    std::memcpy(text, name, sizeof(text) - 1);
    if (std::strstr(text, "arket") || std::strstr(text, "market"))
      V3_INFO("script register '%s' cb=%p", text, callback);
  }
  if (g_origScriptRegister) g_origScriptRegister(name, flags, callback, extra);
}

void LogContainerRead(const char* tag, void* container, void* out, void* arg, void* ret) {
  const uint64_t n = g_containerCalls.fetch_add(1);
  if (n >= 8 || !out) return;
  uint64_t words[6]{};
  std::memcpy(words, out, sizeof(words));
  V3_INFO("eco %s container=%p out=%p arg=%p ret=%p words=%016llx %016llx %016llx %016llx "
          "%016llx %016llx",
          tag, container, out, arg, ret, (unsigned long long)words[0],
          (unsigned long long)words[1], (unsigned long long)words[2],
          (unsigned long long)words[3], (unsigned long long)words[4],
          (unsigned long long)words[5]);
}
void* __fastcall ContainerKeyedThunk(void* container, void* out, void* arg) {
  void* ret = g_origContainerKeyed ? g_origContainerKeyed(container, out, arg) : nullptr;
  LogContainerRead("keyed", container, out, arg, ret);
  return ret;
}
void* __fastcall ContainerIndexedThunk(void* container, void* out, void* arg) {
  void* ret = g_origContainerIndexed ? g_origContainerIndexed(container, out, arg) : nullptr;
  LogContainerRead("indexed", container, out, arg, ret);
  const uint64_t n = g_containerCalls.load();
  if (n < 400 && container && arg) {
    const int goodId = *reinterpret_cast<int*>(static_cast<uint8_t*>(arg) + 0x10);
    if (goodId >= 0 && goodId < 4096) {
      const auto* c = static_cast<const uint8_t*>(container);
      const uint64_t mask =
          *reinterpret_cast<const uint64_t*>(c + 0x20 + (int64_t)(goodId >> 6) * 8);
      if ((mask >> (goodId & 63)) & 1) {
        const auto base = *reinterpret_cast<const uint64_t*>(c + 8);
        const uint64_t value =
            *reinterpret_cast<const uint64_t*>(base + (int64_t)goodId * 8);
        if (value)
          V3_INFO("eco value container=%p good=%d value=%llu (0x%llx)", container, goodId,
                  (unsigned long long)value, (unsigned long long)value);
      }
    }
  }
  return ret;
}
void* __fastcall ProductionReaderThunk(void* ctx, void* out) {
  const uint64_t n = g_productionReaderCalls.fetch_add(1);
  struct EconStateDump {
    int id = 0;
    std::array<uint64_t, 256> prod{}, cons{};
  };
  static std::mutex econMutex;
  static std::vector<EconStateDump> econStates;
  static std::unordered_set<int> collectedStates;
  const auto writeDump = [&]() {
    const std::wstring path = DirectoryOf(RuntimeDataDirectory()) + L"\\economy_dump.txt";
    std::ofstream out(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!out) return;
    uint64_t totalProd = 0, totalCons = 0;
    out << "# states=" << econStates.size() << " scale=100000\n";
    for (const auto& s : econStates) {
      for (int g = 0; g < 256; ++g) {
        if (s.prod[g]) {
          out << "P " << s.id << ' ' << g << ' ' << s.prod[g] << '\n';
          totalProd += s.prod[g];
        }
        if (s.cons[g]) {
          out << "C " << s.id << ' ' << g << ' ' << s.cons[g] << '\n';
          totalCons += s.cons[g];
        }
      }
    }
    out << "# totalProd=" << totalProd << " totalCons=" << totalCons << '\n';
    // Legacy reader samples are unversioned and accumulate across callbacks.
    // They remain diagnostic dumps only; the versioned UI collector is the
    // sole live snapshot source, avoiding old-world or market=1 publication.
    V3_INFO("eco dump states=%zu totalProd=%llu totalCons=%llu", econStates.size(),
            (unsigned long long)totalProd, (unsigned long long)totalCons);
  };
  static uint64_t sumProd = 0, sumCons = 0;
  static int sumGood = -1, sumCount = 0;
  static std::unordered_set<int> seenStates;
  if (n < 3 && ctx && out) {
    const int stateId = *reinterpret_cast<int*>(static_cast<uint8_t*>(ctx) + 0x18);
    uint64_t pre[6]{};
    std::memcpy(pre, out, sizeof(pre));
    V3_INFO("eco reader pre  state=%d out=%p words=%016llx %016llx %016llx %016llx %016llx "
            "%016llx",
            stateId, out, (unsigned long long)pre[0], (unsigned long long)pre[1],
            (unsigned long long)pre[2], (unsigned long long)pre[3],
            (unsigned long long)pre[4], (unsigned long long)pre[5]);
  }
  void* r = g_origProductionReader ? g_origProductionReader(ctx, out) : nullptr;
  if (n < 4000 && ctx) {
    int stateId = *reinterpret_cast<int*>(static_cast<uint8_t*>(ctx) + 0x18);
    using Lookup = void*(__fastcall*)(int*);
    auto lookup = reinterpret_cast<Lookup>(Game::Instance().Base() + 0x007D40C0);
    void* state = lookup(&stateId);
    if (state && *reinterpret_cast<int*>(static_cast<uint8_t*>(state) + 8) == stateId) {
      static std::unordered_set<int> dumpedStateWords;
      if ((stateId == 16 || stateId == 17 || stateId == 18 || stateId == 19 ||
           stateId == 21 || stateId == 23 || stateId == 201 || stateId == 205 ||
           stateId == 132 || stateId == 350 || stateId == 432 || stateId == 436) &&
          dumpedStateWords.insert(stateId).second) {
        uint64_t w[64]{};
        std::memcpy(w, state, sizeof(w));
        for (int i = 0; i < 64; i += 4)
          V3_INFO("eco sw id=%d off=0x%02x %016llx %016llx %016llx %016llx", stateId, i * 8,
                  (unsigned long long)w[i], (unsigned long long)w[i + 1],
                  (unsigned long long)w[i + 2], (unsigned long long)w[i + 3]);
      }
      static std::atomic<bool> scannedState{false};
      if (!scannedState.exchange(true)) {
        const auto* s = static_cast<const uint8_t*>(state);
        for (int off = 0; off < 0x100; off += 8) {
          void* p = *reinterpret_cast<void* const*>(s + off);
          if (!p) continue;
          MEMORY_BASIC_INFORMATION mbi{};
          if (!VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
              (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            continue;
          char buf[0x81]{};
          std::memcpy(buf, p, 0x80);
          for (int i = 0; i + 6 < 0x80; ++i) {
            if (std::memcmp(buf + i, "STATE_", 6) == 0) {
              V3_INFO("eco state key off=0x%x ptr=%p text=%.64s", off, p, buf + i);
              break;
            }
          }
          // Also treat the pointer as an MSVC string (data, size@0x10, cap@0x18).
          const size_t len = *reinterpret_cast<size_t*>(static_cast<uint8_t*>(p) + 0x10);
          const size_t cap = *reinterpret_cast<size_t*>(static_cast<uint8_t*>(p) + 0x18);
          if (len >= 6 && len < 64 && cap >= len && cap < 128) {
            char text[65]{};
            std::memcpy(text, p, len);
            if (std::memcmp(text, "STATE_", 6) == 0)
              V3_INFO("eco state cstr off=0x%x ptr=%p text=%.64s", off, p, text);
          }
        }
      }
    }
    static std::atomic<bool> enumerated{false};
    if (state && *reinterpret_cast<int*>(static_cast<uint8_t*>(state) + 8) == stateId &&
        !enumerated.exchange(true)) {
      void* expectedVtable = *reinterpret_cast<void**>(state);
      int stateCount = 0, prodGoods = 0, consGoods = 0;
      uint64_t totalProd = 0, totalCons = 0;
      for (int id = 0; id < 2048; ++id) {
        int value = id;
        void* s = lookup(&value);
        if (!s || *reinterpret_cast<int*>(static_cast<uint8_t*>(s) + 8) != id ||
            *reinterpret_cast<void**>(s) != expectedVtable)
          continue;
        ++stateCount;
        for (int off : {0xC8, 0x78}) {
          auto* c = static_cast<uint8_t*>(s) + off;
          for (int g = 0; g < 256; ++g) {
            const uint64_t mask =
                *reinterpret_cast<uint64_t*>(c + 0x20 + (int64_t)(g >> 6) * 8);
            if (((mask >> (g & 63)) & 1) == 0) continue;
            const auto base = *reinterpret_cast<uint64_t*>(c + 8);
            const uint64_t v = *reinterpret_cast<uint64_t*>(base + (int64_t)g * 8);
            if (!v) continue;
            if (off == 0xC8) {
              ++prodGoods;
              totalProd += v;
            } else {
              ++consGoods;
              totalCons += v;
            }
          }
        }
      }
      V3_INFO("eco enumerate states=%d prodGoods=%d consGoods=%d totalProd=%llu totalCons=%llu",
              stateCount, prodGoods, consGoods, (unsigned long long)totalProd,
              (unsigned long long)totalCons);
    }
    if (state) {
      if (n < 3) {
        for (int off = 0; off < 0x100; off += 4) {
          if (*reinterpret_cast<int*>(static_cast<uint8_t*>(state) + off) == stateId) {
            V3_INFO("eco state id at +0x%x (state=%p id=%d)", off, state, stateId);
            break;
          }
        }
      }
      void* good = *reinterpret_cast<void**>(static_cast<uint8_t*>(ctx) + 0x10);
      const int goodId = good ? *reinterpret_cast<int*>(static_cast<uint8_t*>(good) + 0x10) : -1;
      uint64_t prod = 0, cons = 0;
      for (int off : {0xC8, 0x78}) {
        auto* c = static_cast<uint8_t*>(state) + off;
        uint64_t mask = 0;
        uint64_t value = 0;
        if (goodId >= 0 && goodId < 4096) {
          mask = *reinterpret_cast<uint64_t*>(c + 0x20 + (int64_t)(goodId >> 6) * 8);
          if ((mask >> (goodId & 63)) & 1) {
            const auto base = *reinterpret_cast<uint64_t*>(c + 8);
            value = *reinterpret_cast<uint64_t*>(base + (int64_t)goodId * 8);
          }
        }
        if (off == 0xC8) prod = value; else cons = value;
        if (n < 3)
          V3_INFO("eco direct state=%d good=%d off=0x%x valid=%d value=%llu (0x%llx)", stateId,
                  goodId, off, int((mask >> (goodId & 63)) & 1), (unsigned long long)value,
                  (unsigned long long)value);
      }
      if (goodId != sumGood) {
        sumGood = goodId;
        sumProd = sumCons = 0;
        sumCount = 0;
        seenStates.clear();
      }
      if (seenStates.insert(stateId).second) {
        sumProd += prod;
        sumCons += cons;
        if (collectedStates.insert(stateId).second) {
          EconStateDump d;
          d.id = stateId;
          for (int g = 0; g < 128; ++g) {
            for (int off : {0xC8, 0x78}) {
              auto* c = static_cast<uint8_t*>(state) + off;
              const uint64_t mask =
                  *reinterpret_cast<uint64_t*>(c + 0x20 + (int64_t)(g >> 6) * 8);
              if (((mask >> (g & 63)) & 1) == 0) continue;
              const auto base = *reinterpret_cast<uint64_t*>(c + 8);
              const uint64_t v = *reinterpret_cast<uint64_t*>(base + (int64_t)g * 8);
              if (!v || v >= 1000000000000ull) continue;
              (off == 0xC8 ? d.prod[g] : d.cons[g]) = v;
            }
          }
          {
            std::lock_guard<std::mutex> lock(econMutex);
            econStates.push_back(std::move(d));
            if (econStates.size() % 25 == 0) writeDump();
          }
        }
        if (++sumCount % 100 == 0)
          V3_INFO("eco sum good=%d states=%d prod=%llu cons=%llu", goodId, sumCount,
                  (unsigned long long)sumProd, (unsigned long long)sumCons);
        // Enumerate every real state once by vtable+id, so the snapshot is not
        // limited to the visible page of the local-prices list.
        static std::atomic<bool> allStatesEnumerated{false};
        if (!allStatesEnumerated.exchange(true)) {
          void* vt = *reinterpret_cast<void**>(state);
          int found = 0;
          for (int id = 0; id < 2048; ++id) {
            int sid = id;
            void* s = lookup(&sid);
            if (!s || *reinterpret_cast<void**>(s) != vt) continue;
            if (*reinterpret_cast<int*>(static_cast<uint8_t*>(s) + 8) != id) continue;
            EconStateDump d;
            d.id = id;
            bool any = false;
            for (int g = 0; g < 128; ++g) {
              for (int off : {0xC8, 0x78}) {
                auto* c = static_cast<uint8_t*>(s) + off;
                const uint64_t mask =
                    *reinterpret_cast<uint64_t*>(c + 0x20 + (int64_t)(g >> 6) * 8);
                if (((mask >> (g & 63)) & 1) == 0) continue;
                const auto base = *reinterpret_cast<uint64_t*>(c + 8);
                if (!base) continue;
                const uint64_t v = *reinterpret_cast<uint64_t*>(base + (int64_t)g * 8);
                if (!v || v >= 1000000000000ull) continue;
                (off == 0xC8 ? d.prod[g] : d.cons[g]) = v;
                any = true;
              }
            }
            if (!any) continue;
            std::lock_guard<std::mutex> lock(econMutex);
            if (collectedStates.insert(id).second) {
              econStates.push_back(std::move(d));
              ++found;
            }
          }
          {
            std::lock_guard<std::mutex> lock(econMutex);
            writeDump();
          }
          V3_INFO("eco all states found=%d total=%zu", found, econStates.size());
          static std::atomic<bool> dumpedSameMarket{false};
          if (!dumpedSameMarket.exchange(true)) {
            for (int id : {16, 17, 18, 132, 432, 205}) {
              int sid = id;
              void* s = lookup(&sid);
              if (!s || *reinterpret_cast<void**>(s) != vt) continue;
              uint64_t w[64]{};
              std::memcpy(w, s, sizeof(w));
              for (int i = 0; i < 64; i += 4)
                V3_INFO("eco sm id=%d off=0x%02x %016llx %016llx %016llx %016llx", id, i * 8,
                        (unsigned long long)w[i], (unsigned long long)w[i + 1],
                        (unsigned long long)w[i + 2], (unsigned long long)w[i + 3]);
              for (int poff : {0x80, 0xa8, 0xd0}) {
                void* p = *reinterpret_cast<void**>(static_cast<uint8_t*>(s) + poff);
                if (!p) continue;
                MEMORY_BASIC_INFORMATION mbi{};
                if (!VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
                    (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                  continue;
                uint64_t pw[16]{};
                std::memcpy(pw, p, sizeof(pw));
                for (int i = 0; i < 16; i += 4)
                  V3_INFO("eco smp id=%d base=0x%02x off=0x%02x %016llx %016llx %016llx %016llx",
                          id, poff, i * 8, (unsigned long long)pw[i],
                          (unsigned long long)pw[i + 1], (unsigned long long)pw[i + 2],
                          (unsigned long long)pw[i + 3]);
              }
            }
          }
        }
      }
    }
  }
  if (n < 8 && out) {
    uint64_t post[8]{};
    std::memcpy(post, out, sizeof(post));
    V3_INFO("eco reader post ret=%p out=%p words=%016llx %016llx %016llx %016llx %016llx "
            "%016llx %016llx %016llx",
            r, out, (unsigned long long)post[0], (unsigned long long)post[1],
            (unsigned long long)post[2], (unsigned long long)post[3],
            (unsigned long long)post[4], (unsigned long long)post[5],
            (unsigned long long)post[6], (unsigned long long)post[7]);
    if (post[1]) {
      uint64_t obj[8]{};
      std::memcpy(obj, reinterpret_cast<const void*>(post[1]), sizeof(obj));
      V3_INFO("eco reader obj  %p words=%016llx %016llx %016llx %016llx %016llx %016llx "
              "%016llx %016llx",
              reinterpret_cast<const void*>(post[1]), (unsigned long long)obj[0],
              (unsigned long long)obj[1], (unsigned long long)obj[2],
              (unsigned long long)obj[3], (unsigned long long)obj[4],
              (unsigned long long)obj[5], (unsigned long long)obj[6],
              (unsigned long long)obj[7]);
    }
  }
  return r;
}
void __fastcall EconomyCallbackThunk(void* ctx, void* result, void* args) {
  const uint64_t n = g_economyCallbackCalls.fetch_add(1);
  void* data = args ? *reinterpret_cast<void**>(args) : nullptr;
  if (n < 5 && ctx) {
    const auto* c = static_cast<const uint8_t*>(ctx);
    uint64_t w[6]{};
    std::memcpy(w, c, sizeof(w));
    V3_INFO("eco ctx words=%016llx %016llx %016llx %016llx %016llx %016llx",
            (unsigned long long)w[0], (unsigned long long)w[1], (unsigned long long)w[2],
            (unsigned long long)w[3], (unsigned long long)w[4], (unsigned long long)w[5]);
    if (data) {
      const auto* d = static_cast<const uint8_t*>(data);
      uint64_t dw[10]{};
      std::memcpy(dw, d, sizeof(dw));
      V3_INFO("eco args data=%p words=%016llx %016llx %016llx %016llx %016llx %016llx "
              "%016llx %016llx %016llx %016llx",
              data, (unsigned long long)dw[0], (unsigned long long)dw[1],
              (unsigned long long)dw[2], (unsigned long long)dw[3],
              (unsigned long long)dw[4], (unsigned long long)dw[5],
              (unsigned long long)dw[6], (unsigned long long)dw[7],
              (unsigned long long)dw[8], (unsigned long long)dw[9]);
    }
  }
  if (g_origEconomyCallback) g_origEconomyCallback(ctx, result, args);
  if (n < 5 && result) {
    uint64_t rw[4]{};
    std::memcpy(rw, result, sizeof(rw));
    V3_INFO("eco result=%p words=%016llx %016llx %016llx %016llx", result,
            (unsigned long long)rw[0], (unsigned long long)rw[1], (unsigned long long)rw[2],
            (unsigned long long)rw[3]);
  }
}

constexpr const char* kWindowTitle = "Ironroad debug - Victoria 3";

}  // namespace

Overlay::~Overlay() {
  StopSidecarWriter();
}

Overlay& Overlay::Instance() {
  // Hooks and registered native contexts are process-lifetime. In particular,
  // do not join a background thread from a CRT destructor under loader lock.
  static Overlay* o = new Overlay;
  return *o;
}

void Overlay::HostSessionResetDispatch(uint64_t sessionGen, uint32_t reason) {
  Instance().OnHostSessionReset(sessionGen, reason);
}

void Overlay::HostServiceRemovedDispatch(const char* serviceName) {
  Instance().OnHostServiceRemoved(serviceName);
}

void Overlay::HostProcessExitDispatch(int32_t exitCode) {
  Instance().OnProcessExit(exitCode);
}

void Overlay::HostPluginsLoadedDispatch(const V3MF_API* api) {
  Instance().OnHostPluginsLoaded(api);
}

void Overlay::HostConfigReloadDispatch() {
  Instance().OnHostConfigReload();
}

std::string Overlay::HostDiagCommandDispatch(const char* args) {
  return Instance().FormatDiagCommand(args);
}

void Overlay::OnHostPluginsLoaded(const V3MF_API* api) noexcept {
  // Host main-thread callback window (V3MF_EVENT_PLUGINS_LOADED): safe to attach v3mf.panel.v1.
  try {
    RefreshPanelSummarySnapshotFromCurrentState();
    const bool attached = m_panelAdapter.TryAttachOnPluginsLoaded(api, m_settings.v3mfPanel);
    if (attached) {
      V3_INFO("v3mf.panel.v1 attached on PLUGINS_LOADED (initial_visible=%d)",
              int(m_settings.v3mfPanel));
    } else if (v3::v3mf_bridge::IsHostPluginMode()) {
      V3_INFO("v3mf.panel.v1 unavailable (v3mf-overlay missing or gui cap denied); staying on ImGui/native UI");
    }
  } catch (...) {
  }
}

void Overlay::OnHostConfigReload() noexcept {
  // Never mutate m_settings directly on the host main thread; defer to Present thread mailbox.
  m_configReloadPending.store(true, std::memory_order_release);
}

void Overlay::DrainPendingConfigReload() {
  if (!m_configReloadPending.exchange(false, std::memory_order_acq_rel)) return;
  if (m_configBridge.IsPendingSeed()) {
    V3_INFO("deferred V3MF_EVENT_CONFIG_RELOAD while v3mf.config.v1 initial seed is pending");
    return;
  }
  std::vector<uint8_t> bytes;
  if (!ReadFileBytes(m_settingsPath, &bytes) || bytes.empty()) {
    V3_INFO("V3MF_EVENT_CONFIG_RELOAD: freight.ini missing or empty; retaining current settings");
    return;
  }
  std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);

  Settings reloaded = m_settings;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = TrimAscii(line.substr(0, eq));
    const std::string v = TrimAscii(line.substr(eq + 1));
    if (k == "native_enabled") reloaded.nativeEnabled = atoi(v.c_str()) != 0;
    else if (k == "route_mode") reloaded.routeMode = atoi(v.c_str());
    else if (k == "v3mf_panel") reloaded.v3mfPanel = atoi(v.c_str()) != 0;
    else if (k.starts_with("economy_")) {
      bool invalid = false;
      reloaded.Read(k, v, &invalid);
      if (invalid) {
        V3_WARN("invalid economy setting during reload '%s'='%s'; using safe fallback/fail-closed value",
                k.c_str(), v.c_str());
      }
    }
  }
  if (reloaded.routeMode < 0 || reloaded.routeMode > 2) reloaded.routeMode = 2;

  const ConfigBridgeValues updated = ConfigBridgeValues::FromSettings(reloaded);
  ApplyLiveConfigBridgeValues(updated, /*syncIniToDisk=*/false);
  if (reloaded.v3mfPanel != m_settings.v3mfPanel) {
    m_settings.v3mfPanel = reloaded.v3mfPanel;
    if (m_panelAdapter.IsAttached()) {
      if (m_settings.v3mfPanel) m_panelAdapter.RequestShow();
      else m_panelAdapter.RequestHide();
    }
  }
  ScheduleConfigPushToHost();
  V3_INFO("applied live freight.ini settings from V3MF_EVENT_CONFIG_RELOAD (beta=%.3f settle=%d route_mode=%d)",
          m_settings.economyBeta, int(m_settings.economySettle), m_settings.routeMode);
}

void Overlay::PushPanelSummarySnapshot(const std::shared_ptr<const LogisticsDocument>& document) noexcept {
  try {
    FreightPanelSummarySnapshot snap{};
    snap.seq = m_panelSnapshotSeq.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    std::snprintf(snap.gameProfile, sizeof(snap.gameProfile), "%s", kGameVersion);
    snap.worldEpoch = m_economyWorld.load(std::memory_order_acquire);

    const uint64_t hostSessionGen = v3::v3mf_bridge::QueryHostSessionGen();
    const uint64_t mapSessionGen = m_mapOverlayAdapter ? m_mapOverlayAdapter->ActiveSessionGen() : 0u;
    snap.sessionGen = (std::max)(hostSessionGen, mapSessionGen);

    const char* gfxName = m_gfxAdapter ? m_gfxAdapter->BackendName() : "local-dxgi";
    std::snprintf(snap.gfxBackend, sizeof(snap.gfxBackend), "%s", gfxName ? gfxName : "local-dxgi");
    if (m_gfxAdapter) {
      const auto gfxStats = m_gfxAdapter->Stats();
      snap.deviceLostCount = gfxStats.deviceLostCount;
      snap.deviceRebuiltCount = gfxStats.hostDeviceResetReadyCount + gfxStats.deviceResetCount;
    }

    snap.arrowCapacity = static_cast<uint32_t>(v3::map_overlay::kMaxArrowPoolSlots);
    if (m_mapOverlayAdapter) {
      const auto mapStats = m_mapOverlayAdapter->Stats();
      snap.arrowActiveSlots = static_cast<uint32_t>(mapStats.activeSlotCount);
      snap.arrowRetiredSlots = static_cast<uint32_t>(mapStats.retiredSlotsCount);
      snap.arrowCacheHits = mapStats.hits;
    }

    const bool mpBlocked = v3::v3mf_bridge::IsHostBlockedByMultiplayer();
    snap.multiplayerBlocked = mpBlocked;
    snap.nativePanelReady = !m_nativePanelUnavailable.load(std::memory_order_acquire);
    snap.standaloneMode = !v3::v3mf_bridge::IsHostPluginMode();

    if (document) {
      snap.syntheticTestSnapshot = document->synthetic;
      std::string focusText;
      if (document->kind == FreightViewKind::State && document->state != UINT32_MAX) {
        std::string stateName;
        for (const auto& s : document->states) {
          if (s.id == document->state) { stateName = s.name; break; }
        }
        focusText = stateName.empty()
                        ? ("State #" + std::to_string(document->state))
                        : ("State #" + std::to_string(document->state) + " (" + stateName + ")");
      } else {
        std::string marketName;
        for (const auto& m : document->markets) {
          if (m.id == document->market) { marketName = m.name; break; }
        }
        focusText = marketName.empty()
                        ? ("Market #" + std::to_string(document->market))
                        : ("Market #" + std::to_string(document->market) + " (" + marketName + ")");
      }
      TruncateUtf8Safe(focusText.c_str(), snap.focusLabel, sizeof(snap.focusLabel));

      snap.totalGoodsVolume = document->allFreight;
      snap.laidTrackLength = document->railMapUnits.value_or(document->builtRailLength);
      if (document->nativeTrade) {
        const double domVol = double(document->nativeTrade->domesticScopeQuantity) / 100000.0;
        const double scopeVol = double(document->nativeTrade->scopeQuantity) / 100000.0;
        snap.domesticVolume = domVol;
        snap.internationalVolume = (std::max)(0.0, scopeVol - domVol);
      } else {
        snap.domesticVolume = document->allFreight;
        snap.internationalVolume = 0.0;
      }
      if (document->scopeCapacity) {
        snap.hasLaMetrics = true;
        snap.rawLa = document->scopeCapacity->rawLa;
        snap.dampedLa = document->scopeCapacity->dampedLa;
        snap.demandTarget = document->scopeCapacity->targetTotal;
        snap.demandAllocated = document->scopeCapacity->fulfilledTotal;
        snap.demandUnmet = (std::max)(0.0, document->scopeCapacity->targetTotal -
                                               document->scopeCapacity->fulfilledTotal);
      } else {
        snap.demandTarget = document->targetImport;
        snap.demandAllocated = document->allocatedImport;
        snap.demandUnmet = document->unmetDemand;
      }
    }

    uint64_t econGen = 0;
    const EconomySettings econCfg = m_economyWrites.Configuration(econGen);
    const auto activePlan = m_economyWrites.CurrentPlan(m_economyWorld, m_snapshotMailbox);
    snap.economyBeta = econCfg.economyBeta;
    snap.economySettle = econCfg.economySettle;
    snap.priceWriteCalls = m_priceWriteCalls.load(std::memory_order_relaxed);
    snap.settleWriteCalls = m_settleWriteCalls.load(std::memory_order_relaxed);
    if (mpBlocked) {
      snap.economyWriteState = 2;
    } else if (activePlan && (econCfg.economyBeta > 0.0f || econCfg.economySettle)) {
      snap.economyWriteState = 1;
    } else {
      snap.economyWriteState = 0;
    }

    m_panelAdapter.UpdateSnapshot(snap);
  } catch (...) {
  }
}

void Overlay::RefreshPanelSummarySnapshotFromCurrentState() noexcept {
  try {
    std::shared_ptr<const LogisticsDocument> doc;
    {
      LockGuard lock(m_logisticsMutex);
      doc = m_logisticsDocument;
    }
    PushPanelSummarySnapshot(doc);
  } catch (...) {
  }
}

void Overlay::WriteDiagnosticsSummaryToLog() noexcept {
  try {
    const auto mapStats = m_mapOverlayAdapter ? m_mapOverlayAdapter->Stats()
                                              : v3::map_overlay::MapOverlayStats{};
    const auto gfxStats = m_gfxAdapter ? m_gfxAdapter->Stats() : v3::gfx::GfxHostStats{};
    uint64_t econGen = 0;
    const EconomySettings econCfg = m_economyWrites.Configuration(econGen);
    V3_INFO("DIAG build=%s ready=%d world=%llu hooks=%d gfx=%s lost=%llu rebuilt=%llu "
            "pool=%llu/%llu ret=%llu hits=%llu beta=%.2f settle=%d price=%llu settleCalls=%llu panel=%s",
            kGameVersion, int(Game::Instance().Ready()),
            (unsigned long long)m_economyWorld.load(std::memory_order_acquire),
            int(m_nativeHooks),
            m_gfxAdapter ? m_gfxAdapter->BackendName() : "inactive",
            (unsigned long long)gfxStats.deviceLostCount,
            (unsigned long long)(gfxStats.hostDeviceResetReadyCount + gfxStats.deviceResetCount),
            (unsigned long long)mapStats.activeSlotCount,
            (unsigned long long)v3::map_overlay::kMaxArrowPoolSlots,
            (unsigned long long)mapStats.retiredSlotsCount,
            (unsigned long long)mapStats.hits,
            double(econCfg.economyBeta), int(econCfg.economySettle),
            (unsigned long long)m_priceWriteCalls.load(std::memory_order_relaxed),
            (unsigned long long)m_settleWriteCalls.load(std::memory_order_relaxed),
            PanelAdapterStateName(m_panelAdapter.State()));
    LogFlush(true);
  } catch (...) {
  }
}

std::string Overlay::FormatDiagCommand(const char* args) noexcept {
  // Strictly read-only console command formatter; never invokes game engine functions
  // or v3mf.panel.v1 directly (visibility toggles are queued for the host main-thread on_frame).
  try {
    std::string raw = args ? TrimAscii(args) : std::string();
    std::string lower = raw;
    for (char& ch : lower) {
      if (ch >= 'A' && ch <= 'Z') ch = char(ch + ('a' - 'A'));
    }

    if (lower == "panel" || lower.rfind("panel ", 0) == 0) {
      std::string sub = lower.size() > 5 ? TrimAscii(lower.substr(5)) : std::string("toggle");
      if (sub.empty()) sub = "toggle";
      const PanelAdapterState st = m_panelAdapter.State();
      if (sub == "status") {
        std::ostringstream oss;
        oss << "v3_freight panel: state=" << PanelAdapterStateName(st)
            << " visible=" << (m_panelAdapter.IsVisible() ? 1 : 0)
            << " auto_refresh=" << (m_panelAdapter.AutoRefreshEnabled() ? 1 : 0)
            << " pushes=" << m_panelAdapter.PublishedRowPushCount();
        return oss.str();
      }
      if (st != PanelAdapterState::Attached) {
        return std::string("v3_freight panel: ") + PanelAdapterStateName(st) +
               " (requires v3mf-overlay and gui capability; use Insert for ImGui diagnostics)";
      }
      RefreshPanelSummarySnapshotFromCurrentState();
      if (sub == "show" || sub == "on") {
        m_panelAdapter.RequestShow();
        return "v3_freight panel: show queued for next main-thread frame";
      }
      if (sub == "hide" || sub == "off") {
        m_panelAdapter.RequestHide();
        return "v3_freight panel: hide queued for next main-thread frame";
      }
      if (sub == "toggle") {
        m_panelAdapter.RequestToggleVisibility();
        return "v3_freight panel: toggle queued for next main-thread frame";
      }
      return "Usage: freight [status | panel [show|hide|toggle|status]]";
    }

    const uint64_t world = m_economyWorld.load(std::memory_order_acquire);
    const uint64_t hostSessionGen = v3::v3mf_bridge::QueryHostSessionGen();
    const uint64_t mapSessionGen = m_mapOverlayAdapter ? m_mapOverlayAdapter->ActiveSessionGen() : 0u;
    const uint64_t sessionGen = (std::max)(hostSessionGen, mapSessionGen);
    const bool mpBlocked = v3::v3mf_bridge::IsHostBlockedByMultiplayer();
    const auto gfxStats = m_gfxAdapter ? m_gfxAdapter->Stats() : v3::gfx::GfxHostStats{};
    const auto mapStats = m_mapOverlayAdapter ? m_mapOverlayAdapter->Stats()
                                              : v3::map_overlay::MapOverlayStats{};
    uint64_t econGen = 0;
    const EconomySettings econCfg = m_economyWrites.Configuration(econGen);
    const auto activePlan = m_economyWrites.CurrentPlan(m_economyWorld, m_snapshotMailbox);
    const char* writeState = mpBlocked
                                 ? "MP_BLOCKED"
                                 : ((activePlan && (econCfg.economyBeta > 0.0f || econCfg.economySettle))
                                        ? "ACTIVE"
                                        : "READ_ONLY");

    char buf[512]{};
    std::ostringstream out;
    std::snprintf(buf, sizeof(buf),
                  "v3_freight %s | mode=%s world=%llu session=%llu mp_guard=%s native_ui=%s",
                  kGameVersion,
                  v3::v3mf_bridge::IsHostPluginMode() ? "plugin" : "standalone",
                  (unsigned long long)world, (unsigned long long)sessionGen,
                  mpBlocked ? "BLOCKED" : "SP",
                  m_nativePanelUnavailable.load(std::memory_order_acquire) ? "unavailable" : "ready");
    out << buf << "\n";

    std::snprintf(buf, sizeof(buf),
                  "gfx=%s (cfg=%s) lost=%llu rebuilt=%llu | map=%s active=%llu/%llu ret=%llu hits=%llu",
                  m_gfxAdapter ? m_gfxAdapter->BackendName() : "inactive",
                  DecodeGfxHostMode(m_diagGfxHostMode.load(std::memory_order_acquire)),
                  (unsigned long long)gfxStats.deviceLostCount,
                  (unsigned long long)(gfxStats.hostDeviceResetReadyCount + gfxStats.deviceResetCount),
                  m_mapOverlayAdapter ? m_mapOverlayAdapter->BackendName() : "inactive",
                  (unsigned long long)mapStats.activeSlotCount,
                  (unsigned long long)v3::map_overlay::kMaxArrowPoolSlots,
                  (unsigned long long)mapStats.retiredSlotsCount,
                  (unsigned long long)mapStats.hits);
    out << buf << "\n";

    std::snprintf(buf, sizeof(buf),
                  "economy_v1=%s beta=%.2f settle=%d price_calls=%llu settle_calls=%llu | v2_pricing=frozen",
                  writeState, double(econCfg.economyBeta), int(econCfg.economySettle),
                  (unsigned long long)m_priceWriteCalls.load(std::memory_order_relaxed),
                  (unsigned long long)m_settleWriteCalls.load(std::memory_order_relaxed));
    out << buf << "\n";

    std::snprintf(buf, sizeof(buf), "panel=%s visible=%d",
                  PanelAdapterStateName(m_panelAdapter.State()),
                  m_panelAdapter.IsVisible() ? 1 : 0);
    out << buf;

    v3::v3mf_bridge::HostProcessMemoryStats ram{};
    if (v3::v3mf_bridge::QueryHostProcessMemory(&ram)) {
      std::snprintf(buf, sizeof(buf),
                    " | ram_private=%.1fMiB ram_ws=%.1fMiB ram_peak=%.1fMiB faults=%u",
                    double(ram.private_bytes) / (1024.0 * 1024.0),
                    double(ram.working_set_bytes) / (1024.0 * 1024.0),
                    double(ram.peak_working_set_bytes) / (1024.0 * 1024.0),
                    unsigned(ram.page_fault_count));
      out << buf;
    }
    out << "\ncommands: freight [status | panel [show|hide|toggle|status]]";
    return out.str();
  } catch (...) {
    return "v3_freight: diagnostics temporarily unavailable";
  }
}

void Overlay::OnPluginsLoadedConfigEvent(const char*, void*, void* user) {
  try {
    auto* self = static_cast<Overlay*>(user);
    if (!self) return;
    const bool wasPendingSeed = self->m_configBridge.IsPendingSeed();
    if (!self->m_configBridge.OnPluginsLoaded(self->m_configBridgeValues)) return;
    if (!wasPendingSeed && self->m_configBridge.IsSeeded()) {
      self->QueueLiveConfigBridgeValues(self->m_configBridgeValues);
    }
  } catch (...) {
  }
}

void Overlay::OnConfigChangedEvent(const char*, void*, void* user) {
  try {
    auto* self = static_cast<Overlay*>(user);
    if (!self) return;
    (void)self->m_configBridge.OnConfigChanged(self->m_configBridgeValues);
  } catch (...) {
  }
}

void Overlay::PushConfigOnMainThunk(void* user) {
  try {
    auto* self = static_cast<Overlay*>(user);
    if (!self || !self->m_configPushPending.exchange(false, std::memory_order_acq_rel)) return;
    ConfigBridgeValues values{};
    {
      std::lock_guard<std::mutex> lock(self->m_configPushMutex);
      values = self->m_pendingConfigPush;
    }
    if (self->m_configBridge.IsServiceActive()) {
      (void)self->m_configBridge.PushValuesToHost(values);
    }
  } catch (...) {
  }
}

void Overlay::ScheduleConfigPushToHost() {
  if (!v3::v3mf_bridge::IsHostPluginMode() || !m_configBridge.IsServiceActive()) return;
  const V3MF_API* api = v3::v3mf_bridge::GetHostApi();
  if (!api || !V3MF_HAS(api, run_on_main)) return;
  {
    std::lock_guard<std::mutex> lock(m_configPushMutex);
    m_pendingConfigPush = ConfigBridgeValues::FromSettings(m_settings);
  }
  if (!m_configPushPending.exchange(true, std::memory_order_acq_rel)) {
    if (api->run_on_main(&Overlay::PushConfigOnMainThunk, this) != V3MF_OK) {
      m_configPushPending.store(false, std::memory_order_release);
    }
  }
}

void Overlay::QueueLiveConfigBridgeValues(const ConfigBridgeValues& updated) {
  {
    std::lock_guard<std::mutex> lock(m_pendingConfigBridgeMutex);
    m_pendingConfigBridge = updated;
  }
  m_pendingConfigBridgeDirty.store(true, std::memory_order_release);
}

void Overlay::DrainPendingConfigBridgeValues() {
  if (!m_pendingConfigBridgeDirty.exchange(false, std::memory_order_acq_rel)) return;
  ConfigBridgeValues updated{};
  {
    std::lock_guard<std::mutex> lock(m_pendingConfigBridgeMutex);
    updated = m_pendingConfigBridge;
  }
  ApplyLiveConfigBridgeValues(updated);
}

void Overlay::ApplyLiveConfigBridgeValues(const ConfigBridgeValues& updated, bool syncIniToDisk) {
  const bool prevNativeEnabled = m_settings.nativeEnabled;
  const int prevRouteMode = m_settings.routeMode;
  updated.ApplyToSettings(m_settings, /*includeRestartKeys=*/false);
  if (prevNativeEnabled && !m_settings.nativeEnabled) {
    ClearRoute();
  }
  if (prevRouteMode != m_settings.routeMode && m_wantsRoute.load()) {
    RequestRoute(m_from, m_to);
  }
  m_economyWrites.Configure(m_settings);
  if (m_settings.economyBeta > 0.0f || m_settings.economySettle) {
    EnsureEconomyWriteHooks();
  } else {
    m_economyClock.Disable();
    ResetShadowWeeks();
  }
  RequestNativeSnapshot(true);
  if (syncIniToDisk) {
    std::string iniErr;
    if (!V3mfConfigBridge::SyncFreightIniPreservingOtherKeys(
            m_settingsPath, updated, /*includeRestartKeys=*/false, &iniErr)) {
      V3_WARN("failed to sync freight.ini from v3mf.config.v1: %s", iniErr.c_str());
    }
  }
}

void Overlay::InstallConfigBridge(const V3MF_API* api) {
  if (!api || !v3::v3mf_bridge::IsHostPluginMode()) return;
  const std::wstring pluginDir = DirectoryOf(m_settingsPath);
  m_configBridgeValues = ConfigBridgeValues::FromSettings(m_settings);
  m_configBridge.SetLiveChangeCallback(
      [this](const ConfigBridgeValues& updated) { QueueLiveConfigBridgeValues(updated); });
  if (!m_configBridge.DefineOptions(api, pluginDir, m_configBridgeValues)) {
    return;
  }
  if (!m_configBridge.IsPendingSeed()) {
    // Already seeded or fresh install: adopt host values immediately before configuring economy.
    m_configBridgeValues.ApplyToSettings(m_settings, /*includeRestartKeys=*/true);
  }
  if (V3MF_HAS(api, on_event)) {
    const int rc1 = api->on_event(V3MF_EVENT_PLUGINS_LOADED, &Overlay::OnPluginsLoadedConfigEvent, this);
    const int rc2 = api->on_event(V3MF_EVENT_CONFIG_CHANGED, &Overlay::OnConfigChangedEvent, this);
    if (rc1 == V3MF_OK && rc2 == V3MF_OK) {
      m_configEventsSubscribed = true;
    } else {
      if (V3MF_HAS(api, off_event)) {
        if (rc2 == V3MF_OK) (void)api->off_event(V3MF_EVENT_CONFIG_CHANGED, &Overlay::OnConfigChangedEvent, this);
        if (rc1 == V3MF_OK) (void)api->off_event(V3MF_EVENT_PLUGINS_LOADED, &Overlay::OnPluginsLoadedConfigEvent, this);
      }
      V3_WARN("failed to subscribe v3mf.config.v1 lifecycle events (rc1=%d rc2=%d)", rc1, rc2);
    }
  }
}

void Overlay::EnsureDiagnosticArrowHooks() {
  static std::mutex diagInstallMutex;
  std::lock_guard<std::mutex> lock(diagInstallMutex);
  if (!Game::Instance().Ready() || !Game::Instance().Base()) return;
  if (m_arrowHotPathHooks.AreDiagnosticHooksInstalled() ||
      m_diagArrowHooksInstalled.load(std::memory_order_acquire)) {
    return;
  }
  const bool wantDiag = v3::map_overlay::ShouldInstallDiagnosticArrowHooks(
      m_piggyback, v3::map_overlay::IsArrowCaptureEnvEnabled());
  if (!wantDiag) return;

  uint8_t* base = Game::Instance().Base();
  std::string hookErr;
  const bool setPathOk = v3::hooks::Install(
      "arrow_set_path", base + kRvaSetPath, reinterpret_cast<void*>(&Overlay::SetPathThunk),
      v3::map_overlay::SetPathHookSlot().RawSlotAddress(), v3::hooks::Kind::Raw, &hookErr);
  const bool appendOk = setPathOk && v3::hooks::Install(
      "arrow_bucket_append", base + kRvaBucketAppend, reinterpret_cast<void*>(&Overlay::AppendThunk),
      v3::map_overlay::BucketAppendHookSlot().RawSlotAddress(), v3::hooks::Kind::Raw, &hookErr);
  if (setPathOk && appendOk) {
    m_diagArrowHooksInstalled.store(true, std::memory_order_release);
    V3_INFO("diagnostic arrow hooks installed on demand (setPath=%p append=%p)",
            base + kRvaSetPath, base + kRvaBucketAppend);
  } else {
    if (setPathOk) {
      std::string rbErr;
      (void)v3::hooks::Disable(base + kRvaSetPath, &rbErr);
    }
    V3_WARN("diagnostic arrow hooks unavailable: %s", hookErr.c_str());
  }
}

bool Overlay::InstallLocalDxgiHooks(std::string* error) {
  std::lock_guard<std::mutex> lock(m_localDxgiInstallMutex);
  if (m_localDxgiHooksInstalled.load(std::memory_order_acquire)) {
    m_presentHooked = true;
    return true;
  }

#ifndef FREIGHT_V3MF_PLUGIN
  // shortcut: the standard chain lost Present after frame one here. Replace this boot-thread delay once a reliable first-frame signal is available.
  const std::wstring chainDll = DetectChainDllName();
  if (Game::Instance().Ready() && GetModuleHandleW(chainDll.c_str())) {
    V3_INFO("detected chain module '%s'; delaying DXGI probe 9 s", Narrow(chainDll).c_str());
    Sleep(9000);
  }
#endif

  // Build a throwaway swap chain to resolve IDXGISwapChain::Present. This runs on
  // the bootstrap thread (or main thread under V3MF), never under the loader lock.
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"IronroadProbeWindow";
  RegisterClassExW(&wc);
  HWND probe = CreateWindowExW(0, L"IronroadProbeWindow", L"", WS_POPUP, 0, 0, 8, 8, nullptr,
                               nullptr, wc.hInstance, nullptr);
  if (!probe) {
    if (error) *error = "probe window creation failed";
    return false;
  }

  DXGI_SWAP_CHAIN_DESC desc{};
  desc.BufferCount = 1;
  desc.BufferDesc.Width = 8;
  desc.BufferDesc.Height = 8;
  desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  desc.OutputWindow = probe;
  desc.SampleDesc.Count = 1;
  desc.Windowed = TRUE;
  desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

  IDXGISwapChain* probeSwap = nullptr;
  ID3D11Device* probeDevice = nullptr;
  ID3D11DeviceContext* probeContext = nullptr;
  D3D_FEATURE_LEVEL level{};
  auto d3d11Create = ResolveD3D11CreateDeviceAndSwapChain();
  HRESULT hr = d3d11Create
                   ? d3d11Create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                 D3D11_SDK_VERSION, &desc, &probeSwap, &probeDevice, &level, &probeContext)
                   : E_FAIL;
  if (FAILED(hr) || !probeSwap) {
    DestroyWindow(probe);
    UnregisterClassW(L"IronroadProbeWindow", wc.hInstance);
    if (error) *error = "probe D3D11 device creation failed";
    return false;
  }

  void** vt = *(void***)probeSwap;
  void* presentAddr = vt[8];
  void* resizeAddr = vt[13];
  IDXGISwapChain1* probeSwap1 = nullptr;
  void* present1Addr = nullptr;
  if (SUCCEEDED(probeSwap->QueryInterface(__uuidof(IDXGISwapChain1),
                                          reinterpret_cast<void**>(&probeSwap1))) && probeSwap1) {
    present1Addr = (*(void***)probeSwap1)[22];
    probeSwap1->Release();
  }
  std::string hookErr;
#ifdef FREIGHT_V3MF_PLUGIN
  const V3MF_API* hostApi = v3::v3mf_bridge::GetHostApi();
  const bool presentHostRaw = HasExclusiveHostRawHook(hostApi, presentAddr);
  const bool present1HostRaw = present1Addr && present1Addr != presentAddr &&
                               HasExclusiveHostRawHook(hostApi, present1Addr);
  const bool resizeHostRaw = HasExclusiveHostRawHook(hostApi, resizeAddr);
  if (presentHostRaw) {
    V3_WARN("host holds exclusive raw hook on DXGI Present (%p); skipping safe hook to avoid conflict",
            presentAddr);
  }
  if (present1HostRaw) {
    V3_WARN("host holds exclusive raw hook on DXGI Present1 (%p); skipping safe hook to avoid conflict",
            present1Addr);
  }
  if (resizeHostRaw) {
    V3_WARN("host holds exclusive raw hook on DXGI ResizeBuffers (%p); skipping safe hook to avoid conflict",
            resizeAddr);
  }
  const bool presentOk = !presentHostRaw &&
                         v3::hooks::InstallSafe("dxgi_present", presentAddr,
                                                &Overlay::PresentSafePre, &Overlay::PresentSafePost,
                                                nullptr, &hookErr);
  const bool present1Ok = !present1HostRaw && present1Addr && present1Addr != presentAddr &&
                          v3::hooks::InstallSafe("dxgi_present1", present1Addr,
                                                 &Overlay::Present1SafePre, &Overlay::Present1SafePost,
                                                 nullptr, &hookErr);
  const bool resizeOk = !resizeHostRaw &&
                        v3::hooks::InstallSafe("dxgi_resize_buffers", resizeAddr,
                                               &Overlay::ResizeBuffersSafePre, &Overlay::ResizeBuffersSafePost,
                                               nullptr, &hookErr);
  if (!presentOk && !present1Ok && (presentHostRaw || present1HostRaw) && hookErr.empty()) {
    hookErr = "host holds exclusive raw hook on DXGI Present";
  }
#else
  const bool presentOk = v3::hooks::Install("dxgi_present", presentAddr,
                                            reinterpret_cast<void*>(&Overlay::PresentThunk),
                                            g_origPresentSlot.RawSlotAddress(), v3::hooks::Kind::Safe, &hookErr);
  const bool present1Ok = present1Addr && present1Addr != presentAddr &&
                          v3::hooks::Install("dxgi_present1", present1Addr,
                                             reinterpret_cast<void*>(&Overlay::Present1Thunk),
                                             g_origPresent1Slot.RawSlotAddress(), v3::hooks::Kind::Safe, &hookErr);
  const bool resizeOk = v3::hooks::Install("dxgi_resize_buffers", resizeAddr,
                                           reinterpret_cast<void*>(&Overlay::ResizeBuffersThunk),
                                           g_origResizeBuffersSlot.RawSlotAddress(), v3::hooks::Kind::Safe, &hookErr);
#endif
  probeSwap->Release();
  probeContext->Release();
  probeDevice->Release();
  DestroyWindow(probe);
  UnregisterClassW(L"IronroadProbeWindow", wc.hInstance);

  if (presentOk) m_dxgiPresentTarget = presentAddr;
  if (present1Ok) m_dxgiPresent1Target = present1Addr;
  if (resizeOk) m_dxgiResizeTarget = resizeAddr;
  m_presentHooked = presentOk || present1Ok;
  if (!m_presentHooked) {
    if (resizeOk) {
      std::string rbErr;
      (void)v3::hooks::Disable(resizeAddr, &rbErr);
      m_dxgiResizeTarget = nullptr;
    }
    if (error) *error = hookErr.empty() ? "Present hook installation failed" : hookErr;
    return false;
  }
  m_localDxgiHooksInstalled.store(true, std::memory_order_release);
  V3_INFO("local DXGI hooks installed (present=%p present1=%p resize=%p resize_ok=%d)",
          presentAddr, present1Addr, resizeAddr, int(resizeOk));
  return true;
}

void Overlay::RollbackMainPhase() noexcept {
  try {
    m_installCompleted.store(false, std::memory_order_release);
    v3::v3mf_bridge::SetSessionResetCallback(nullptr);
    v3::v3mf_bridge::SetServiceRemovedCallback(nullptr);
    v3::v3mf_bridge::SetProcessExitCallback(nullptr);
    v3::v3mf_bridge::SetConfigReloadCallback(nullptr);
    v3::v3mf_bridge::SetDiagCommandFormatter(nullptr);
    v3::v3mf_bridge::SetPluginsLoadedCallback(nullptr);
    m_panelAdapter.OnProcessExit();

    const V3MF_API* api = v3::v3mf_bridge::GetHostApi();
    if (m_configEventsSubscribed && api && V3MF_HAS(api, off_event)) {
      (void)api->off_event(V3MF_EVENT_CONFIG_CHANGED, &Overlay::OnConfigChangedEvent, this);
      (void)api->off_event(V3MF_EVENT_PLUGINS_LOADED, &Overlay::OnPluginsLoadedConfigEvent, this);
    }
    m_configEventsSubscribed = false;
    (void)m_configBridge.OnServiceRemoved(V3MF_CONFIG_SERVICE);

    if (m_gfxAdapter) {
      m_gfxAdapter->Deactivate();
    }
    if (m_mapOverlayAdapter) {
      m_mapOverlayAdapter->Deactivate();
    }

    if (Game::Instance().Ready() && Game::Instance().Base()) {
      uint8_t* base = Game::Instance().Base();
      std::string ignored;
      if (m_diagArrowHooksInstalled.exchange(false, std::memory_order_acq_rel)) {
        (void)v3::hooks::Disable(base + kRvaBucketAppend, &ignored);
        (void)v3::hooks::Disable(base + kRvaSetPath, &ignored);
      }
      if (m_nativeHooks) {
        m_arrowHotPathHooks.Uninstall(MakeRawHookInstallerOps());
        m_nativeHooks = false;
      }
      if (m_economyHooksInstalled.exchange(false, std::memory_order_acq_rel)) {
        (void)v3::hooks::Disable(base + kRvaStateRebuildOrders, &ignored);
        (void)v3::hooks::Disable(base + kRvaStateUpdateAccessAndImpact, &ignored);
      }
      if (m_accessScopeHookInstalled.exchange(false, std::memory_order_acq_rel)) {
        (void)v3::hooks::Disable(base + kRvaAccessScopeEnd, &ignored);
      }
      if (m_retireHookInstalled.exchange(false, std::memory_order_acq_rel)) {
        (void)v3::hooks::Disable(base + kRvaDestroyNativeWorld, &ignored);
      }
      m_nativeCaptureHooked.store(false, std::memory_order_release);
    }

    if (m_localDxgiHooksInstalled.exchange(false, std::memory_order_acq_rel)) {
      std::string ignored;
      if (m_dxgiResizeTarget) (void)v3::hooks::Disable(m_dxgiResizeTarget, &ignored);
      if (m_dxgiPresent1Target) (void)v3::hooks::Disable(m_dxgiPresent1Target, &ignored);
      if (m_dxgiPresentTarget) (void)v3::hooks::Disable(m_dxgiPresentTarget, &ignored);
      m_dxgiResizeTarget = nullptr;
      m_dxgiPresent1Target = nullptr;
      m_dxgiPresentTarget = nullptr;
    }
    m_presentHooked = false;
    m_useSharedGfxHost.store(false, std::memory_order_release);
    m_economyWrites.Clear();
    m_economyClock.Reset();
    ResetCaptureSidecarState();
    PublishNativeLogisticsSort(nullptr);
    v3::v3mf_bridge::ClearShadowValuation();
  } catch (...) {
  }
}

void Overlay::OnHostSessionReset(uint64_t sessionGen, uint32_t reason) noexcept {
  // Never join worker threads here; only advance epoch and invalidate owned state.
  try {
    if (sessionGen != 0) {
      uint64_t prevGen = m_lastHandledHostSessionGen.load(std::memory_order_acquire);
      while (sessionGen > prevGen) {
        if (m_lastHandledHostSessionGen.compare_exchange_weak(
                prevGen, sessionGen, std::memory_order_acq_rel)) {
          break;
        }
      }
      if (sessionGen <= prevGen) {
        V3_INFO("host session reset deduplicated: gen=%llu prev=%llu reason=0x%x",
                (unsigned long long)sessionGen, (unsigned long long)prevGen, unsigned(reason));
        return;
      }
    }
    if (reason == 'I' || reason == 'l') {
      m_lastDestroyRetiredWorldEpoch.store(0, std::memory_order_release);
      m_panelAdapter.OnSessionReset(sessionGen);
      RequestNativeSnapshot(false);
      V3_INFO("host session lifecycle event acknowledged without invalidating active world: gen=%llu reason=0x%x",
              (unsigned long long)sessionGen, unsigned(reason));
      return;
    }
    const uint64_t destroyEpoch =
        m_lastDestroyRetiredWorldEpoch.exchange(0, std::memory_order_acq_rel);
    const uint64_t currentWorld = m_economyWorld.load(std::memory_order_acquire);
    if (destroyEpoch != 0 && currentWorld >= destroyEpoch) {
      m_panelAdapter.OnSessionReset(sessionGen);
      V3_INFO("host session reset skipped (already retired by DestroyNativeWorld): gen=%llu reason=0x%x destroy_epoch=%llu current_world=%llu",
              (unsigned long long)sessionGen, unsigned(reason),
              (unsigned long long)destroyEpoch, (unsigned long long)currentWorld);
      return;
    }
    const uint64_t nextWorld = m_economyWorld.fetch_add(1, std::memory_order_acq_rel) + 1;
    m_snapshotMailbox.Retire();
    m_economyClock.Reset();
    m_economyWrites.Clear();
    ResetCaptureSidecarState();
    PublishNativeLogisticsSort(nullptr);
    m_freightKey.store(0, std::memory_order_release);
    m_nativePoolWorld.store(0, std::memory_order_release);
    m_nativeRecoveryStatusDirty.store(true, std::memory_order_release);
    if (m_mapOverlayAdapter) {
      m_mapOverlayAdapter->OnSessionReset(sessionGen, nextWorld);
    }
    m_panelAdapter.OnSessionReset(sessionGen);
    V3_INFO("host session reset event: gen=%llu reason=0x%x next_world=%llu",
            (unsigned long long)sessionGen, unsigned(reason), (unsigned long long)nextWorld);
  } catch (...) {
  }
}

void Overlay::OnHostServiceRemoved(const char* serviceName) noexcept {
  if (!serviceName || !serviceName[0]) return;
  try {
    (void)m_configBridge.OnServiceRemoved(serviceName);
    (void)m_panelAdapter.OnServiceRemoved(serviceName);
    if (m_gfxAdapter) {
      m_gfxAdapter->OnServiceRemoved(serviceName);
      if (m_gfxAdapter->BackendKind() == v3::gfx::GfxBackendKind::LocalDxgi) {
        m_useSharedGfxHost.store(false, std::memory_order_release);
      }
    }
    if (m_mapOverlayAdapter) {
      m_mapOverlayAdapter->OnServiceRemoved(serviceName);
    }
    V3_WARN("host service removed: %s", serviceName);
  } catch (...) {
  }
}

void Overlay::OnProcessExit(int32_t exitCode) noexcept {
  // Strict non-blocking shutdown under RtlExitUserProcess:
  // NEVER call join(), Deactivate(), ShutdownImGuiState(), SetWindowLongPtrW,
  // D3D11 Release(), destroy(), off_frame(), or unhook().
  try {
    m_nativeCaptureHooked.store(false, std::memory_order_release);
    m_economyHooksInstalled.store(false, std::memory_order_release);
    m_visible.store(false, std::memory_order_release);
    m_panelAdapter.OnProcessExit();
    {
      std::lock_guard<std::mutex> lock(m_sidecarQueueMutex);
      m_sidecarStopping = true;
      m_sidecarQueue.clear();
    }
    m_sidecarQueueCv.notify_all();
    (void)m_configBridge.OnServiceRemoved(V3MF_CONFIG_SERVICE);
    V3_INFO("process exit notification received (code=%d); non-blocking stop signaled", int(exitCode));
    LogFlush(true);
  } catch (...) {
  }
}

bool Overlay::Install(std::string* error) {
  Game& game = Game::Instance();
  const V3MF_API* hostApi = v3::v3mf_bridge::GetHostApi();

  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     (LPCWSTR)&Overlay::WndProcThunk, &self);
  m_dataDir = DirectoryOf(ModulePath(self));
  if (m_dataDir.empty()) m_dataDir = DirectoryOf(ModulePath(nullptr));
  m_dataDir += L"\\ironroad";
  if (!RuntimeDataDirectory().empty()) m_dataDir = RuntimeDataDirectory();
  m_settingsPath = m_dataDir + L"\\freight.ini";
  if (!RuntimeRootDirectory().empty()) {
    m_settingsPath = RuntimeRootDirectory() + L"\\freight.ini";
  } else if (!RuntimeDataDirectory().empty()) {
    const auto root = DirectoryOf(RuntimeDataDirectory());
    if (!root.empty()) m_settingsPath = root + L"\\freight.ini";
  }
  {
    const auto settingsDir = DirectoryOf(m_settingsPath);
    const std::filesystem::path p(settingsDir);
    if (v3::v3mf_bridge::IsHostPluginMode()) {
      // Plugin mode stores checkpoints directly under <pluginDir>/state/<world_key>/.
      if (!p.empty()) m_shadowStore = std::make_unique<ShadowStateStore>(p, 16, false);
    } else {
      // Standalone ShadowStateStore appends "freight/state/<world_key>". Strip trailing
      // "freight" component so checkpoints land at <freightDir>/state/<world_key>/.
      std::wstring leaf = p.filename().wstring();
      for (wchar_t& c : leaf) if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
      const std::filesystem::path baseDir = (leaf == L"freight") ? p.parent_path() : p;
      if (!baseDir.empty()) m_shadowStore = std::make_unique<ShadowStateStore>(baseDir, 16, true);
    }
  }
  LoadSettings();
  InstallConfigBridge(hostApi);
  m_economyWrites.Configure(m_settings);
  {
    V3mfPanelCallbacks panelCb{};
    panelCb.onRefreshRequested = [this]() {
      RequestNativeSnapshot(false);
      RefreshPanelSummarySnapshotFromCurrentState();
    };
    panelCb.onFlushLogRequested = [this]() { WriteDiagnosticsSummaryToLog(); };
    m_panelAdapter.SetCallbacks(std::move(panelCb));
  }
  v3::v3mf_bridge::SetSessionResetCallback(&Overlay::HostSessionResetDispatch);
  v3::v3mf_bridge::SetServiceRemovedCallback(&Overlay::HostServiceRemovedDispatch);
  v3::v3mf_bridge::SetProcessExitCallback(&Overlay::HostProcessExitDispatch);
  v3::v3mf_bridge::SetConfigReloadCallback(&Overlay::HostConfigReloadDispatch);
  v3::v3mf_bridge::SetDiagCommandFormatter(&Overlay::HostDiagCommandDispatch);
  v3::v3mf_bridge::SetPluginsLoadedCallback(&Overlay::HostPluginsLoadedDispatch);

  wchar_t clearBuf[8]{};
  m_clearTest = GetEnvironmentVariableW(L"IRONROAD_CLEAR_TEST", clearBuf, 8) > 0;
  m_emptyUi = GetEnvironmentVariableW(L"IRONROAD_EMPTY_UI", nullptr, 0) > 0;
  m_noRender = GetEnvironmentVariableW(L"IRONROAD_NO_RENDER", nullptr, 0) > 0;
  m_readbackWanted = GetEnvironmentVariableW(L"IRONROAD_READBACK", nullptr, 0) > 0;
  const bool initialVisible =
      (GetEnvironmentVariableW(L"IRONROAD_DEBUG_UI", nullptr, 0) > 0) || m_readbackWanted;
  m_visible.store(initialVisible, std::memory_order_release);

  wchar_t timing[2]{};
  LARGE_INTEGER frequency{};
  m_frameTiming=GetEnvironmentVariableW(L"IRONROAD_FRAME_TIMING",timing,2)==1 && timing[0]==L'1' &&
      QueryPerformanceFrequency(&frequency) && frequency.QuadPart>0;
  if(m_frameTiming){
    m_frameTimingFrequency=uint64_t(frequency.QuadPart);
    V3_INFO("FRAME PERF enabled frequency=%llu batch=64 metric=Present-entry-interval",
        (unsigned long long)m_frameTimingFrequency);
  }
  auto geography = std::make_shared<RouteGeography>();
  { std::string why; if (!geography->splines.Load(m_dataDir, &why)) V3_WARN("authored routing unavailable: %s", why.c_str()); }

  if (LoadRouteData(m_dataDir, &geography->states, &geography->heights, &geography->provinces, &m_stateError)) {
    m_stateDataLoaded = true;
    m_originState = std::min<int>(m_originState, (int)geography->states.size() - 1);
    m_destState = std::min<int>(std::max(1, m_destState), (int)geography->states.size() - 1);
  } else {
    V3_ERR("route data unavailable: %s", m_stateError.c_str());
  }
  m_geography = std::move(geography);
  if (m_stateDataLoaded) {
    try { m_preview = std::make_unique<PreviewWorker>(m_geography); }
    catch (const std::exception& e) { m_stateError = e.what(); m_stateDataLoaded = false; }
  }
  if (m_stateDataLoaded) {
    // The session owns the freight worker and caches. It has no live snapshot
    // source until a verified economy access window exists; until then the UI
    // must keep showing unavailable values instead of invented numbers.
    try { m_logisticsSession = std::make_unique<LogisticsSession>(m_geography, FreightPolicy{}); }
    catch (const std::exception& e) { V3_WARN("freight session unavailable: %s", e.what()); }
    if (m_logisticsSession && m_settings.testSnapshot) {
      // Restored debug setting: re-create the same synthetic input, still
      // labelled as a test value everywhere it is shown.
      std::string reason;
      auto testInput = BuildSyntheticSnapshot(*m_geography);
      testInput.world = m_economyWorld.load();
      testInput.revision = ++m_economyRevision;
      auto snapshot = std::make_shared<const EconomySnapshot>(std::move(testInput));
      if (!m_logisticsSession->SetSnapshot(snapshot, &reason, true))
        V3_WARN("synthetic snapshot rejected: %s", reason.c_str());
      else
        V3_INFO("synthetic freight test snapshot restored (%zu orders)", snapshot->orders.size());
    }
  }
  std::string hookErr;
  if (!v3::hooks::Initialize(&hookErr)) {
    if (error) *error = hookErr.empty() ? "Hook backend initialization failed" : hookErr;
    return false;
  }

  if (game.Ready()) {
    uint8_t* base = game.Base();
    if(m_settings.nativeVariables){
      std::string why;
      if(!InstallNativeLogisticsSort(base,&why))V3_WARN("native logistics sorting unavailable: %s",why.c_str());
    }
    if (m_settings.nativeVariables && m_stateDataLoaded) {
      if (game.HasAccessScopeEndConflict()) {
        V3_WARN("AccessScopeEnd (0x%x) occupied by exclusive hook; degrading native capture/economy writes",
                unsigned(kRvaAccessScopeEnd));
      } else {
        void* end=base+kRvaAccessScopeEnd;
        void* retire=base+kRvaDestroyNativeWorld;
#ifdef FREIGHT_V3MF_PLUGIN
        const bool retireOk = v3::hooks::InstallSafe("destroy_native_world", retire,
                                                     &Overlay::DestroyNativeWorldSafePre,
                                                     nullptr, nullptr, &hookErr);
#else
        const bool retireOk = v3::hooks::Install("destroy_native_world", retire,
                                                 reinterpret_cast<void*>(&Overlay::DestroyNativeWorldThunk),
                                                 g_origDestroyNativeWorldSlot.RawSlotAddress(),
                                                 v3::hooks::Kind::Safe, &hookErr);
#endif
        const bool endOk = retireOk && v3::hooks::Install("access_scope_end", end,
                                                          reinterpret_cast<void*>(&Overlay::AccessScopeEndThunk),
                                                          g_origAccessScopeEndSlot.RawSlotAddress(),
                                                          v3::hooks::Kind::Raw, &hookErr);
        if (retireOk && endOk) {
          m_retireHookInstalled.store(true, std::memory_order_release);
          m_accessScopeHookInstalled.store(true, std::memory_order_release);
          if (m_settings.economyBeta > 0 || m_settings.economySettle) EnsureEconomyWriteHooks();
          m_nativeCaptureHooked.store(true);
          RequestNativeSnapshot();
          V3_INFO("native world retirement and completed command snapshot hooks installed");
        } else {
          if (retireOk) {
            std::string rbErr;
            (void)v3::hooks::Disable(retire, &rbErr);
          }
          V3_WARN("native world retirement/capture hook failed (%s); economy unavailable", hookErr.c_str());
        }
      }
    }
    if (m_settings.probeAccess && !kNativeDiagnosticsVerified)
      V3_WARN("native diagnostics disabled: this build's optional hooks are not verified");
    if (m_settings.probeAccess && kNativeDiagnosticsVerified) {
      void* tick=base+kRvaPartialDailyTick;
      if (v3::hooks::Install("partial_daily_tick", tick, reinterpret_cast<void*>(&PartialDailyTickThunk),
                             reinterpret_cast<void**>(&g_origPartialDailyTick), v3::hooks::Kind::Raw, &hookErr))
        V3_INFO("native access tick probe installed (16 observations only)");
      else V3_WARN("native access tick probe hook failed: %s", hookErr.c_str());
      constexpr uint8_t straitSignature[] = {0x40,0x53,0x55,0x57,0x41,0x56,0x48,0x83};
      void* permission=base+0x00BE7C10;
      if(std::memcmp(permission,straitSignature,sizeof(straitSignature))!=0)
        V3_WARN("native strait probe refused: signature mismatch");
      else if(v3::hooks::Install("strait_permission", permission, reinterpret_cast<void*>(&StraitPermissionProbe),
                                 reinterpret_cast<void**>(&g_origStraitPermission), v3::hooks::Kind::Raw, &hookErr))
        V3_INFO("native strait probe installed (32 observations only)");
      else V3_WARN("native strait probe hook failed: %s", hookErr.c_str());
      constexpr uint8_t classificationSignature[]={0x48,0x89,0x4c,0x24,0x08,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56};
      void* classification=base+0x0141FDA0;
      if(std::memcmp(classification,classificationSignature,sizeof(classificationSignature))!=0)
        V3_WARN("native strait classification probe refused: signature mismatch");
      else if(g_origStraitPermission &&
              v3::hooks::Install("strait_classification", classification, reinterpret_cast<void*>(&StraitClassificationProbe),
                                 reinterpret_cast<void**>(&g_origStraitClassification), v3::hooks::Kind::Raw, &hookErr))
        V3_INFO("native strait classification probe installed (owned outputs, diagnostic only)");
      else V3_WARN("native strait classification probe hook failed: %s", hookErr.c_str());
      constexpr uint8_t buildSignature[]={0x48,0x89,0x4c,0x24,0x08,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55};
      constexpr uint8_t constructorSignature[]={0x4c,0x89,0x44,0x24,0x18,0x48,0x89,0x54,0x24,0x10,0x53,0x41,0x54};
      void* build=base+0x0140D830;void* constructor=base+0x0140FAA0;
      if(std::memcmp(build,buildSignature,sizeof(buildSignature))!=0 ||
         std::memcmp(constructor,constructorSignature,sizeof(constructorSignature))!=0)
        V3_WARN("native domestic lane probe refused: signature mismatch");
      else if(g_origStraitClassification &&
              v3::hooks::Install("shipping_constructor", constructor, reinterpret_cast<void*>(&ShippingConstructorProbe),
                                 reinterpret_cast<void**>(&g_origShippingConstructor), v3::hooks::Kind::Raw, &hookErr) &&
              v3::hooks::Install("domestic_lane_build", build, reinterpret_cast<void*>(&DomesticLaneBuildProbe),
                                 reinterpret_cast<void**>(&g_origDomesticLaneBuild), v3::hooks::Kind::Raw, &hookErr))
        V3_INFO("native domestic lane probe installed (natural builds, diagnostic only)");
      else V3_WARN("native domestic lane probe hook failed: %s", hookErr.c_str());
      constexpr uint8_t tradeSignature[]={0x48,0x8b,0xc4,0x48,0x89,0x58,0x10,0x4c,0x89,0x48,0x20,0x4c,0x89,0x40,0x18};
      void* tradeSearch=base+0x0141F1D0;
      if(std::memcmp(tradeSearch,tradeSignature,sizeof(tradeSignature))!=0)
        V3_WARN("native trade search probe refused: signature mismatch");
      else if(g_origStraitClassification &&
              v3::hooks::Install("native_trade_search", tradeSearch, reinterpret_cast<void*>(&NativeTradeSearchProbe),
                                 reinterpret_cast<void**>(&g_origNativeTradeSearch), v3::hooks::Kind::Raw, &hookErr))
        V3_INFO("native trade search probe installed (seven slots, 4352 owned results, scoped budgets, diagnostic only)");
      else V3_WARN("native trade search probe hook failed: %s", hookErr.c_str());
      constexpr uint8_t portSignature[]={0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x48,0x89,0x7c,0x24,0x18};
      void* portSearch=base+0x014500F0;
      if(std::memcmp(portSearch,portSignature,sizeof(portSignature))!=0)
        V3_WARN("native port selection probe refused: signature mismatch");
      else if(g_origNativeTradeSearch && g_origDomesticLaneBuild &&
              v3::hooks::Install("native_port_search", portSearch, reinterpret_cast<void*>(&NativePortSearchProbe),
                                 reinterpret_cast<void**>(&g_origNativePortSearch), v3::hooks::Kind::Raw, &hookErr))
        V3_INFO("native port selection probe installed (nine slots, full states, natural calls, diagnostic only)");
      else V3_WARN("native port selection probe hook failed: %s", hookErr.c_str());
      constexpr uint8_t pathSignature[]={0x48,0x8b,0xc4,0x48,0x89,0x50,0x10,0x55,0x53,0x56,0x57,0x41,0x54};
      void* path=base+0x014043D0;
      if(std::memcmp(path,pathSignature,sizeof(pathSignature))!=0)
        V3_WARN("native path probe refused: signature mismatch");
      else if(v3::hooks::Install("native_path_search", path, reinterpret_cast<void*>(&NativePathSearchProbe),
                                 reinterpret_cast<void**>(&g_origNativePathSearch), v3::hooks::Kind::Raw, &hookErr))
        V3_INFO("native path probe installed (natural searches, 64 owned results, diagnostic only)");
      else V3_WARN("native path probe hook failed: %s", hookErr.c_str());
    }
    if (m_settings.probePanelMarket && kNativeDiagnosticsVerified) {
      constexpr uint8_t expected[] = {0x40,0x53,0x48,0x83,0xEC,0x30,0x48,0x83,0xC1,0x70};
      void* getter = base + 0x0225AC90;
      if (std::memcmp(getter, expected, sizeof(expected)) != 0) {
        V3_WARN("panel market probe refused: getter signature mismatch");
      } else if (v3::hooks::Install("panel_market", getter, reinterpret_cast<void*>(&PanelMarketThunk),
                                    reinterpret_cast<void**>(&g_origPanelMarket), v3::hooks::Kind::Raw, &hookErr)) {
        V3_INFO("panel market getter probe installed (observation only)");
      } else {
        V3_WARN("panel market getter probe hook failed: %s", hookErr.c_str());
      }
    }
    if (m_settings.probeRegister && kNativeDiagnosticsVerified) {
      void* reg = base + kRvaScriptRegister;
      if (v3::hooks::Install("script_register", reg, reinterpret_cast<void*>(&ScriptRegisterThunk),
                             reinterpret_cast<void**>(&g_origScriptRegister), v3::hooks::Kind::Raw, &hookErr)) {
        V3_INFO("script register probe installed at %p", reg);
      } else {
        V3_WARN("script register probe hook failed: %s", hookErr.c_str());
      }
    }

    // Wire ResilientMapOverlayAdapter. Keep preferV3mfMapOverlayService=false (locked):
    // verified against V3MF PR #39 (c4b329e) that host_core.c never registers a live
    // Victoria 3 1.15.3 CArrowObject backend (g_mo.has_backend == 0, synthetic tokens only).
    // Live gameplay therefore stays on LocalMapOverlayAdapter's 8,192-slot engine pool.
    v3::map_overlay::MapOverlayFactoryOptions mapOpts{};
    mapOpts.preferV3mfMapOverlayService = false;
    mapOpts.hasGfxCapability = v3::v3mf_bridge::IsHostPluginMode();
    mapOpts.hostGfxCouplesMapOverlayLost =
        v3::v3mf_bridge::IsHostPluginMode() && (m_settings.v3mfGfxHost != "off") &&
        IsValidGfxServiceTable(hostApi, nullptr);
    mapOpts.v3mfMapOverlayService =
        (hostApi && V3MF_HAS(hostApi, get_service))
            ? hostApi->get_service(v3::map_overlay::kV3mfMapOverlayServiceName)
            : nullptr;
    mapOpts.localConfig.initialWorldEpoch = m_economyWorld.load();
    mapOpts.localConfig.initialSessionGen = v3::v3mf_bridge::QueryHostSessionGen();
    auto& ops = mapOpts.localConfig.ops;
    ops.moduleBase = reinterpret_cast<uint64_t>(base);
    ops.gameAllocator = game.GameAllocator();
    ops.memoryReader = [](uint64_t address, void* out, size_t bytes) {
      SIZE_T copied = 0;
      return address && bytes <= UINT64_MAX - address &&
             ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                               out, bytes, &copied) &&
             copied == bytes;
    };
    ops.clockSeconds = []() {
      static const LARGE_INTEGER freq = []() {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
      }();
      LARGE_INTEGER now{};
      QueryPerformanceCounter(&now);
      return freq.QuadPart > 0 ? double(now.QuadPart) / double(freq.QuadPart) : 0.0;
    };
    ops.resolveArrowType = [](const char* style, std::string* errOut) {
      return Game::Instance().ResolveArrowType(style, errOut);
    };
    ops.forgetArrowTypes = []() { Game::Instance().ForgetArrowTypes(); };
    ops.createSupplyArrow = [](void* arrowType) {
      void* arrow = Game::Instance().CreateSupplyArrow(arrowType);
      if (arrow) {
        float* matrix = reinterpret_cast<float*>(static_cast<uint8_t*>(arrow) + kOffMatrix);
        std::memset(matrix, 0, 0x40);
        matrix[0] = matrix[5] = matrix[10] = matrix[15] = 1.0f;
        *(static_cast<uint8_t*>(arrow) + kOffFlags) |= 6u;
      }
      return arrow;
    };
    ops.allocateGameMemory = [](size_t bytes, size_t alignment) {
      return Game::Instance().AllocateGameMemory(bytes, alignment);
    };
    ops.setPath = [this](void* arrow, ArrowPath* path) {
      m_inSetPath = true;
      const bool ok = Game::Instance().SetPath(arrow, path);
      m_inSetPath = false;
      return ok;
    };
    ops.ensureConstants = [this](void* arrow) {
      Game::Instance().EnsureConstants(arrow);
      ++m_uploadedRoutes;
    };
    ops.readArrowBuffers = [](void* arrow, void** outVertex, void** outConstant) {
      if (!arrow) return;
      if (outVertex) *outVertex = *reinterpret_cast<void**>(static_cast<uint8_t*>(arrow) + kOffVertexBuffer);
      if (outConstant) *outConstant = *reinterpret_cast<void**>(static_cast<uint8_t*>(arrow) + kOffConstantBuffer);
    };
    ops.setArrowVisibleFlag = [](void* arrow, bool active) {
      if (!arrow) return;
      auto* flags = static_cast<uint8_t*>(arrow) + kOffFlags;
      if (active) *flags |= 1u;
      else *flags &= static_cast<uint8_t>(~1u);
    };
    ops.submitArrow = [this](void* arrow, void* rawPassContext) {
      m_submittingOwn = true;
      Game::Instance().Submit(arrow, rawPassContext);
      m_submittingOwn = false;
    };
    ops.isRecoveryCurrent = [this](uint64_t worldEpoch, uint64_t /*sessionGen*/) {
      if (!m_logisticsSession) return false;
      const uint64_t world = m_economyWorld.load();
      if (world != worldEpoch) return false;
      const auto status = m_logisticsSession->Status();
      const auto frame = m_logisticsSession->Frame();
      return frame && !status.synthetic && status.world == world && frame->world == world &&
             m_logisticsSession->FrameIsCurrent(frame, status.applied);
    };
    ops.onBackendFallback = [](const char* reason) {
      V3_WARN("map overlay adapter fell back to local-ribbon-pool: %s", reason ? reason : "unknown");
    };

    m_mapOverlayAdapter = std::make_unique<v3::map_overlay::ResilientMapOverlayAdapter>(std::move(mapOpts));
    std::string mapErr;
    if (!m_mapOverlayAdapter->Activate(&mapErr)) {
      V3_ERR("map overlay adapter activation failed: %s", mapErr.c_str());
    } else {
      V3_INFO("map overlay adapter active: backend=%s", m_mapOverlayAdapter->BackendName());
    }

    // Hot-path RenderPass uses hook_raw + static persistent RenderPassHookSlot().
    // SetPath and BucketAppend are installed ONLY on demand (piggyback or IRONROAD_CAPTURE_ARROWS).
    v3::map_overlay::ArrowHotPathHookTargets arrowTargets{};
    arrowTargets.renderPassTarget = base + kRvaRenderPass;
    arrowTargets.renderPassDetour = reinterpret_cast<void*>(&Overlay::PassThunk);
    arrowTargets.setPathTarget = base + kRvaSetPath;
    arrowTargets.setPathDetour = reinterpret_cast<void*>(&Overlay::SetPathThunk);
    arrowTargets.bucketAppendTarget = base + kRvaBucketAppend;
    arrowTargets.bucketAppendDetour = reinterpret_cast<void*>(&Overlay::AppendThunk);
    v3::map_overlay::ArrowHotPathHookPolicy arrowPolicy{};
    arrowPolicy.piggyback = m_piggyback;
    arrowPolicy.envCaptureArrows = v3::map_overlay::IsArrowCaptureEnvEnabled();

    if (m_arrowHotPathHooks.Install(MakeRawHookInstallerOps(), arrowTargets, arrowPolicy, &hookErr)) {
      m_nativeHooks = true;
      V3_INFO("native arrow hooks installed (renderPass=%p hook_raw, diagHooks=%d)",
              base + kRvaRenderPass, int(m_arrowHotPathHooks.AreDiagnosticHooksInstalled()));
    } else {
      V3_ERR("native arrow hook installation failed: %s", hookErr.c_str());
    }

    if (m_settings.probeEconomy && kNativeDiagnosticsVerified) {
      void* target = base + 0x019791F0;
      if (v3::hooks::Install("economy_callback", target, reinterpret_cast<void*>(&EconomyCallbackThunk),
                             reinterpret_cast<void**>(&g_origEconomyCallback), v3::hooks::Kind::Raw, &hookErr)) {
        V3_INFO("economy production probe installed at %p", target);
        void* reader = base + 0x0195BA00;
        if (v3::hooks::Install("production_reader", reader, reinterpret_cast<void*>(&ProductionReaderThunk),
                               reinterpret_cast<void**>(&g_origProductionReader), v3::hooks::Kind::Raw, &hookErr)) {
          V3_INFO("economy reader probe installed at %p", reader);
        } else {
          V3_WARN("economy reader probe hook failed: %s", hookErr.c_str());
        }
        void* keyed = base + 0x0103F3C0;
        void* indexed = base + 0x0103F440;
        if (v3::hooks::Install("container_keyed", keyed, reinterpret_cast<void*>(&ContainerKeyedThunk),
                               reinterpret_cast<void**>(&g_origContainerKeyed), v3::hooks::Kind::Raw, &hookErr)) {
          V3_INFO("economy keyed container probe installed at %p", keyed);
        } else {
          V3_WARN("economy keyed container hook failed: %s", hookErr.c_str());
        }
        if (v3::hooks::Install("container_indexed", indexed, reinterpret_cast<void*>(&ContainerIndexedThunk),
                               reinterpret_cast<void**>(&g_origContainerIndexed), v3::hooks::Kind::Raw, &hookErr)) {
          V3_INFO("economy indexed container probe installed at %p", indexed);
        } else {
          V3_WARN("economy indexed container hook failed: %s", hookErr.c_str());
        }
      } else {
        V3_WARN("economy production probe hook failed: %s", hookErr.c_str());
      }
    }
  } else {
    V3_WARN("native profile not ready; arrow hooks disabled");
  }

  // Wire ResilientGfxHostAdapter. With V3MF PR #39 primary-swapchain filtering and
  // silent device-reset fixes shipped, plugin mode defaults to v3mf_gfx_host=auto
  // (preferring v3mf.gfx.v1 when valid so Present hooks coexist cleanly with PR #40
  // v3mf-overlay). Users on legacy hosts may set v3mf_gfx_host=off to force local-dxgi.
  v3::gfx::GfxHostFactoryOptions gfxOpts{};
  const void* hostGfxSvc = nullptr;
  const bool pluginMode = v3::v3mf_bridge::IsHostPluginMode();
  const bool hasValidHostGfx = pluginMode && IsValidGfxServiceTable(hostApi, &hostGfxSvc);
  const bool preferSharedGfx = pluginMode && (m_settings.v3mfGfxHost != "off") && hasValidHostGfx;
  if (pluginMode && m_settings.v3mfGfxHost == "on" && !hasValidHostGfx) {
    V3_WARN("v3mf_gfx_host=on requested but v3mf.gfx.v1 is unavailable; falling back to local-dxgi");
  }
  gfxOpts.preferV3mfGfxService = preferSharedGfx;
  gfxOpts.hasGfxCapability = pluginMode;
  if (hasValidHostGfx) {
    gfxOpts.v3mfGfxService = hostGfxSvc;
  }
  gfxOpts.localConfig.toggleHotkey = VK_INSERT;
  gfxOpts.localConfig.initialVisible = initialVisible;
  gfxOpts.localConfig.noRender = m_noRender;
  gfxOpts.localConfig.loadSystemLibrariesOnActivate = true;
  gfxOpts.localConfig.requireD3DCompiler = false;
  gfxOpts.localConfig.handleHotkeyInWndProc = true;

  v3::gfx::GfxHostCallbacks gfxCb{};
  gfxCb.onInitDevice = [this](const v3::gfx::GfxFrameContext& frame) {
    return InitImGuiForFrame(frame);
  };
  gfxCb.onReleaseRtv = [this]() { ReleaseBackbuffer(); };
  gfxCb.onShutdownImGui = [this]() { ShutdownImGuiState(); };
  gfxCb.onNewFrameAndRender = [this](const v3::gfx::GfxFrameContext& frame) {
    RenderOverlayFrame(frame);
  };
  gfxCb.onHiddenMaintenance = [this](const v3::gfx::GfxFrameContext& frame) {
    RunMaintenanceOverlayFrame(frame);
  };
  gfxCb.onHiddenTransition = [this]() { OnHiddenOverlayTransition(); };
  gfxCb.onPresentPost = [this](const v3::gfx::GfxFrameContext& frame) {
    OnPresentPostFrame(frame);
  };
  gfxCb.onForwardImGuiInput = [this](const v3::gfx::GfxWndProcEvent& ev) {
    return ForwardHostWndProc(ev);
  };
  gfxCb.isMainSwapChain = [this](const v3::gfx::GfxFrameContext& frame) {
    auto* swap = static_cast<IDXGISwapChain*>(frame.swapChain);
    return swap && ((m_imguiReady && swap == m_swap) || IsMainSwapchain(swap));
  };
  gfxCb.onDeviceLost = [this](void* swapChain, int32_t reasonHr) {
    HandleDeviceLost(static_cast<IDXGISwapChain*>(swapChain), static_cast<HRESULT>(reasonHr));
  };
  gfxCb.queryWantCaptureMouse = [this]() {
    return m_imguiReady && ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse;
  };
  gfxCb.queryWantCaptureKeyboard = [this]() {
    return m_imguiReady && ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput;
  };
  gfxCb.onVisibilityChanged = [this](bool vis) {
    m_visible.store(vis, std::memory_order_release);
    if (!vis) ClearRoute();
  };
  gfxCb.isDeviceRemoved = [](void* dev) {
    return dev == nullptr || FAILED(static_cast<ID3D11Device*>(dev)->GetDeviceRemovedReason());
  };
  gfxCb.onBackendFallback = [this](const char* reason) {
    m_useSharedGfxHost.store(false, std::memory_order_release);
    if (m_mapOverlayAdapter) m_mapOverlayAdapter->OnDeviceLost();
    const bool runtimeFallback = m_installCompleted.load(std::memory_order_acquire);
    V3_WARN("graphics host adapter fell back to local-dxgi: %s%s",
            reason ? reason : "unknown",
            runtimeFallback ? " (runtime service removal)" : "");
    if (!runtimeFallback || m_localDxgiHooksInstalled.load(std::memory_order_acquire)) {
      return;
    }
    const bool skipProbe = reason && (std::strstr(reason, "revoked") != nullptr ||
                                      std::strstr(reason, "removed") != nullptr ||
                                      std::strstr(reason, "conflict") != nullptr);
    if (skipProbe) {
      V3_WARN("skipping runtime local DXGI probe inside SERVICE_REMOVED/conflict fallback");
      return;
    }
    const V3MF_API* api = v3::v3mf_bridge::GetHostApi();
    if (m_dxgiPresentTarget != nullptr) {
      if (HasExclusiveHostRawHook(api, m_dxgiPresentTarget)) {
        V3_WARN("host holds exclusive raw hook on DXGI Present (%p); skipping local DXGI install",
                m_dxgiPresentTarget);
        return;
      }
    } else if (api && V3MF_HAS(api, query_hook)) {
      // Path A started without probing local DXGI targets; InstallLocalDxgiHooks will
      // check api->query_hook(presentAddr) immediately after probing before hooking.
      V3_INFO("runtime graphics fallback probing DXGI targets with host query_hook guard");
    }
    std::string fbErr;
    if (!InstallLocalDxgiHooks(&fbErr)) {
      V3_ERR("runtime fallback local DXGI hook install failed: %s", fbErr.c_str());
    }
  };

  m_gfxAdapter = std::make_unique<v3::gfx::ResilientGfxHostAdapter>(std::move(gfxOpts));
  std::string gfxErr;
  if (!m_gfxAdapter->Activate(std::move(gfxCb), &m_gfxPoolSync, &gfxErr)) {
    if (error) *error = gfxErr.empty() ? "graphics host adapter activation failed" : gfxErr;
    return false;
  }

  if (m_gfxAdapter->BackendKind() == v3::gfx::GfxBackendKind::V3mfSharedHost) {
    m_useSharedGfxHost.store(true, std::memory_order_release);
    m_presentHooked = true;
    V3_INFO("graphics host attached via %s (zero local DXGI/WndProc hooks)",
            m_gfxAdapter->BackendName());
  } else {
    m_useSharedGfxHost.store(false, std::memory_order_release);
    if (!InstallLocalDxgiHooks(error)) {
      return false;
    }
  }
  m_installCompleted.store(true, std::memory_order_release);
  return true;
}

void Overlay::LoadSettings() {
  std::string text;
  std::vector<uint8_t> bytes;
  // Canonical root first; fall back to the legacy map-data copy for a smooth
  // migration after the path fix.
  if (!ReadFileBytes(m_settingsPath, &bytes) &&
      !ReadFileBytes(m_dataDir + L"\\freight.ini", &bytes)) {
    bytes.clear();
  }
  if (!bytes.empty()) text.assign((const char*)bytes.data(), bytes.size());
  if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
  if (!text.empty() && m_settingsPath.empty()) V3_WARN("settings path unavailable");
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string k = TrimAscii(line.substr(0, eq)), v = TrimAscii(line.substr(eq + 1));
    if (k == "arrow_type") m_settings.arrowType = v;
    else if (k == "height_scale") m_settings.heightScale = (float)atof(v.c_str());
    else if (k == "height_offset") m_settings.heightOffset = (float)atof(v.c_str());
    else if (k == "coord_scale") m_settings.coordScale = (float)atof(v.c_str());
    else if (k == "native_enabled") m_settings.nativeEnabled = atoi(v.c_str()) != 0;
    else if (k == "route_mode") m_settings.routeMode = atoi(v.c_str());
    else if (k == "auto_test") m_settings.autoTest = atoi(v.c_str()) != 0;
    else if (k == "preview_consumption") m_settings.previewConsumption = (float)atof(v.c_str());
    else if (k == "test_snapshot") m_settings.testSnapshot = atoi(v.c_str()) != 0;
    else if (k == "probe_variables") m_settings.probeVariables = atoi(v.c_str()) != 0;
    else if (k == "probe_write") m_settings.probeWrite = atoi(v.c_str()) != 0;
    else if (k == "native_variables") m_settings.nativeVariables = atoi(v.c_str()) != 0;
    else if (k == "test_hide_variable") m_settings.testHideVariable = atoi(v.c_str()) != 0;
    else if (k == "probe_economy") m_settings.probeEconomy = atoi(v.c_str()) != 0;
    else if (k == "probe_access") m_settings.probeAccess = atoi(v.c_str()) != 0;
    else if (k == "test_world_change") m_settings.testWorldChange = atoi(v.c_str()) != 0;
    else if (k == "probe_market") m_settings.probeMarket = atoi(v.c_str()) != 0;
    else if (k == "market_override") m_settings.marketOverride = atoi(v.c_str());
    else if (k == "probe_register") m_settings.probeRegister = atoi(v.c_str()) != 0;
    else if (k == "probe_registry") m_settings.probeRegistry = atoi(v.c_str()) != 0;
    else if (k == "probe_panel_market") m_settings.probePanelMarket = atoi(v.c_str()) != 0;
    else if (k == "piggyback") m_piggyback = atoi(v.c_str()) != 0;
    else if (k == "v3mf_gfx_host") {
      bool valid = true;
      m_settings.v3mfGfxHost = NormalizeGfxHostMode(v, &valid);
      if (!valid) {
        V3_WARN("invalid v3mf_gfx_host='%s'; expected auto|on|off, defaulting to auto", v.c_str());
      }
    } else if (k == "v3mf_panel") {
      m_settings.v3mfPanel = atoi(v.c_str()) != 0;
    } else if (k.starts_with("economy_")) {
      bool invalid = false;
      m_settings.Read(k, v, &invalid);
      if (invalid) V3_WARN("invalid economy setting '%s'='%s'; using safe fallback/fail-closed value", k.c_str(), v.c_str());
    }
  }
  if (m_settings.routeMode < 0 || m_settings.routeMode > 2) m_settings.routeMode = 2;
  if (m_settings.arrowType == "supplyRouteArrowFlatMap") m_settings.arrowType = "ironroadBuildingOutput";
  if (m_settings.arrowType == "ironroadGreen") m_settings.arrowType = "ironroadBuildingOutput";
  if (m_settings.arrowType == "ironroadRed") m_settings.arrowType = "ironroadBuildingInput";
  if (m_settings.arrowType == "ironroadYellow") m_settings.arrowType = "ironroadBuildingYellow";
  const char* allowed[] = {"supplyRouteArrow", "supplyRouteArrowFlatMap", "ironroadBuildingOutput", "ironroadBuildingInput", "ironroadBuildingYellow", "ironroadGreen", "ironroadRed", "ironroadYellow", "ironroadBlue", "ironroadTrafficGreen", "ironroadTrafficLime", "ironroadTrafficYellow", "ironroadTrafficOrange", "ironroadTrafficRed"};
  if (std::none_of(std::begin(allowed), std::end(allowed), [&](const char* s) { return m_settings.arrowType == s; }))
    m_settings.arrowType = "ironroadBuildingOutput";
  if (!(m_settings.coordScale > 0.01f && m_settings.coordScale < 100.0f)) m_settings.coordScale = 1.0f;
  if (!(m_settings.heightScale >= 0.0f && m_settings.heightScale < 100.0f)) m_settings.heightScale = 0.0f;
  if (!(m_settings.previewConsumption > 0 && m_settings.previewConsumption <= 1.e9f)) m_settings.previewConsumption = 100;
  m_settings.v3mfGfxHost = NormalizeGfxHostMode(m_settings.v3mfGfxHost, nullptr);
  m_diagGfxHostMode.store(EncodeGfxHostMode(m_settings.v3mfGfxHost), std::memory_order_release);
  V3_INFO("settings: type='%s' coordScale=%.3f heightScale=%.4f heightOffset=%.2f mode=%d v3mf_gfx_host=%s v3mf_panel=%d",
          m_settings.arrowType.c_str(), m_settings.coordScale, m_settings.heightScale,
          m_settings.heightOffset, m_settings.routeMode,
          m_settings.v3mfGfxHost.c_str(), int(m_settings.v3mfPanel));
  V3_INFO("settings flags: native=%d world_change=%d probe_econ=%d test_snapshot=%d",
          int(m_settings.nativeVariables), int(m_settings.testWorldChange),
          int(m_settings.probeEconomy), int(m_settings.testSnapshot));
  V3_INFO("economy settings: beta=%.3f settle=%d k1=%.2f c_trans=%.3f impact_min=%.2f max_la_step=%.2f",
          m_settings.economyBeta, int(m_settings.economySettle), m_settings.economyK1,
          m_settings.economyTransportPerFreight, m_settings.economyImpactMin, m_settings.economyMaxLaStep);
}

void Overlay::SaveSettings() {
  std::ostringstream out;
  out << "building_flow_version=1\n"
      << "arrow_type=" << m_settings.arrowType << "\n"
      << "height_scale=" << m_settings.heightScale << "\n"
      << "height_offset=" << m_settings.heightOffset << "\n"
      << "coord_scale=" << m_settings.coordScale << "\n"
      << "native_enabled=" << (m_settings.nativeEnabled ? 1 : 0) << "\n"
      << "route_mode=" << m_settings.routeMode << "\n"
      << "auto_test=" << (m_settings.autoTest ? 1 : 0) << "\n"
      << "preview_consumption=" << m_settings.previewConsumption << "\n"
      << "test_snapshot=" << (m_settings.testSnapshot ? 1 : 0) << "\n"
      << "probe_variables=" << (m_settings.probeVariables ? 1 : 0) << "\n"
      << "probe_write=" << (m_settings.probeWrite ? 1 : 0) << "\n"
      << "native_variables=" << (m_settings.nativeVariables ? 1 : 0) << "\n"
      << "test_hide_variable=" << (m_settings.testHideVariable ? 1 : 0) << "\n"
      << "probe_economy=" << (m_settings.probeEconomy ? 1 : 0) << "\n"
      << "probe_access=" << (m_settings.probeAccess ? 1 : 0) << "\n"
      << "test_world_change=" << (m_settings.testWorldChange ? 1 : 0) << "\n"
      << "probe_market=" << (m_settings.probeMarket ? 1 : 0) << "\n"
      << "probe_registry=" << (m_settings.probeRegistry ? 1 : 0) << "\n"
      << "probe_panel_market=" << (m_settings.probePanelMarket ? 1 : 0) << "\n"
      << "market_override=" << m_settings.marketOverride << "\n"
      << "piggyback=" << (m_piggyback ? 1 : 0) << "\n"
      << "v3mf_gfx_host=" << m_settings.v3mfGfxHost << "\n"
      << "v3mf_panel=" << (m_settings.v3mfPanel ? 1 : 0) << "\n"
      << "economy_beta=" << m_settings.economyBeta << "\n"
      << "economy_settle=" << (m_settings.economySettle ? 1 : 0) << "\n"
      << "economy_k1=" << m_settings.economyK1 << "\n"
      << "economy_c_trans=" << m_settings.economyTransportPerFreight << "\n"
      << "economy_impact_min=" << m_settings.economyImpactMin << "\n"
      << "economy_max_la_step=" << m_settings.economyMaxLaStep << "\n";
  std::string text = out.str();
  const auto parent = DirectoryOf(m_settingsPath);
  if (!parent.empty()) {
    std::error_code ignored;
    std::filesystem::create_directories(parent, ignored);
  }
  const auto temporary = m_settingsPath + L".tmp-" + std::to_wstring(GetCurrentProcessId());
  HANDLE f = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
                         CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  DWORD wrote = 0;
  bool ok = f != INVALID_HANDLE_VALUE &&
      WriteFile(f, text.data(), (DWORD)text.size(), &wrote, nullptr) && wrote == text.size();
  if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
  if (ok) ok = MoveFileExW(temporary.c_str(), m_settingsPath.c_str(),
      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
  if (!ok) {
    DeleteFileW(temporary.c_str());
    V3_ERR("settings save failed: %ls", m_settingsPath.c_str());
    return;
  }
  V3_INFO("settings saved");
  ScheduleConfigPushToHost();
}

void Overlay::RequestRoute(int from, int to) {
  if (!m_preview || from < 0 || to < 0 ||
      from >= int(m_geography->states.size()) || to >= int(m_geography->states.size())) return;
  PreviewRequest request;
  request.from = m_geography->states[from].id;
  request.to = m_geography->states[to].id;
  request.mode = m_settings.routeMode; request.style = m_settings.arrowType;
  request.coordScale = m_settings.coordScale; request.heightScale = m_settings.heightScale;
  request.heightOffset = m_settings.heightOffset;
  request.previewConsumption = m_settings.previewConsumption;
  m_generation = m_preview->Request(std::move(request));
  m_wantsRoute = true;
  m_from = from; m_to = to;
}

void Overlay::ClearRoute() {
  if (m_preview) m_generation = m_preview->Cancel();
  m_wantsRoute = false;
  // Any freight ribbons that were requested into the shared pool stop being
  // submitted; their slots stay cached for a later identical view.
  m_freightKey.store(0);
  if (m_mapOverlayAdapter) m_mapOverlayAdapter->ClearView();
}

void Overlay::SetArrowType(const char* name) {
  if (!name || m_settings.arrowType == name) return;
  static const char* allowed[] = {"supplyRouteArrow", "supplyRouteArrowFlatMap", "ironroadBuildingOutput", "ironroadBuildingInput", "ironroadBuildingYellow", "ironroadGreen", "ironroadRed", "ironroadYellow", "ironroadBlue", "ironroadTrafficGreen", "ironroadTrafficLime", "ironroadTrafficYellow", "ironroadTrafficOrange", "ironroadTrafficRed"};
  if (std::none_of(std::begin(allowed), std::end(allowed), [&](const char* s) { return std::strcmp(s, name) == 0; })) return;
  V3_INFO("switch arrow type '%s' -> '%s'", m_settings.arrowType.c_str(), name);
  const bool wasActive = m_wantsRoute.load();
  ClearRoute();
  m_settings.arrowType = name;
  SaveSettings();
  if (wasActive) RequestRoute(m_from, m_to);
}

int Overlay::FindState(const char* key) const {
  for (int i = 0; i < (int)m_geography->states.size(); ++i)
    if (m_geography->states[i].key == key) return i;
  return -1;
}

void Overlay::ApplyPendingRoute() {
  if (!m_mapOverlayAdapter || NativeWorldRetired()) return;
  if (!m_visible.load() && m_logisticsSession &&
      IsNativeLogisticsOwner(m_logisticsSession->Status().owner)) {
    ApplyPendingFreight();
    return;
  }
  if (m_viewMode != 0) {
    ApplyPendingFreight();
    return;
  }
  if (!m_preview) return;
  const uint64_t generation = m_preview->Generation();
  if (generation != m_seenGeneration) {
    m_mapOverlayAdapter->ClearView();
    m_routeActive = false;
    m_seenGeneration = generation;
  }
  if (!m_visible.load() || !m_settings.nativeEnabled || m_viewMode != 0) {
    m_mapOverlayAdapter->ClearView();
    m_routeActive = false;
    return;
  }
  const auto reply = m_preview->Poll();
  if (reply && reply->generation == generation && generation == m_preview->Generation() &&
      reply->generation != m_builtGeneration) {
    const auto& result = reply->value;
    if (reply->error.empty() && !result.ribbons.empty() && !m_type) return;
    v3::map_overlay::MapOverlayViewSubmission sub{};
    sub.ribbons = reply->error.empty() ? result.ribbons : RibbonBatch{};
    sub.viewKey = (1ULL << 63) | reply->generation;
    sub.worldEpoch = m_mapOverlayAdapter->ActiveWorldEpoch();
    sub.sessionGen = m_mapOverlayAdapter->ActiveSessionGen();
    sub.visible = true;
    sub.nativeEnabled = m_settings.nativeEnabled;
    sub.hideFlows = false;
    sub.preSortedAndDeduped = false;
    (void)m_mapOverlayAdapter->SubmitViewBatch(sub);
    m_builtGeneration = reply->generation;
    m_lastBuildMs = result.computeMs;
    const std::string& error = reply->error.empty() ? result.error : reply->error;
    if (!error.empty()) std::snprintf(m_lastResult, sizeof(m_lastResult), "%s", error.c_str());
    else std::snprintf(m_lastResult, sizeof(m_lastResult), "worker: %zu points, %d nodes, %.2f ms; route cache %s",
        result.rawPoints, result.usedNodes, result.computeMs, result.routeCacheHit ? "hit" : "miss");
    V3_INFO("preview generation=%llu %d -> %d mode=%d points=%zu compute=%.3f ms cache=%d error=%s",
        (unsigned long long)reply->generation, result.from, result.to, result.mode,
        result.rawPoints, result.computeMs, int(result.routeCacheHit), error.c_str());
  }
}

void Overlay::ApplyPendingFreight() {
  if (!m_mapOverlayAdapter || NativeWorldRetired()) return;
  if (!m_logisticsSession) return;
  const auto status = m_logisticsSession->Status();
  auto frame = m_logisticsSession->Frame();
  const bool nativeOwner = IsNativeLogisticsOwner(status.owner);
  const uint64_t currentKey = m_freightKey.load();
  if ((!m_visible.load() && !nativeOwner) || !m_settings.nativeEnabled || m_hideFlows.load() || !frame ||
      !m_logisticsSession->FrameIsCurrent(frame, status.applied)) {
    if (currentKey) {
      m_mapOverlayAdapter->ClearView();
      m_freightKey.store(0);
      m_routeActive = false;
    }
    return;
  }
  if (status.applied != currentKey) {
    v3::map_overlay::MapOverlayViewSubmission sub{};
    sub.ribbons = frame->ribbons;
    sub.viewKey = status.applied;
    sub.worldEpoch = m_mapOverlayAdapter->ActiveWorldEpoch();
    sub.sessionGen = m_mapOverlayAdapter->ActiveSessionGen();
    sub.visible = true;
    sub.nativeEnabled = true;
    sub.hideFlows = false;
    sub.preSortedAndDeduped = false;
    if (m_mapOverlayAdapter->SubmitViewBatch(sub)) {
      m_freightKey.store(status.applied);
      m_lastBuildMs = frame->computeMs;
      std::snprintf(m_lastResult, sizeof(m_lastResult),
                    "%s %zu ribbons, %zu records, %.2f ms%s", frame->nativeFacts ? "native trade" : "model freight",
                    frame->ribbons.size(),
                    frame->nativeFacts ? frame->nativeFacts->bindings.size() : frame->allocation ? frame->allocation->shipments.size() : size_t(0),
                    frame->computeMs, status.synthetic ? " (TEST INPUT)" : "");
      V3_INFO("freight view gen=%llu world=%llu rev=%llu ribbons=%zu compute=%.3f ms synthetic=%d",
              (unsigned long long)status.applied, (unsigned long long)frame->world,
              (unsigned long long)frame->economyRevision, frame->ribbons.size(),
              frame->computeMs, int(status.synthetic));
    }
  }
}

void Overlay::ProbeVariablesIfEnabled(bool force) {
  if (!m_settings.probeVariables && !force) return;
  Game& game = Game::Instance();
  if (!game.Ready()) return;
  const uint64_t now = GetTickCount64();
  if (!force && now - m_lastVarProbe < 2000) return;
  m_lastVarProbe = now;
  const auto sanitize = [](std::string text) {
    for (char& c : text)
      if (static_cast<unsigned char>(c) < 32 || static_cast<unsigned char>(c) > 126) c = '.';
    if (text.size() > 80) text.resize(80);
    return text;
  };
  const auto report = [&](const GuiVariableProbe& probe, const char* label,
                          std::set<uint32_t>& seen, std::string& summary, size_t& lastCount,
                          size_t& logged) {
    if (!probe.ok) {
      if (summary != probe.error) {
        summary = probe.error;
        V3_WARN("%s probe failed: %s", label, probe.error.c_str());
      }
      return;
    }
    bool changed = false;
    for (const auto& entry : probe.entries) {
      if (!seen.insert(entry.hash).second) continue;
      changed = true;
      if (logged < 40) {
        V3_INFO("%s key='%s' hash=%08x value='%s'", label, sanitize(entry.key).c_str(),
                entry.hash, sanitize(entry.value).c_str());
        ++logged;
      }
    }
    if (changed || probe.entries.size() != lastCount) {
      lastCount = probe.entries.size();
      char text[192];
      std::snprintf(text, sizeof(text), "obj=%p buckets=%u count=%d level=%u load=%.2f entries=%zu",
                    probe.object, probe.mask + 1, probe.count, probe.level, probe.loadFactor,
                    probe.entries.size());
      summary = text;
      V3_INFO("%s %s", label, summary.c_str());
    }
  };
  report(ProbeGuiVariables(game.Base()), "GUI variable map", m_varProbeSeen, m_varProbeSummary,
         m_varProbeCount, m_varProbeLogged);
  report(ProbeGlobalStringMap(game.Base()), "global string map", m_globalProbeSeen,
         m_globalProbeSummary, m_globalProbeCount, m_globalProbeLogged);
  if (m_settings.probeWrite && !m_writeTestDone) {
    m_writeTestDone = true;
    std::string error;
    const bool first = WriteGuiVariableProbe(game.Base(), "ironroad_probe_long_key", "long-value-1", &error);
    V3_INFO("GUI variable write test #1: %s%s%s", first ? "ok" : "failed",
            error.empty() ? "" : " - ", error.c_str());
    if (first) {
      error.clear();
      const bool second = WriteGuiVariableProbe(game.Base(), "ironroad_probe_long_key", "long-value-2", &error);
      V3_INFO("GUI variable write test #2 (update): %s%s%s", second ? "ok" : "failed",
              error.empty() ? "" : " - ", error.c_str());
    }
    m_lastVarProbe = 0;  // read the new entry back on the next tick
  }
}

v3::gfx::GfxFrameContext Overlay::BuildFrameContextFromSwapChain(IDXGISwapChain* swap, UINT flags,
                                                                 HRESULT hr) const noexcept {
  v3::gfx::GfxFrameContext ctx{};
  ctx.swapChain = swap;
  ctx.presentFlags = flags;
  ctx.presentResult = hr;
  if (!swap) return ctx;
  if (swap == m_swap && m_device) {
    ctx.device = m_device;
    ctx.deviceContext = m_context;
    ctx.hwnd = m_hwnd;
    ctx.width = m_rtvWidth;
    ctx.height = m_rtvHeight;
    return ctx;
  }
  ID3D11Device* dev = nullptr;
  if (SUCCEEDED(swap->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) && dev) {
    ctx.device = dev;
    dev->Release();
  }
  DXGI_SWAP_CHAIN_DESC desc{};
  if (SUCCEEDED(swap->GetDesc(&desc))) {
    ctx.hwnd = desc.OutputWindow;
    ctx.width = desc.BufferDesc.Width;
    ctx.height = desc.BufferDesc.Height;
  }
  return ctx;
}

void __fastcall Overlay::PassThunk(void* ctx) {
  using FnRenderPass = void(__fastcall*)(void*);
  Overlay& o = Instance();
  v3::map_overlay::InvokeRenderPassHotPath(
      o.m_inPass,
      [&]() { o.OnRenderPass(ctx); },
      [&]() {
        auto* orig = reinterpret_cast<FnRenderPass>(v3::map_overlay::RenderPassHookSlot().LoadAcquire());
        if (orig) orig(ctx);
      });
}
#ifdef FREIGHT_V3MF_PLUGIN
void Overlay::ResizeBuffersSafePre(V3MF_HookCall* call) {
  if (!call) return;
  try {
    Overlay& o = Instance();
    if (!o.m_gfxAdapter) return;
    v3::gfx::GfxResizeContext rz{};
    rz.swapChain = reinterpret_cast<void*>(call->args[0]);
    rz.bufferCount = static_cast<uint32_t>(call->args[1]);
    rz.width = static_cast<uint32_t>(call->args[2]);
    rz.height = static_cast<uint32_t>(call->args[3]);
    rz.format = static_cast<uint32_t>(call->args[4]);
    rz.flags = static_cast<uint32_t>(call->args[5]);
    o.m_gfxAdapter->OnResizeBefore(rz);
  } catch (...) {
  }
}
void Overlay::ResizeBuffersSafePost(V3MF_HookCall* call) {
  if (!call) return;
  try {
    Overlay& o = Instance();
    if (!o.m_gfxAdapter) return;
    const HRESULT hr = static_cast<HRESULT>(static_cast<uint32_t>(call->ret));
    v3::gfx::GfxResizeContext rz{};
    rz.swapChain = reinterpret_cast<void*>(call->args[0]);
    rz.bufferCount = static_cast<uint32_t>(call->args[1]);
    rz.width = static_cast<uint32_t>(call->args[2]);
    rz.height = static_cast<uint32_t>(call->args[3]);
    rz.format = static_cast<uint32_t>(call->args[4]);
    rz.flags = static_cast<uint32_t>(call->args[5]);
    rz.resizeResult = static_cast<int32_t>(hr);
    o.m_gfxAdapter->OnResizeAfter(rz);
  } catch (...) {
  }
}
void Overlay::PresentSafePre(V3MF_HookCall* call) {
  if (!call) return;
  try {
    Overlay& o = Instance();
    auto* self = reinterpret_cast<IDXGISwapChain*>(call->args[0]);
    const UINT flags = static_cast<UINT>(call->args[2]);
    if (o.m_frameTiming) {
      if (g_frameTimingDepth == 0) o.RecordFrameTiming(self, flags);
      ++g_frameTimingDepth;
      call->scratch[0] = 1;
    }
    const bool isMain = (o.m_imguiReady && self == o.m_swap) || o.IsMainSwapchain(self);
    if (!isMain || !o.m_gfxAdapter) return;
    call->scratch[1] = 1;
    o.m_gfxAdapter->OnPresentPre(o.BuildFrameContextFromSwapChain(self, flags));
  } catch (...) {
  }
}
void Overlay::PresentSafePost(V3MF_HookCall* call) {
  if (!call) return;
  try {
    Overlay& o = Instance();
    if (call->scratch[0] && g_frameTimingDepth > 0) --g_frameTimingDepth;
    if (!call->scratch[1] || !o.m_gfxAdapter) return;
    auto* self = reinterpret_cast<IDXGISwapChain*>(call->args[0]);
    const UINT flags = static_cast<UINT>(call->args[2]);
    const HRESULT hr = static_cast<HRESULT>(static_cast<uint32_t>(call->ret));
    o.m_gfxAdapter->OnPresentPost(o.BuildFrameContextFromSwapChain(self, flags, hr));
  } catch (...) {
  }
}
void Overlay::Present1SafePre(V3MF_HookCall* call) {
  PresentSafePre(call);
}
void Overlay::Present1SafePost(V3MF_HookCall* call) {
  PresentSafePost(call);
}
#endif

void Overlay::OnRenderPass(void* ctx) {
  ++m_passCalls;
  Game& game = Game::Instance();
  if (!game.Ready() || !ctx || !m_mapOverlayAdapter) return;
  const int32_t* passWords = (const int32_t*)ctx;
  if (m_passCalls <= 12) {
    int32_t domain, stage; game.ArrowSubmissionScope(&domain, &stage);
    V3_INFO("arrow pass #%llu scope=%d/%d/%d native-scope=%d/%d eligible=%d frame=%llu",
            (unsigned long long)m_passCalls, passWords[0], passWords[2], passWords[4],
            domain, stage, (int)game.IsArrowSubmissionPass(ctx), (unsigned long long)game.Frame());
  }
  if (!game.IsArrowSubmissionPass(ctx)) return;
  if (m_frameTiming) {
    static thread_local uint64_t lastFrame = UINT64_MAX;
    if (lastFrame != game.Frame()) {
      lastFrame = game.Frame();
      RecordFrameTiming(m_swap, 0, true);
    }
  }

  const bool nativeOwner = m_logisticsSession &&
      IsNativeLogisticsOwner(m_logisticsSession->Status().owner);
  if (m_settings.nativeEnabled && (m_visible.load() || nativeOwner)) {
    ++m_matchingPassCalls;
    if (m_renderStyle != m_settings.arrowType) {
      m_mapOverlayAdapter->ClearView();
      m_renderStyle = m_settings.arrowType;
      m_type = nullptr;
      m_lastTypeAttempt = 0;
      m_typeFailedFor.clear();
    }
    if (m_passCalls <= 3) {
      const uint32_t* tri = (const uint32_t*)ctx;
      V3_INFO("arrow pass #%llu entered ctx=%p tri=%u/%u/%u (frame %llu)",
              (unsigned long long)m_passCalls, ctx, tri[0], tri[2], tri[4],
              (unsigned long long)game.Frame());
    }
    if (!m_type) {
      uint64_t now = GetTickCount64();
      if (!m_lastTypeAttempt || now - m_lastTypeAttempt >= 15000) {
        m_lastTypeAttempt = now;
        std::string err;
        m_type = game.ResolveArrowType(m_settings.arrowType.c_str(), &err);
        if (!m_type && m_typeFailedFor != m_settings.arrowType) {
          m_typeFailedFor = m_settings.arrowType;
          V3_WARN("arrow type '%s' unavailable (%s); retrying every 15 s. Check embedded "
                  "asset startup registration and game shader errors.",
                  m_settings.arrowType.c_str(), err.c_str());
        }
      }
    }
    if (m_visible.load() && m_viewMode == 0 && m_settings.autoTest && !m_autoTestDone && m_type && m_passCalls > 30) {
      m_autoTestDone = true;
      int a = FindState("STATE_HOME_COUNTIES");
      int b = FindState("STATE_LANCASHIRE");
      if (a < 0 || b < 0) {
        a = FindState("STATE_SVEALAND");
        b = FindState("STATE_GOTALAND");
      }
      if (a >= 0 && b >= 0) {
        m_originState = a;
        m_destState = b;
        V3_INFO("auto-test route %s -> %s (disable with auto_test=0)",
                m_geography->states[a].name.c_str(), m_geography->states[b].name.c_str());
        RequestRoute(a, b);
        m_autoCaptureAt = GetTickCount64() + 3000;
      }
    }
  }

  ApplyPendingRoute();

  int32_t domain = -1, stage = -1;
  game.ArrowSubmissionScope(&domain, &stage);
  bool consumedPoolReset = false;
  v3::map_overlay::MapOverlayRenderPassInput passInput{};
  passInput.frame = game.Frame();
  passInput.passContext = *reinterpret_cast<const ArrowPassContext*>(ctx);
  passInput.expectedDomain = domain;
  passInput.expectedStage = stage;
  passInput.currentWorldEpoch = m_economyWorld.load(std::memory_order_acquire);
  passInput.currentSessionGen =
      std::max(v3::v3mf_bridge::QueryHostSessionGen(), m_mapOverlayAdapter->ActiveSessionGen());
  passInput.deviceReady = m_gfxPoolSync.deviceReadyForPool.load(std::memory_order_acquire);
  passInput.poolResetPending = m_gfxPoolSync.nativePoolResetPending.load(std::memory_order_acquire);
  passInput.poolDeviceChanged = m_gfxPoolSync.nativePoolDeviceChanged.load(std::memory_order_acquire);
  passInput.activeDevice = m_gfxPoolSync.activeDevice.load(std::memory_order_acquire);
  passInput.rawPassContext = ctx;
  passInput.outConsumedPoolReset = &consumedPoolReset;

  const size_t submitted = m_mapOverlayAdapter->OnRenderPass(passInput);
  if (consumedPoolReset) {
    m_type = nullptr;
    m_renderStyle.clear();
    m_lastTypeAttempt = 0;
    m_typeFailedFor.clear();
    m_gfxPoolSync.nativePoolResetPending.store(false, std::memory_order_release);
    if (m_gfxPoolSync.deviceReadyForPool.load(std::memory_order_acquire)) {
      m_gfxPoolSync.nativePoolDeviceChanged.store(false, std::memory_order_release);
    }
    m_nativeRecoveryStatusDirty.store(true, std::memory_order_release);
  }

  const bool nowRetired = m_mapOverlayAdapter->IsWorldRetired();
  const bool wasRetired = m_lastObservedWorldRetired.exchange(nowRetired, std::memory_order_acq_rel);
  if (wasRetired != nowRetired) {
    if (wasRetired && !nowRetired) {
      m_type = nullptr;
      m_renderStyle.clear();
      m_lastTypeAttempt = 0;
      m_typeFailedFor.clear();
    }
    m_nativeRecoveryStatusDirty.store(true, std::memory_order_release);
  }
  const auto stats = m_mapOverlayAdapter->Stats();
  m_cacheHits = stats.hits;
  m_routeActive = (stats.visibleArrowCount > 0);
  if (submitted > 0) {
    m_lastSubmitFrame = game.Frame();
    m_lastSubmitCtx = ctx;
    m_submitted += submitted;
    uint64_t now = GetTickCount64();
    if (now - m_lastPassSummary >= 5000) {
      m_lastPassSummary = now;
      V3_INFO("SUBMIT scope=%d/%d/%d frame=%llu pass=%llu matching=%llu submitted=%llu uploads=%llu cache=%llu",
              passWords[0], passWords[2], passWords[4], (unsigned long long)game.Frame(),
              (unsigned long long)m_passCalls, (unsigned long long)m_matchingPassCalls,
              (unsigned long long)m_submitted, (unsigned long long)m_uploadedRoutes,
              (unsigned long long)m_cacheHits);
    }
  }
}

void __fastcall Overlay::SetPathThunk(void* arrow, void* path) {
  Overlay& o = Instance();
  try {
    if (!o.m_inSetPath && o.m_captureRemaining && arrow && path) {
      o.m_inSetPath = true;
      ArrowPath* p = (ArrowPath*)path;
      uint32_t n = p->points.count;
      if (n >= 2 && p->points.data) {
        const Vec3* pts = (const Vec3*)p->points.data;
        const Vec3& a = pts[0];
        const Vec3& b = pts[n - 1];
        void* type = *(void**)((uint8_t*)arrow + kOffType);
        float h0 = o.m_geography->heights.Valid() ? o.m_geography->heights.Sample(a.x, a.z) : 0.0f;
        float h1 = o.m_geography->heights.Valid() ? o.m_geography->heights.Sample(b.x, b.z) : 0.0f;
        V3_INFO("CAPTURE setpath obj=%p type=%p n=%u mv=%.1f anim=%.1f clip=%.1f "
                "first=(%.2f %.2f %.2f) last=(%.2f %.2f %.2f) heightmap=(%.1f %.1f) flags=%02x",
                arrow, type, n, p->moveLength, p->animationLength, p->clipLength, a.x, a.y, a.z,
                b.x, b.y, b.z, h0, h1, (unsigned)*(uint8_t*)((uint8_t*)arrow + kOffFlags));
        --o.m_captureRemaining;
      }
      o.m_inSetPath = false;
    }
  } catch (...) {
    o.m_inSetPath = false;
  }
  auto* orig = reinterpret_cast<FnSetPath>(v3::map_overlay::SetPathHookSlot().LoadAcquire());
  if (orig) orig(arrow, path);
}

// Diagnostic hook: observes the game's own append calls (installed on demand only).
void __fastcall Overlay::AppendThunk(void* arrow, void* ctx) {
  Overlay& o = Instance();
  auto* orig = reinterpret_cast<FnAppend>(v3::map_overlay::BucketAppendHookSlot().LoadAcquire());
  if (!orig) return;
  if (o.m_inAppend || o.m_submittingOwn) {
    orig(arrow, ctx);
    return;
  }
  o.m_inAppend = true;
  try {
    if (o.m_appendLog < 40 && arrow) {
      uint32_t* tri = (uint32_t*)ctx;
      void* type = *(void**)((uint8_t*)arrow + kOffType);
      V3_INFO("APPEND native arrow=%p type=%p bucket=%d ctx=%u/%u/%u", arrow, type,
              type ? (int)*(int16_t*)((uint8_t*)type + 0x30) : -1, tri ? tri[0] : 0,
              tri ? tri[2] : 0, tri ? tri[4] : 0);
      ++o.m_appendLog;
    }
  } catch (...) {
  }
  o.m_inAppend = false;
  orig(arrow, ctx);
}

bool Overlay::IsMainSwapchain(IDXGISwapChain* swap) const {
  if (!swap) return false;
  DXGI_SWAP_CHAIN_DESC desc{};
  if (FAILED(swap->GetDesc(&desc)) || !desc.OutputWindow) return false;
  DWORD pid = 0;
  GetWindowThreadProcessId(desc.OutputWindow, &pid);
  if (pid != GetCurrentProcessId()) return false;
  RECT rc{};
  if (!GetClientRect(desc.OutputWindow, &rc)) return false;
  if (rc.right - rc.left < 320 || rc.bottom - rc.top < 240) return false;
  return true;
}

HRESULT WINAPI Overlay::ResizeBuffersThunk(IDXGISwapChain* self, UINT bufferCount, UINT width,
                                           UINT height, DXGI_FORMAT format, UINT flags) {
  Overlay& o = Instance();
  v3::gfx::GfxResizeContext rz{self, bufferCount, width, height, uint32_t(format), flags, 0};
  if (o.m_gfxAdapter) o.m_gfxAdapter->OnResizeBefore(rz);
  auto* orig = reinterpret_cast<FnResizeBuffers>(g_origResizeBuffersSlot.LoadAcquire());
  const HRESULT hr = orig ? orig(self, bufferCount, width, height, format, flags) : E_FAIL;
  rz.resizeResult = static_cast<int32_t>(hr);
  if (o.m_gfxAdapter) o.m_gfxAdapter->OnResizeAfter(rz);
  return hr;
}

HRESULT WINAPI Overlay::PresentThunk(IDXGISwapChain* self, UINT sync, UINT flags) {
  Overlay& o = Instance();
  FrameTimingScope timing(g_frameTimingDepth, o.m_frameTiming);
  if (timing.outer) o.RecordFrameTiming(self, flags);
  const bool isMain = (o.m_imguiReady && self == o.m_swap) || o.IsMainSwapchain(self);
  v3::gfx::GfxFrameContext frame{};
  if (isMain && o.m_gfxAdapter) {
    frame = o.BuildFrameContextFromSwapChain(self, flags);
    o.m_gfxAdapter->OnPresentPre(frame);
  }
  auto* orig = reinterpret_cast<FnPresent>(g_origPresentSlot.LoadAcquire());
  const HRESULT hr = orig ? orig(self, sync, flags) : E_FAIL;
  if (isMain && o.m_gfxAdapter) {
    frame.presentResult = static_cast<int32_t>(hr);
    o.m_gfxAdapter->OnPresentPost(frame);
  }
  return hr;
}

HRESULT WINAPI Overlay::Present1Thunk(IDXGISwapChain1* self, UINT sync, UINT flags,
                                      const DXGI_PRESENT_PARAMETERS* params) {
  Overlay& o = Instance();
  FrameTimingScope timing(g_frameTimingDepth, o.m_frameTiming);
  if (timing.outer) o.RecordFrameTiming(self, flags);
  const bool isMain = (o.m_imguiReady && self == o.m_swap) || o.IsMainSwapchain(self);
  v3::gfx::GfxFrameContext frame{};
  if (isMain && o.m_gfxAdapter) {
    frame = o.BuildFrameContextFromSwapChain(self, flags);
    o.m_gfxAdapter->OnPresentPre(frame);
  }
  auto* orig = reinterpret_cast<FnPresent1>(g_origPresent1Slot.LoadAcquire());
  const HRESULT hr = orig ? orig(self, sync, flags, params) : E_FAIL;
  if (isMain && o.m_gfxAdapter) {
    frame.presentResult = static_cast<int32_t>(hr);
    o.m_gfxAdapter->OnPresentPost(frame);
  }
  return hr;
}

void Overlay::RecordFrameTiming(IDXGISwapChain* swap,UINT flags,bool mapPass) {
  if((flags&DXGI_PRESENT_TEST) || !m_imguiReady || swap!=m_swap)return;
  static thread_local FrameTimingSamples presentSamples,mapSamples;
  auto& samples=mapPass?mapSamples:presentSamples;
  LARGE_INTEGER now{};
  if(!QueryPerformanceCounter(&now) || now.QuadPart<=0){samples.Reset();return;}
  const auto world=m_economyWorld.load();
  if(!samples.Push(reinterpret_cast<uintptr_t>(swap),world,uint64_t(now.QuadPart)))return;
  std::string raw;raw.reserve(1408);
  for(uint64_t tick:samples.ticks){if(!raw.empty())raw+=',';raw+=std::to_string(tick);}
  V3_INFO("%s PERF thread=%lu world=%llu swap=%p frequency=%llu begin=%llu end=%llu count=64 ticks=%s",
      mapPass?"MAP":"FRAME",GetCurrentThreadId(),(unsigned long long)world,swap,(unsigned long long)m_frameTimingFrequency,
      (unsigned long long)samples.begin,(unsigned long long)samples.end,raw.c_str());
}

void Overlay::ReleaseBackbuffer() {
  if (m_rtv) { m_rtv->Release(); m_rtv = nullptr; }
  if (m_backbuffer) { m_backbuffer->Release(); m_backbuffer = nullptr; }
}

void Overlay::ShutdownImGuiState() {
  m_gfxPoolSync.deviceReadyForPool.store(false, std::memory_order_release);
  m_gfxPoolSync.activeDevice.store(nullptr, std::memory_order_release);
  if (m_hwnd) {
    KillTimer(m_hwnd, 0x4952);
    KillTimer(m_hwnd, 0x4953);
    if (m_origWndProc) {
      SetWindowLongPtrW(m_hwnd, GWLP_WNDPROC, (LONG_PTR)m_origWndProc);
      m_origWndProc = nullptr;
    }
  }
  ReleaseBackbuffer();
  if (ImGui::GetCurrentContext()) {
    if (m_imguiReady) {
      ImGui_ImplDX11_Shutdown();
      ImGui_ImplWin32_Shutdown();
    }
    ImGui::DestroyContext();
  }
  if (m_context) { m_context->Release(); m_context = nullptr; }
  if (m_device) { m_device->Release(); m_device = nullptr; }
  m_swap = nullptr;
  m_hwnd = nullptr;
  m_imguiReady = false;
  m_readbackDone = false;
  m_postLoadWriteDone = false;
  m_passStableSince = 0;
  {
    LockGuard lock(m_publishMutex);
    m_lastPublished = {};
    m_lastGoods.clear();
    m_lastStateId.clear();
  }
  m_gfxPoolSync.needUiResync.store(true, std::memory_order_release);
}

void Overlay::HandleDeviceLost(IDXGISwapChain* swap, HRESULT reasonHr) {
  if (!m_deviceLostLogged) {
    m_deviceLostLogged = true;
    const HRESULT reason = m_device ? m_device->GetDeviceRemovedReason() : reasonHr;
    V3_WARN("DXGI device lost/reset (reason=0x%08lx, swap=%p); retiring old native pool", (unsigned long)reason, swap);
  }
  ReleaseBackbuffer();
  m_gfxPoolSync.MarkDeviceLost();
  m_nativePoolWorld.store(0, std::memory_order_release);
  m_nativeRecoveryStatusDirty.store(true, std::memory_order_release);
  if (m_mapOverlayAdapter) {
    m_mapOverlayAdapter->OnDeviceLost();
  }
}

void Overlay::LogVideoMemory(const char* tag, IDXGISwapChain* swap) {
  if (swap || m_device) {
    IDXGIDevice* dxgiDevice = nullptr;
    if (m_device && FAILED(m_device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDevice))) dxgiDevice = nullptr;
    if (!dxgiDevice && swap) {
      ID3D11Device* dev = nullptr;
      if (SUCCEEDED(swap->GetDevice(__uuidof(ID3D11Device), (void**)&dev)) && dev) {
        dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDevice);
        dev->Release();
      }
    }
    if (dxgiDevice) {
      IDXGIAdapter* adapter = nullptr;
      if (SUCCEEDED(dxgiDevice->GetAdapter(&adapter)) && adapter) {
        IDXGIAdapter3* adapter3 = nullptr;
        if (SUCCEEDED(adapter->QueryInterface(__uuidof(IDXGIAdapter3), (void**)&adapter3)) && adapter3) {
          DXGI_QUERY_VIDEO_MEMORY_INFO info{};
          if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
            V3_INFO("VRAM PERF tag=%s usage_mib=%.2f budget_mib=%.2f available_mib=%.2f",
                    tag ? tag : "sample",
                    double(info.CurrentUsage) / (1024.0 * 1024.0),
                    double(info.Budget) / (1024.0 * 1024.0),
                    double(info.AvailableForReservation) / (1024.0 * 1024.0));
          }
          adapter3->Release();
        }
        adapter->Release();
      }
      dxgiDevice->Release();
    }
  }
  v3::v3mf_bridge::HostProcessMemoryStats ram{};
  if (v3::v3mf_bridge::QueryHostProcessMemory(&ram)) {
    V3_INFO("RAM PERF tag=%s private_mib=%.2f ws_mib=%.2f peak_ws_mib=%.2f faults=%u",
            tag ? tag : "sample",
            double(ram.private_bytes) / (1024.0 * 1024.0),
            double(ram.working_set_bytes) / (1024.0 * 1024.0),
            double(ram.peak_working_set_bytes) / (1024.0 * 1024.0),
            unsigned(ram.page_fault_count));
  }
}

bool Overlay::InitImGuiForFrame(const v3::gfx::GfxFrameContext& frame) {
  auto* swap = static_cast<IDXGISwapChain*>(frame.swapChain);
  if (!swap || m_imguiDisabled) return false;
  if (!IsMainSwapchain(swap)) return false;

  wchar_t envbuf[8]{};
  if (GetEnvironmentVariableW(L"IRONROAD_NO_IMGUI", envbuf, 8) > 0) {
    m_imguiDisabled = true;
    V3_INFO("ImGui rendering disabled by IRONROAD_NO_IMGUI");
    return false;
  }
  ID3D11Device* device = nullptr;
  if (FAILED(swap->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device))) || !device) {
    V3_ERR("swap chain has no D3D11 device");
    return false;
  }
  if (FAILED(device->GetDeviceRemovedReason())) {
    V3_WARN("swap chain D3D11 device is removed; deferring ImGui init");
    device->Release();
    return false;
  }
  ID3D11DeviceContext* context = nullptr;
  device->GetImmediateContext(&context);
  if (!context) {
    device->Release();
    return false;
  }
  DXGI_SWAP_CHAIN_DESC desc{};
  if (FAILED(swap->GetDesc(&desc)) || !desc.OutputWindow) {
    V3_ERR("swap chain has no window");
    context->Release();
    device->Release();
    return false;
  }
  m_device = device;
  m_context = context;
  m_swap = swap;
  m_hwnd = desc.OutputWindow;
  m_rtvWidth = desc.BufferDesc.Width;
  m_rtvHeight = desc.BufferDesc.Height;

  bool win32Init = false, dx11Init = false;
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.LogFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

  ImGui::StyleColorsDark();
  ImGuiStyle& style = ImGui::GetStyle();
  style.WindowRounding = 4.0f;
  style.FrameRounding = 3.0f;
  style.Colors[ImGuiCol_WindowBg].w = 0.94f;

  constexpr const char* fontPath = "C:\\Windows\\Fonts\\segoeui.ttf";
  ImFont* font = GetFileAttributesA(fontPath) != INVALID_FILE_ATTRIBUTES
      ? io.Fonts->AddFontFromFileTTF(fontPath, 18.0f) : nullptr;
  if (!font) {
    V3_WARN("Segoe UI unavailable, using ImGui default font");
    io.Fonts->AddFontDefault();
  } else {
    io.FontDefault = font;
  }

  auto failInit = [&](const char* why) {
    V3_ERR("%s", why);
    if (dx11Init) ImGui_ImplDX11_Shutdown();
    if (win32Init) ImGui_ImplWin32_Shutdown();
    if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
    if (m_context) { m_context->Release(); m_context = nullptr; }
    m_gfxPoolSync.deviceReadyForPool.store(false, std::memory_order_release);
    m_gfxPoolSync.activeDevice.store(nullptr, std::memory_order_release);
    if (m_device) { m_device->Release(); m_device = nullptr; }
    m_swap = nullptr;
    m_hwnd = nullptr;
    return false;
  };
  if (!ImGui_ImplWin32_Init(m_hwnd)) return failInit("ImGui Win32 backend init failed");
  win32Init = true;
  if (!ImGui_ImplDX11_Init(m_device, m_context)) return failInit("ImGui D3D11 backend init failed");
  dx11Init = true;

  // Path A (v3mf.gfx.v1) already subclasses GWLP_WNDPROC centrally; only subclass locally in Path B.
  if (!m_useSharedGfxHost.load(std::memory_order_acquire)) {
    m_origWndProc = (WNDPROC)SetWindowLongPtrW(m_hwnd, GWLP_WNDPROC, (LONG_PTR)&Overlay::WndProcThunk);
  }
  if (desktop_test::Install(m_hwnd)) V3_INFO("isolated desktop test input enabled");
  SetTimer(m_hwnd, 0x4952, 500, nullptr);
  SetTimer(m_hwnd, 0x4953, 25, nullptr);
  m_gfxPoolSync.MarkDeviceReady(m_device);
  m_deviceLostLogged = false;
  m_imguiReady = true;
  V3_INFO("ImGui ready (hwnd %p, %ux%u, backend=%s)", m_hwnd,
          desc.BufferDesc.Width, desc.BufferDesc.Height,
          m_gfxAdapter ? m_gfxAdapter->BackendName() : "local");
  return true;
}

void Overlay::EnsureBackbufferRtv(IDXGISwapChain* swap) {
  if (!m_device || !swap) return;
  ID3D11Texture2D* back = nullptr;
  if (FAILED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back)) || !back) return;
  if (back != m_backbuffer) {
    if (m_rtv) { m_rtv->Release(); m_rtv = nullptr; }
    if (m_backbuffer) { m_backbuffer->Release(); m_backbuffer = nullptr; }
    if (SUCCEEDED(m_device->CreateRenderTargetView(back, nullptr, &m_rtv))) {
      m_backbuffer = back;
      D3D11_TEXTURE2D_DESC td{};
      back->GetDesc(&td);
      m_rtvWidth = td.Width;
      m_rtvHeight = td.Height;
      m_viewport = D3D11_VIEWPORT{0.f, 0.f, (float)td.Width, (float)td.Height, 0.f, 1.f};
    } else {
      back->Release();
    }
  } else {
    back->Release();
  }
}

void Overlay::DebugReadbackOnce() {
  if (!m_device || !m_swap || !m_context) return;
  ID3D11Texture2D* bb = nullptr;
  if (FAILED(m_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb)) || !bb) return;
  D3D11_TEXTURE2D_DESC td{};
  bb->GetDesc(&td);
  const auto channels=ReadbackRgbChannels(td.Format);
  if (!channels) {
    V3_WARN("readback unsupported format=%u", unsigned(td.Format));
    bb->Release();
    return;
  }
  td.Usage = D3D11_USAGE_STAGING;
  td.BindFlags = 0;
  td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  td.MiscFlags = 0;
  ID3D11Texture2D* staging = nullptr;
  if (FAILED(m_device->CreateTexture2D(&td, nullptr, &staging))) {
    bb->Release();
    return;
  }
  m_context->CopyResource(staging, bb);
  D3D11_MAPPED_SUBRESOURCE mapped{};
  if (SUCCEEDED(m_context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
    std::wstring path = DirectoryOf(RuntimeDataDirectory()) + L"\\readback.ppm";
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (f) {
      std::fprintf(f, "P6\n%u %u\n255\n", td.Width, td.Height);
      unsigned changed = 0;
      for (UINT y = 0; y < td.Height; ++y) {
        const unsigned char* row = (const unsigned char*)mapped.pData + (size_t)y * mapped.RowPitch;
        for (UINT x = 0; x < td.Width; ++x) {
          if (row[x * 4] > 40 || row[x * 4 + 1] > 40 || row[x * 4 + 2] > 40) ++changed;
          const unsigned char rgb[3]={row[x*4+(*channels)[0]],row[x*4+(*channels)[1]],row[x*4+(*channels)[2]]};
          std::fwrite(rgb, 1, 3, f);
        }
      }
      std::fclose(f);
      V3_INFO("readback written: %ux%u, %u bright pixels -> %s (format=%u)", td.Width, td.Height, changed,
              Narrow(path).c_str(), unsigned(td.Format));
    }
    m_context->Unmap(staging, 0);
  }
  staging->Release();
  bb->Release();
}

void Overlay::RunPendingCapture() {
  if (m_readbackWanted && !m_readbackDone) {
    m_readbackDone = true;
    DebugReadbackOnce();
  }
  if (desktop_test::TakeCapture() || m_captureFrameRequested) {
    m_captureFrameRequested = false;
    DebugReadbackOnce();
  }
}

void Overlay::RunMaintenanceOverlayFrame(const v3::gfx::GfxFrameContext& frame) {
  DrainPendingConfigBridgeValues();
  DrainPendingConfigReload();
  auto* swap = static_cast<IDXGISwapChain*>(frame.swapChain);
  if (!m_imguiReady || !swap || !m_context) return;
  if (swap != m_swap) m_swap = swap;

  if (m_clearTest) {
    EnsureBackbufferRtv(swap);
    if (!m_rtv) return;
    const float magenta[4] = {1.0f, 0.0f, 1.0f, 1.0f};
    m_context->OMSetRenderTargets(1, &m_rtv, nullptr);
    m_context->ClearRenderTargetView(m_rtv, magenta);
    return;
  }

  RunPendingCapture();
}

void Overlay::RenderOverlayFrame(const v3::gfx::GfxFrameContext& frame) {
  DrainPendingConfigBridgeValues();
  DrainPendingConfigReload();
  auto* swap = static_cast<IDXGISwapChain*>(frame.swapChain);
  if (!m_imguiReady || !swap || !m_context) return;
  if (swap != m_swap) m_swap = swap;

  if (m_clearTest) {
    EnsureBackbufferRtv(swap);
    if (!m_rtv) return;
    const float magenta[4] = {1.0f, 0.0f, 1.0f, 1.0f};
    m_context->OMSetRenderTargets(1, &m_rtv, nullptr);
    m_context->ClearRenderTargetView(m_rtv, magenta);
    return;
  }

  ImGui_ImplDX11_NewFrame();
  ImGui_ImplWin32_NewFrame();
  ImGui::NewFrame();
  if (!m_emptyUi) DrawUi();
  ImGui::Render();

  ImDrawData* dd = ImGui::GetDrawData();
  if (m_debugFrames < 4) {
    ++m_debugFrames;
    if (dd) {
      V3_INFO("drawdata display=%.0fx%.0f fb=%.2fx%.2f lists=%d vtx=%d idx=%d",
              dd->DisplaySize.x, dd->DisplaySize.y, dd->FramebufferScale.x, dd->FramebufferScale.y,
              dd->CmdListsCount, dd->TotalVtxCount, dd->TotalIdxCount);
      for (int i = 0; i < dd->CmdListsCount && i < 4; ++i) {
        const ImDrawList* dl = dd->CmdLists[i];
        V3_INFO("  list %d cmds=%d vtx=%d idx=%d clip=(%.0f,%.0f)-(%.0f,%.0f)", i,
                dl->CmdBuffer.Size, dl->VtxBuffer.Size, dl->IdxBuffer.Size, dl->CmdBuffer[0].ClipRect.x,
                dl->CmdBuffer[0].ClipRect.y, dl->CmdBuffer[0].ClipRect.z, dl->CmdBuffer[0].ClipRect.w);
        for (int c = 0; c < dl->CmdBuffer.Size && c < 3; ++c)
          V3_INFO("    cmd %d elems=%u", c, dl->CmdBuffer[c].ElemCount);
      }
    }
  }

  if (!m_noRender && dd && dd->CmdListsCount > 0) {
    EnsureBackbufferRtv(swap);
    if (m_rtv) {
      m_context->OMSetRenderTargets(1, &m_rtv, nullptr);
      m_context->RSSetViewports(1, &m_viewport);
      ImGui_ImplDX11_RenderDrawData(dd);
    }
  }

  RunPendingCapture();
}

void Overlay::OnHiddenOverlayTransition() {
  if (m_logisticsWasActive) {
    QueueLogisticsSelection(false);
    m_logisticsWasActive = false;
  }
  if (m_logisticsSession) {
    m_logisticsSession->Close(kOwnerDebugPreview);
    const bool nativeActive = IsNativeLogisticsOwner(m_logisticsSession->Status().owner);
    if (!nativeActive && !m_settings.probeEconomy) PublishLogisticsDocument(nullptr);
  }
}

void Overlay::OnPresentPostFrame(const v3::gfx::GfxFrameContext& frame) {
  auto* swap = static_cast<IDXGISwapChain*>(frame.swapChain);
  if (m_presentLog < 6) {
    ++m_presentLog;
    ImDrawData* dd = ImGui::GetCurrentContext() ? ImGui::GetDrawData() : nullptr;
    const int vtx = dd ? dd->TotalVtxCount : (m_imguiReady && !m_visible.load() ? 0 : -1);
    V3_INFO("present #%u hr=0x%08lx imgui=%d vtx=%d", m_presentLog, (unsigned long)frame.presentResult,
            (int)m_imguiReady, vtx);
  }
  // Allow isolated desktop DXGI_PRESENT_TEST to run lifecycle ticks, post-load write
  // scheduling, and auto-capture (RecordFrameTiming itself skips DXGI_PRESENT_TEST).
  if (!m_imguiReady) return;

  if (m_useSharedGfxHost.load(std::memory_order_acquire) && m_frameTiming) {
    RecordFrameTiming(swap ? swap : m_swap, frame.presentFlags);
  }
  if (!m_passWarned && Game::Instance().Ready() && Game::Instance().Frame() > 300 &&
      m_passCalls == 0) {
    m_passWarned = true;
    V3_INFO("no arrow render pass observed after %llu frames; waiting for a map "
            "(main menu/loading can be normal)",
            (unsigned long long)Game::Instance().Frame());
  }
  ProbeVariablesIfEnabled();
  if (m_settings.nativeVariables && Game::Instance().Ready()) {
    if (m_passCalls > 0) {
      if (!m_passStableSince) m_passStableSince = GetTickCount64();
      if (!m_postLoadWriteDone && GetTickCount64() - m_passStableSince > 5000) {
        m_postLoadWriteDone = true;
        std::shared_ptr<const LogisticsDocument> document;
        {
          LockGuard lock(m_logisticsMutex);
          document = m_logisticsDocument;
        }
        QueueLogisticsVariables(document);
      }
    } else {
      m_passStableSince = 0;
    }
  }
  if (m_autoCaptureAt && GetTickCount64() >= m_autoCaptureAt) {
    m_autoCaptureAt = 0;
    if (m_routeActive) {
      m_captureFrameRequested = true;
      V3_INFO("auto-capture: saving the next frame with the test route");
    } else {
      m_autoCaptureAt = GetTickCount64() + 1000;
    }
  }
  if (m_frameTiming || m_visible.load()) {
    const uint64_t nowMs = GetTickCount64();
    if (nowMs - m_lastVramLogAt >= 10000) {
      m_lastVramLogAt = nowMs;
      LogVideoMemory("present", swap ? swap : m_swap);
    }
  }
  if (m_panelAdapter.IsAttached() && m_panelAdapter.IsVisible()) {
    const uint64_t nowMs = GetTickCount64();
    if (nowMs - m_lastPanelPushAt >= 500) {
      m_lastPanelPushAt = nowMs;
      RefreshPanelSummarySnapshotFromCurrentState();
    }
  }
  Game::Instance().NextFrame();
  LogFlush(false);
}

bool Overlay::ForwardHostWndProc(const v3::gfx::GfxWndProcEvent& ev) {
  auto hwnd = static_cast<HWND>(ev.hwnd);
  if (m_useSharedGfxHost.load(std::memory_order_acquire)) {
    if (desktop_test::Message(hwnd, ev.msg, ev.wparam, ev.lparam)) return true;
    if (ev.msg == WM_APP + 0x51) {
      OnUiThreadPublish();
      return true;
    }
    if (ev.msg == WM_TIMER && ev.wparam == 0x4952) {
      PollHideFlows();
      return true;
    }
    if (ev.msg == WM_TIMER && ev.wparam == 0x4953) {
      PollNativeMarketPanel();
      return true;
    }
  }
  if (m_imguiReady && ImGui::GetCurrentContext()) {
    ImGui_ImplWin32_WndProcHandler(hwnd, ev.msg, ev.wparam, ev.lparam);
  }
  return false;
}

bool Overlay::PickState(const char* label, int* value, const char* filterId) {
  bool changed = false;
  const char* preview = (*value >= 0 && *value < (int)m_geography->states.size())
                            ? m_geography->states[*value].name.c_str()
                            : "(none)";
  ImGui::TextUnformatted(label);
  ImGui::SetNextItemWidth(-1);
  char comboId[48];
  std::snprintf(comboId, sizeof(comboId), "##%s", label);
  if (ImGui::BeginCombo(comboId, preview)) {
    char* filter = (filterId && filterId[0] == 'd') ? m_filterDest : m_filter;
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##filter", "search state...", filter, 64);
    ImGui::BeginChild("##states", ImVec2(0, 280), ImGuiChildFlags_Border);
    std::string f = LowerAscii(filter);
    for (int i = 0; i < (int)m_geography->states.size(); ++i) {
      if (!f.empty() && LowerAscii(m_geography->states[i].name).find(f) == std::string::npos) continue;
      bool selected = (*value == i);
      ImGui::PushID(i);
      if (ImGui::Selectable(m_geography->states[i].name.c_str(), selected)) {
        *value = i;
        changed = true;
      }
      if (selected) ImGui::SetItemDefaultFocus();
      ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::EndCombo();
  }
  return changed;
}

void Overlay::DrawStatus() {
  Game& game = Game::Instance();
  auto row = [](const char* k, const char* v) {
    ImGui::TextUnformatted(k);
    ImGui::SameLine(180);
    ImGui::TextUnformatted(v);
  };
  row("Loader", v3::v3mf_bridge::IsHostPluginMode()
                    ? "V3MF v2 plugin -> v3_freight.dll"
                    : "version.dll -> freight/freight.dll");
  row("Graphics host", m_gfxAdapter ? m_gfxAdapter->BackendName() : "inactive");
  row("Map overlay", m_mapOverlayAdapter ? m_mapOverlayAdapter->BackendName() : "inactive");
  row("V3MF panel", PanelAdapterStateName(m_panelAdapter.State()));
  row("Build", game.Ready() ? kGameVersion : "unsupported");
  if (!game.Ready()) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.45f, 1.0f));
    ImGui::TextWrapped("%s", game.Error().c_str());
    ImGui::PopStyleColor();
  }
  row("Native hooks", m_nativeHooks ? "installed" : "disabled");
  row("Style resources", EmbeddedAssetsMounted() ? "embedded archive mounted" : "waiting for embedded assets");
  row("Arrow type", m_type ? m_settings.arrowType.c_str() : "not resolved");
  char passText[64];
  std::snprintf(passText, sizeof(passText), "%llu calls, %llu submitted",
                (unsigned long long)m_passCalls, (unsigned long long)m_submitted);
  row("Arrow pass", passText);
  const char* autoText = !m_settings.autoTest ? "off" : (m_autoTestDone ? "done" : "pending");
  row("Auto-test", autoText);
  row("Route", m_routeActive ? "active" : "none");
  row("ImGui", m_imguiReady ? "ready" : "pending");
}

namespace {
// Slider plus a numeric entry field, so exact calibration values can be typed.
bool SliderFloatWithInput(const char* label, float* value, float min, float max,
                          const char* fmt, float step) {
  bool changed = false;
  ImGui::SetNextItemWidth(190);
  if (ImGui::SliderFloat(label, value, min, max, fmt)) changed = true;
  ImGui::SameLine();
  ImGui::SetNextItemWidth(95);
  char id[96];
  std::snprintf(id, sizeof(id), "##input_%s", label);
  if (ImGui::InputFloat(id, value, step, step * 10.0f, fmt)) {
    if (*value < min) *value = min;
    if (*value > max) *value = max;
    changed = true;
  }
  return changed;
}
}  // namespace

void Overlay::PublishLogisticsDocument(std::shared_ptr<const LogisticsDocument> document) {
  // The GUI variables are a pure function of the document plus the scope-bearing
  // status fields below, so republishing an identical state would only rewrite
  // the same strings again.
  const auto status = m_logisticsSession ? m_logisticsSession->Status() : LogisticsStatus{};
  PublishedKey key;
  key.document = document.get();
  key.owner = status.owner;
  key.world = status.world;
  key.revision = status.revision;
  key.panelUnavailable = m_nativePanelUnavailable.load();
  key.goodsUnavailable = m_goodsMetadataUnavailable.load();
  key.worldRetired = NativeWorldRetired();
  key.valid = true;
  {
    LockGuard lock(m_logisticsMutex);
    if (m_publishedKey == key) return;
    m_publishedKey = key;
    m_logisticsDocument = document;
  }
  V3_INFO("publish document=%d synthetic=%d", int(document != nullptr),
          document ? int(document->synthetic) : -1);
  if (m_panelAdapter.IsAttached() && m_panelAdapter.IsVisible()) {
    PushPanelSummarySnapshot(document);
  }
  PublishLogisticsVariables(document);
}

void Overlay::PublishRealEconomy(std::shared_ptr<const EconomySnapshot> snapshot,
    std::shared_ptr<const std::atomic<uint64_t>> laneEpoch, uint64_t laneGeneration,
    std::shared_ptr<const NativeTradeFacts> facts) {
  if (!snapshot || !m_logisticsSession) return;
  if (m_logisticsSession->SnapshotIsCurrent(m_nativeStateRoster.snapshot) &&
      m_logisticsSession->HasEquivalentSnapshot(*snapshot,laneEpoch,laneGeneration)) {
    V3_INFO("real economy snapshot unchanged: retaining current revision and view");
    return;
  }
  std::string reason;
  if (!m_logisticsSession->SetSnapshot(snapshot, &reason, false,std::move(laneEpoch),laneGeneration,std::move(facts))) {
    V3_WARN("real economy snapshot rejected: %s", reason.c_str());
  } else {
    m_nativeStateRoster=CopyNativeStateRoster(snapshot);
    // Snapshot availability does not activate a panel. Only the observed open
    // native market/state panel may own the formal view (PollNativeMarketPanel).
    PublishLogisticsDocument(nullptr);
    V3_INFO("real economy snapshot accepted: orders=%zu goods=%zu primary=%u (diagnostic)",
            snapshot->orders.size(), snapshot->goods.size(), snapshot->primaryMarket);
  }
}

void Overlay::PublishLogisticsVariables(const std::shared_ptr<const LogisticsDocument>& document) {
  QueueLogisticsVariables(document);
}

void Overlay::QueueLogisticsVariables(const std::shared_ptr<const LogisticsDocument>& document) {
  if (!m_settings.nativeVariables) return;
  if (!Game::Instance().Ready()) return;
  const auto status = m_logisticsSession ? m_logisticsSession->Status() : LogisticsStatus{};
  const auto frame = m_logisticsSession ? m_logisticsSession->Frame() : nullptr;
  const bool live = document && !document->synthetic && !m_goodsMetadataUnavailable.load() &&
      document->nativeTrade && frame && frame->nativeFacts && frame->nativeView &&
      status.world==m_economyWorld.load() &&
      document->kind==FreightViewKind::Market &&
      (status.owner==kOwnerNativePanel || status.owner==kOwnerHover) && document->world == status.world &&
      document->revision == status.revision && frame && frame->filter.market == document->market &&
      m_logisticsSession->StatisticsAreCurrent(frame);
  const bool stateLive=document && !document->synthetic && !m_goodsMetadataUnavailable.load() &&
      document->nativeTrade && frame && frame->nativeFacts && frame->nativeView &&
      status.world==m_economyWorld.load() &&
      status.owner==kOwnerNativeState && document->kind==FreightViewKind::State &&
      document->world==status.world && document->revision==status.revision && frame &&
      frame->filter.kind==FreightViewKind::State && frame->filter.state==document->state &&
      frame->filter.market==document->market && m_logisticsSession->StatisticsAreCurrent(frame);
  if(document && document->nativeTrade)
    V3_INFO("queue native trade vars live=%d selection_fixed=%lld scope_fixed=%lld drawable_fixed=%lld scale=%lld",int(live),
        (long long)document->nativeTrade->selectionQuantity,(long long)document->nativeTrade->scopeQuantity,
        (long long)document->nativeTrade->scopeDrawable,(long long)kNativeTradeQuantityScale);
  else if (document)
    V3_INFO("queue vars live=%d freight=%.2f target=%.2f allocated=%.2f unmet=%.2f", int(live),
            document->allFreight, document->targetImport, document->allocatedImport,
            document->unmetDemand);
  char buffer[64];
  const auto number = [&](double value) {
    std::snprintf(buffer, sizeof(buffer), "%.2f", value);
    return std::string(buffer);
  };
  std::array<std::string, 9> values;
  std::string scope = document && document->nativeTrade?"native trade (market ":"model allocation (market ";
  if (document) scope += std::to_string(document->market);
  scope += m_settings.marketOverride > 0 ? ", override)" : ", panel)";
  if (NativeWorldRetired()) scope += " - native map validation pending";
  values[0] = live ? scope : (m_goodsMetadataUnavailable.load()
                                ? "waiting for goods metadata" :
                                m_nativePanelUnavailable.load() ? "native market panel unavailable" :
                                m_nativeFiltersPending.load() ? "waiting for native goods filters" :
                                "waiting for trade view");
  values[1] = FormatFreightWork(live ? document.get() : nullptr);
  values[2] = live ? number(document->targetImport) : "--";
  values[3] = live ? number(document->allocatedImport) : "--";
  values[4] = live ? number(document->unmetDemand) : "--";
  if(live && document->nativeTrade){
    const auto& quantity=*document->nativeTrade;
    values[2]=FormatNativeTradeQuantity(quantity.scopeQuantity);
    values[3]=FormatNativeTradeQuantity(quantity.scopeQuantity-quantity.domesticScopeQuantity);
    values[4]=FormatNativeTradeQuantity(quantity.domesticScopeQuantity);
  }
  values[5] = FormatLaidTrack(live ? document.get() : nullptr);
  if(document && document->nativeTrade)
    V3_INFO("queue railway vars live=%d value=%s market=%u world=%llu revision=%llu",int(live),values[5].c_str(),
        document->market,(unsigned long long)document->world,(unsigned long long)document->revision);
  values[6] = document && document->synthetic ? "1" : "0";
  {
    std::lock_guard<std::mutex> lock(m_marketSummaryMutex);
    values[7] = m_marketSummary.empty() ? "--" : m_marketSummary;
  }
  values[8] = FormatFreightDemand(live ? document.get() : nullptr);
  auto goods=FormatFreightGoods(live ? document.get() : nullptr);
  const std::string stateId=stateLive?std::to_string(int32_t(document->state)):"ironroad-state-unavailable";
  if(stateLive)goods=FormatStateFreightGoods(document.get(),document->state);
  // The post-load map move path is only reliable for heap strings (>=16 chars);
  // short SSO values arrived corrupted (R18). Pad short values with spaces.
  for (auto& value : values)
    if (value.size() < 16) value.resize(16, ' ');
  {
    LockGuard lock(m_publishMutex);
    m_pendingPublishFrame=(live || stateLive)?frame:nullptr;
    m_pendingPublishApplied=status.applied;
    if (values == m_lastPublished && goods == m_lastGoods && stateId==m_lastStateId) return;
    m_lastStateId=stateId;m_pendingStateId=stateId;
    m_pendingStateDocument=stateLive?document:nullptr;
    m_pendingSortDocument=(live || stateLive)?document:nullptr;
    m_lastPublished = values;
    m_lastGoods=goods;
    m_pendingGoods=std::move(goods);
    m_pendingPublish = values;
    if (m_publishPending) return;
    m_publishPending = true;
  }
  if (m_hwnd) PostMessageW(m_hwnd, WM_APP + 0x51, 0, 0);
}

static bool ReadEconomyField(uint64_t address, void* out, size_t size) {
  SIZE_T copied = 0;
  return address >= 0x10000 && size <= UINT64_MAX - address &&
      ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), out, size, &copied) &&
      copied == size;
}

void __fastcall Overlay::StateUpdateAccessAndImpactThunk(void* stateMarketData) {
  using FnUpdateAccess = void(__fastcall*)(void*);
  auto& self = Instance();
  auto* orig = reinterpret_cast<FnUpdateAccess>(g_origStateUpdateAccessAndImpactSlot.LoadAcquire());
  if (orig) orig(stateMarketData);
  try {
    if (!self.m_economyHooksInstalled.load()) return;
    const auto plan = self.m_economyWrites.CurrentPlan(self.m_economyWorld, self.m_snapshotMailbox);
    if (!plan || !plan->priceWriteEnabled || !Game::Instance().Ready() || !stateMarketData) return;
    if (v3::v3mf_bridge::IsHostBlockedByMultiplayer()) {
      self.m_economyWrites.RevokeSession(self.m_economyClock, plan);
      return;
    }
    const uint64_t module = reinterpret_cast<uint64_t>(Game::Instance().Base());
    const uint64_t smd = reinterpret_cast<uint64_t>(stateMarketData);
    const GoodsMemoryReader directRead = ReadEconomyField;
    uint32_t stateId = UINT32_MAX;
    if (!self.m_economyWrites.ValidateWriteTarget(plan, self.m_economyClock, directRead, module, smd, &stateId)) return;
    const auto raw = ReadLivePriceImpact(directRead, smd - 0x18, plan->priceImpactModId);
    if (!raw) return;
    if ((smd & 7) != 0) return;
    if (self.m_economyWrites.CommitPrice(plan, self.m_economyWorld, self.m_snapshotMailbox,
                                         stateId, *raw, *reinterpret_cast<int64_t*>(smd + 0x48)))
      self.m_priceWriteCalls.fetch_add(1, std::memory_order_relaxed);
  } catch (const std::bad_alloc&) {
    V3_WARN("price tracking unavailable; skipping write");
  } catch (...) {
  }
}

void __fastcall Overlay::StateRebuildOrdersThunk(void* stateMarketData, uint8_t flag) {
  using FnRebuildOrders = void(__fastcall*)(void*, uint8_t);
  using FnGoodsCounterAdd = void(__fastcall*)(void*, const void*, int64_t);
  auto& self = Instance();
  auto* orig = reinterpret_cast<FnRebuildOrders>(g_origStateRebuildOrdersSlot.LoadAcquire());
  if (orig) orig(stateMarketData, flag);
  try {
    if (!self.m_economyHooksInstalled.load()) return;
    const auto plan = self.m_economyWrites.CurrentPlan(self.m_economyWorld, self.m_snapshotMailbox);
    if (!plan || !plan->settleWriteEnabled || plan->transportationGoodId == UINT32_MAX ||
        !Game::Instance().Ready() || !stateMarketData) return;
    if (v3::v3mf_bridge::IsHostBlockedByMultiplayer()) {
      self.m_economyWrites.RevokeSession(self.m_economyClock, plan);
      return;
    }
    const uint64_t module = reinterpret_cast<uint64_t>(Game::Instance().Base());
    const uint64_t smd = reinterpret_cast<uint64_t>(stateMarketData);
    const GoodsMemoryReader directRead = ReadEconomyField;
    uint32_t stateId = UINT32_MAX;
    if (!self.m_economyWrites.ValidateWriteTarget(plan, self.m_economyClock, directRead, module, smd, &stateId)) return;
    const auto it = plan->states.find(stateId);
    if (it == plan->states.end() || it->second.settledTransportFixed <= 0) return;
    const auto injectFixed = LiveTransportOrderFixed(directRead, smd - 0x18, plan->goodCount,
                                                      plan->transportationGoodId, it->second);
    if (injectFixed <= 0) return;
    struct GoodIdStub {
      uint64_t pad0 = 0;
      uint64_t pad1 = 0;
      int32_t id = 0;
      int32_t pad2 = 0;
    } stub{0, 0, static_cast<int32_t>(plan->transportationGoodId), 0};
    auto* addCounter = reinterpret_cast<FnGoodsCounterAdd>(module + kRvaGoodsCounterAdd);
    if (self.m_economyWrites.CommitTransport(plan, self.m_economyWorld, self.m_snapshotMailbox, [&] {
          addCounter(reinterpret_cast<void*>(smd + 0x258), &stub, injectFixed);
          addCounter(reinterpret_cast<void*>(smd + 0x68), &stub, injectFixed);
        })) self.m_settleWriteCalls.fetch_add(1, std::memory_order_relaxed);
  } catch (...) {
  }
}

void Overlay::EnsureEconomyWriteHooks() {
  static std::mutex installMutex;
  std::lock_guard<std::mutex> lock(installMutex);
  if (m_economyHooksInstalled || !Game::Instance().Ready() || !Game::Instance().Base()) return;
  uint8_t* base = Game::Instance().Base();
  auto* targetAccess = base + kRvaStateUpdateAccessAndImpact;
  auto* targetOrders = base + kRvaStateRebuildOrders;
  // A concurrent callback can still hold its trampoline after disable. Keep it for retries.
  std::string err;
  auto ensureInstalled = [&](const char* name, void* target, void* thunk,
                             v3::map_overlay::PersistentRawHookSlot& slot, std::atomic<void*>& mirror) {
    if (!v3::hooks::Install(name, target, thunk, slot.RawSlotAddress(), v3::hooks::Kind::Raw, &err)) return false;
    mirror.store(slot.LoadAcquire());
    return true;
  };
  if (!ensureInstalled("state_update_access_and_impact", targetAccess,
                       reinterpret_cast<void*>(&Overlay::StateUpdateAccessAndImpactThunk),
                       g_origStateUpdateAccessAndImpactSlot, m_origStateUpdateAccessAndImpact)) {
    V3_WARN("failed to enable StateUpdateAccessAndImpact hook: %s", err.c_str());
    return;
  }
  if (!ensureInstalled("state_rebuild_orders", targetOrders,
                       reinterpret_cast<void*>(&Overlay::StateRebuildOrdersThunk),
                       g_origStateRebuildOrdersSlot, m_origStateRebuildOrders)) {
    std::string rollbackErr;
    const bool rolledBack = v3::hooks::Disable(targetAccess, &rollbackErr);
    V3_WARN("failed to enable StateRebuildOrders hook (%s); price rollback=%d (%s)",
            err.c_str(), int(rolledBack), rollbackErr.c_str());
    return;
  }
  m_economyHooksInstalled = true;
  V3_INFO("installed controlled economy write hooks at %p and %p", targetAccess, targetOrders);
}

void Overlay::ResetCaptureSidecarState() {
  ResetShadowWeeks();
  LockGuard lock(m_precomputedMutex);
  m_lastNativeCaptureError.clear();
}

void Overlay::ResetShadowWeeks() {
  v3::v3mf_bridge::ClearShadowValuation();
  std::lock_guard<std::mutex> lock(m_sidecarQueueMutex);
  if (!m_sidecarWorld) return;
  ++m_sidecarEpoch;
  m_sidecarWorld = 0;
  m_sidecarQueue.clear();
  m_sidecarQueueCv.notify_all();
}

void Overlay::EnqueueShadowWeek(const std::shared_ptr<const EconomySnapshot>& snapshot, uint32_t hour,
                                uint64_t generation, std::map<uint32_t, double> la) noexcept {
  try {
    std::unique_lock<std::mutex> lock(m_sidecarQueueMutex);
    uint64_t current = 0;
    m_economyWrites.Configuration(current);
    if (m_sidecarStopping || snapshot->world != m_economyWorld.load() || current != generation) return;
    if (m_sidecarWorld != snapshot->world || hour < m_sidecarLastHour) {
      ++m_sidecarEpoch;
      m_sidecarQueue.clear();
    } else if (hour / 168 == m_sidecarLastHour / 168) {
      m_sidecarLastHour = hour;
      return;
    }
    if (!m_sidecarThread.joinable())
      m_sidecarThread = std::thread([this] { SidecarWriterLoop(); });
    // Non-blocking bounded queue: never stall the command thread on shadow I/O.
    // On overload, reset the read-only shadow epoch instead of silently skipping weeks.
    constexpr size_t kMaxQueuedShadowWeeks = 8;
    if (m_sidecarQueue.size() >= kMaxQueuedShadowWeeks) {
      static uint64_t lastDropWarnAt = 0;
      const uint64_t nowMs = GetTickCount64();
      if (!lastDropWarnAt || nowMs - lastDropWarnAt >= 5000) {
        lastDropWarnAt = nowMs;
        V3_WARN("shadow queue full (%zu/%zu); resetting read-only shadow epoch (native economy unaffected)",
                m_sidecarQueue.size(), kMaxQueuedShadowWeeks);
      }
      ++m_sidecarEpoch;
      m_sidecarQueue.clear();
    }
    if (!m_sidecarFirstWorld) m_sidecarFirstWorld = snapshot->world;
    m_sidecarQueue.push_back({snapshot, hour, m_sidecarEpoch.load(),
                              snapshot->world == m_sidecarFirstWorld, std::move(la)});
    m_sidecarWorld = snapshot->world;
    m_sidecarLastHour = hour;
    m_sidecarQueueCv.notify_one();
  } catch (...) {
    V3_WARN("shadow week unavailable, committed native plan retained");
  }
}

void Overlay::StopSidecarWriter() {
  std::thread worker;
  {
    std::lock_guard<std::mutex> lock(m_sidecarQueueMutex);
    m_sidecarStopping = true;
    m_sidecarQueue.clear();
    if (m_sidecarThread.joinable()) worker = std::move(m_sidecarThread);
  }
  m_sidecarQueueCv.notify_all();
  if (worker.joinable()) worker.join();
}

void Overlay::SidecarWriterLoop() {
  // Optional process-local binding for a single, explicitly identified campaign.
  // A second world in the same process must never inherit the first one's key.
  char campaign[129]{};
  const DWORD size = GetEnvironmentVariableA("V3_FREIGHT_SHADOW_CAMPAIGN", campaign, sizeof(campaign));
  if (size >= sizeof(campaign)) campaign[0] = 0;
  ShadowSession session;
  uint64_t epoch = 0;
  for (;;) {
    ShadowWeekJob job;
    {
      std::unique_lock<std::mutex> lock(m_sidecarQueueMutex);
      m_sidecarQueueCv.wait(lock, [&] {
        return m_sidecarStopping || epoch != m_sidecarEpoch.load() || !m_sidecarQueue.empty();
      });
      if (m_sidecarStopping) return;
      if (epoch != m_sidecarEpoch.load()) {
        epoch = m_sidecarEpoch.load();
        lock.unlock();
        session = {};
        continue;
      }
      job = std::move(m_sidecarQueue.front());
      m_sidecarQueue.pop_front();
    }
    try {
      const auto& snapshot = *job.snapshot;
      const auto key = job.firstWorld ? ShadowCampaignKey(snapshot, campaign) : std::string{};
      std::string error;
      const auto started = NowQpcUs();
      if (!session.Advance(snapshot, job.hour, m_shadowStore.get(), key, error)) {
        if (!error.empty()) V3_WARN("shadow week skipped: %s", error.c_str());
        continue;
      }
      if (job.epoch != m_sidecarEpoch.load() || snapshot.world != m_economyWorld.load()) continue;
      auto& state = session.state;
      state.previousLa = std::move(job.la);
      V3_INFO("shadow week (read-only): world=%llu week=%llu inventory=%zu transit=%zu contracts=%zu plan=%016llx model=%.2f ms",
              (unsigned long long)snapshot.world, (unsigned long long)state.weekIndex,
              state.inventory.size(), state.inTransit.size(), state.lockedContracts.size(),
              (unsigned long long)state.lastPlanDigest, double(NowQpcUs() - started) / 1000.0);
      if (m_shadowStore && !key.empty() && !m_shadowStore->SaveCheckpoint(key, state, &error))
        V3_WARN("shadow checkpoint unavailable: %s", error.c_str());
    } catch (...) {
      V3_WARN("shadow week failed, native economy unaffected");
    }
  }
}

void Overlay::RefreshEconomyWritePlan(const std::shared_ptr<const EconomySnapshot>& snapshot,
                                      const EconomySettings& settings, uint64_t generation,
                                      uint32_t gameHour,
                                      uint64_t* outFactsUs,
                                      uint64_t* outWritePlanUs,
                                      uint64_t* outSidecarUs,
                                      std::shared_ptr<const NativeTradeFacts>* outFacts) {
  if (outFactsUs) *outFactsUs = 0;
  if (outWritePlanUs) *outWritePlanUs = 0;
  if (outSidecarUs) *outSidecarUs = 0;
  if (outFacts) outFacts->reset();
  if (!m_economyHooksInstalled || !snapshot || !snapshot->nativeTrade ||
      snapshot->nativeTrade->stateCapacities.empty()) return;
  const auto& trade = *snapshot->nativeTrade;
  const auto& first = trade.stateCapacities.front();
  if (!first.world) return;
  const auto stale = [&] {
    return snapshot->world != m_economyWorld.load() ||
           snapshot->revision != m_snapshotMailbox.LatestRevision();
  };
  // Only owned data is used here. Finish at the command boundary so WM_TIMER,
  // frame rate and worker completion order never decide which plan takes effect.
  std::string why;
  const uint64_t factsStartUs = NowQpcUs();
  auto factsOpt = BuildNativeTradeFacts(*snapshot, stale, &why);
  const uint64_t factsDoneUs = NowQpcUs();
  if (outFactsUs && factsDoneUs >= factsStartUs) *outFactsUs = factsDoneUs - factsStartUs;
  if (!factsOpt || !factsOpt->capacity || stale()) {
    if (!why.empty()) V3_WARN("economy plan unavailable: %s", why.c_str());
    return;
  }
  auto facts = std::make_shared<NativeTradeFacts>(std::move(*factsOpt));
  if (outFacts) *outFacts = facts;
  uint32_t transGoodId = UINT32_MAX;
  for (const auto& g : snapshot->goods) {
    if (g.key == "transportation") { transGoodId = g.id; break; }
  }
  auto plan = std::make_shared<EconomyWritePlan>(BuildEconomyWritePlan(
      snapshot->world, first.world, snapshot->revision, trade.capacityParams, *facts->capacity,
      first.priceImpactModId, transGoodId, settings.economyBeta > 0, settings.economySettle));
  plan->goodCount = static_cast<uint32_t>(snapshot->goods.size());
  std::map<uint32_t,double> la;
  for (const auto& [id, st] : facts->capacity->states) la.emplace(id, st.dampedLa);
  NativeBuyerShares committedShares = facts->domestic ? facts->domestic->buyerShares : NativeBuyerShares{};
  if (stale() || !m_economyWrites.SetPlan(plan, generation)) return;
  m_economyClock.Commit(la, committedShares);
  const uint64_t planDoneUs = NowQpcUs();
  if (outWritePlanUs && planDoneUs >= factsDoneUs) *outWritePlanUs = planDoneUs - factsDoneUs;
  uint32_t plannedStates = 0, limited = 0, unknownPrice = 0;
  // Compare ordered, applied plan fields across speeds, never pointer values or padding.
  uint64_t digest = 14695981039346656037ull;
  const auto mix = [&](uint64_t v) { digest = (digest ^ v) * 1099511628211ull; };
  double totalPlannedFixed = 0;
  for (const auto& [sid, e] : plan->states) {
    mix(sid); mix(e.priceDeltaFixed); mix(e.floorImpactFixed); mix(e.priceImpactUnreliable);
    mix(e.settledTransportFixed); mix(e.transitTransportFixed); mix(e.transportLimited);
    if (e.priceImpactUnreliable) ++unknownPrice;
    if (e.settledTransportFixed > 0) { ++plannedStates; totalPlannedFixed += e.settledTransportFixed; }
    if (e.transportLimited) ++limited;
  }
  size_t verified = 0, detours = 0;
  for (const auto& row : facts->domesticCarriage) {
    if (!row.flow) continue;
    ++verified;
    if (row.detourFreight > 0) ++detours;
  }
  V3_INFO("economy write plan active: world=%llu rev=%llu price=%d(beta=%.2f) settle=%d states=%zu planned_states=%u d_trans_planned=%.2f limited=%u price_unknown=%u routes=%zu/%zu detours=%zu plan=%016llx",
          (unsigned long long)plan->world, (unsigned long long)plan->revision,
          int(plan->priceWriteEnabled), plan->beta,
          int(plan->settleWriteEnabled), plan->states.size(),
          plannedStates, double(totalPlannedFixed) / 100000.0, limited, unknownPrice,
          verified, facts->domesticCarriage.size(), detours, (unsigned long long)digest);
  const uint64_t scStartUs = NowQpcUs();
  EnqueueShadowWeek(snapshot, gameHour, generation, std::move(la));
  if (outSidecarUs) *outSidecarUs = NowQpcUs() - scStartUs;
  // Keep the shadow ledger out of the applied-plan digest and both write hooks.
  if(facts->domestic){
    digest=14695981039346656037ull;
    size_t quoted=0,noShare=0,unknownRoute=0,empty=0;
    __int128 paid=0,received=0,buyerFees=0,sellerFees=0;
    for(size_t i=0;i<facts->domesticCarriage.size();++i){
      const auto& s=facts->domestic->allocation.shipments[i];
      const auto& row=facts->domesticCarriage[i];
      const auto& q=row.estimate;
      mix(s.market);mix(s.good);mix(s.source);mix(s.destination);mix(bool(q));
      if(!q){
        if(facts->domestic->buyerShareFixed[i]<0)++noShare;
        else if(!row.flow)++unknownRoute;
        else if(!row.primaryFreight && !row.detourFreight)++empty;
        continue;
      }
      ++quoted;
      mix(q->quantityMilli);mix(q->goodsFixed);mix(q->buyerFeeFixed);mix(q->sellerFeeFixed);
      paid+=q->buyerPaidFixed;received+=q->sellerReceivedFixed;
      buyerFees+=q->buyerFeeFixed;sellerFees+=q->sellerFeeFixed;
    }
    const auto& qs = facts->domesticQuoteSummary;
    V3_INFO("domestic estimate: quoted=%zu/%zu mixed=%u estimated=%u paid=%.5f received=%.5f buyer_fee=%.5f seller_fee=%.5f balanced=%d digest=%016llx no_share=%zu unknown_route=%zu empty=%zu unpriced=%u frac=%u rem_milli=%.3f",
        quoted,facts->domesticCarriage.size(),qs.mixedCount,qs.estimatedCount,
        double(paid)/100000,double(received)/100000,
        double(buyerFees)/100000,double(sellerFees)/100000,int(paid-received==buyerFees+sellerFees),(unsigned long long)digest,
        noShare,unknownRoute,empty,qs.skippedUnpriced,
        qs.skippedFractional,double(qs.remainderMilli));
  }
}

void Overlay::HandleDestroyNativeWorld(void* nativeWorld) noexcept {
  // Decoupled from render-thread arrow pool: only advances economy epoch and posts
  // atomic control-plane invalidation to m_mapOverlayAdapter (never touches m_slots).
  try {
    const auto world = m_snapshotMailbox.RetireWorld(reinterpret_cast<uint64_t>(nativeWorld), m_economyWorld);
    if (world) {
      m_lastDestroyRetiredWorldEpoch.store(world, std::memory_order_release);
      m_economyClock.Reset();
      m_economyWrites.Clear();
      ResetCaptureSidecarState();
      PublishNativeLogisticsSort(nullptr);
      m_nativeRecoveryStatusDirty.store(true, std::memory_order_release);
      if (m_mapOverlayAdapter) {
        m_mapOverlayAdapter->OnDestroyNativeWorld(reinterpret_cast<uint64_t>(nativeWorld), world);
      }
      V3_INFO("native world retirement event: thread=%lu next world=%llu; source retired before original destruction",
              GetCurrentThreadId(), (unsigned long long)world);
    }
  } catch (...) {
    const uint64_t world = ++m_economyWorld;
    m_lastDestroyRetiredWorldEpoch.store(world, std::memory_order_release);
    m_snapshotMailbox.Retire();
    m_economyClock.Reset();
    m_economyWrites.Clear();
    ResetCaptureSidecarState();
    PublishNativeLogisticsSort(nullptr);
    if (m_mapOverlayAdapter) {
      m_mapOverlayAdapter->OnDestroyNativeWorld(reinterpret_cast<uint64_t>(nativeWorld), world);
    }
    V3_WARN("native world retirement handoff failed; old requests discarded");
  }
}

void __fastcall Overlay::DestroyNativeWorldThunk(void* nativeWorld) {
  Instance().HandleDestroyNativeWorld(nativeWorld);
  auto* orig = reinterpret_cast<void(__fastcall*)(void*)>(g_origDestroyNativeWorldSlot.LoadAcquire());
  if (orig) orig(nativeWorld);
}
#ifdef FREIGHT_V3MF_PLUGIN
void Overlay::DestroyNativeWorldSafePre(V3MF_HookCall* call) {
  if (!call) return;
  Instance().HandleDestroyNativeWorld(reinterpret_cast<void*>(call->args[0]));
}
#endif

void __fastcall Overlay::AccessScopeEndThunk(void* scope) {
  auto& o = Instance();
  try {
    const uint64_t caller = reinterpret_cast<uint64_t>(__builtin_return_address(0)) -
        reinterpret_cast<uint64_t>(Game::Instance().Base());
    if (caller == kRvaCommandScopeReturn && o.m_nativeCaptureHooked.load()) {
      try { o.CopyAtNativeScopeEnd(caller); }
      catch (const std::exception& e) { o.m_economyClock.Retry(); o.m_economyWrites.Clear(); V3_WARN("completed command copy failed: %s", e.what()); }
      catch (...) { o.m_economyClock.Retry(); o.m_economyWrites.Clear(); V3_WARN("completed command copy failed"); }
    }
  } catch (...) {
  }
  auto* orig = reinterpret_cast<void(__fastcall*)(void*)>(g_origAccessScopeEndSlot.LoadAcquire());
  if (orig) orig(scope);
}

void Overlay::RequestNativeSnapshot(bool refresh) {
  if(!m_nativeCaptureHooked.load())return;
  const auto requested=m_snapshotMailbox.Pending();
  if(!refresh && requested && requested->world>=m_economyWorld.load())return;
  auto request=std::make_shared<NativeCaptureRequest>();
  request->world=m_economyWorld.load();request->revision=++m_economyRevision;
  request->marketOverride=m_settings.marketOverride>0?uint32_t(m_settings.marketOverride):0;
  m_snapshotMailbox.Ensure(std::move(request), refresh);
}

void Overlay::CopyAtNativeScopeEnd(uint64_t caller) {
  auto request=m_snapshotMailbox.Pending();if(!request)return;
  const auto base=reinterpret_cast<uint64_t>(Game::Instance().Base());
  const GoodsMemoryReader memory=[](uint64_t address,void* out,size_t size){
    SIZE_T copied=0;return address && size<=UINT64_MAX-address &&
        ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),out,size,&copied) && copied==size;
  };
  const uint64_t tls=__readgsqword(0x58);
  const auto access=ObserveNativeAccess(memory,base,tls);
  if(!access || access->phase!=4){
    m_economyWrites.RevokeSession(m_economyClock);
    ResetShadowWeeks();
    return;
  }
  if(!IsNativeCapturePoint(caller,*access))return;
  const uint64_t world=m_snapshotMailbox.BindSource(*access,m_economyWorld);
  if(!world)return;
  if(request->world!=world) {
    auto replacement=std::make_shared<NativeCaptureRequest>(*request);
    replacement->world=world;replacement->revision=++m_economyRevision;
    request=m_snapshotMailbox.Ensure(std::move(replacement));
    if(!request || request->world!=m_economyWorld.load())return;
    V3_INFO("native snapshot source bound before copy: world=%llu",(unsigned long long)request->world);
  }
  const auto start=GetTickCount64();std::string why;
  uint64_t generation=0;
  const auto config=m_economyWrites.Configuration(generation);
  const bool hostBlocksWrite = v3::v3mf_bridge::IsHostBlockedByMultiplayer();
  const bool active=!hostBlocksWrite && m_economyHooksInstalled.load() &&
      (config.economyBeta>0 || config.economySettle) &&
      ValidateEconomySession(memory,base,access->world);
  if(!active){
    m_economyWrites.RevokeSession(m_economyClock);
    ResetShadowWeeks();
  }
  const bool due=active ? m_economyClock.Begin(world,request->revision,access->date) :
      NativeCaptureDue(access->paused,m_lastNativeCommandPaused.load(),
                                  request->world,m_lastNativeAttemptWorld.load(),
                                  request->revision,m_lastNativeRequestRevision.load(),
                                  start,m_lastNativeAttemptAt.load(),m_lastNativeAttemptPublished.load());
  m_lastNativeCommandPaused.store(access->paused);
  if(!due)return;
  // Count from completion even if decoding throws or publication is rejected.
  m_lastNativeAttemptAt.store(start);
  m_lastNativeAttemptPublished.store(false);
  m_lastNativeAttemptWorld.store(request->world);
  m_lastNativeRequestRevision.store(request->revision);
  struct FinishAttempt {
    std::atomic<uint64_t>& at;
    ~FinishAttempt(){at.store(GetTickCount64());}
  } finish{m_lastNativeAttemptAt};
  const uint64_t revision=++m_economyRevision;
  const uint64_t totalStartUs=NowQpcUs();
  // Attach owned inputs before freezing the trade snapshot. Never clone its route tables on the UI thread.
  NativeCaptureRequest inputs=*request;
  inputs.capacityParams=config.CapacityParams();
  if(active){
    inputs.previousLa=m_economyClock.Previous();
    inputs.previousShares=m_economyClock.PreviousShares();
  }
  NativeSnapshotTiming snapTiming{};
  auto copy=CopyNativeSnapshot(memory,base,tls,caller,std::move(inputs),revision,[&]{
    return m_snapshotMailbox.Current(request) && request->world==m_economyWorld.load();
  },&why,[](uint64_t worldMarket,uint32_t source,uint32_t destination,uint64_t country){
    return Game::Instance().SelectTradePath(worldMarket,source,destination,country);
  },{},nullptr,[](uint64_t state){return Game::Instance().WorldMarketHub(state);},&snapTiming);
  if(!copy){
    m_snapshotMailbox.Fail(request,revision,why);
    bool logErr=false;
    {
      LockGuard lock(m_precomputedMutex);
      if(m_snapshotMailbox.Current(request) && why!=m_lastNativeCaptureError){
        m_lastNativeCaptureError=why;logErr=true;
      }
    }
    if(logErr)V3_WARN("completed command snapshot pending: %s",why.c_str());
    return;
  }
  const uint64_t copyDoneUs=NowQpcUs();
  uint64_t factsUs=0, writePlanUs=0, sidecarUs=0, restoreStartUs=0, restoreDoneUs=0;
  if(m_snapshotMailbox.Publish(request,copy,[&]{
    restoreStartUs=NowQpcUs();
    PriceRestoreStats restoreStats{};
    size_t restored = 0;
    if (v3::v3mf_bridge::IsHostBlockedByMultiplayer()) {
      restoreStats.refusedSession = 1;
      m_economyWrites.RevokeSession(m_economyClock);
    } else {
      restored = m_economyWrites.RestorePrices(memory, base, m_economyWorld, access->world,
                                               copy->snapshot->nativeTrade->stateCapacities,
                                               &restoreStats);
    }
    restoreDoneUs=NowQpcUs();
    if (restored || restoreStats.skippedUnreliable || restoreStats.missingState ||
        restoreStats.casFailed || restoreStats.refusedSession) {
      V3_INFO("controlled price restore: restored=%zu skipped_unreliable=%zu missing=%zu cas_failed=%zu refused_session=%zu",
              restored, restoreStats.skippedUnreliable, restoreStats.missingState,
              restoreStats.casFailed, restoreStats.refusedSession);
    }
    if(active && NativeCaptureMatches(*copy,*access,world,m_snapshotMailbox.LatestRevision(),
                                     ReadNativeStateObject(memory,base,copy->anchorId)))
      RefreshEconomyWritePlan(copy->snapshot,config,generation,copy->identity.date,
                              &factsUs,&writePlanUs,&sidecarUs,&copy->facts);
  })) {
    m_lastNativeAttemptPublished.store(true);
    const uint64_t totalDoneUs=NowQpcUs();
    const double totalMs=totalDoneUs>=totalStartUs?double(totalDoneUs-totalStartUs)/1000.0:0.0;
    const double captureMs=copyDoneUs>=totalStartUs?double(copyDoneUs-totalStartUs)/1000.0:0.0;
    const double restoreMs=restoreDoneUs>=restoreStartUs?double(restoreDoneUs-restoreStartUs)/1000.0:0.0;
    const NativeTradeTiming ft=copy->facts?copy->facts->timing:NativeTradeTiming{};
    V3_INFO("native snapshot copied: thread=%lu world=%llu revision=%llu date=%u states=%zu goods=%zu total=%.2f ms capture=%.2f ms (goods=%.2f states=%.2f world=%.2f splines=%.2f domestic=%.2f sea=%.2f cap=%.2f verify=%.2f) restore=%.2f ms plan=%.2f ms (model=%.2f alloc=%.2f cap=%.2f reroute=%.2f quote=%.2f shadow=%.2f) writeplan=%.2f ms sidecar=%.2f ms",
        GetCurrentThreadId(),(unsigned long long)request->world,(unsigned long long)revision,
        copy->identity.date,copy->states.size(),copy->catalog.goods.size(),totalMs,captureMs,
        double(snapTiming.goodsUs)/1000.0,double(snapTiming.statesUs)/1000.0,
        double(snapTiming.worldTradeUs)/1000.0,double(snapTiming.splinesUs)/1000.0,
        double(snapTiming.domesticUs)/1000.0,double(snapTiming.seaGeoUs)/1000.0,
        double(snapTiming.capacitiesUs)/1000.0,double(snapTiming.verifyUs)/1000.0,
        restoreMs,double(factsUs)/1000.0,
        double(ft.domesticModelUs)/1000.0,double(ft.allocateUs)/1000.0,
        double(ft.capacityUs)/1000.0,double(ft.rerouteUs)/1000.0,
        double(ft.quoteUs)/1000.0,double(ft.shadowUs)/1000.0,
        double(writePlanUs)/1000.0,double(sidecarUs)/1000.0);
    const auto& trade=*copy->snapshot->nativeTrade;
    size_t destinations=0,alternatives=0,selected=0;
    for(const auto& group:trade.groups)for(const auto& dest:group.destinations){
      ++destinations;alternatives+=dest.candidates.size();selected+=dest.selected.has_value();
    }
    const auto peerChoices=std::count_if(trade.statePairs.begin(),trade.statePairs.end(),
        [](const auto& pair){return pair.selectedPath.has_value();});
    V3_INFO("native trade copied: world=%llu revision=%llu groups=%zu destinations=%zu alternatives=%zu selected=%zu pairs=%zu straits=%zu peer_choices=%zu grouped_check=%d",
        (unsigned long long)request->world,(unsigned long long)revision,trade.groups.size(),destinations,
        alternatives,selected,trade.statePairs.size(),trade.straits.size(),size_t(peerChoices),int(trade.hasGroupedExports));
    const auto& geometry=*trade.geometry;
    V3_INFO("native spline geometry copied: map=%ux%u points=%zu segments=%zu connections=%zu",
        geometry.width,geometry.height,geometry.points.size(),geometry.strips.size(),geometry.connections.size());
    const auto& sea=*trade.seaGeography;
    V3_INFO("native sea geography copied: definitions=%zu referenced_provinces=%zu states=%zu",
        sea.definitions.size(),sea.provinces.size(),sea.states.size());
  }
}

void Overlay::CollectRealEconomy() {
  if(!m_settings.nativeVariables || !Game::Instance().Ready() ||
     !m_nativeCaptureHooked.load() || !m_hwnd ||
     GetWindowThreadProcessId(m_hwnd,nullptr)!=GetCurrentThreadId())return;
  CheckWorldLifecycle(true);
  const auto base=Game::Instance().Base();if(!base)return;
  const GoodsMemoryReader memory=[](uint64_t address,void* out,size_t size){
    SIZE_T copied=0;return address && size<=UINT64_MAX-address &&
        ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),out,size,&copied) && copied==size;
  };
  const auto phase=DecodeNativeMarketPanel(memory,reinterpret_cast<uint64_t>(base));
  if(!phase.available || !phase.ingame)return;
  const auto error=m_snapshotMailbox.TakeError();
  if(!error.empty()) {
    // A failed publication already invalidated its revision. A later plan may be live.
    m_goodsMetadataUnavailable.store(true);
    if(m_logisticsSession)m_nativeMarketOwner.Close(*m_logisticsSession);
    if(m_logisticsSession)m_nativeStateOwner.Close(*m_logisticsSession);
    m_nativeStateRoster={};m_nativeMarketOwner.Reset();
    m_realMarketIds.clear();m_realGoodsByKey.clear();m_hoverVariableKeys.clear();PublishLogisticsDocument(nullptr);
  }
  auto capture=m_snapshotMailbox.Take();
  if(!capture){RequestNativeSnapshot();return;}
  const auto identity=ObserveNativeAccess(memory,reinterpret_cast<uint64_t>(base),__readgsqword(0x58));
  const auto snapshot=capture->snapshot;
  const auto anchor=ReadNativeStateObject(memory,reinterpret_cast<uint64_t>(base),capture->anchorId);
  if(!identity || !NativeCaptureMatches(*capture,*identity,m_economyWorld.load(),m_snapshotMailbox.LatestRevision(),anchor)){
    V3_INFO("native snapshot handoff rejected: retired source identity");RequestNativeSnapshot();return;
  }
  uint64_t generation = 0;
  const auto config = m_economyWrites.Configuration(generation);
  // The settings owner already requested a replacement. A late UI handoff must not retire it.
  if (!snapshot->nativeTrade || snapshot->nativeTrade->capacityParams != config.CapacityParams()) return;
  const auto& catalog=capture->catalog;
  const int states=int(capture->states.size());
  std::map<uint32_t,int> marketCounts;
  for(const auto& state:capture->states)++marketCounts[state.market];
  m_economyAnchorId=capture->anchorId;m_economyAnchor=reinterpret_cast<void*>(capture->anchor);
  V3_INFO("native snapshot UI handoff: thread=%lu world=%llu revision=%llu states=%d orders=%zu",
      GetCurrentThreadId(),(unsigned long long)snapshot->world,(unsigned long long)snapshot->revision,
      states,snapshot->orders.size());
  m_goodsMetadataUnavailable.store(false);
  const auto localGoods = std::count_if(snapshot->goods.begin(), snapshot->goods.end(),
                                      [](const auto& g) { return g.localOnly; });
  const auto nontradeable = std::count_if(snapshot->goods.begin(), snapshot->goods.end(),
                                        [](const auto& g) { return !g.tradeable && !g.localOnly; });
  V3_INFO("real goods metadata catalog=%zu observed=%zu local=%zu nontradeable=%zu thread=%lu",
          catalog.goods.size(), snapshot->goods.size(), size_t(localGoods), size_t(nontradeable),
          GetCurrentThreadId());
  m_economyCollected = true;
  V3_INFO("real economy collected states=%d orders=%zu goods=%zu", states,
          snapshot->orders.size(), snapshot->goods.size());
  uint32_t primaryMarket = 0;
  m_realMarketIds.clear();
  for (const auto& [market, count] : marketCounts) m_realMarketIds.insert(market);
  m_realGoodsByKey.clear();
  m_hoverVariableKeys.clear();
  for (const auto& good : snapshot->goods) {
    m_realGoodsByKey.emplace(good.key,good.id);
    m_hoverVariableKeys.push_back("ironroad_market_hover_"+good.key);
  }
  int primaryCount = 0;
  for (const auto& [market, count] : marketCounts)
    if (count > primaryCount) {
      primaryCount = count;
      primaryMarket = market;
    }
  if (m_settings.marketOverride > 0 && marketCounts.count(m_settings.marketOverride)) {
    primaryMarket = static_cast<uint32_t>(m_settings.marketOverride);
    primaryCount = marketCounts[primaryMarket];
  }
  std::vector<std::pair<int, uint32_t>> topMarkets;
  for (const auto& [market, count] : marketCounts)
    topMarkets.push_back({count, market});
  std::sort(topMarkets.rbegin(), topMarkets.rend());
  std::string topText;
  for (size_t i = 0; i < topMarkets.size() && i < 3; ++i)
    topText += std::to_string(topMarkets[i].second) + ":" +
               std::to_string(topMarkets[i].first) + " ";
  {
    std::string summary;
    for (size_t i = 0; i < topMarkets.size() && i < 5; ++i) {
      summary += std::to_string(topMarkets[i].second) + ":" +
                 std::to_string(topMarkets[i].first);
      summary += (i + 1 < topMarkets.size() && i + 1 < 5) ? " " : "";
    }
    std::lock_guard<std::mutex> lock(m_marketSummaryMutex);
    m_marketSummary = std::move(summary);
  }
  V3_INFO("real economy markets=%zu primary=%u states=%d top=%s", marketCounts.size(),
          primaryMarket, primaryCount, topText.c_str());
  {
    // Full id list so the snapshot side of the market-identity question is on
    // record in the log instead of only the top three.
    std::vector<uint32_t> ids;
    ids.reserve(marketCounts.size());
    for (const auto& [market, count] : marketCounts) ids.push_back(market);
    std::sort(ids.begin(), ids.end());
    std::string list;
    for (size_t i = 0; i < ids.size(); ++i) {
      list += std::to_string(ids[i]);
      if (i + 1 < ids.size()) list += ' ';
    }
    V3_INFO("real economy market ids: %s", list.c_str());
  }
  if (m_settings.probeRegistry && kNativeDiagnosticsVerified) {
    static std::atomic<bool> dumpedRegistry{false};
    if (!dumpedRegistry.exchange(true)) {
      const uintptr_t registry = reinterpret_cast<uintptr_t>(base) + 0x59FD648;
      if (PointerReadable(reinterpret_cast<const void*>(registry), 0x10)) {
        auto* data = *reinterpret_cast<uint8_t**>(registry);
        const int sizeA = *reinterpret_cast<int*>(registry + 0x08);
        const int sizeB = *reinterpret_cast<int*>(registry + 0x0C);
        uint64_t h[4]{};
        std::memcpy(h, reinterpret_cast<const void*>(registry), sizeof(h));
        V3_INFO("script registry hdr=%llx %llx %llx %llx data=%p sizeA=%d sizeB=%d",
                (unsigned long long)h[0], (unsigned long long)h[1],
                (unsigned long long)h[2], (unsigned long long)h[3], data, sizeA, sizeB);
        const int count = sizeA > 0 && sizeA < 2000 ? sizeA : sizeB;
        for (int i = 0; i < count && i < 400; ++i) {
          auto* entry = data + size_t(i) * 0x78;
          if (!PointerReadable(entry, 0x78)) break;
          auto* np = *reinterpret_cast<const char**>(entry + 0x40);
          const uint64_t ns = *reinterpret_cast<uint64_t*>(entry + 0x50);
          if (!np || ns == 0 || ns >= 64 || !PointerReadable(np, static_cast<size_t>(ns)))
            continue;
          std::string name(np, static_cast<size_t>(ns));
          if (i < 10)
            V3_INFO("script registry[%d] '%s' q20=%llx q30=%llx", i, name.c_str(),
                    (unsigned long long)*reinterpret_cast<uint64_t*>(entry + 0x20),
                    (unsigned long long)*reinterpret_cast<uint64_t*>(entry + 0x30));
          if (name.find("arket") == std::string::npos) continue;
          V3_INFO("script registry '%s' q20=%llx q28=%llx q30=%llx q38=%llx",
                  name.c_str(),
                  (unsigned long long)*reinterpret_cast<uint64_t*>(entry + 0x20),
                  (unsigned long long)*reinterpret_cast<uint64_t*>(entry + 0x28),
                  (unsigned long long)*reinterpret_cast<uint64_t*>(entry + 0x30),
                  (unsigned long long)*reinterpret_cast<uint64_t*>(entry + 0x38));
        }
      }
    }
  }
  if (m_settings.probeMarket) {
    const auto lookup=[&](uint32_t id){return reinterpret_cast<void*>(
        ReadNativeStateObject(memory,reinterpret_cast<uint64_t>(base),id));};
    // Historical field diagnostic only; field48 never selects a market.
    {
      std::map<uint64_t, int> counts;
      for (const auto& state : capture->states) {
        const auto id=state.id;
        void* s = lookup(id);
        if (!s) continue;
        uint64_t value=0;if(!memory(reinterpret_cast<uint64_t>(s)+0x48,&value,8))continue;
        ++counts[value];
      }
      std::vector<std::pair<int, uint64_t>> top;
      for (const auto& [v, n] : counts) top.push_back({n, v});
      std::sort(top.rbegin(), top.rend());
      std::string text;
      for (size_t i = 0; i < top.size() && i < 12; ++i)
        text += std::to_string(top[i].second) + ":" + std::to_string(top[i].first) + " ";
      V3_INFO("eco field48 distinct=%zu top=%s", counts.size(), text.c_str());
    }
    for (int id : {17, 19, 132}) {
      void* s = lookup(uint32_t(id));
      if (!s) continue;
      uint64_t w[64]{};
      if(!memory(reinterpret_cast<uint64_t>(s),w,sizeof(w)))continue;
      for (int i = 0; i < 64; i += 4)
        V3_INFO("eco state id=%d off=0x%02x %016llx %016llx %016llx %016llx", id, i * 8,
                (unsigned long long)w[i], (unsigned long long)w[i + 1],
                (unsigned long long)w[i + 2], (unsigned long long)w[i + 3]);
    }
    for (int id : {17, 19, 132, 350, 201, 205, 432, 436}) {
      void* s = lookup(uint32_t(id));
      if (!s) continue;
      uint64_t value=0;if(!memory(reinterpret_cast<uint64_t>(s)+0x48,&value,8))continue;
      V3_INFO("eco market id=%d market=%llu", id,
              (unsigned long long)value);
    }
    for (int id : {16, 17, 18, 132, 432, 205, 201, 350}) {
      void* s = lookup(uint32_t(id));
      if (!s) continue;
      for (int off : {0xC8, 0x78}) {
        uint64_t h[8]{};
        if(!memory(reinterpret_cast<uint64_t>(s)+off,h,sizeof(h)))continue;
        V3_INFO("eco container id=%d off=0x%x %016llx %016llx %016llx %016llx %016llx %016llx %016llx %016llx",
                id, off, (unsigned long long)h[0], (unsigned long long)h[1],
                (unsigned long long)h[2], (unsigned long long)h[3],
                (unsigned long long)h[4], (unsigned long long)h[5],
                (unsigned long long)h[6], (unsigned long long)h[7]);
      }
    }
  }
  PublishRealEconomy(snapshot,capture->laneAccessEpoch,capture->laneAccessGeneration,capture->facts);
}

void Overlay::CheckWorldLifecycle(bool force) {
  const auto world=m_economyWorld.load();
  if(m_uiEconomyWorld!=world){ApplyEconomyWorld(world,"native source changed");return;}
  if (!m_economyAnchor) return;
  if (!force && ++m_lifecycleTicks % 4) return;
  const auto base = Game::Instance().Base();
  if (!base) return;
  const GoodsMemoryReader read=[](uint64_t address,void* out,size_t size){
    SIZE_T copied=0;return address && size<=UINT64_MAX-address &&
      ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),out,size,&copied) && copied==size;
  };
  const auto state=ReadNativeStateObject(read,reinterpret_cast<uint64_t>(base),m_economyAnchorId);
  if(state && reinterpret_cast<void*>(state)==m_economyAnchor)return;
  // Losing one UI anchor does not establish a world change. The command owner binds the source.
  ApplyEconomyWorld(m_economyWorld.load(),"state anchor retired");
}

void Overlay::InvalidateEconomy(const char* why) {
  uint64_t expected=m_uiEconomyWorld;
  m_economyWorld.compare_exchange_strong(expected,m_uiEconomyWorld+1);
  ApplyEconomyWorld(m_economyWorld.load(),why);
}

void Overlay::ApplyEconomyWorld(uint64_t world,const char* why) {
  // A command may already have committed a plan for this world. The registry
  // rejects old worlds without a delayed UI reset clearing the new plan.
  // The pool is no longer ready for this world. Its render-side recovery must
  // verify retained registration/resources; never destruct or reconstruct it.
  m_uiEconomyWorld=world;
  RequestNativeSnapshot();
  V3_INFO("%s: invalidating economy snapshot, next world=%llu", why, (unsigned long long)world);
  m_economyCollected = false;
  m_economyAnchor = nullptr;
  if (m_logisticsSession) m_logisticsSession->ResetWorld();
  if (m_logisticsSession) m_nativeStateOwner.Close(*m_logisticsSession);
  m_nativeStateRoster={};
  m_nativeMarketOwner.Reset();
  m_realMarketIds.clear();
  m_realGoodsByKey.clear();
  m_hoverVariableKeys.clear();
  {
    std::lock_guard<std::mutex> lock(m_marketSummaryMutex);
    m_marketSummary.clear();
  }
  {
    LockGuard lock(m_precomputedMutex);
    m_lastNativeCaptureError.clear();
  }
  m_freightKey.store(0);
  if (m_mapOverlayAdapter) {
    m_mapOverlayAdapter->OnDestroyNativeWorld(0, world);
  }
  std::snprintf(m_lastResult, sizeof(m_lastResult), "idle");
  PublishLogisticsDocument(nullptr);
}

void Overlay::PollNativeMarketPanel() {
  if (!m_settings.nativeVariables || !m_logisticsSession || !m_hwnd || !Game::Instance().Ready() ||
      GetWindowThreadProcessId(m_hwnd,nullptr)!=GetCurrentThreadId()) return;
  if(m_uiEconomyWorld!=m_economyWorld.load())CheckWorldLifecycle(true);
  const auto reader=[](uint64_t address,void* out,size_t bytes) {
    if (!address || bytes>UINT64_MAX-address) return false;
    SIZE_T copied=0;
    return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),
                             out,bytes,&copied) && copied==bytes;
  };
  const auto panel=DecodeNativeMarketPanel(reader,reinterpret_cast<uint64_t>(Game::Instance().Base()));
  if (panel.available && !panel.ingame && m_economyAnchor)
    InvalidateEconomy("left game phase");
  const bool availabilityChanged=m_nativePanelUnavailable.exchange(!panel.available)!=!panel.available;
  const auto change=m_nativeMarketOwner.Update(*m_logisticsSession,panel,m_realMarketIds,
        !m_goodsMetadataUnavailable.load(),m_settings.marketOverride);
  const bool marketLogisticsActive=panel.available && panel.ingame && panel.marketOpen &&
      panel.tab=="ironroad_logistics";
  const bool transientPending=marketLogisticsActive && !panel.visibleGoods &&
      m_nativeMarketOwner.IsPendingFilter();
  const bool pending=marketLogisticsActive && !panel.visibleGoods && !transientPending;
  const bool filterPendingChanged=m_nativeFiltersPending.exchange(pending)!=pending;
  if (panel.error!=m_nativePanelError) {
    m_nativePanelError=panel.error;
    if (!panel.error.empty()) V3_WARN("native market panel/filter unavailable: %s",panel.error.c_str());
  }
  const auto statePanel=DecodeNativeStatePanel(reader,reinterpret_cast<uint64_t>(Game::Instance().Base()));
  const auto previousStateContext=m_nativeStateOwner.Context();
  const auto stateChange=m_nativeStateOwner.Update(*m_logisticsSession,statePanel,m_nativeStateRoster,
        !m_goodsMetadataUnavailable.load());
  if(previousStateContext!=m_nativeStateOwner.Context()){
    std::string error;
    bool wroteAny = false;
    bool ready=SetGuiVariable(Game::Instance().Base(),"ironroad_state_controls_id_v1","ironroad-state-unavailable",&error);
    wroteAny = wroteAny || ready;
    if (ready) {
      ready = SetGuiVariable(Game::Instance().Base(),"ironroad_state_context_v1",m_nativeStateOwner.Context(),&error);
      wroteAny = wroteAny || ready;
    }
    for(const auto& key:m_nativeStateOwner.FilterKeys())
      if(ready) {
        ready=SetGuiVariable(Game::Instance().Base(),key,m_nativeStateOwner.Context()+":all",&error);
        wroteAny = wroteAny || ready;
      }
    if(ready) {
      if (SetGuiVariable(Game::Instance().Base(),"ironroad_state_controls_id_v1",m_nativeStateOwner.ReadyId(),&error))
        wroteAny = true;
    }
    if (wroteAny) v3::v3mf_bridge::NotifyGuiDirty();
    if(!error.empty())V3_WARN("native state controls unavailable: %s",error.c_str());
  }
  // Diagnostic only (no view authorisation): the vanilla panel resolves its market
  // through the GUI registry, the snapshot groups states by state+0x48. Log both so
  // the two id spaces can be reconciled from evidence instead of assumption.
  {
    static uint32_t lastGuiMarket=UINT32_MAX, lastCandidate=UINT32_MAX;
    if (panel.available && panel.marketOpen &&
        (panel.market!=lastGuiMarket || panel.simulationMarket!=lastCandidate)) {
      lastGuiMarket=panel.market;lastCandidate=panel.simulationMarket;
      V3_INFO("native market identity gui=%u sim_candidate=%u in_snapshot=%d snapshot_markets=%zu",
              panel.market, panel.simulationMarket,
              int(m_realMarketIds.count(panel.simulationMarket)!=0), m_realMarketIds.size());
    }
  }
  const auto& context=m_nativeMarketOwner.Context();
  if (m_hoverContext!=context && (!m_hoverContext.empty() || context!="ironroad-hover-inactive")) {
    m_hoverContext=context;
    std::string error;
    const bool ctxOk = SetGuiVariable(Game::Instance().Base(),"ironroad_hover_context_v1",context,&error);
    m_hoverContextReady = ctxOk &&
        SetGuiVariable(Game::Instance().Base(),"ironroad_market_color_v1",context+":all",&error);
    if (ctxOk) v3::v3mf_bridge::NotifyGuiDirty();
    if (!m_hoverContextReady) V3_WARN("native hover context unavailable: %s",error.c_str());
  }
  auto variableKeys=m_nativeStateOwner.FilterKeys();
  if(marketLogisticsActive && m_hoverContextReady && context!="ironroad-hover-inactive"){
    variableKeys.insert(variableKeys.end(),m_hoverVariableKeys.begin(),m_hoverVariableKeys.end());
    variableKeys.push_back("ironroad_market_color_v1");
  }
  const auto variables=!variableKeys.empty()?ProbeGuiVariableKeys(Game::Instance().Base(),variableKeys):GuiVariableProbe{};
  const bool colorChanged=m_nativeMarketOwner.UpdateColor(*m_logisticsSession,variables);
  const bool hoverChanged=m_nativeMarketOwner.UpdateHover(*m_logisticsSession,variables,m_realGoodsByKey);
  const bool stateFilterChanged=m_nativeStateOwner.UpdateFilters(*m_logisticsSession,variables,m_realGoodsByKey);
  if (change.changed || stateChange.changed || stateFilterChanged || hoverChanged || colorChanged || availabilityChanged || filterPendingChanged) {
    const auto status=m_logisticsSession->Status();
    // A lower-priority panel change must not erase another owner's document.
    if ((change.changed || stateChange.changed || availabilityChanged || filterPendingChanged) &&
        (!status.active || IsNativeLogisticsOwner(status.owner))) PublishLogisticsDocument(nullptr);
    V3_INFO("native market owner %s panel=%u tab=%s reason=%s",
            change.changed ? (change.closed?"closed":"selected") : (hoverChanged?"hover":"state ready"),
            panel.market,panel.tab.c_str(),panel.error.c_str());
    if(stateChange.changed)V3_INFO("native state owner %s state=%u tab=%s reason=%s",
        stateChange.closed?"closed":"selected",statePanel.state,statePanel.tab.c_str(),statePanel.error.c_str());
    if(stateFilterChanged)V3_INFO("native state map filter changed state=%u",statePanel.state);
    if(colorChanged)V3_INFO("native market color mode changed market=%u",panel.market);
  }
  if (auto document=m_logisticsSession->Poll()) PublishLogisticsDocument(std::move(document));
}

void Overlay::PollHideFlows() {
  if (!m_settings.nativeVariables || !Game::Instance().Ready()) return;
  const auto base = Game::Instance().Base();
  if (!base) return;
  const auto probe = ProbeGuiVariableKeys(base,{"ironroad_hide_flows"});
  bool hide = false;
  for (const auto& entry : probe.entries) {
    if (entry.key == "ironroad_hide_flows") {
      hide = true;
      break;
    }
  }
  const bool previous = m_hideFlows.exchange(hide);
  if (previous != hide) V3_INFO("native panel hide flows=%d", int(hide));
  if (m_settings.testWorldChange && m_economyCollected) {
    m_settings.testWorldChange = false;
    InvalidateEconomy("TEST world-change");
  }
  CheckWorldLifecycle();
  // Completed commands maintain the latest owned input. UI consumes it without
  // scanning an idle paused world's databases or waiting for another command.
  if (m_snapshotMailbox.Ready() || (m_economyAttempts++ % 10 == 0)) CollectRealEconomy();
  if (m_logisticsSession) {
    if (auto document = m_logisticsSession->Poll())
      PublishLogisticsDocument(std::move(document));
    if (m_nativeRecoveryStatusDirty.exchange(false))
      PublishLogisticsDocument(m_logisticsDocument);
    static uint64_t lastGen = 0;
    static uint64_t statusTicks = 0;
    const auto st = m_logisticsSession->Status();
    if (++statusTicks % 10 == 0)
      V3_INFO("native session tick owner=%u gen=%llu ready=%d frame=%d ribbons=%zu err=%s",
              st.owner, (unsigned long long)st.generation, int(st.snapshotReady),
              int(st.haveFrame), st.ribbons, st.error.c_str());
    if (st.generation != lastGen) {
      lastGen = st.generation;
      V3_INFO("native session gen=%llu ready=%d frame=%d owner=%u ribbons=%zu err=%s",
              (unsigned long long)st.generation, int(st.snapshotReady), int(st.haveFrame),
              st.owner, st.ribbons, st.error.c_str());
    }
  }
}

void Overlay::OnUiThreadPublish() {  std::array<std::string, 9> values;
  if (m_gfxPoolSync.needUiResync.exchange(false, std::memory_order_acq_rel)) {
    m_writtenGoodsKeys.clear();
    LockGuard lock(m_publishMutex);
    m_lastPublished = {};
    m_lastGoods.clear();
    m_lastStateId.clear();
  }
  RefreshNativeLogisticsSort();
  std::vector<std::pair<std::string,std::string>> goods;
  std::shared_ptr<const FreightFrame> frame;
  std::shared_ptr<const LogisticsDocument> stateDocument;
  std::shared_ptr<const LogisticsDocument> sortDocument;
  std::string stateId;
  uint64_t applied=0;
  {
    LockGuard lock(m_publishMutex);
    if (!m_publishPending) return;
    values = m_pendingPublish;
    goods=std::move(m_pendingGoods);
    frame=std::move(m_pendingPublishFrame);applied=m_pendingPublishApplied;
    stateDocument=std::move(m_pendingStateDocument);stateId=std::move(m_pendingStateId);
    sortDocument=std::move(m_pendingSortDocument);
    m_publishPending = false;
  }
  const auto current=[&]{return frame && m_logisticsSession && m_logisticsSession->Status().world==m_economyWorld.load() &&
      m_logisticsSession->StatisticsAreCurrent(frame);};
  const auto stateCurrent=[&]{return stateDocument && m_logisticsSession &&
      stateDocument->world==m_economyWorld.load() &&
      m_nativeStateOwner.CanPublish(*m_logisticsSession,*stateDocument,frame,applied) &&
      stateId==m_nativeStateOwner.ReadyId();};
  PublishNativeLogisticsSort(nullptr);
  if (frame && !current()) {
    values[0]="waiting for model view";
    for (size_t i=1;i<=5;++i)values[i]="--              ";
    values[8]="-- / -- / --    ";goods.clear();
    LockGuard lock(m_publishMutex);m_lastPublished={};m_lastGoods.clear();
  }
  std::string gateError;
  if (!SetGuiVariable(Game::Instance().Base(),"ironroad_state_rows_id_v1","ironroad-state-unavailable",&gateError)) {
    V3_WARN("native state publication unavailable: %s",gateError.c_str());return;
  }
  if (!SetGuiVariable(Game::Instance().Base(),"ironroad_goods_context_v1","ironroad-rows-unavailable",&gateError)) {
    V3_WARN("native goods publication unavailable: %s",gateError.c_str());return;
  }
  bool published=true;
  if (!SetGuiVariable(Game::Instance().Base(),"ironroad_map_status_v1",
                      NativeWorldRetired()?"map-retired-state-v1":"map-available-state-v1",&gateError)) {
    published=false;
    V3_WARN("native map status publication unavailable: %s",gateError.c_str());
  }
  static const char* const keys[9] = {"ironroad_status_v1",    "ironroad_freight_v1",
                                      "ironroad_target_v1",    "ironroad_allocated_v1",
                                      "ironroad_unmet_v1",     "ironroad_track_v1",
                                      "ironroad_synthetic_v1", "ironroad_markets_v1",
                                      "ironroad_demand_v1"};
  for (size_t i = 0; i < values.size(); ++i) {
    std::string error;
    std::string displayValue = TrimAscii(values[i]);
    if (displayValue.empty() && !values[i].empty()) displayValue = values[i];
    bool written = SetGuiVariable(Game::Instance().Base(), keys[i], values[i], &error);
    if (written && displayValue.size() < 16)
      written = SetGuiVariable(Game::Instance().Base(), keys[i], displayValue, &error);
    if (!written) {
      published=false;
      V3_WARN("UI-thread variable %s failed: %s", keys[i], error.c_str());
    }
  }
  std::map<std::string,std::string> rows;
  for (const auto& key:m_writtenGoodsKeys)rows[key]="--";
  m_writtenGoodsKeys.clear();
  for (auto& [key,value]:goods){rows[key]=value;m_writtenGoodsKeys.push_back(key);}
  for (auto& [key,value]:rows) {
    const std::string displayValue=value;
    if(value.size()<16)value.resize(16,' ');
    std::string error;
    bool written=SetGuiVariable(Game::Instance().Base(),key,value,&error);
    // Prime short strings through the verified heap path, then assign the
    // unpadded text to the existing entry. Padding otherwise elides as "...".
    if(written && displayValue.size()<16)
      written=SetGuiVariable(Game::Instance().Base(),key,displayValue,&error);
    if(!written) {
      published=false;V3_WARN("UI-thread goods variable %s failed: %s",key.c_str(),error.c_str());
    }
  }
  if (published && stateCurrent()) {
    std::string error;
    if(!SetGuiVariable(Game::Instance().Base(),"ironroad_state_rows_id_v1",stateId,&error))
      V3_WARN("native state ready ID failed: %s",error.c_str());
  }
  if (published && !stateDocument && current() && !goods.empty() && m_nativeMarketOwner.Context()!="ironroad-hover-inactive") {
    std::string error;
    if(!SetGuiVariable(Game::Instance().Base(),"ironroad_goods_context_v1",m_nativeMarketOwner.Context(),&error))
      V3_WARN("native goods ready context failed: %s",error.c_str());
  }
  bool staleCleared = false;
  if (frame && !current()) {
    for (size_t i=0;i<values.size();++i) {
      if (i==6 || i==7)continue;
      std::string error;
      const std::string unavailable=i==0?"waiting for model view":(i==8?"-- / -- / --    ":"--              ");
      std::string displayUnavailable=TrimAscii(unavailable);
      if (displayUnavailable.empty()) displayUnavailable=unavailable;
      bool ok=SetGuiVariable(Game::Instance().Base(),keys[i],unavailable,&error);
      if (ok && displayUnavailable.size()<16 && displayUnavailable!=unavailable)
        ok=SetGuiVariable(Game::Instance().Base(),keys[i],displayUnavailable,&error);
      if (ok) staleCleared = true;
      else V3_WARN("UI-thread stale summary clear failed: %s",error.c_str());
    }
    std::string error;
    if (SetGuiVariable(Game::Instance().Base(),"ironroad_goods_context_v1","ironroad-rows-unavailable",&error))
      staleCleared = true;
    if (SetGuiVariable(Game::Instance().Base(),"ironroad_state_rows_id_v1","ironroad-state-unavailable",&error))
      staleCleared = true;
    LockGuard lock(m_publishMutex);m_lastPublished={};m_lastGoods.clear();
  }
  if(published && current() && !NativeWorldRetired() && (!stateDocument || stateCurrent())){
    PublishNativeLogisticsSort(sortDocument.get());
    RefreshNativeLogisticsSort();
  }
  if (published || staleCleared) v3::v3mf_bridge::NotifyGuiDirty();
  V3_INFO("UI-thread variables published");
  if (m_settings.testHideVariable && !m_hideTestWritten) {
    std::string error;
    if (SetGuiVariable(Game::Instance().Base(), "ironroad_hide_flows",
                       "1               ", &error)) {
      m_hideTestWritten = true;
      v3::v3mf_bridge::NotifyGuiDirty();
      V3_INFO("TEST ironroad_hide_flows written from UI thread");
    } else {
      V3_WARN("TEST ironroad_hide_flows failed: %s", error.c_str());
    }
  }
}

std::optional<LogisticsSelection> Overlay::TakeLogisticsRequest() {
  LockGuard lock(m_logisticsMutex);
  auto request = std::move(m_logisticsRequest);
  m_logisticsRequest.reset();
  return request;
}

void Overlay::DrawPreviewControls() {
    ImGui::TextUnformatted("Route preview");
    if (!m_stateDataLoaded) {
      ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "Route data missing: %s", m_stateError.c_str());
    } else {
      PickState("Origin", &m_originState, "origin");
      PickState("Destination", &m_destState, "dest");
      ImGui::TextUnformatted("Geometry");
      int mode = m_settings.routeMode;
      if (ImGui::RadioButton("Authored splines", &mode, 2)) {
        m_settings.routeMode = mode; SaveSettings();
        if (m_wantsRoute.load()) RequestRoute(m_from, m_to);
      }
      ImGui::SameLine();
      if (ImGui::RadioButton("Province land path", &mode, 1)) {
        m_settings.routeMode = mode;
        SaveSettings();
        if (m_wantsRoute.load()) RequestRoute(m_from, m_to);
      }
      ImGui::SameLine();
      if (ImGui::RadioButton("Straight chord", &mode, 0)) {
        m_settings.routeMode = mode;
        SaveSettings();
        if (m_wantsRoute.load()) RequestRoute(m_from, m_to);
      }
      if (!m_geography->provinces.Valid())
        ImGui::TextDisabled("province graph missing: straight chord only");
      static const char* kTypeNames[] = {"ironroadBuildingOutput", "ironroadBuildingInput",
                                         "ironroadBuildingYellow", "ironroadBlue", "supplyRouteArrow",
                                         "ironroadTrafficGreen", "ironroadTrafficLime", "ironroadTrafficYellow",
                                         "ironroadTrafficOrange", "ironroadTrafficRed"};
      static const char* kTypeLabels[] = {"Building flow (green)", "Building flow (orange)",
                                          "Building flow (yellow)", "Building flow (blue)", "Vanilla (tan)",
                                          "Traffic (green)", "Traffic (lime)", "Traffic (yellow)",
                                          "Traffic (orange)", "Traffic (red)"};
      int typeIndex = 0;
      for (int i = 0; i < 10; ++i)
        if (m_settings.arrowType == kTypeNames[i]) typeIndex = i;
      ImGui::TextUnformatted("Colour");
      ImGui::SetNextItemWidth(-1);
      if (ImGui::BeginCombo("##colour", kTypeLabels[typeIndex])) {
        for (int i = 0; i < 10; ++i) {
          if (ImGui::Selectable(kTypeLabels[i], i == typeIndex)) SetArrowType(kTypeNames[i]);
        }
        ImGui::EndCombo();
      }
      float consumption = m_settings.previewConsumption;
      if (ImGui::SliderFloat("Preview consumption", &consumption, 1, 100000, "%.0f units", ImGuiSliderFlags_Logarithmic)) {
        m_settings.previewConsumption = consumption;
        if (m_wantsRoute.load()) RequestRoute(m_from, m_to);
      }
      ImGui::TextDisabled("Manual preview amount; allocated freight determines width in freight views.");
      if (typeIndex < 4 && !m_type)
        ImGui::TextDisabled("Embedded styles not registered. Restart with the latest DLL and check the log.");
      if (ImGui::Button("Draw route", ImVec2(140, 0))) {
        RequestRoute(m_originState, m_destState);
      }
      ImGui::SameLine();
      if (ImGui::Button("Clear", ImVec2(90, 0))) ClearRoute();
      ImGui::SameLine();
      ImGui::TextDisabled("generation %llu", (unsigned long long)m_generation.load());
    }

}

void Overlay::DrawDiagnostics() {
    if (ImGui::CollapsingHeader("Status", ImGuiTreeNodeFlags_DefaultOpen)) {
      DrawStatus();
      bool enabled = m_settings.nativeEnabled;
      if (ImGui::Checkbox("Enable native arrow submission", &enabled)) {
        m_settings.nativeEnabled = enabled;
        if (!enabled) ClearRoute();
        SaveSettings();
      }
      ImGui::TextDisabled("Turn off to use the panel without calling the arrow renderer.");
      bool piggy = m_piggyback;
      if (ImGui::Checkbox("Diagnostic: piggyback on a native append", &piggy)) {
        m_piggyback = piggy;
        if (piggy) EnsureDiagnosticArrowHooks();
        SaveSettings();
      }
      bool autoTest = m_settings.autoTest;
      if (ImGui::Checkbox("Auto-test route on first load (Home Counties -> Lancashire)", &autoTest)) {
        m_settings.autoTest = autoTest;
        SaveSettings();
      }
    }

    if (m_logisticsSession) {
      const auto status = m_logisticsSession->Status();
      if (ImGui::CollapsingHeader("Freight session (model worker)")) {        ImGui::Text("snapshot %s   world %llu   revision %llu   owner %u",
                    status.synthetic ? "TEST INPUT"
                                     : (status.snapshotReady ? "ready" : "unavailable"),
                    (unsigned long long)status.world, (unsigned long long)status.revision,
                    status.owner);
        ImGui::Text("frame %s   ribbons %zu   generation %llu",
                    status.haveFrame ? "ready" : "--", status.ribbons,
                    (unsigned long long)status.generation);
        ImGui::Text("allocation %llu build / %llu hit   view %llu build / %llu hit",
                    (unsigned long long)status.allocationBuilds,
                    (unsigned long long)status.allocationHits,
                    (unsigned long long)status.viewBuilds,
                    (unsigned long long)status.viewHits);
        ImGui::Text("last compute %.2f ms   %s", status.computeMs,
                    status.error.empty() ? "ok" : status.error.c_str());
        bool testSnapshot = m_settings.testSnapshot;
        if (ImGui::Checkbox("Synthetic test snapshot (NOT live)", &testSnapshot)) {
          m_settings.testSnapshot = testSnapshot;
          if (testSnapshot) {
            auto testInput = BuildSyntheticSnapshot(*m_geography);
            testInput.world = ++m_economyWorld;
            testInput.revision = ++m_economyRevision;
            auto snapshot = std::make_shared<const EconomySnapshot>(std::move(testInput));
            std::string reason;
            if (m_logisticsSession->SetSnapshot(snapshot, &reason, true))
              V3_INFO("synthetic freight test snapshot: %zu states/orders (debug input)",
                      snapshot->orders.size());
            else
              V3_WARN("synthetic snapshot rejected: %s", reason.c_str());
          } else {
            ++m_economyWorld;
            m_logisticsSession->ResetWorld();
            m_freightKey.store(0);
          }
          SaveSettings();
        }
        ImGui::TextDisabled("Generated debug input; values are not game readings.");
        ImGui::TextWrapped(
            "Live snapshots are copied at completed command boundaries and processed off the render thread. "
            "If no snapshot is ready yet, values stay unavailable.");
      }
    }

    if (ImGui::CollapsingHeader("Logistics Economy")) {
      auto slider = [](const char* label, float* value, float lo, float hi, const char* format) {
        ImGui::SliderFloat(label, value, lo, hi, format, ImGuiSliderFlags_AlwaysClamp);
        return ImGui::IsItemDeactivatedAfterEdit();
      };
      bool econChanged = slider("Price beta (Stage 2B)", &m_settings.economyBeta, 0.0f, 1.0f, "%.2f");
      econChanged |= ImGui::Checkbox("Settle rail D_trans (Stage 3B)", &m_settings.economySettle);
      econChanged |= slider("Base k1 (infra->freight)", &m_settings.economyK1, 0.0f, 50.0f, "%.1f");
      econChanged |= slider("Rail c_trans (trans/freight)", &m_settings.economyTransportPerFreight, 0.01f, 2.0f, "%.2f");
      if (ImGui::Button("Reset economy to defaults")) {
        static_cast<EconomySettings&>(m_settings) = {};
        econChanged = true;
      }
      ImGui::SameLine();
      if (ImGui::Button("Read-only (off)")) {
        m_settings.economyBeta = 0.0f;
        m_settings.economySettle = false;
        econChanged = true;
      }
      if (econChanged) {
        m_economyWrites.Configure(m_settings);
        if (m_settings.economyBeta > 0 || m_settings.economySettle) EnsureEconomyWriteHooks();
        else {
          m_economyClock.Disable();
          ResetShadowWeeks();
        }
        RequestNativeSnapshot(true);
        SaveSettings();
      }
      const auto activePlan = m_economyWrites.CurrentPlan(m_economyWorld, m_snapshotMailbox);
      ImGui::TextDisabled("Hooks=%d Plan=%s priceCalls=%llu settleCalls=%llu",
                          int(m_economyHooksInstalled.load()),
                          activePlan ? "ACTIVE" : "OFF (read-only)",
                          (unsigned long long)m_priceWriteCalls.load(std::memory_order_relaxed),
                          (unsigned long long)m_settleWriteCalls.load(std::memory_order_relaxed));
    }
    if (ImGui::CollapsingHeader("GUI variable probe (read-only)")) {
      bool enabled = m_settings.probeVariables;
      if (ImGui::Checkbox("Probe every 2 s (debug)", &enabled)) {
        m_settings.probeVariables = enabled;
        SaveSettings();
      }
      ImGui::SameLine();
      if (ImGui::Button("Probe now")) ProbeVariablesIfEnabled(true);
      ImGui::TextWrapped("GUI: %s", m_varProbeSummary.c_str());
      ImGui::TextWrapped("Global: %s", m_globalProbeSummary.c_str());
      bool write = m_settings.probeWrite;
      if (ImGui::Checkbox("Write test (debug, SSO only)", &write)) {
        m_settings.probeWrite = write;
        m_writeTestDone = false;
        SaveSettings();
      }
      ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f),
                         "Writes one debug key into the GUI variable map; never live data.");
      ImGui::TextDisabled("Read-only default: verifies the map layout; writes only when explicitly enabled (DECISIONS D17).");
    }

    if (ImGui::CollapsingHeader("Calibration", ImGuiTreeNodeFlags_DefaultOpen)) {
      ImGui::TextWrapped(
          "Authored mode preserves the game's stored path points and direction. "
          "Province and straight modes are explicit approximations. Type exact values in the fields, "
          "then Save.");
      float scale = m_settings.coordScale;
      if (SliderFloatWithInput("Coordinate scale", &scale, 0.25f, 4.0f, "%.3f", 0.01f)) {
        m_settings.coordScale = scale;
        if (m_wantsRoute.load()) RequestRoute(m_from, m_to);
      }
      float hs = m_settings.heightScale;
      if (SliderFloatWithInput("Height scale", &hs, 0.0f, 0.1f, "%.5f", 0.0005f)) {
        m_settings.heightScale = hs;
        if (m_wantsRoute.load()) RequestRoute(m_from, m_to);
      }
      float ho = m_settings.heightOffset;
      if (SliderFloatWithInput("Height offset", &ho, -2000.0f, 2000.0f, "%.1f", 1.0f)) {
        m_settings.heightOffset = ho;
        if (m_wantsRoute.load()) RequestRoute(m_from, m_to);
      }
      if (ImGui::Button("Reset calibration")) {
        m_settings.coordScale = 1.0f;
        m_settings.heightScale = 0.0f;
        m_settings.heightOffset = 0.0f;
        SaveSettings();
        if (m_wantsRoute.load()) RequestRoute(m_from, m_to);
      }
      ImGui::SameLine();
      if (ImGui::Button("Save settings")) SaveSettings();
      ImGui::SameLine();
      ImGui::TextDisabled("%s", Narrow(m_dataDir).c_str());
    }

    ImGui::Separator();
    if (ImGui::CollapsingHeader("Diagnostics", ImGuiTreeNodeFlags_DefaultOpen)) {
      const auto mapStats = m_mapOverlayAdapter ? m_mapOverlayAdapter->Stats() : v3::map_overlay::MapOverlayStats{};
      ImGui::Text("frame %llu   pass calls %llu   submitted %llu   dup-skipped %llu",
                  (unsigned long long)Game::Instance().Frame(), (unsigned long long)m_passCalls,
                  (unsigned long long)m_submitted, (unsigned long long)mapStats.skippedDuplicatePasses);
      ImGui::Text("route uploads %llu   build %.2f ms   capture left %u",
                  (unsigned long long)m_uploadedRoutes, m_lastBuildMs, m_captureRemaining);
      ImGui::Text("cache hits %llu; authored graph %zu junctions / %zu strips",
                  (unsigned long long)m_cacheHits, m_geography->splines.nodes.size(), m_geography->splines.edges.size());
      ImGui::Text("visible %s   native pool %llu active / %llu retired (quota left %llu / 8192)",
                  m_routeActive ? "yes" : "no",
                  (unsigned long long)mapStats.activeSlotCount,
                  (unsigned long long)mapStats.retiredSlotsCount,
                  (unsigned long long)mapStats.remainingPoolQuota);
      ImGui::Text("ribbons %llu ready / %llu pending; %llu failed / %llu dropped; upload %.3f ms",
                  (unsigned long long)mapStats.visibleArrowCount,
                  (unsigned long long)mapStats.pendingUploads,
                  (unsigned long long)mapStats.failures, (unsigned long long)mapStats.dropped,
                  mapStats.buildSeconds * 1000.0);
      ImGui::Text("graph %zu nodes / %zu edges   mode %s", m_geography->provinces.nodes.size(),
                  m_geography->provinces.edges.size(), m_settings.routeMode == 2 ? "authored" : (m_settings.routeMode == 1 ? "province" : "straight"));
      ImGui::TextWrapped("last: %s", m_lastResult);
      ImGui::Text("log: %s", Narrow(LogPath()).c_str());
      if (v3::v3mf_bridge::IsHostPluginMode()) {
        const uint64_t nowMs = GetTickCount64();
        if (nowMs - m_lastRamDiagAt >= 1000) {
          m_lastRamDiagAt = nowMs;
          v3::v3mf_bridge::HostProcessMemoryStats ram{};
          m_hasCachedRamDiag = v3::v3mf_bridge::QueryHostProcessMemory(&ram);
          if (m_hasCachedRamDiag) m_cachedRamDiag = ram;
        }
        if (m_hasCachedRamDiag) {
          ImGui::Text("Process RAM: private %.1f MiB | ws %.1f MiB | peak %.1f MiB | faults %u",
                      double(m_cachedRamDiag.private_bytes) / (1024.0 * 1024.0),
                      double(m_cachedRamDiag.working_set_bytes) / (1024.0 * 1024.0),
                      double(m_cachedRamDiag.peak_working_set_bytes) / (1024.0 * 1024.0),
                      unsigned(m_cachedRamDiag.page_fault_count));
        }
      }
      if (m_panelAdapter.IsAttached()) {
        if (ImGui::Button("Toggle V3MF panel (Ctrl+F8)")) {
          RefreshPanelSummarySnapshotFromCurrentState();
          m_panelAdapter.RequestToggleVisibility();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("panel %s", m_panelAdapter.IsVisible() ? "visible" : "hidden");
      }
      if (ImGui::Button("Capture frame (readback.ppm)")) m_captureFrameRequested = true;
      ImGui::SameLine();
      if (ImGui::Button("Write diagnostics to log")) {
        WriteDiagnosticsSummaryToLog();
      }
    }
    ImGui::Separator();
}

void Overlay::QueueLogisticsSelection(bool active) {
  auto selection=m_logisticsPanel.Selection();
  selection.flowsVisible=active && selection.flowsVisible;
  if (!active) selection.hoverGood=-1;
  LockGuard lock(m_logisticsMutex);m_logisticsRequest=std::move(selection);
}

void Overlay::DrawUi() {
  const auto nativeActive = [this] {
    return m_logisticsSession && IsNativeLogisticsOwner(m_logisticsSession->Status().owner);
  };
  if (!m_visible.load()) {
    if (m_logisticsWasActive) QueueLogisticsSelection(false);
    m_logisticsWasActive=false;
    if (m_logisticsSession) {
      m_logisticsSession->Close(kOwnerDebugPreview);
      if (!nativeActive() && !m_settings.probeEconomy) PublishLogisticsDocument(nullptr);
    }
    return;
  }
  if (m_logisticsSession) {
    if (m_viewMode != 1 && m_viewMode != 2) {
      m_logisticsSession->Close(kOwnerDebugPreview);
      if (!nativeActive() && !m_settings.probeEconomy) PublishLogisticsDocument(nullptr);
    } else {
      if (auto request = TakeLogisticsRequest())
        m_logisticsSession->SetSelection(kOwnerDebugPreview, kOwnerDebugPreview, *request);
      if (auto document = m_logisticsSession->Poll()) PublishLogisticsDocument(std::move(document));
    }
  }
  const auto display = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowSize(ImVec2(std::min(620.f, display.x - 30), std::min(850.f, display.y - 45)), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(ImVec2(20, 25), ImGuiCond_FirstUseEver);
  ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(.10f,.12f,.135f,.97f));
  ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(.16f,.23f,.28f,1));
  bool open = m_visible.load();
  if (ImGui::Begin(kWindowTitle, &open)) {
    static constexpr const char* modes[] = {"UI prototype", "State prototype", "Route preview", "Diagnostics"};
    static constexpr int values[] = {2,1,0,3};
    const float width=(ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x*3)/4;
    for (int i=0;i<4;++i) {
      if (i) ImGui::SameLine();
      const bool selected=m_viewMode==values[i];
      if (selected) ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(.35f,.30f,.19f,1));
      const bool clicked=ImGui::Button(modes[i],ImVec2(width,30));
      if (selected) ImGui::PopStyleColor();
      if (clicked && !selected) { ClearRoute(); m_viewMode=values[i]; }
    }
    ImGui::Separator();
    if (m_viewMode==1 || m_viewMode==2) {
      std::shared_ptr<const LogisticsDocument> document;
      { LockGuard lock(m_logisticsMutex); document=m_logisticsDocument; }
      if (m_logisticsPanel.Draw(document.get(),m_viewMode==1?FreightViewKind::State:FreightViewKind::Market))
        QueueLogisticsSelection(open);
    } else if (m_viewMode==0) DrawPreviewControls();
    else DrawDiagnostics();
    ImGui::Spacing();ImGui::TextDisabled("Insert toggles this panel.");
  }
  ImGui::End();ImGui::PopStyleColor(2);
  m_visible.store(open);
  if (m_gfxAdapter && m_gfxAdapter->IsVisible() != open) {
    m_gfxAdapter->SetVisible(open);
  }
  const bool active=open && (m_viewMode==1 || m_viewMode==2);
  if (active!=m_logisticsWasActive) QueueLogisticsSelection(active);
  m_logisticsWasActive=active;
  if (!open) {
    ClearRoute();
  }
}

LRESULT CALLBACK Overlay::WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  Overlay& o = Instance();
  if (desktop_test::Message(hwnd,msg,wp,lp)) return 0;
  if (msg == WM_APP + 0x51) {
    o.OnUiThreadPublish();
    return 0;
  }
  if (msg == WM_TIMER && wp == 0x4952) {
    o.PollHideFlows();
    return 0;
  }
  if (msg == WM_TIMER && wp == 0x4953) {
    o.PollNativeMarketPanel();
    return 0;
  }
  if (o.m_gfxAdapter) {
    const auto res = o.m_gfxAdapter->OnWndProc({hwnd, msg, wp, lp});
    if (res.handled) return res.lresult;
  }
  return CallWindowProcW(o.m_origWndProc, hwnd, msg, wp, lp);
}

}  // namespace v3










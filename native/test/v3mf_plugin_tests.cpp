#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef FREIGHT_ENABLE_V3MF_BRIDGE_CORE
#define FREIGHT_ENABLE_V3MF_BRIDGE_CORE
#endif
#include "../third_party/v3mf/v3mf.h"
#include "../third_party/v3mf/v3mf_gui_vars.h"
#include "../third_party/v3mf/v3mf_memory.h"
#include "../third_party/v3mf/v3mf_services.h"
#include "../third_party/v3mf/v3mf_testkit.h"
#include "hook_backend.h"
#include "v3mf_plugin.h"

#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#define CHECK(expr)                                                                 \
  do {                                                                              \
    if (!(expr)) {                                                                  \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr);                  \
      std::exit(1);                                                                 \
    }                                                                               \
  } while (0)

namespace {

int g_rawCalls = 0;
int g_safeCalls = 0;
int g_unhookCalls = 0;
void* g_lastTarget = nullptr;
v3mf_hook_fn g_lastSafePre = nullptr;
v3mf_hook_fn g_lastSafePost = nullptr;
void* g_lastSafeUser = nullptr;
void* g_fakeTrampoline = reinterpret_cast<void*>(0x12345678ULL);

int MockHookRaw(void* target, void*, void** outOriginal) {
  ++g_rawCalls;
  g_lastTarget = target;
  if (outOriginal) *outOriginal = g_fakeTrampoline;
  return V3MF_OK;
}

int MockHookSafe(void* target, v3mf_hook_fn pre, v3mf_hook_fn post, void* user) {
  ++g_safeCalls;
  g_lastTarget = target;
  g_lastSafePre = pre;
  g_lastSafePost = post;
  g_lastSafeUser = user;
  return V3MF_OK;
}

int MockUnhook(void* target) {
  ++g_unhookCalls;
  g_lastTarget = target;
  return V3MF_OK;
}

int g_guiDirtyCount = 0;
uint64_t g_guiEpoch = 1u;
void MockMarkGuiDirty() { ++g_guiDirtyCount; ++g_guiEpoch; }
uint64_t MockGuiDirtyEpoch() { return g_guiEpoch; }

uint64_t g_mockSessionGen = 42u;
int g_mockSingleplayer = 1;
uint8_t g_mockMpRole = 0u;
uint8_t g_mockMpFlagAlt = 0u;
uint64_t MockSessionGen() { return g_mockSessionGen; }
uint8_t MockMpRole() { return g_mockMpRole != 0u ? g_mockMpRole : (g_mockSingleplayer ? 0u : 1u); }
uint8_t MockMpFlagAlt() { return g_mockMpFlagAlt; }
int MockIsSingleplayer() { return g_mockSingleplayer; }

int g_vfsNegCacheInvalidations = 0;
void MockInvalidateVfsNegCache() { ++g_vfsNegCacheInvalidations; }

int g_guiVarsDirtyCount = 0;
uint64_t g_guiVarsEpoch = 10u;
int MockGvSetText(const char*, const char*) { return V3MF_OK; }
int MockGvGetText(const char*, char*, size_t) { return V3MF_ENOTFOUND; }
int MockGvSetBool(const char*, int) { return V3MF_OK; }
int MockGvGetBool(const char*, int*) { return V3MF_ENOTFOUND; }
int MockGvSetI64(const char*, int64_t) { return V3MF_OK; }
int MockGvGetI64(const char*, int64_t*) { return V3MF_ENOTFOUND; }
int MockGvRemove(const char*) { return V3MF_OK; }
void MockGvMarkDirty() { ++g_guiVarsDirtyCount; ++g_guiVarsEpoch; }
uint64_t MockGvDirtyEpoch() { return g_guiVarsEpoch; }

int g_memQueryCalls = 0;
int g_memQueryRc = V3MF_OK;
V3MF_MemoryStats g_mockMemStats{
    uint32_t(sizeof(V3MF_MemoryStats)), 1234u, 512ull << 20, 768ull << 20, 1024ull << 20, 600ull << 20};
int MockQueryMemory(V3MF_MemoryStats* out) {
  ++g_memQueryCalls;
  if (!out || out->struct_size < sizeof(V3MF_MemoryStats)) return V3MF_EARG;
  if (g_memQueryRc != V3MF_OK) return g_memQueryRc;
  *out = g_mockMemStats;
  return V3MF_OK;
}

V3PerfGuiV1 g_mockGuiSvc{sizeof(V3PerfGuiV1), 1u, &MockMarkGuiDirty, &MockGuiDirtyEpoch};
V3PerfSessionV1 g_mockSessSvc{sizeof(V3PerfSessionV1), 1u, &MockSessionGen, &MockMpRole,
                              &MockMpFlagAlt, &MockIsSingleplayer};
V3PerfGameV1 g_mockGameSvc{sizeof(V3PerfGameV1), 1u, &g_mockSessSvc, &g_mockGuiSvc,
                           &MockInvalidateVfsNegCache};
V3MF_GuiVars g_mockGuiVarsSvc{
    uint32_t(sizeof(V3MF_GuiVars)), V3MF_GUI_VARS_VERSION,
    &MockGvSetText, &MockGvGetText, &MockGvSetBool, &MockGvGetBool,
    &MockGvSetI64, &MockGvGetI64, &MockGvRemove, &MockGvMarkDirty, &MockGvDirtyEpoch};
V3MF_Memory g_mockMemorySvc{uint32_t(sizeof(V3MF_Memory)), V3MF_MEMORY_VERSION, &MockQueryMemory};

bool g_provideGuiVars = true;
bool g_provideMemory = true;
bool g_providePerfGui = true;
bool g_providePerfSession = true;
bool g_providePerfGame = true;

const void* MockGetService(const char* name) {
  if (!name) return nullptr;
  if (g_providePerfGui && std::strcmp(name, V3PERF_GUI_SERVICE) == 0) return &g_mockGuiSvc;
  if (g_providePerfSession && std::strcmp(name, V3PERF_SESSION_SERVICE) == 0) return &g_mockSessSvc;
  if (g_providePerfGame && std::strcmp(name, V3PERF_GAME_SERVICE) == 0) return &g_mockGameSvc;
  if (g_provideGuiVars && std::strcmp(name, V3MF_GUI_VARS_SERVICE) == 0) return &g_mockGuiVarsSvc;
  if (g_provideMemory && std::strcmp(name, V3MF_MEMORY_SERVICE) == 0) return &g_mockMemorySvc;
  return nullptr;
}

void DummySafeCb(V3MF_HookCall*) {}
void DummyRawDetour() {}

// Tracked mock host for two-phase lifecycle and exit-order verification.
struct MockTwoPhaseHost {
  int earlyPhase = 1;
  std::string pluginDir = "C:\\game\\binaries\\V3Performance\\plugins\\v3_freight\\";
  std::string exeSha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
  bool failMainReadySubscribe = false;

  struct Sub {
    std::string event;
    v3mf_event_fn fn;
    void* user;
  };
  struct Cmd {
    std::string name;
    v3mf_command_fn fn;
    void* user;
  };
  std::vector<Sub> subs;
  std::vector<Cmd> cmds;
  std::vector<std::string> registeredServices;
  std::vector<std::string> unregisteredServices;
  std::vector<std::string> registeredCommands;
  std::vector<std::string> unregisteredCommands;
  std::vector<std::string> printedLines;
  std::vector<std::string> loggedLines;
  int onFrameCalls = 0;
  int offFrameCalls = 0;
  v3mf_frame_fn lastFrameFn = nullptr;
  void* lastFrameUser = nullptr;
  std::vector<std::string> callOrder;

  static MockTwoPhaseHost* current;

  static const char* PluginDirUtf8() { return current->pluginDir.c_str(); }
  static const char* ExeSha256() { return current->exeSha256.c_str(); }
  static int IsEarlyPhase() { return current->earlyPhase; }
  static void HostLog(int level, const char* tag, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    current->loggedLines.push_back(std::to_string(level) + ":" + (tag ? tag : "") + ":" + buf);
  }
  static int HostPrint(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    current->printedLines.push_back(buf);
    return n;
  }
  static int RegisterCommand(const char* name, const char*, v3mf_command_fn fn, void* user) {
    current->cmds.push_back({name ? name : "", fn, user});
    current->registeredCommands.push_back(name ? name : "");
    return V3MF_OK;
  }
  static int UnregisterCommand(const char* name) {
    current->unregisteredCommands.push_back(name ? name : "");
    for (auto it = current->cmds.begin(); it != current->cmds.end(); ++it) {
      if (it->name == (name ? name : "")) {
        current->cmds.erase(it);
        return V3MF_OK;
      }
    }
    return V3MF_ENOTFOUND;
  }
  static int OnFrame(v3mf_frame_fn fn, void* user) {
    ++current->onFrameCalls;
    current->lastFrameFn = fn;
    current->lastFrameUser = user;
    return V3MF_OK;
  }
  static int OffFrame(v3mf_frame_fn fn, void* user) {
    ++current->offFrameCalls;
    current->lastFrameFn = fn;
    current->lastFrameUser = user;
    return V3MF_OK;
  }
  static int OnEvent(const char* name, v3mf_event_fn fn, void* user) {
    if (current->failMainReadySubscribe && name && std::strcmp(name, V3MF_EVENT_MAIN_READY) == 0) {
      return V3MF_EFAIL;
    }
    current->subs.push_back({name ? name : "", fn, user});
    return V3MF_OK;
  }
  static int OffEvent(const char* name, v3mf_event_fn fn, void* user) {
    for (auto it = current->subs.begin(); it != current->subs.end(); ++it) {
      if (it->event == (name ? name : "") && it->fn == fn && it->user == user) {
        current->subs.erase(it);
        return V3MF_OK;
      }
    }
    return V3MF_ENOTFOUND;
  }
  static int RegisterService(const char* name, const void*) {
    current->registeredServices.push_back(name ? name : "");
    current->callOrder.push_back(std::string("register:") + (name ? name : ""));
    return V3MF_OK;
  }
  static int UnregisterService(const char* name) {
    // Verify shadow valuation is already cleared BEFORE unregister_service runs!
    const auto* svc = v3::v3mf_bridge::GetShadowValServiceV1();
    if (svc && svc->acquire_latest(0u) != nullptr) {
      current->callOrder.push_back("ERROR:shadow_not_cleared_before_unregister");
    }
    current->unregisteredServices.push_back(name ? name : "");
    current->callOrder.push_back(std::string("unregister:") + (name ? name : ""));
    return V3MF_OK;
  }

  void Emit(const char* eventName, void* data) {
    auto copy = subs;
    for (const auto& s : copy) {
      if (s.event == eventName && s.fn) {
        s.fn(eventName, data, s.user);
      }
    }
  }

  bool ExecCommand(const char* name, const char* args) {
    for (const auto& c : cmds) {
      if (c.name == name && c.fn) {
        c.fn(args, c.user);
        return true;
      }
    }
    return false;
  }

  V3MF_API MakeApi() {
    current = this;
    V3MF_API api{};
    api.api_version = V3MF_API_VERSION;
    api.struct_size = uint32_t(sizeof(V3MF_API));
    api.plugin_dir_utf8 = &PluginDirUtf8;
    api.log = &HostLog;
    api.print = &HostPrint;
    api.register_command = &RegisterCommand;
    api.unregister_command = &UnregisterCommand;
    api.hook_raw = &MockHookRaw;
    api.hook_safe = &MockHookSafe;
    api.unhook = &MockUnhook;
    api.on_frame = &OnFrame;
    api.off_frame = &OffFrame;
    api.get_service = &MockGetService;
    api.on_event = &OnEvent;
    api.off_event = &OffEvent;
    api.register_service = &RegisterService;
    api.unregister_service = &UnregisterService;
    api.exe_sha256 = &ExeSha256;
    api.is_early_init_phase = &IsEarlyPhase;
    return api;
  }
};

MockTwoPhaseHost* MockTwoPhaseHost::current = nullptr;

// Lifecycle test hook recorders.
struct HookLog {
  int earlyCalls = 0;
  int overlayCalls = 0;
  int rollbackEarlyCalls = 0;
  int rollbackMainCalls = 0;
  int flushCalls = 0;
  int configReloadCalls = 0;
  int pluginsLoadedCalls = 0;
  int diagFormatterCalls = 0;
  int logMirrorSetCount = 0;
  int logMirrorClearCount = 0;
  v3::v3mf_bridge::HostLogMirrorBridgeFn activeLogMirror = nullptr;
  bool failEarly = false;
  bool failOverlay = false;
  bool lastDeferRouteData = false;
  std::string lastPrecomputedSha;
  std::string lastDiagArgs;
  std::vector<std::string> vfsRemoved;
  std::vector<std::string> serviceRemoved;
  std::vector<std::pair<uint64_t, uint32_t>> sessionResets;
  std::vector<int32_t> processExits;
};

HookLog g_hookLog;

bool TestInitEarly(const std::wstring&, const char* sha, bool deferRoute, std::string* err) {
  ++g_hookLog.earlyCalls;
  g_hookLog.lastDeferRouteData = deferRoute;
  g_hookLog.lastPrecomputedSha = sha ? sha : "";
  if (g_hookLog.failEarly) {
    if (err) *err = "injected early failure";
    return false;
  }
  return true;
}

bool TestInitOverlay(std::string* err) {
  ++g_hookLog.overlayCalls;
  if (g_hookLog.failOverlay) {
    if (err) *err = "injected overlay failure";
    return false;
  }
  return true;
}

void TestRollbackEarly() { ++g_hookLog.rollbackEarlyCalls; }
void TestRollbackMain() { ++g_hookLog.rollbackMainCalls; }
void TestOnVfsRemoved(const char* name) { g_hookLog.vfsRemoved.push_back(name ? name : ""); }
void TestFlushLog() {
  ++g_hookLog.flushCalls;
  if (MockTwoPhaseHost::current) MockTwoPhaseHost::current->callOrder.push_back("flush_log");
}
void TestSetHostLogMirror(v3::v3mf_bridge::HostLogMirrorBridgeFn fn) {
  g_hookLog.activeLogMirror = fn;
  if (fn) {
    ++g_hookLog.logMirrorSetCount;
  } else {
    ++g_hookLog.logMirrorClearCount;
  }
}

void TestConfigReloadCb() { ++g_hookLog.configReloadCalls; }
void TestPluginsLoadedCb(const V3MF_API*) { ++g_hookLog.pluginsLoadedCalls; }
std::string TestDiagFormatter(const char* args) {
  ++g_hookLog.diagFormatterCalls;
  g_hookLog.lastDiagArgs = args ? args : "";
  return std::string("custom-diag:") + g_hookLog.lastDiagArgs;
}
void DummyFrameCb(void*) {}

void TestServiceRemovedCb(const char* name) {
  g_hookLog.serviceRemoved.push_back(name ? name : "");
}

void TestSessionResetCb(uint64_t gen, uint32_t reason) {
  g_hookLog.sessionResets.push_back({gen, reason});
}

void TestProcessExitCb(int32_t code) {
  g_hookLog.processExits.push_back(code);
  if (MockTwoPhaseHost::current) {
    // Borrowed pointers must already be cleared before ProcessExitCb runs.
    if (v3::v3mf_bridge::QueryHostSessionGen() != 0u) {
      MockTwoPhaseHost::current->callOrder.push_back("ERROR:borrowed_session_not_cleared");
    }
    // UnregisterMainFrameCallback must refuse to call off_frame during exit.
    if (v3::v3mf_bridge::UnregisterMainFrameCallback(&DummyFrameCb, nullptr)) {
      MockTwoPhaseHost::current->callOrder.push_back("ERROR:off_frame_called_during_exit");
    }
    MockTwoPhaseHost::current->callOrder.push_back("process_exit_cb");
  }
}

v3::v3mf_bridge::LifecycleTestHooks MakeLifecycleHooks() {
  v3::v3mf_bridge::LifecycleTestHooks h{};
  h.init_early = &TestInitEarly;
  h.init_overlay = &TestInitOverlay;
  h.rollback_early = &TestRollbackEarly;
  h.rollback_main_phase = &TestRollbackMain;
  h.on_vfs_service_removed = &TestOnVfsRemoved;
  h.flush_log = &TestFlushLog;
  h.set_host_log_mirror = &TestSetHostLogMirror;
  return h;
}

void TestManifestLayoutAndV2Contract() {
  static_assert(std::is_same_v<decltype(V3PerfSessionV1::mp_role), uint8_t (*)(void)>);
  static_assert(std::is_same_v<decltype(V3PerfSessionV1::mp_flag_alt), uint8_t (*)(void)>);
  static_assert(std::is_same_v<decltype(V3MF_GuiVars::mark_dirty), void (*)(void)>);
  static_assert(std::is_same_v<decltype(V3MF_Memory::query_process), int (*)(V3MF_MemoryStats*)>);
  static_assert(V3MF_API_VERSION == 2u);
  static_assert((V3MF_FLAG_REQUIRE_BUILD | V3MF_FLAG_EARLY_INIT) == 5u);

  static constexpr V3MF_PluginManifest kManifest = {
      uint32_t(sizeof(V3MF_PluginManifest)),
      uint32_t(V3MF_FLAG_REQUIRE_BUILD | V3MF_FLAG_EARLY_INIT),
      2u,
      0u,
      "v3_freight",
      "0.1.1",
      "NoFires",
      "Domestic freight visualization and single-player logistics economy model",
      "release/1.15.3;6b0d428d-612f000",
      nullptr,
      "hook,gfx,config,content,gui",
  };
  static_assert(sizeof(V3MF_PluginManifest) >= 72);
  static_assert(kManifest.struct_size >= 72);
  static_assert(kManifest.flags == (V3MF_FLAG_REQUIRE_BUILD | V3MF_FLAG_EARLY_INIT));
  static_assert(kManifest.min_api_version == 2u);
  CHECK(std::strcmp(kManifest.id, "v3_freight") == 0);
  CHECK(std::strcmp(kManifest.author, "NoFires") == 0);
  CHECK(std::strcmp(kManifest.capabilities, "hook,gfx,config,content,gui") == 0);

  // Zero-defaulted PODs guarantee g_shadowPool resides in .bss (0 disk bytes).
  const v3::v3mf_bridge::ShadowValEntryV1 defaultEntry{};
  const v3::v3mf_bridge::ShadowValSnapshotV1 defaultSnap{};
  CHECK(defaultEntry.effective_output_cap_fixed == 0 && defaultEntry.buyer_share_fixed == 0);
  CHECK(defaultSnap.abi_version == 0 && defaultSnap.global_flags == 0);
}

void TestHookBackendDispatchAndInstallSafe() {
  V3MF_API api{};
  api.api_version = V3MF_API_VERSION;
  api.struct_size = uint32_t(sizeof(V3MF_API));
  api.hook_raw = &MockHookRaw;
  api.hook_safe = &MockHookSafe;
  api.unhook = &MockUnhook;
  api.get_service = &MockGetService;

  g_rawCalls = g_safeCalls = g_unhookCalls = 0;
  v3::hooks::SetV3mfApi(&api);
  CHECK(v3::hooks::IsPluginMode());
  std::string err;
  CHECK(v3::hooks::Initialize(&err));
  CHECK(std::strcmp(v3::hooks::StatusName(V3MF_EHOOK_CONFLICT), "V3MF_EHOOK_CONFLICT") == 0);
  CHECK(std::strcmp(v3::hooks::StatusName(V3MF_EQUOTA), "V3MF_EQUOTA") == 0);

  void* targetA = reinterpret_cast<void*>(0x1000ULL);
  void* targetB = reinterpret_cast<void*>(0x2000ULL);
  void* orig = nullptr;
  CHECK(v3::hooks::Install("raw_a", targetA, reinterpret_cast<void*>(&DummyRawDetour),
                           &orig, v3::hooks::Kind::Raw, &err));
  CHECK(g_rawCalls == 1 && orig == g_fakeTrampoline && g_lastTarget == targetA);

  // Raw detour tagged Kind::Safe with non-null outOriginal must route via hook_raw (ABI safe).
  void* orig2 = nullptr;
  CHECK(v3::hooks::Install("safe_tramp", targetB, reinterpret_cast<void*>(&DummyRawDetour),
                           &orig2, v3::hooks::Kind::Safe, &err));
  CHECK(g_rawCalls == 2 && orig2 == g_fakeTrampoline && g_lastTarget == targetB);

  // True v3mf_hook_fn callback with outOriginal == nullptr routes via hook_safe.
  CHECK(v3::hooks::Install("safe_cb", targetB, reinterpret_cast<void*>(&DummySafeCb),
                           nullptr, v3::hooks::Kind::Safe, &err));
  CHECK(g_safeCalls == 1 && g_lastTarget == targetB);

  // Explicit InstallSafe with pre/post/user forwarding.
  void* userTag = reinterpret_cast<void*>(0xCAFEULL);
  CHECK(v3::hooks::InstallSafe("safe_both", targetA, &DummySafeCb, &DummySafeCb, userTag, &err));
  CHECK(g_safeCalls == 2 && g_lastTarget == targetA && g_lastSafePre == &DummySafeCb &&
        g_lastSafePost == &DummySafeCb && g_lastSafeUser == userTag);

  CHECK(v3::hooks::Disable(targetA, &err));
  CHECK(g_unhookCalls == 1 && g_lastTarget == targetA);

  // V3MF has no separate re-enable call; retry via Install -> hook_raw must succeed.
  CHECK(!v3::hooks::Enable(targetA, &err));
  void* origRetry = nullptr;
  CHECK(v3::hooks::Install("raw_a_retry", targetA, reinterpret_cast<void*>(&DummyRawDetour),
                           &origRetry, v3::hooks::Kind::Raw, &err));
  CHECK(g_rawCalls == 3 && origRetry == g_fakeTrampoline && g_lastTarget == targetA);

  v3::hooks::SetV3mfApi(nullptr);
}

void TestHostServicesVfsNegCacheAndRemoval() {
  v3::v3mf_bridge::ResetBridgeStateForTest();
  CHECK(v3::v3mf_bridge::NormalizePluginDirUtf8("C:\\game\\plugins\\v3_freight\\") ==
        L"C:\\game\\plugins\\v3_freight");
  CHECK(v3::v3mf_bridge::NormalizePluginDirUtf8("C:/game/plugins/v3_freight///") ==
        L"C:/game/plugins/v3_freight");
  CHECK(v3::v3mf_bridge::NormalizePluginDirUtf8("").empty());

  g_providePerfGui = g_providePerfSession = g_providePerfGame = true;
  g_provideGuiVars = g_provideMemory = true;
  V3MF_API api{};
  api.api_version = V3MF_API_VERSION;
  api.struct_size = uint32_t(sizeof(V3MF_API));
  api.get_service = &MockGetService;
  v3::v3mf_bridge::ProbeHostServicesForTest(&api);

  g_guiDirtyCount = 0;
  g_guiVarsDirtyCount = 0;
  g_vfsNegCacheInvalidations = 0;
  g_memQueryCalls = 0;
  g_memQueryRc = V3MF_OK;
  v3::v3mf_bridge::NotifyGuiDirty();
  CHECK(g_guiDirtyCount == 1 && g_guiVarsDirtyCount == 0);
  v3::v3mf_bridge::InvalidateVfsNegCache();
  CHECK(g_vfsNegCacheInvalidations == 1);

  // R2: v3mf.memory.v1 query & error/removal behavior.
  v3::v3mf_bridge::HostProcessMemoryStats memStats{};
  CHECK(!v3::v3mf_bridge::QueryHostProcessMemory(nullptr));
  CHECK(v3::v3mf_bridge::QueryHostProcessMemory(&memStats));
  CHECK(g_memQueryCalls == 1);
  CHECK(memStats.page_fault_count == g_mockMemStats.page_fault_count &&
        memStats.private_bytes == g_mockMemStats.private_bytes &&
        memStats.working_set_bytes == g_mockMemStats.working_set_bytes &&
        memStats.peak_working_set_bytes == g_mockMemStats.peak_working_set_bytes &&
        memStats.pagefile_bytes == g_mockMemStats.pagefile_bytes);
  g_memQueryRc = V3MF_EFAIL;
  CHECK(!v3::v3mf_bridge::QueryHostProcessMemory(&memStats));
  g_memQueryRc = V3MF_OK;

  bool isMp = true;
  g_mockSingleplayer = 1;
  g_mockMpRole = 0u;
  g_mockMpFlagAlt = 0u;
  CHECK(v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp) && !isMp);
  CHECK(!v3::v3mf_bridge::IsHostBlockedByMultiplayer());
  CHECK(v3::v3mf_bridge::QueryHostSessionGen() == 42u);

  // R1 strict fail-closed: UINT8_MAX (unavailable sentinel) and any nonzero role/alt MUST block writes.
  g_mockMpFlagAlt = UINT8_MAX;
  CHECK(v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp) && isMp);
  CHECK(v3::v3mf_bridge::IsHostBlockedByMultiplayer());
  g_mockMpFlagAlt = 1u;
  CHECK(v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp) && isMp);
  CHECK(v3::v3mf_bridge::IsHostBlockedByMultiplayer());
  g_mockMpFlagAlt = 0u;
  g_mockMpRole = UINT8_MAX;
  CHECK(v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp) && isMp);
  CHECK(v3::v3mf_bridge::IsHostBlockedByMultiplayer());
  g_mockMpRole = 2u;
  CHECK(v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp) && isMp);
  CHECK(v3::v3mf_bridge::IsHostBlockedByMultiplayer());
  g_mockMpRole = 0u;

  g_mockSingleplayer = 0;
  CHECK(v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp) && isMp);
  CHECK(v3::v3mf_bridge::IsHostBlockedByMultiplayer());
  g_mockSingleplayer = 1;

  // R1 cascade removal & v3mf.gui_vars.v1::mark_dirty fallback:
  // Removing V3PERF.GUI.V1 clears g_guiService AND cascades to g_gameService (whose gui points to it),
  // while NotifyGuiDirty() seamlessly falls back to v3mf.gui_vars.v1::mark_dirty()!
  g_hookLog = {};
  v3::v3mf_bridge::SetServiceRemovedCallback(&TestServiceRemovedCb);
  v3::v3mf_bridge::DispatchServiceRemovedForTest("V3PERF.GUI.V1");
  v3::v3mf_bridge::InvalidateVfsNegCache();
  CHECK(g_vfsNegCacheInvalidations == 1); // g_gameService cascade-cleared (no dangling game->gui)!
  v3::v3mf_bridge::NotifyGuiDirty();
  CHECK(g_guiDirtyCount == 1 && g_guiVarsDirtyCount == 1); // Fell back to v3mf.gui_vars.v1::mark_dirty!

  // Removing V3MF.GUI_VARS.V1 disables fallback cleanly.
  v3::v3mf_bridge::DispatchServiceRemovedForTest("V3MF.GUI_VARS.V1");
  v3::v3mf_bridge::NotifyGuiDirty();
  CHECK(g_guiDirtyCount == 1 && g_guiVarsDirtyCount == 1);

  // Removing V3MF.MEMORY.V1 detaches cleanly without calling old table.
  const int memCallsBefore = g_memQueryCalls;
  v3::v3mf_bridge::DispatchServiceRemovedForTest("V3MF.MEMORY.V1");
  CHECK(!v3::v3mf_bridge::QueryHostProcessMemory(&memStats));
  CHECK(g_memQueryCalls == memCallsBefore);

  // Re-probe and verify V3PERF.SESSION.V1 removal also cascades to g_gameService.
  v3::v3mf_bridge::ProbeHostServicesForTest(&api);
  v3::v3mf_bridge::InvalidateVfsNegCache();
  CHECK(g_vfsNegCacheInvalidations == 2);
  v3::v3mf_bridge::DispatchServiceRemovedForTest("V3PERF.SESSION.V1");
  CHECK(!v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp));
  CHECK(!v3::v3mf_bridge::IsHostBlockedByMultiplayer());
  CHECK(v3::v3mf_bridge::QueryHostSessionGen() == 0u);
  v3::v3mf_bridge::InvalidateVfsNegCache();
  CHECK(g_vfsNegCacheInvalidations == 2); // g_gameService cascade-cleared on session removal!

  v3::v3mf_bridge::DispatchServiceRemovedForTest("V3PERF.GAME.V1");
  v3::v3mf_bridge::DispatchServiceRemovedForTest("V3MF.GFX.V1");
  v3::v3mf_bridge::DispatchServiceRemovedForTest("V3MF.CONFIG.V1");
  CHECK(g_hookLog.serviceRemoved.size() == 7u);

  // R1 PLUGINS_LOADED incremental re-probe: fills only missing optional services without clobbering active ones.
  v3::v3mf_bridge::ResetBridgeStateForTest();
  g_providePerfGui = g_providePerfSession = g_providePerfGame = true;
  g_provideGuiVars = false;
  g_provideMemory = false;
  v3::v3mf_bridge::ProbeHostServicesForTest(&api);
  CHECK(!v3::v3mf_bridge::QueryHostProcessMemory(&memStats));
  g_provideGuiVars = true;
  g_provideMemory = true;
  g_hookLog = {};
  v3::v3mf_bridge::SetPluginsLoadedCallback(&TestPluginsLoadedCb);
  v3::v3mf_bridge::DispatchPluginsLoadedForTest(&api);
  CHECK(g_hookLog.pluginsLoadedCalls == 1);
  CHECK(v3::v3mf_bridge::QueryHostProcessMemory(&memStats));
  CHECK(v3::v3mf_bridge::QueryHostSessionGen() == 42u);

  // Truncated v1 API table lacks exe_sha256 / is_early_init_phase / get_service_from.
  V3MF_API v1Trunc{};
  v1Trunc.api_version = 1u;
  v1Trunc.struct_size = uint32_t(offsetof(V3MF_API, exe_sha256));
  v1Trunc.plugin_dir_utf8 = []() { return "C:\\game\\plugins\\v3_freight"; };
  v1Trunc.hook_raw = &MockHookRaw;
  v1Trunc.unhook = &MockUnhook;
  CHECK(!V3MF_HAS(&v1Trunc, exe_sha256));
  CHECK(!V3MF_HAS(&v1Trunc, is_early_init_phase));
  CHECK(v3::v3mf_bridge::RunPluginLoadWithHooksForTest(&v1Trunc, MakeLifecycleHooks()) == V3MF_EARG);

  v3::v3mf_bridge::ResetBridgeStateForTest();
}

void TestTwoPhaseLifecycleAndFailureRollback() {
  using namespace v3::v3mf_bridge;

  // 1. Happy two-phase startup (early_init_phase == 1 -> V3MF_EVENT_MAIN_READY).
  ResetBridgeStateForTest();
  g_hookLog = {};
  MockTwoPhaseHost host{};
  host.earlyPhase = 1;
  V3MF_API api = host.MakeApi();
  SetSessionResetCallback(&TestSessionResetCb);
  SetServiceRemovedCallback(&TestServiceRemovedCb);
  SetProcessExitCallback(&TestProcessExitCb);

  CHECK(RunPluginLoadWithHooksForTest(&api, MakeLifecycleHooks()) == V3MF_OK);
  CHECK(g_hookLog.earlyCalls == 1 && g_hookLog.overlayCalls == 0);
  CHECK(g_hookLog.lastDeferRouteData == true);
  CHECK(g_hookLog.lastPrecomputedSha == host.exeSha256);

  // Uppercase SHA-256 hex must be rejected (consistent with game.cpp lowercase format).
  {
    ResetBridgeStateForTest();
    g_hookLog = {};
    MockTwoPhaseHost upperHost{};
    upperHost.earlyPhase = 1;
    upperHost.exeSha256 = "0123456789ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef";
    V3MF_API upperApi = upperHost.MakeApi();
    CHECK(RunPluginLoadWithHooksForTest(&upperApi, MakeLifecycleHooks()) == V3MF_OK);
    CHECK(g_hookLog.lastPrecomputedSha.empty());
    // Restore clean host state for subsequent two-phase checks.
    ResetBridgeStateForTest();
    g_hookLog = {};
    host.subs.clear();
    host.registeredServices.clear();
    host.unregisteredServices.clear();
    host.callOrder.clear();
    api = host.MakeApi();
    SetSessionResetCallback(&TestSessionResetCb);
    SetServiceRemovedCallback(&TestServiceRemovedCb);
    SetProcessExitCallback(&TestProcessExitCb);
    CHECK(RunPluginLoadWithHooksForTest(&api, MakeLifecycleHooks()) == V3MF_OK);
  }
  CHECK(!IsMainPhaseInitializedForTest());
  CHECK(!IsShadowServiceRegisteredForTest());
  CHECK(!IsDiagCommandRegisteredForTest());
  CHECK(g_hookLog.logMirrorSetCount == 1 && g_hookLog.activeLogMirror != nullptr);

  // Forward a fatal line through the installed host log mirror -> reaches api->log.
  g_hookLog.activeLogMirror(V3MF_LOG_ERROR, "mirror test error");
  CHECK(!host.loggedLines.empty() &&
        host.loggedLines.back().find("mirror test error") != std::string::npos);

  // Phase 1 VFS removal routing while still before MAIN_READY.
  V3MF_ServiceRemoved vfsEarlyRm{};
  vfsEarlyRm.struct_size = uint32_t(sizeof(V3MF_ServiceRemoved));
  std::strcpy(vfsEarlyRm.name, "v3mf.vfs.v1");
  host.Emit(V3MF_EVENT_SERVICE_REMOVED, &vfsEarlyRm);
  CHECK(g_hookLog.vfsRemoved.size() == 1u && g_hookLog.vfsRemoved[0] == "v3mf.vfs.v1");

  // Emit MAIN_READY -> triggers Phase 2 + registers freight.shadow_valuation.v1 + freight command.
  host.Emit(V3MF_EVENT_MAIN_READY, nullptr);
  CHECK(g_hookLog.overlayCalls == 1);
  CHECK(IsMainPhaseInitializedForTest());
  CHECK(IsShadowServiceRegisteredForTest());
  CHECK(IsDiagCommandRegisteredForTest());
  CHECK(host.registeredServices.size() == 1u &&
        host.registeredServices[0] == kShadowValServiceName);
  CHECK(host.registeredCommands.size() == 1u &&
        host.registeredCommands[0] == kDiagCommandName);

  // Duplicate MAIN_READY must be ignored (re-entrancy guard).
  host.Emit(V3MF_EVENT_MAIN_READY, nullptr);
  CHECK(g_hookLog.overlayCalls == 1);

  // Emit PLUGINS_LOADED -> invokes PluginsLoadedCallback.
  SetPluginsLoadedCallback(&TestPluginsLoadedCb);
  host.Emit(V3MF_EVENT_PLUGINS_LOADED, nullptr);
  CHECK(g_hookLog.pluginsLoadedCalls == 1);

  // Main-frame callback registration / unregistration passthrough.
  void* frameCtx = reinterpret_cast<void*>(0x4444ULL);
  CHECK(RegisterMainFrameCallback(&DummyFrameCb, frameCtx));
  CHECK(host.onFrameCalls == 1 && host.lastFrameFn == &DummyFrameCb && host.lastFrameUser == frameCtx);
  CHECK(UnregisterMainFrameCallback(&DummyFrameCb, frameCtx));
  CHECK(host.offFrameCalls == 1);

  // R4: V3MF_EVENT_CONFIG_RELOAD filters target plugin ID cleanly.
  SetConfigReloadCallback(&TestConfigReloadCb);
  host.Emit(V3MF_EVENT_CONFIG_RELOAD, nullptr);
  CHECK(g_hookLog.configReloadCalls == 1);
  char targetSelf[] = " V3_FREIGHT ";
  host.Emit(V3MF_EVENT_CONFIG_RELOAD, targetSelf);
  CHECK(g_hookLog.configReloadCalls == 2);
  char targetOther[] = "v3_memory";
  host.Emit(V3MF_EVENT_CONFIG_RELOAD, targetOther);
  CHECK(g_hookLog.configReloadCalls == 2);

  // R4: Read-only `freight` console command (default built-in summary + custom formatter).
  host.printedLines.clear();
  CHECK(host.ExecCommand(kDiagCommandName, ""));
  CHECK(host.printedLines.size() == 1u &&
        host.printedLines[0].find("v3_freight status:") != std::string::npos &&
        host.printedLines[0].find("ram_private_mib=") != std::string::npos);

  SetDiagCommandFormatter(&TestDiagFormatter);
  CHECK(host.ExecCommand(kDiagCommandName, "status"));
  CHECK(g_hookLog.diagFormatterCalls == 1 && g_hookLog.lastDiagArgs == "status");
  CHECK(host.printedLines.size() == 2u && host.printedLines[1] == "custom-diag:status\n");

  // R3: V3MF_EVENT_SESSION_RESET validation, monotonic dedupe, and non-destructive 'I'/'l' preservation!
  const ShadowValEntryV1 sampleEntry{1u, 2u, 1u, 0u, 100000, 120000, 20000, 5000, 0, 0, 0, 0, 100000, 50000};
  ShadowValPublishMeta meta{};
  meta.native_world_ptr = 0x112233445566ULL;
  meta.world_epoch = 9u;
  meta.game_hour = 480u;
  meta.week_index = 5u;
  meta.plan_digest = 0xABCDEF0123456789ULL;
  PublishShadowValuation(meta, &sampleEntry, 1u, 0u);
  const auto* snapBefore = GetShadowValServiceV1()->acquire_latest(42u);
  CHECK(snapBefore != nullptr &&
        snapBefore->native_world_ptr == meta.native_world_ptr &&
        snapBefore->world_epoch == meta.world_epoch &&
        snapBefore->game_hour == meta.game_hour &&
        snapBefore->week_index == meta.week_index &&
        snapBefore->plan_digest == meta.plan_digest &&
        (snapBefore->global_flags & kShadowValFlagReadOnly) != 0u);
  GetShadowValServiceV1()->release(snapBefore);

  // Malformed/truncated session reset event must NOT clear snapshot.
  V3SessionResetEventV1 malformedEv{4u, 'D', 75u};
  host.Emit(V3MF_EVENT_SESSION_RESET, nullptr);
  host.Emit(V3MF_EVENT_SESSION_RESET, &malformedEv);
  const auto* snapStillAfterMalformed = GetShadowValServiceV1()->acquire_latest(42u);
  CHECK(snapStillAfterMalformed != nullptr);
  GetShadowValServiceV1()->release(snapStillAfterMalformed);
  CHECK(g_hookLog.sessionResets.empty());

  // Non-destructive 'I' and 'l' edges must NOT clear freshly published snapshot, but still notify callback.
  V3SessionResetEventV1 initEv{uint32_t(sizeof(V3SessionResetEventV1)), 'I', 75u};
  host.Emit(V3MF_EVENT_SESSION_RESET, &initEv);
  const auto* snapStillAfterI = GetShadowValServiceV1()->acquire_latest(42u);
  CHECK(snapStillAfterI != nullptr);
  GetShadowValServiceV1()->release(snapStillAfterI);
  CHECK(g_hookLog.sessionResets.size() == 1u && g_hookLog.sessionResets[0].second == 'I');

  V3SessionResetEventV1 loadedEv{uint32_t(sizeof(V3SessionResetEventV1)), 'l', 76u};
  host.Emit(V3MF_EVENT_SESSION_RESET, &loadedEv);
  const auto* snapStillAfterLoaded = GetShadowValServiceV1()->acquire_latest(42u);
  CHECK(snapStillAfterLoaded != nullptr);
  GetShadowValServiceV1()->release(snapStillAfterLoaded);
  CHECK(g_hookLog.sessionResets.size() == 2u && g_hookLog.sessionResets[1].second == 'l');

  // Destructive 'L' edge clears snapshot and notifies callback.
  V3SessionResetEventV1 resetEv{uint32_t(sizeof(V3SessionResetEventV1)), 'L', 77u};
  host.Emit(V3MF_EVENT_SESSION_RESET, &resetEv);
  CHECK(GetShadowValServiceV1()->acquire_latest(0u) == nullptr);
  CHECK(g_hookLog.sessionResets.size() == 3u && g_hookLog.sessionResets[2].first == 77u &&
        g_hookLog.sessionResets[2].second == 'L');

  // Out-of-order / duplicate older session_gen (<= 77) must be dropped without clearing new snapshot.
  PublishShadowValuation(meta, &sampleEntry, 1u, 0u);
  V3SessionResetEventV1 staleEv{uint32_t(sizeof(V3SessionResetEventV1)), 'D', 77u};
  V3SessionResetEventV1 olderEv{uint32_t(sizeof(V3SessionResetEventV1)), 'D', 50u};
  host.Emit(V3MF_EVENT_SESSION_RESET, &staleEv);
  host.Emit(V3MF_EVENT_SESSION_RESET, &olderEv);
  const auto* snapAfterStale = GetShadowValServiceV1()->acquire_latest(42u);
  CHECK(snapAfterStale != nullptr);
  GetShadowValServiceV1()->release(snapAfterStale);
  CHECK(g_hookLog.sessionResets.size() == 3u);

  // Emit V3MF_EVENT_SERVICE_REMOVED("V3MF.VFS.V1") -> routes to VFS removal + overlay listener.
  V3MF_ServiceRemoved rmEv{};
  rmEv.struct_size = uint32_t(sizeof(V3MF_ServiceRemoved));
  std::strcpy(rmEv.name, "V3MF.VFS.V1");
  host.Emit(V3MF_EVENT_SERVICE_REMOVED, &rmEv);
  CHECK(g_hookLog.vfsRemoved.size() == 2u && g_hookLog.vfsRemoved[1] == "V3MF.VFS.V1");
  CHECK(g_hookLog.serviceRemoved.size() == 2u && g_hookLog.serviceRemoved[1] == "V3MF.VFS.V1");

  // Re-publish shadow valuation and emit V3MF_EVENT_PROCESS_EXIT -> verify strict shutdown order
  // and Gate-1 Nail #4: NEVER call unregister_command() or off_frame() during process exit!
  PublishShadowValuation(6u, &sampleEntry, 1u, 0u);
  host.callOrder.clear();
  const int offFrameBeforeExit = host.offFrameCalls;
  int32_t exitCode = 0;
  host.Emit(V3MF_EVENT_PROCESS_EXIT, &exitCode);
  CHECK(IsProcessExiting());
  CHECK(!IsShadowServiceRegisteredForTest());
  CHECK(!IsDiagCommandRegisteredForTest());
  CHECK(g_hookLog.activeLogMirror == nullptr && g_hookLog.logMirrorClearCount == 1);
  CHECK(GetShadowValServiceV1()->acquire_latest(0u) == nullptr);
  CHECK(host.unregisteredServices.size() == 1u &&
        host.unregisteredServices[0] == kShadowValServiceName);
  CHECK(host.unregisteredCommands.empty()); // Nail #4: never unregister_command during PROCESS_EXIT!
  CHECK(host.offFrameCalls == offFrameBeforeExit); // Nail #4: never off_frame during PROCESS_EXIT!
  CHECK(host.callOrder.size() == 3u);
  CHECK(host.callOrder[0] == std::string("unregister:") + kShadowValServiceName);
  CHECK(host.callOrder[1] == "process_exit_cb");
  CHECK(host.callOrder[2] == "flush_log");

  // Console command invoked after PROCESS_EXIT must return immediately on line 1 (0 print/formatter calls).
  const size_t printedBeforePostExit = host.printedLines.size();
  const int fmtBeforePostExit = g_hookLog.diagFormatterCalls;
  CHECK(host.ExecCommand(kDiagCommandName, "after_exit"));
  CHECK(host.printedLines.size() == printedBeforePostExit);
  CHECK(g_hookLog.diagFormatterCalls == fmtBeforePostExit);

  // Duplicate PROCESS_EXIT is idempotent (no second unregister or callback).
  host.Emit(V3MF_EVENT_PROCESS_EXIT, &exitCode);
  CHECK(host.unregisteredServices.size() == 1u);
  CHECK(g_hookLog.processExits.size() == 1u);

  // 2. Phase 2 MAIN_READY failure must actively roll back main phase and never register service/command.
  ResetBridgeStateForTest();
  g_hookLog = {};
  g_hookLog.failOverlay = true;
  MockTwoPhaseHost hostFailMain{};
  hostFailMain.earlyPhase = 1;
  V3MF_API apiFailMain = hostFailMain.MakeApi();
  CHECK(RunPluginLoadWithHooksForTest(&apiFailMain, MakeLifecycleHooks()) == V3MF_OK);
  hostFailMain.Emit(V3MF_EVENT_MAIN_READY, nullptr);
  CHECK(g_hookLog.overlayCalls == 1);
  CHECK(g_hookLog.rollbackMainCalls == 1);
  CHECK(!IsShadowServiceRegisteredForTest());
  CHECK(!IsDiagCommandRegisteredForTest());
  CHECK(hostFailMain.registeredServices.empty());
  CHECK(hostFailMain.registeredCommands.empty());

  // 3. Failed MAIN_READY subscription during early phase aborts load, rolls back early state & clears log mirror.
  ResetBridgeStateForTest();
  g_hookLog = {};
  MockTwoPhaseHost hostFailSub{};
  hostFailSub.earlyPhase = 1;
  hostFailSub.failMainReadySubscribe = true;
  V3MF_API apiFailSub = hostFailSub.MakeApi();
  CHECK(RunPluginLoadWithHooksForTest(&apiFailSub, MakeLifecycleHooks()) == V3MF_EFAIL);
  CHECK(g_hookLog.rollbackEarlyCalls == 1);
  CHECK(g_hookLog.activeLogMirror == nullptr && g_hookLog.logMirrorClearCount == 1);
  CHECK(hostFailSub.subs.empty());
  CHECK(!IsHostPluginMode());

  // 4. Single-phase fallback (early_init_phase == 0) executes Phase 2 inline and registers command.
  ResetBridgeStateForTest();
  g_hookLog = {};
  MockTwoPhaseHost hostSingle{};
  hostSingle.earlyPhase = 0;
  V3MF_API apiSingle = hostSingle.MakeApi();
  CHECK(RunPluginLoadWithHooksForTest(&apiSingle, MakeLifecycleHooks()) == V3MF_OK);
  CHECK(g_hookLog.earlyCalls == 1 && g_hookLog.overlayCalls == 1);
  CHECK(g_hookLog.lastDeferRouteData == false);
  CHECK(IsShadowServiceRegisteredForTest());
  CHECK(IsDiagCommandRegisteredForTest());

  // 5. Inline Phase 2 failure rolls back early state and clears host log mirror cleanly.
  ResetBridgeStateForTest();
  g_hookLog = {};
  g_hookLog.failOverlay = true;
  MockTwoPhaseHost hostSingleFail{};
  hostSingleFail.earlyPhase = 0;
  V3MF_API apiSingleFail = hostSingleFail.MakeApi();
  CHECK(RunPluginLoadWithHooksForTest(&apiSingleFail, MakeLifecycleHooks()) == V3MF_EFAIL);
  CHECK(g_hookLog.rollbackMainCalls == 1 && g_hookLog.rollbackEarlyCalls == 1);
  CHECK(g_hookLog.activeLogMirror == nullptr);
  CHECK(!IsDiagCommandRegisteredForTest());

  // 6. Main-phase rollback (non-exit path) MUST unregister both shadow service and `freight` command.
  ResetBridgeStateForTest();
  g_hookLog = {};
  MockTwoPhaseHost hostCmdRb{};
  hostCmdRb.earlyPhase = 0;
  V3MF_API apiCmdRb = hostCmdRb.MakeApi();
  CHECK(RunPluginLoadWithHooksForTest(&apiCmdRb, MakeLifecycleHooks()) == V3MF_OK);
  CHECK(IsShadowServiceRegisteredForTest() && IsDiagCommandRegisteredForTest());
  DispatchMainPhaseRollbackForTest(&apiCmdRb);
  CHECK(g_hookLog.rollbackMainCalls == 1);
  CHECK(!IsShadowServiceRegisteredForTest());
  CHECK(!IsDiagCommandRegisteredForTest());
  CHECK(hostCmdRb.unregisteredServices.size() == 1u &&
        hostCmdRb.unregisteredServices[0] == kShadowValServiceName);
  CHECK(hostCmdRb.unregisteredCommands.size() == 1u &&
        hostCmdRb.unregisteredCommands[0] == kDiagCommandName);

  // 7. Exception during Phase 2 registration rolls back service, command, and early state.
  ResetBridgeStateForTest();
  g_hookLog = {};
  MockTwoPhaseHost hostThrowRb{};
  hostThrowRb.earlyPhase = 0;
  V3MF_API apiThrowRb = hostThrowRb.MakeApi();
  apiThrowRb.register_command = [](const char*, const char*, v3mf_command_fn, void*) -> int {
    throw std::runtime_error("injected register_command exception");
  };
  CHECK(RunPluginLoadWithHooksForTest(&apiThrowRb, MakeLifecycleHooks()) == V3MF_EFAIL);
  CHECK(g_hookLog.rollbackMainCalls == 1 && g_hookLog.rollbackEarlyCalls == 1);
  CHECK(!IsShadowServiceRegisteredForTest());
  CHECK(!IsDiagCommandRegisteredForTest());
  CHECK(hostThrowRb.unregisteredServices.size() == 1u &&
        hostThrowRb.unregisteredServices[0] == kShadowValServiceName);

  ResetBridgeStateForTest();
}

void TestOfficialV3mfTestkitEndToEnd() {
  using namespace v3::v3mf_bridge;
  ResetBridgeStateForTest();
  g_hookLog = {};

  const V3MF_API* api = v3mf_testkit_open_mock(1);
  CHECK(api != nullptr && api->api_version == V3MF_API_VERSION);

  CHECK(v3mf_testkit_provide(V3PERF_GUI_SERVICE, &g_mockGuiSvc) == V3MF_OK);
  CHECK(v3mf_testkit_provide(V3PERF_SESSION_SERVICE, &g_mockSessSvc) == V3MF_OK);
  CHECK(v3mf_testkit_provide(V3PERF_GAME_SERVICE, &g_mockGameSvc) == V3MF_OK);
  CHECK(v3mf_testkit_provide(V3MF_GUI_VARS_SERVICE, &g_mockGuiVarsSvc) == V3MF_OK);
  CHECK(v3mf_testkit_provide(V3MF_MEMORY_SERVICE, &g_mockMemorySvc) == V3MF_OK);

  SetServiceRemovedCallback(&TestServiceRemovedCb);
  CHECK(RunPluginLoadWithHooksForTest(api, MakeLifecycleHooks()) == V3MF_OK);
  CHECK(g_hookLog.earlyCalls == 1 && g_hookLog.overlayCalls == 1);
  CHECK(IsShadowServiceRegisteredForTest());
  CHECK(IsDiagCommandRegisteredForTest());

  g_vfsNegCacheInvalidations = 0;
  InvalidateVfsNegCache();
  CHECK(g_vfsNegCacheInvalidations == 1);

  HostProcessMemoryStats mem{};
  CHECK(QueryHostProcessMemory(&mem) && mem.private_bytes == g_mockMemStats.private_bytes);

  // Official testkit withdraw emits V3MF_EVENT_SERVICE_REMOVED on main thread.
  CHECK(v3mf_testkit_withdraw(V3PERF_GAME_SERVICE) == V3MF_OK);
  InvalidateVfsNegCache();
  CHECK(g_vfsNegCacheInvalidations == 1); // Detached cleanly!

  // Withdraw V3PERF_GUI_SERVICE -> NotifyGuiDirty falls back to v3mf.gui_vars.v1::mark_dirty().
  g_guiDirtyCount = 0;
  g_guiVarsDirtyCount = 0;
  CHECK(v3mf_testkit_withdraw(V3PERF_GUI_SERVICE) == V3MF_OK);
  NotifyGuiDirty();
  CHECK(g_guiDirtyCount == 0 && g_guiVarsDirtyCount == 1);

  CHECK(v3mf_testkit_withdraw(V3MF_MEMORY_SERVICE) == V3MF_OK);
  CHECK(!QueryHostProcessMemory(&mem));

  // Console command execution through official testkit exec_capture.
  std::string captured;
  CHECK(api->exec_capture("freight",
                          [](const char* text, void* ud) {
                            if (text && ud) *static_cast<std::string*>(ud) += text;
                          },
                          &captured) == V3MF_OK);
  CHECK(captured.find("v3_freight status:") != std::string::npos);

  v3mf_testkit_close();
  ResetBridgeStateForTest();
}

void TestShadowValuationFixedSlotPool() {
  using namespace v3::v3mf_bridge;
  ResetBridgeStateForTest();
  V3MF_API api{};
  api.api_version = V3MF_API_VERSION;
  api.struct_size = uint32_t(sizeof(V3MF_API));
  api.get_service = &MockGetService;
  ProbeHostServicesForTest(&api);
  g_mockSessionGen = 42u;

  const ShadowValServiceV1* svc = GetShadowValServiceV1();
  CHECK(svc && svc->struct_size == sizeof(ShadowValServiceV1) &&
        svc->abi_version == kShadowValAbiVersion &&
        svc->acquire_latest && svc->release);

  ClearShadowValuation();
  CHECK(svc->acquire_latest(42u) == nullptr);

  // Publish unsorted entries; pool sorts them ascending by (state_id, good_id).
  const ShadowValEntryV1 batch1[2] = {
      {5u, 2u, 1u, kShadowValFlagEstimated, 2500000, 2600000, 100000, 1000, 0, 0, 0, 0, 100000, 60000},
      {1u, 3u, 1u, 0u, 2750000, 3014000, 440000, 100000, 50000, 0, 40000, 40000, 100000, 60000},
  };
  PublishShadowValuation(10u, batch1, 2u, kShadowValFlagEstimated);

  // Mismatched session generation returns null.
  CHECK(svc->acquire_latest(99u) == nullptr);

  // Pin 4 distinct published snapshots simultaneously; 5th publish skips without overwriting.
  const ShadowValSnapshotV1* s1 = svc->acquire_latest(42u);
  CHECK(s1 && s1->week_index == 10u && (s1->global_flags & kShadowValFlagReadOnly));
  ShadowValEntryV1 hit{};
  CHECK(LookupShadowValEntry(s1, 1u, 3u, &hit) && hit.landed_unit_price_fixed == 3014000);
  CHECK(LookupShadowValEntry(s1, 5u, 2u, &hit) && hit.origin_price_fixed == 2500000);
  CHECK(!LookupShadowValEntry(s1, 2u, 1u, &hit));

  PublishShadowValuation(11u, batch1, 1u, 0u);
  const ShadowValSnapshotV1* s2 = svc->acquire_latest(42u);
  CHECK(s2 && s2->week_index == 11u && s2 != s1);

  PublishShadowValuation(12u, batch1, 1u, 0u);
  const ShadowValSnapshotV1* s3 = svc->acquire_latest(42u);
  CHECK(s3 && s3->week_index == 12u);

  PublishShadowValuation(13u, batch1, 1u, 0u);
  const ShadowValSnapshotV1* s4 = svc->acquire_latest(42u);
  CHECK(s4 && s4->week_index == 13u);

  PublishShadowValuation(14u, batch1, 1u, 0u);
  const ShadowValSnapshotV1* sStill = svc->acquire_latest(42u);
  CHECK(sStill && sStill->week_index == 13u);
  CHECK(s1->week_index == 10u && s2->week_index == 11u && s3->week_index == 12u);

  svc->release(sStill);
  svc->release(s1);
  PublishShadowValuation(14u, batch1, 1u, 0u);
  const ShadowValSnapshotV1* s14 = svc->acquire_latest(42u);
  CHECK(s14 && s14->week_index == 14u);

  svc->release(s14);
  svc->release(s4);
  svc->release(s3);
  svc->release(s2);

  // Concurrent reader/writer smoke test.
  std::atomic<bool> started{false};
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> reads{0};
  PublishShadowValuation(19u, batch1, 2u, 0u);
  std::thread reader([&]() {
    started.store(true, std::memory_order_release);
    while (!stop.load(std::memory_order_relaxed)) {
      if (const auto* s = svc->acquire_latest(42u)) {
        ShadowValEntryV1 e{};
        (void)LookupShadowValEntry(s, 1u, 3u, &e);
        reads.fetch_add(1u, std::memory_order_relaxed);
        svc->release(s);
      }
    }
  });
  while (!started.load(std::memory_order_acquire)) {}
  for (uint64_t w = 20u; w < 2000u; ++w) {
    PublishShadowValuation(w, batch1, 2u, 0u);
  }
  while (reads.load(std::memory_order_relaxed) == 0u) {
    std::this_thread::yield();
  }
  stop.store(true, std::memory_order_relaxed);
  reader.join();
  CHECK(reads.load() >= 1u);

  ClearShadowValuation();
  CHECK(svc->acquire_latest(42u) == nullptr);
  ResetBridgeStateForTest();
}

} // namespace

int main() {
  TestManifestLayoutAndV2Contract();
  TestHookBackendDispatchAndInstallSafe();
  TestHostServicesVfsNegCacheAndRemoval();
  TestTwoPhaseLifecycleAndFailureRollback();
  TestOfficialV3mfTestkitEndToEnd();
  TestShadowValuationFixedSlotPool();
  std::puts("PASS: v3mf v2 manifest, two-phase lifecycle, service removal, exit order, testkit e2e, fixed-slot shadow pool");
  return 0;
}

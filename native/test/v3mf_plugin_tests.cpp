#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef FREIGHT_ENABLE_V3MF_BRIDGE_CORE
#define FREIGHT_ENABLE_V3MF_BRIDGE_CORE
#endif
#include "../third_party/v3mf/v3mf.h"
#include "../third_party/v3mf/v3mf_services.h"
#include "../third_party/v3mf/v3mf_testkit.h"
#include "hook_backend.h"
#include "v3mf_plugin.h"

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

V3PerfGuiV1 g_mockGuiSvc{sizeof(V3PerfGuiV1), 1u, &MockMarkGuiDirty, &MockGuiDirtyEpoch};
V3PerfSessionV1 g_mockSessSvc{sizeof(V3PerfSessionV1), 1u, &MockSessionGen, &MockMpRole,
                              &MockMpFlagAlt, &MockIsSingleplayer};
V3PerfGameV1 g_mockGameSvc{sizeof(V3PerfGameV1), 1u, &g_mockSessSvc, &g_mockGuiSvc,
                           &MockInvalidateVfsNegCache};

const void* MockGetService(const char* name) {
  if (!name) return nullptr;
  if (std::strcmp(name, V3PERF_GUI_SERVICE) == 0) return &g_mockGuiSvc;
  if (std::strcmp(name, V3PERF_SESSION_SERVICE) == 0) return &g_mockSessSvc;
  if (std::strcmp(name, V3PERF_GAME_SERVICE) == 0) return &g_mockGameSvc;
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
  std::vector<Sub> subs;
  std::vector<std::string> registeredServices;
  std::vector<std::string> unregisteredServices;
  std::vector<std::string> callOrder;

  static MockTwoPhaseHost* current;

  static const char* PluginDirUtf8() { return current->pluginDir.c_str(); }
  static const char* ExeSha256() { return current->exeSha256.c_str(); }
  static int IsEarlyPhase() { return current->earlyPhase; }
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

  V3MF_API MakeApi() {
    current = this;
    V3MF_API api{};
    api.api_version = V3MF_API_VERSION;
    api.struct_size = uint32_t(sizeof(V3MF_API));
    api.plugin_dir_utf8 = &PluginDirUtf8;
    api.hook_raw = &MockHookRaw;
    api.hook_safe = &MockHookSafe;
    api.unhook = &MockUnhook;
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
  bool failEarly = false;
  bool failOverlay = false;
  bool lastDeferRouteData = false;
  std::string lastPrecomputedSha;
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
  return h;
}

void TestManifestLayoutAndV2Contract() {
  static_assert(std::is_same_v<decltype(V3PerfSessionV1::mp_role), uint8_t (*)(void)>);
  static_assert(std::is_same_v<decltype(V3PerfSessionV1::mp_flag_alt), uint8_t (*)(void)>);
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
      "hook,gfx,config,content",
  };
  static_assert(sizeof(V3MF_PluginManifest) >= 72);
  static_assert(kManifest.struct_size >= 72);
  static_assert(kManifest.flags == (V3MF_FLAG_REQUIRE_BUILD | V3MF_FLAG_EARLY_INIT));
  static_assert(kManifest.min_api_version == 2u);
  CHECK(std::strcmp(kManifest.id, "v3_freight") == 0);
  CHECK(std::strcmp(kManifest.author, "NoFires") == 0);
  CHECK(std::strcmp(kManifest.capabilities, "hook,gfx,config,content") == 0);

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

  V3MF_API api{};
  api.api_version = V3MF_API_VERSION;
  api.struct_size = uint32_t(sizeof(V3MF_API));
  api.get_service = &MockGetService;
  v3::v3mf_bridge::ProbeHostServicesForTest(&api);

  g_guiDirtyCount = 0;
  g_vfsNegCacheInvalidations = 0;
  v3::v3mf_bridge::NotifyGuiDirty();
  CHECK(g_guiDirtyCount == 1);
  v3::v3mf_bridge::InvalidateVfsNegCache();
  CHECK(g_vfsNegCacheInvalidations == 1);

  bool isMp = true;
  g_mockSingleplayer = 1;
  g_mockMpRole = 0u;
  g_mockMpFlagAlt = 0u;
  CHECK(v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp) && !isMp);
  CHECK(!v3::v3mf_bridge::IsHostBlockedByMultiplayer());
  CHECK(v3::v3mf_bridge::QueryHostSessionGen() == 42u);

  // Depth-defense cross-checks: UINT8_MAX means unavailable; nonzero role/alt trips MP even if sp==1.
  g_mockMpFlagAlt = UINT8_MAX;
  CHECK(v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp) && !isMp);
  g_mockMpFlagAlt = 1u;
  CHECK(v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp) && isMp);
  CHECK(v3::v3mf_bridge::IsHostBlockedByMultiplayer());
  g_mockMpFlagAlt = 0u;
  g_mockMpRole = 2u;
  CHECK(v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp) && isMp);
  CHECK(v3::v3mf_bridge::IsHostBlockedByMultiplayer());
  g_mockMpRole = 0u;

  g_mockSingleplayer = 0;
  CHECK(v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp) && isMp);
  CHECK(v3::v3mf_bridge::IsHostBlockedByMultiplayer());

  // Case-insensitive SERVICE_REMOVED must clear borrowed pointers and forward to listener.
  g_hookLog = {};
  v3::v3mf_bridge::SetServiceRemovedCallback(&TestServiceRemovedCb);
  v3::v3mf_bridge::DispatchServiceRemovedForTest("V3PERF.GUI.V1");
  v3::v3mf_bridge::NotifyGuiDirty();
  CHECK(g_guiDirtyCount == 1); // no call after removal!

  v3::v3mf_bridge::DispatchServiceRemovedForTest("V3PERF.SESSION.V1");
  CHECK(!v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp));
  CHECK(!v3::v3mf_bridge::IsHostBlockedByMultiplayer());
  CHECK(v3::v3mf_bridge::QueryHostSessionGen() == 0u);

  v3::v3mf_bridge::DispatchServiceRemovedForTest("V3PERF.GAME.V1");
  v3::v3mf_bridge::InvalidateVfsNegCache();
  CHECK(g_vfsNegCacheInvalidations == 1); // no call after removal!

  v3::v3mf_bridge::DispatchServiceRemovedForTest("V3MF.GFX.V1");
  v3::v3mf_bridge::DispatchServiceRemovedForTest("V3MF.CONFIG.V1");
  CHECK(g_hookLog.serviceRemoved.size() == 5u);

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

  // Emit MAIN_READY -> triggers Phase 2 + registers freight.shadow_valuation.v1.
  host.Emit(V3MF_EVENT_MAIN_READY, nullptr);
  CHECK(g_hookLog.overlayCalls == 1);
  CHECK(IsMainPhaseInitializedForTest());
  CHECK(IsShadowServiceRegisteredForTest());
  CHECK(host.registeredServices.size() == 1u &&
        host.registeredServices[0] == kShadowValServiceName);

  // Duplicate MAIN_READY must be ignored (re-entrancy guard).
  host.Emit(V3MF_EVENT_MAIN_READY, nullptr);
  CHECK(g_hookLog.overlayCalls == 1);

  // Emit V3MF_EVENT_SESSION_RESET -> clears shadow valuation & invokes callback.
  const ShadowValEntryV1 sampleEntry{1u, 2u, 1u, 0u, 100000, 120000, 20000, 5000, 0, 0, 0, 0, 100000, 50000};
  PublishShadowValuation(5u, &sampleEntry, 1u, 0u);
  const auto* snapBefore = GetShadowValServiceV1()->acquire_latest(42u);
  CHECK(snapBefore != nullptr);
  GetShadowValServiceV1()->release(snapBefore);

  V3SessionResetEventV1 resetEv{uint32_t(sizeof(V3SessionResetEventV1)), 'L', 77u};
  host.Emit(V3MF_EVENT_SESSION_RESET, &resetEv);
  CHECK(GetShadowValServiceV1()->acquire_latest(0u) == nullptr);
  CHECK(g_hookLog.sessionResets.size() == 1u && g_hookLog.sessionResets[0].first == 77u &&
        g_hookLog.sessionResets[0].second == 'L');

  // Emit V3MF_EVENT_SERVICE_REMOVED("V3MF.VFS.V1") -> routes to VFS removal + overlay listener.
  V3MF_ServiceRemoved rmEv{};
  rmEv.struct_size = uint32_t(sizeof(V3MF_ServiceRemoved));
  std::strcpy(rmEv.name, "V3MF.VFS.V1");
  host.Emit(V3MF_EVENT_SERVICE_REMOVED, &rmEv);
  CHECK(g_hookLog.vfsRemoved.size() == 1u && g_hookLog.vfsRemoved[0] == "V3MF.VFS.V1");
  CHECK(g_hookLog.serviceRemoved.size() == 1u && g_hookLog.serviceRemoved[0] == "V3MF.VFS.V1");

  // Re-publish shadow valuation and emit V3MF_EVENT_PROCESS_EXIT -> verify strict shutdown order!
  PublishShadowValuation(6u, &sampleEntry, 1u, 0u);
  host.callOrder.clear();
  int32_t exitCode = 0;
  host.Emit(V3MF_EVENT_PROCESS_EXIT, &exitCode);
  CHECK(IsProcessExiting());
  CHECK(!IsShadowServiceRegisteredForTest());
  CHECK(GetShadowValServiceV1()->acquire_latest(0u) == nullptr);
  CHECK(host.unregisteredServices.size() == 1u &&
        host.unregisteredServices[0] == kShadowValServiceName);
  CHECK(host.callOrder.size() == 3u);
  CHECK(host.callOrder[0] == std::string("unregister:") + kShadowValServiceName);
  CHECK(host.callOrder[1] == "process_exit_cb");
  CHECK(host.callOrder[2] == "flush_log");

  // Duplicate PROCESS_EXIT is idempotent (no second unregister or callback).
  host.Emit(V3MF_EVENT_PROCESS_EXIT, &exitCode);
  CHECK(host.unregisteredServices.size() == 1u);
  CHECK(g_hookLog.processExits.size() == 1u);

  // 2. Phase 2 MAIN_READY failure must actively roll back main phase and never register service.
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
  CHECK(hostFailMain.registeredServices.empty());

  // 3. Failed MAIN_READY subscription during early phase aborts load and rolls back early state.
  ResetBridgeStateForTest();
  g_hookLog = {};
  MockTwoPhaseHost hostFailSub{};
  hostFailSub.earlyPhase = 1;
  hostFailSub.failMainReadySubscribe = true;
  V3MF_API apiFailSub = hostFailSub.MakeApi();
  CHECK(RunPluginLoadWithHooksForTest(&apiFailSub, MakeLifecycleHooks()) == V3MF_EFAIL);
  CHECK(g_hookLog.rollbackEarlyCalls == 1);
  CHECK(hostFailSub.subs.empty());
  CHECK(!IsHostPluginMode());

  // 4. Single-phase fallback (early_init_phase == 0) executes Phase 2 inline.
  ResetBridgeStateForTest();
  g_hookLog = {};
  MockTwoPhaseHost hostSingle{};
  hostSingle.earlyPhase = 0;
  V3MF_API apiSingle = hostSingle.MakeApi();
  CHECK(RunPluginLoadWithHooksForTest(&apiSingle, MakeLifecycleHooks()) == V3MF_OK);
  CHECK(g_hookLog.earlyCalls == 1 && g_hookLog.overlayCalls == 1);
  CHECK(g_hookLog.lastDeferRouteData == false);
  CHECK(IsShadowServiceRegisteredForTest());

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

  SetServiceRemovedCallback(&TestServiceRemovedCb);
  CHECK(RunPluginLoadWithHooksForTest(api, MakeLifecycleHooks()) == V3MF_OK);
  CHECK(g_hookLog.earlyCalls == 1 && g_hookLog.overlayCalls == 1);
  CHECK(IsShadowServiceRegisteredForTest());

  g_vfsNegCacheInvalidations = 0;
  InvalidateVfsNegCache();
  CHECK(g_vfsNegCacheInvalidations == 1);

  // Official testkit withdraw emits V3MF_EVENT_SERVICE_REMOVED on main thread.
  CHECK(v3mf_testkit_withdraw(V3PERF_GAME_SERVICE) == V3MF_OK);
  InvalidateVfsNegCache();
  CHECK(g_vfsNegCacheInvalidations == 1); // Detached cleanly!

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

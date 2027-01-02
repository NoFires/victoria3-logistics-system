#include "v3mf_plugin.h"
#include "hook_backend.h"

#if defined(FREIGHT_V3MF_PLUGIN) || defined(FREIGHT_ENABLE_V3MF_BRIDGE_CORE)

#include "../third_party/v3mf/v3mf.h"
#include "../third_party/v3mf/v3mf_services.h"
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <type_traits>

#ifdef FREIGHT_V3MF_PLUGIN
#include "embedded_assets.h"
#include "log.h"
#include "overlay.h"
#endif

static_assert(std::is_same_v<decltype(V3PerfSessionV1::mp_role), uint8_t (*)(void)>,
              "V3PerfSessionV1::mp_role must return uint8_t (Win64 ABI)");
static_assert(std::is_same_v<decltype(V3PerfSessionV1::mp_flag_alt), uint8_t (*)(void)>,
              "V3PerfSessionV1::mp_flag_alt must return uint8_t (Win64 ABI)");
static_assert(std::is_same_v<decltype(V3PerfSessionV1::is_singleplayer), int (*)(void)>,
              "V3PerfSessionV1::is_singleplayer must return int");
static_assert(std::is_same_v<decltype(V3PerfGameV1::invalidate_vfs_neg_cache), void (*)(void)>,
              "V3PerfGameV1::invalidate_vfs_neg_cache signature mismatch");

namespace {

// Pure POD slot so g_shadowPool[4] resides 100% in .bss (0 disk bytes under GCC 13).
// Atomicity and Dekker ordering use __atomic_* builtins with __ATOMIC_SEQ_CST.
struct ShadowSlot {
  uint32_t refs;
  uint64_t gen;
  v3::v3mf_bridge::ShadowValSnapshotV1 snap;
  v3::v3mf_bridge::ShadowValEntryV1 entries[v3::v3mf_bridge::kShadowValMaxEntries];
};
static_assert(std::is_trivial_v<ShadowSlot> || std::is_trivially_default_constructible_v<ShadowSlot>,
              "ShadowSlot must be trivially default-constructible so g_shadowPool stays in .bss");

// Fixed immortal slot pool (never deleted while process lives; zero heap alloc on read).
// Under MinGW GCC 13 with -fdata-sections, zero-initialized anon-namespace arrays
// otherwise emit .data$<sym> (1.5 MiB on disk); pin them explicitly to ALLOC-only .bss.
#if defined(__GNUC__) && !defined(__clang__)
#define V3MF_BRIDGE_BSS __attribute__((section(".bss")))
#else
#define V3MF_BRIDGE_BSS
#endif
V3MF_BRIDGE_BSS ShadowSlot g_shadowPool[v3::v3mf_bridge::kShadowValPoolSize];
V3MF_BRIDGE_BSS uint64_t g_latestPacked; // 0 = empty; else (gen << 8) | (slotIndex + 1)
V3MF_BRIDGE_BSS uint64_t g_publishGen;
#undef V3MF_BRIDGE_BSS
std::mutex g_publishMutex;

std::atomic<bool> g_pluginMode{false};
std::atomic<bool> g_mainInitialized{false};
std::atomic<bool> g_serviceRegistered{false};
std::atomic<bool> g_processExiting{false};
std::atomic<const V3MF_API*> g_api{nullptr};
std::atomic<const V3PerfGuiV1*> g_guiService{nullptr};
std::atomic<const V3PerfSessionV1*> g_sessionService{nullptr};
std::atomic<const V3PerfGameV1*> g_gameService{nullptr};
std::atomic<bool> g_guiFromGame{false};
std::atomic<bool> g_sessionFromGame{false};

std::atomic<v3::v3mf_bridge::SessionResetCallback> g_sessionResetCb{nullptr};
std::atomic<v3::v3mf_bridge::ServiceRemovedCallback> g_serviceRemovedCb{nullptr};
std::atomic<v3::v3mf_bridge::ProcessExitCallback> g_processExitCb{nullptr};

std::wstring g_pluginRootDir;
std::mutex g_rootMutex;

std::mutex g_hooksMutex;
v3::v3mf_bridge::LifecycleTestHooks g_activeHooks{};

bool AsciiIEquals(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    auto lower = [](unsigned char c) -> char {
      return (c >= 'A' && c <= 'Z') ? char(c + ('a' - 'A')) : char(c);
    };
    if (lower(static_cast<unsigned char>(a[i])) != lower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

bool IsValidSha256Hex64(const char* s) noexcept {
  if (!s) return false;
  for (size_t i = 0; i < 64u; ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c == '\0') return false;
    const bool digit = (c >= '0' && c <= '9');
    const bool hexLo = (c >= 'a' && c <= 'f');
    if (!digit && !hexLo) return false;
  }
  return s[64] == '\0';
}

const v3::v3mf_bridge::ShadowValSnapshotV1* AcquireLatestShadow(uint64_t expected_session_gen) {
  for (int attempt = 0; attempt < 16; ++attempt) {
    const uint64_t packed = __atomic_load_n(&g_latestPacked, __ATOMIC_SEQ_CST);
    if (packed == 0) return nullptr;
    const uint32_t slotIdx = uint32_t(packed & 0xFFu) - 1u;
    const uint64_t expectedGen = packed >> 8;
    if (slotIdx >= v3::v3mf_bridge::kShadowValPoolSize) return nullptr;

    ShadowSlot& slot = g_shadowPool[slotIdx];
    __atomic_fetch_add(&slot.refs, 1u, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&g_latestPacked, __ATOMIC_SEQ_CST) == packed &&
        __atomic_load_n(&slot.gen, __ATOMIC_SEQ_CST) == expectedGen) {
      if (expected_session_gen != 0 && slot.snap.session_gen != expected_session_gen) {
        __atomic_fetch_sub(&slot.refs, 1u, __ATOMIC_SEQ_CST);
        return nullptr;
      }
      return &slot.snap;
    }
    __atomic_fetch_sub(&slot.refs, 1u, __ATOMIC_SEQ_CST);
  }
  return nullptr;
}

void ReleaseShadow(const v3::v3mf_bridge::ShadowValSnapshotV1* snap) {
  if (!snap) return;
  for (uint32_t i = 0; i < v3::v3mf_bridge::kShadowValPoolSize; ++i) {
    ShadowSlot& slot = g_shadowPool[i];
    if (snap == &slot.snap) {
      uint32_t cur = __atomic_load_n(&slot.refs, __ATOMIC_SEQ_CST);
      while (cur > 0) {
        if (__atomic_compare_exchange_n(&slot.refs, &cur, cur - 1u, true,
                                          __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
          break;
        }
      }
      return;
    }
  }
}

const v3::v3mf_bridge::ShadowValServiceV1 g_shadowService{
    uint32_t(sizeof(v3::v3mf_bridge::ShadowValServiceV1)),
    v3::v3mf_bridge::kShadowValAbiVersion,
    &AcquireLatestShadow,
    &ReleaseShadow,
};

void ClearBorrowedHostServices() noexcept {
  g_guiService.store(nullptr, std::memory_order_release);
  g_sessionService.store(nullptr, std::memory_order_release);
  g_gameService.store(nullptr, std::memory_order_release);
  g_guiFromGame.store(false, std::memory_order_release);
  g_sessionFromGame.store(false, std::memory_order_release);
}

void ProbeHostServices(const V3MF_API* api) {
  ClearBorrowedHostServices();
  if (!api || !V3MF_HAS(api, get_service)) return;

  const V3PerfGameV1* game = v3perf_game_get(api);
  if (game) {
    g_gameService.store(game, std::memory_order_release);
  }

  const V3PerfGuiV1* gui = v3perf_gui_get(api);
  if (gui) {
    g_guiService.store(gui, std::memory_order_release);
    g_guiFromGame.store(false, std::memory_order_release);
  } else if (game && v3perf_gui_valid(game->gui)) {
    g_guiService.store(game->gui, std::memory_order_release);
    g_guiFromGame.store(true, std::memory_order_release);
  }

  const V3PerfSessionV1* sess = v3perf_session_get(api);
  if (sess) {
    g_sessionService.store(sess, std::memory_order_release);
    g_sessionFromGame.store(false, std::memory_order_release);
  } else if (game && v3perf_session_valid(game->session)) {
    g_sessionService.store(game->session, std::memory_order_release);
    g_sessionFromGame.store(true, std::memory_order_release);
  }
}

v3::v3mf_bridge::LifecycleTestHooks SnapshotHooks() {
  std::lock_guard<std::mutex> lock(g_hooksMutex);
  return g_activeHooks;
}

void HandleServiceRemoved(const char* serviceName) noexcept {
  if (!serviceName || !serviceName[0]) return;
  try {
    const std::string_view name(serviceName);
    if (AsciiIEquals(name, V3PERF_GUI_SERVICE)) {
      g_guiService.store(nullptr, std::memory_order_release);
      g_guiFromGame.store(false, std::memory_order_release);
    } else if (AsciiIEquals(name, V3PERF_SESSION_SERVICE)) {
      g_sessionService.store(nullptr, std::memory_order_release);
      g_sessionFromGame.store(false, std::memory_order_release);
    } else if (AsciiIEquals(name, V3PERF_GAME_SERVICE)) {
      g_gameService.store(nullptr, std::memory_order_release);
      if (g_guiFromGame.exchange(false, std::memory_order_acq_rel)) {
        g_guiService.store(nullptr, std::memory_order_release);
      }
      if (g_sessionFromGame.exchange(false, std::memory_order_acq_rel)) {
        g_sessionService.store(nullptr, std::memory_order_release);
      }
    }

    if (AsciiIEquals(name, "v3mf.vfs.v1")) {
      const auto hooks = SnapshotHooks();
      if (hooks.on_vfs_service_removed) {
        hooks.on_vfs_service_removed(serviceName);
      }
    }

    if (auto cb = g_serviceRemovedCb.load(std::memory_order_acquire)) {
      cb(serviceName);
    }
  } catch (...) {
  }
}

void HandleSessionReset(const V3SessionResetEventV1* ev) noexcept {
  try {
    v3::v3mf_bridge::ClearShadowValuation();
    if (!ev || ev->struct_size < sizeof(V3SessionResetEventV1)) return;
    if (auto cb = g_sessionResetCb.load(std::memory_order_acquire)) {
      cb(ev->session_gen, ev->reason);
    }
  } catch (...) {
  }
}

void HandleProcessExit(const V3MF_API* api, int32_t exitCode) noexcept {
  if (g_processExiting.exchange(true, std::memory_order_acq_rel)) return;
  try {
    // Strict shutdown order (never join worker threads under RtlExitUserProcess):
    // 1. ClearShadowValuation()
    // 2. unregister_service("freight.shadow_valuation.v1")
    // 3. Clear borrowed service pointers & notify overlay non-blocking stop
    // 4. Flush logs
    v3::v3mf_bridge::ClearShadowValuation();

    if (g_serviceRegistered.exchange(false, std::memory_order_acq_rel)) {
      if (api && V3MF_HAS(api, unregister_service)) {
        (void)api->unregister_service(v3::v3mf_bridge::kShadowValServiceName);
      }
    }

    ClearBorrowedHostServices();

    if (auto cb = g_processExitCb.load(std::memory_order_acquire)) {
      cb(exitCode);
    }

    const auto hooks = SnapshotHooks();
    if (hooks.flush_log) {
      hooks.flush_log();
    }
  } catch (...) {
  }
}

void OnServiceRemovedEvent(const char*, void* data, void*) {
  if (!data) return;
  const auto* ev = static_cast<const V3MF_ServiceRemoved*>(data);
  if (ev->struct_size < sizeof(V3MF_ServiceRemoved)) return;
  char nameCopy[sizeof(ev->name) + 1]{};
  std::memcpy(nameCopy, ev->name, sizeof(ev->name));
  nameCopy[sizeof(ev->name)] = '\0';
  HandleServiceRemoved(nameCopy);
}

void OnSessionResetEvent(const char*, void* data, void*) {
  HandleSessionReset(static_cast<const V3SessionResetEventV1*>(data));
}

void OnProcessExitEvent(const char*, void* data, void*) {
  const int32_t exitCode = data ? *static_cast<const int32_t*>(data) : 0;
  HandleProcessExit(g_api.load(std::memory_order_acquire), exitCode);
}

bool RunMainPhaseInit(const V3MF_API* api, const v3::v3mf_bridge::LifecycleTestHooks& hooks,
                      std::string* outErr) noexcept {
  if (g_processExiting.load(std::memory_order_acquire)) {
    if (outErr) *outErr = "process exiting";
    return false;
  }
  try {
    ProbeHostServices(api);
    std::string err;
    const bool ok = hooks.init_overlay ? hooks.init_overlay(&err) : false;
    if (!ok) {
      if (outErr) *outErr = err.empty() ? "unknown" : err;
      if (api && V3MF_HAS(api, log)) {
        api->log(V3MF_LOG_ERROR, "v3_freight", "Phase 2 main-thread init failed: %s",
                 err.empty() ? "unknown" : err.c_str());
      }
      if (hooks.rollback_main_phase) {
        hooks.rollback_main_phase();
      }
      v3::v3mf_bridge::ClearShadowValuation();
      if (g_serviceRegistered.exchange(false, std::memory_order_acq_rel) &&
          api && V3MF_HAS(api, unregister_service)) {
        (void)api->unregister_service(v3::v3mf_bridge::kShadowValServiceName);
      }
      return false;
    }

    if (api && V3MF_HAS(api, register_service)) {
      const int rc = api->register_service(v3::v3mf_bridge::kShadowValServiceName,
                                           v3::v3mf_bridge::GetShadowValServiceV1());
      if (rc == V3MF_OK) {
        g_serviceRegistered.store(true, std::memory_order_release);
      } else if (V3MF_HAS(api, log)) {
        api->log(V3MF_LOG_WARN, "v3_freight",
                 "register_service(%s) returned rc=%d; continuing without shadow valuation export",
                 v3::v3mf_bridge::kShadowValServiceName, rc);
      }
    }
    return true;
  } catch (...) {
    if (outErr) *outErr = "unhandled exception during Phase 2 main-thread init";
    try {
      if (hooks.rollback_main_phase) hooks.rollback_main_phase();
      v3::v3mf_bridge::ClearShadowValuation();
      if (g_serviceRegistered.exchange(false, std::memory_order_acq_rel) &&
          api && V3MF_HAS(api, unregister_service)) {
        (void)api->unregister_service(v3::v3mf_bridge::kShadowValServiceName);
      }
    } catch (...) {
    }
    return false;
  }
}

void OnMainReadyEvent(const char*, void*, void*) {
  if (g_mainInitialized.exchange(true, std::memory_order_acq_rel)) return;
  const V3MF_API* api = g_api.load(std::memory_order_acquire);
  if (!api || g_processExiting.load(std::memory_order_acquire)) return;
  const auto hooks = SnapshotHooks();
  std::string err;
  (void)RunMainPhaseInit(api, hooks, &err);
}

void UnsubscribeLifecycleEvents(const V3MF_API* api, bool mainReady, bool processExit,
                                bool sessionReset, bool serviceRemoved) noexcept {
  if (!api || !V3MF_HAS(api, off_event)) return;
  try {
    if (mainReady) (void)api->off_event(V3MF_EVENT_MAIN_READY, &OnMainReadyEvent, nullptr);
    if (processExit) (void)api->off_event(V3MF_EVENT_PROCESS_EXIT, &OnProcessExitEvent, nullptr);
    if (sessionReset) (void)api->off_event(V3MF_EVENT_SESSION_RESET, &OnSessionResetEvent, nullptr);
    if (serviceRemoved) (void)api->off_event(V3MF_EVENT_SERVICE_REMOVED, &OnServiceRemovedEvent, nullptr);
  } catch (...) {
  }
}

int ExecutePluginLoad(const V3MF_API* api, const v3::v3mf_bridge::LifecycleTestHooks& hooks,
                      bool pinSelfOnSuccess) {
  if (!api || api->api_version < 2u ||
      !V3MF_HAS(api, plugin_dir_utf8) ||
      !V3MF_HAS(api, hook_raw) ||
      !V3MF_HAS(api, unhook)) {
    return V3MF_EARG;
  }

  const std::wstring rootDir = v3::v3mf_bridge::NormalizePluginDirUtf8(api->plugin_dir_utf8());
  if (rootDir.empty()) return V3MF_EARG;

  {
    std::lock_guard<std::mutex> lock(g_hooksMutex);
    g_activeHooks = hooks;
  }
  {
    std::lock_guard<std::mutex> lock(g_rootMutex);
    g_pluginRootDir = rootDir;
  }
  g_processExiting.store(false, std::memory_order_release);
  g_mainInitialized.store(false, std::memory_order_release);
  g_serviceRegistered.store(false, std::memory_order_release);
  g_api.store(api, std::memory_order_release);
  g_pluginMode.store(true, std::memory_order_release);
  v3::hooks::SetV3mfApi(api);
  ProbeHostServices(api);

  bool subServiceRemoved = false;
  bool subSessionReset = false;
  bool subProcessExit = false;
  bool subMainReady = false;

  auto abortLoad = [&](bool rollbackEarly) -> int {
    UnsubscribeLifecycleEvents(api, subMainReady, subProcessExit, subSessionReset, subServiceRemoved);
    if (rollbackEarly && hooks.rollback_early) {
      try {
        hooks.rollback_early();
      } catch (...) {
      }
    }
    v3::v3mf_bridge::ClearShadowValuation();
    if (g_serviceRegistered.exchange(false, std::memory_order_acq_rel) &&
        V3MF_HAS(api, unregister_service)) {
      (void)api->unregister_service(v3::v3mf_bridge::kShadowValServiceName);
    }
    ClearBorrowedHostServices();
    v3::hooks::SetV3mfApi(nullptr);
    g_api.store(nullptr, std::memory_order_release);
    g_pluginMode.store(false, std::memory_order_release);
    return V3MF_EFAIL;
  };

  if (V3MF_HAS(api, on_event)) {
    if (api->on_event(V3MF_EVENT_SERVICE_REMOVED, &OnServiceRemovedEvent, nullptr) == V3MF_OK) {
      subServiceRemoved = true;
    }
    if (api->on_event(V3MF_EVENT_SESSION_RESET, &OnSessionResetEvent, nullptr) == V3MF_OK) {
      subSessionReset = true;
    }
    if (api->on_event(V3MF_EVENT_PROCESS_EXIT, &OnProcessExitEvent, nullptr) == V3MF_OK) {
      subProcessExit = true;
    }
  }

  const char* rawExeSha = V3MF_HAS(api, exe_sha256) ? api->exe_sha256() : nullptr;
  const char* precomputedExeSha = IsValidSha256Hex64(rawExeSha) ? rawExeSha : nullptr;
  const bool earlyOnly = V3MF_HAS(api, is_early_init_phase) && (api->is_early_init_phase() != 0);

  std::string err;
  bool earlyOk = false;
  try {
    earlyOk = hooks.init_early ? hooks.init_early(rootDir, precomputedExeSha, earlyOnly, &err) : false;
  } catch (...) {
    err = "unhandled exception during FreightInitEarly";
    earlyOk = false;
  }
  if (!earlyOk) {
    if (V3MF_HAS(api, log)) {
      api->log(V3MF_LOG_ERROR, "v3_freight", "FreightInitEarly failed: %s",
               err.empty() ? "unknown" : err.c_str());
    }
    return abortLoad(/*rollbackEarly=*/true);
  }

  if (earlyOnly) {
    if (!V3MF_HAS(api, on_event) ||
        api->on_event(V3MF_EVENT_MAIN_READY, &OnMainReadyEvent, nullptr) != V3MF_OK) {
      if (V3MF_HAS(api, log)) {
        api->log(V3MF_LOG_ERROR, "v3_freight",
                 "failed to subscribe V3MF_EVENT_MAIN_READY during early init; aborting load");
      }
      return abortLoad(/*rollbackEarly=*/true);
    }
    subMainReady = true;
  } else {
    if (V3MF_HAS(api, log)) {
      api->log(V3MF_LOG_WARN, "v3_freight",
               "v3mf_plugin_load running outside early phase; executing Phase 2 inline");
    }
    g_mainInitialized.store(true, std::memory_order_release);
    if (!RunMainPhaseInit(api, hooks, &err)) {
      return abortLoad(/*rollbackEarly=*/true);
    }
  }

  if (pinSelfOnSuccess) {
    // Pin this module ONLY right before reporting success (never on failure).
    HMODULE pinned = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&ExecutePluginLoad), &pinned);
  }
  return V3MF_OK;
}

std::wstring Utf8ToWide(const char* s) {
  if (!s || !s[0]) return {};
  const int need = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
  if (need <= 1) return {};
  std::wstring out(static_cast<size_t>(need - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), need);
  return out;
}

} // namespace

namespace v3::v3mf_bridge {

std::wstring NormalizePluginDirUtf8(const char* dirUtf8) {
  std::wstring out = Utf8ToWide(dirUtf8);
  while (!out.empty() && (out.back() == L'\\' || out.back() == L'/')) {
    out.pop_back();
  }
  return out;
}

void ResetBridgeStateForTest() {
  ClearShadowValuation();
  ClearBorrowedHostServices();
  g_sessionResetCb.store(nullptr, std::memory_order_release);
  g_serviceRemovedCb.store(nullptr, std::memory_order_release);
  g_processExitCb.store(nullptr, std::memory_order_release);
  g_api.store(nullptr, std::memory_order_release);
  g_pluginMode.store(false, std::memory_order_release);
  g_mainInitialized.store(false, std::memory_order_release);
  g_serviceRegistered.store(false, std::memory_order_release);
  g_processExiting.store(false, std::memory_order_release);
  v3::hooks::SetV3mfApi(nullptr);
  {
    std::lock_guard<std::mutex> lock(g_rootMutex);
    g_pluginRootDir.clear();
  }
  {
    std::lock_guard<std::mutex> lock(g_hooksMutex);
    g_activeHooks = {};
  }
}

void ProbeHostServicesForTest(const V3MF_API* api) {
  ProbeHostServices(api);
}

void DispatchServiceRemovedForTest(const char* service_name) {
  HandleServiceRemoved(service_name);
}

void DispatchSessionResetForTest(const V3SessionResetEventV1* ev) {
  HandleSessionReset(ev);
}

void DispatchProcessExitForTest(const V3MF_API* api, int32_t exit_code, bool service_registered) {
  g_processExiting.store(false, std::memory_order_release);
  g_serviceRegistered.store(service_registered, std::memory_order_release);
  HandleProcessExit(api, exit_code);
}

int RunPluginLoadWithHooksForTest(const V3MF_API* api, const LifecycleTestHooks& hooks) {
  return ExecutePluginLoad(api, hooks, /*pinSelfOnSuccess=*/false);
}

bool IsShadowServiceRegisteredForTest() {
  return g_serviceRegistered.load(std::memory_order_acquire);
}

bool IsMainPhaseInitializedForTest() {
  return g_mainInitialized.load(std::memory_order_acquire);
}

void NotifyGuiDirty() {
  const V3PerfGuiV1* svc = g_guiService.load(std::memory_order_acquire);
  if (svc && svc->mark_gui_dirty) {
    try {
      svc->mark_gui_dirty();
    } catch (...) {
    }
  }
}

void InvalidateVfsNegCache() {
  const V3PerfGameV1* svc = g_gameService.load(std::memory_order_acquire);
  if (svc && svc->invalidate_vfs_neg_cache) {
    try {
      svc->invalidate_vfs_neg_cache();
    } catch (...) {
    }
  }
}

bool IsHostPluginMode() {
  return g_pluginMode.load(std::memory_order_acquire);
}

bool IsProcessExiting() {
  return g_processExiting.load(std::memory_order_acquire);
}

const V3MF_API* GetHostApi() {
  return g_api.load(std::memory_order_acquire);
}

std::wstring PluginRootDir() {
  std::lock_guard<std::mutex> lock(g_rootMutex);
  return g_pluginRootDir;
}

bool QueryHostIsMultiplayer(bool* out_is_mp) {
  if (out_is_mp) *out_is_mp = false;
  const V3PerfSessionV1* sess = g_sessionService.load(std::memory_order_acquire);
  if (!sess || !sess->is_singleplayer) return false;
  try {
    bool isMp = (sess->is_singleplayer() == 0);
    if (sess->mp_role && sess->mp_role() != 0u) isMp = true;
    if (sess->mp_flag_alt) {
      const uint8_t alt = sess->mp_flag_alt();
      if (alt != 0u && alt != UINT8_MAX) isMp = true;
    }
    if (out_is_mp) *out_is_mp = isMp;
    return true;
  } catch (...) {
    return false;
  }
}

bool IsHostBlockedByMultiplayer() {
  bool isMp = false;
  return QueryHostIsMultiplayer(&isMp) && isMp;
}

uint64_t QueryHostSessionGen() {
  const V3PerfSessionV1* sess = g_sessionService.load(std::memory_order_acquire);
  if (!sess || !sess->session_gen) return 0u;
  try {
    return sess->session_gen();
  } catch (...) {
    return 0u;
  }
}

void SetSessionResetCallback(SessionResetCallback cb) {
  g_sessionResetCb.store(cb, std::memory_order_release);
}

void SetServiceRemovedCallback(ServiceRemovedCallback cb) {
  g_serviceRemovedCb.store(cb, std::memory_order_release);
}

void SetProcessExitCallback(ProcessExitCallback cb) {
  g_processExitCb.store(cb, std::memory_order_release);
}

void PublishShadowValuation(uint64_t tick_week, const ShadowValEntryV1* entries,
                            uint32_t count, uint32_t flags) {
  if (g_processExiting.load(std::memory_order_acquire)) return;
  std::lock_guard<std::mutex> lock(g_publishMutex);
  const uint64_t curPacked = __atomic_load_n(&g_latestPacked, __ATOMIC_SEQ_CST);
  const int curSlot = curPacked ? int(curPacked & 0xFFu) - 1 : -1;

  int chosen = -1;
  for (int i = 0; i < int(kShadowValPoolSize); ++i) {
    if (i == curSlot) continue;
    if (__atomic_load_n(&g_shadowPool[i].refs, __ATOMIC_SEQ_CST) == 0u) {
      chosen = i;
      break;
    }
  }
  if (chosen < 0) return; // All non-latest slots are pinned by readers; skip without blocking.

  ShadowSlot& slot = g_shadowPool[chosen];
  const uint32_t copyCount = entries ? std::min<uint32_t>(count, kShadowValMaxEntries) : 0u;
  if (copyCount > 0) {
    std::memcpy(slot.entries, entries, size_t(copyCount) * sizeof(ShadowValEntryV1));
    std::sort(slot.entries, slot.entries + copyCount, [](const auto& a, const auto& b) {
      return a.state_id != b.state_id ? a.state_id < b.state_id : a.good_id < b.good_id;
    });
  }

  const uint64_t sessionGen = QueryHostSessionGen();
  const uint64_t nextGen = (__atomic_fetch_add(&g_publishGen, 1u, __ATOMIC_SEQ_CST) + 1u) &
                           0x00FFFFFFFFFFFFFFULL;
  slot.snap = ShadowValSnapshotV1{};
  slot.snap.struct_size = uint32_t(sizeof(ShadowValSnapshotV1));
  slot.snap.abi_version = kShadowValAbiVersion;
  slot.snap.session_gen = sessionGen;
  slot.snap.week_index = tick_week;
  slot.snap.global_flags = flags | kShadowValFlagReadOnly;
  slot.snap.entry_count = copyCount;
  slot.snap.entries = copyCount ? slot.entries : nullptr;
  slot.snap.opaque = &slot;

  __atomic_store_n(&slot.gen, nextGen, __ATOMIC_SEQ_CST);
  __atomic_store_n(&g_latestPacked, (nextGen << 8) | uint64_t(chosen + 1), __ATOMIC_SEQ_CST);
}

void ClearShadowValuation() {
  std::lock_guard<std::mutex> lock(g_publishMutex);
  __atomic_store_n(&g_latestPacked, 0, __ATOMIC_SEQ_CST);
}

const ShadowValServiceV1* GetShadowValServiceV1() {
  return &g_shadowService;
}

} // namespace v3::v3mf_bridge

// Exported compile-time .rdata manifest inspected from disk before LoadLibraryW.
// Must remain non-static extern "C" __declspec(dllexport) const.
#if defined(FREIGHT_V3MF_PLUGIN)
#ifndef FREIGHT_PLUGIN_VERSION
#define FREIGHT_PLUGIN_VERSION "0.1.1"
#endif
#if defined(FREIGHT_PROFILE_1153)
#define FREIGHT_PLUGIN_GAME_BUILDS "release/1.15.3;6b0d428d-612f000"
#else
#define FREIGHT_PLUGIN_GAME_BUILDS "release/1.15.1"
#endif
extern "C" __declspec(dllexport) const V3MF_PluginManifest v3mf_plugin_manifest = {
    uint32_t(sizeof(V3MF_PluginManifest)),
    uint32_t(V3MF_FLAG_REQUIRE_BUILD | V3MF_FLAG_EARLY_INIT),
    2u,
    0u,
    "v3_freight",
    FREIGHT_PLUGIN_VERSION,
    "NoFires",
    "Victoria 3 Freight Logistics & Ironroad Native Plugin",
    FREIGHT_PLUGIN_GAME_BUILDS,
    nullptr,
    "hook,gfx,config,content",
};

static_assert(sizeof(V3MF_PluginManifest) >= 72, "V3MF_PluginManifest must be >= 72 bytes");

namespace {

bool ProductionInitEarly(const std::wstring& rootDir, const char* precomputedExeSha256,
                         bool deferRouteData, std::string* error) {
  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&ProductionInitEarly), &self);
  return v3::FreightInitEarly(self, rootDir, /*installVeh=*/false, error,
                              precomputedExeSha256, deferRouteData);
}

bool ProductionInitOverlay(std::string* error) {
  return v3::FreightInitOverlay(error);
}

void ProductionRollbackEarly() {
  v3::FreightRollbackEarly();
}

void ProductionRollbackMainPhase() {
  v3::FreightRollbackMainPhase();
}

void ProductionOnVfsServiceRemoved(const char* serviceName) {
  std::string err;
  (void)v3::OnEmbeddedVfsServiceRemoved(serviceName, &err);
}

void ProductionFlushLog() {
  v3::LogFlush(true);
}

} // namespace

extern "C" __declspec(dllexport) int v3mf_plugin_load(const V3MF_API* api) {
  v3::v3mf_bridge::LifecycleTestHooks hooks{};
  hooks.init_early = &ProductionInitEarly;
  hooks.init_overlay = &ProductionInitOverlay;
  hooks.rollback_early = &ProductionRollbackEarly;
  hooks.rollback_main_phase = &ProductionRollbackMainPhase;
  hooks.on_vfs_service_removed = &ProductionOnVfsServiceRemoved;
  hooks.flush_log = &ProductionFlushLog;
  return ExecutePluginLoad(api, hooks, /*pinSelfOnSuccess=*/true);
}
#endif

#endif // FREIGHT_V3MF_PLUGIN || FREIGHT_ENABLE_V3MF_BRIDGE_CORE

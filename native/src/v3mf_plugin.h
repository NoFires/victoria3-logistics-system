#pragma once
#include <cstdint>
#include <string>

struct V3MF_API;
struct V3SessionResetEventV1;

namespace v3::v3mf_bridge {

inline constexpr uint32_t kShadowValAbiVersion = 1u;
inline constexpr uint32_t kShadowValPoolSize = 4u;
inline constexpr uint32_t kShadowValMaxEntries = 4096u;

inline constexpr uint32_t kShadowValFlagReadOnly  = (1u << 0);
inline constexpr uint32_t kShadowValFlagEstimated = (1u << 1);
inline constexpr uint32_t kShadowValFlagMixedIntl = (1u << 2);
inline constexpr uint32_t kShadowValFlagSimulated = (1u << 3);
inline constexpr uint32_t kShadowValFlagStale     = (1u << 4);

inline constexpr const char* kShadowValServiceName = "freight.shadow_valuation.v1";
inline constexpr const char* kPerfGuiServiceName = "v3perf.gui.v1";
inline constexpr const char* kPerfSessionServiceName = "v3perf.session.v1";
inline constexpr const char* kPerfGameServiceName = "v3perf.game.v1";
inline constexpr const char* kGuiVarsServiceName = "v3mf.gui_vars.v1";
inline constexpr const char* kMemoryServiceName = "v3mf.memory.v1";
inline constexpr const char* kDiagCommandName = "freight";

// Pure POD entry sorted ascending by (state_id, good_id).
// Currency/ratios use 1e5 fixed-point; quantities use milli-orders (1e3).
struct ShadowValEntryV1 {
  uint32_t state_id;
  uint32_t good_id;
  uint32_t market_id;
  uint32_t flags;
  int64_t  origin_price_fixed;
  int64_t  landed_unit_price_fixed;
  int64_t  marginal_unit_freight_fixed;
  int64_t  delivered_milli;
  int64_t  unmet_source_milli;
  int64_t  unmet_transport_milli;
  int64_t  stock_milli;
  int64_t  stock_coverage_weeks_fixed;
  int64_t  effective_output_cap_fixed;
  int64_t  buyer_share_fixed;
};

struct ShadowValSnapshotV1 {
  uint32_t struct_size;
  uint32_t abi_version;
  uint64_t session_gen;
  uint64_t native_world_ptr;
  uint64_t world_epoch;
  uint64_t game_hour;
  uint64_t week_index;
  uint64_t plan_digest;
  uint32_t global_flags;
  uint32_t entry_count;
  const ShadowValEntryV1* entries;
  void* opaque;
};

// Fixed-slot-pool lock-free read-only service table (no cross-DLL lookup callback).
struct ShadowValServiceV1 {
  uint32_t struct_size = 0;
  uint32_t abi_version = kShadowValAbiVersion;
  const ShadowValSnapshotV1* (*acquire_latest)(uint64_t expected_session_gen) = nullptr;
  void (*release)(const ShadowValSnapshotV1* snap) = nullptr;
};

struct HostProcessMemoryStats {
  uint32_t page_fault_count = 0;
  uint64_t private_bytes = 0;
  uint64_t working_set_bytes = 0;
  uint64_t peak_working_set_bytes = 0;
  uint64_t pagefile_bytes = 0;
};

struct ShadowValPublishMeta {
  uint64_t native_world_ptr = 0;
  uint64_t world_epoch = 0;
  uint64_t game_hour = 0;
  uint64_t week_index = 0;
  uint64_t plan_digest = 0;
};

using SessionResetCallback = void (*)(uint64_t session_gen, uint32_t reason);
using ServiceRemovedCallback = void (*)(const char* service_name);
using ProcessExitCallback = void (*)(int32_t exit_code);
using ConfigReloadCallback = void (*)();
using DiagCommandFormatter = std::string (*)(const char* args);
using PluginsLoadedCallback = void (*)(const V3MF_API* api);
using MainFrameCallback = void (*)(void* user);
using HostLogMirrorBridgeFn = void (*)(int v3mf_level, const char* msg);

inline bool LookupShadowValEntry(const ShadowValSnapshotV1* snap,
                                 uint32_t state_id, uint32_t good_id,
                                 ShadowValEntryV1* out_entry) {
  if (!snap || !out_entry || !snap->entries || snap->entry_count == 0) return false;
  if (snap->struct_size < sizeof(ShadowValSnapshotV1) ||
      snap->abi_version != kShadowValAbiVersion) {
    return false;
  }
  uint32_t lo = 0, hi = snap->entry_count;
  while (lo < hi) {
    const uint32_t mid = lo + (hi - lo) / 2u;
    const auto& e = snap->entries[mid];
    if (e.state_id < state_id || (e.state_id == state_id && e.good_id < good_id)) {
      lo = mid + 1u;
    } else if (e.state_id > state_id || e.good_id > good_id) {
      hi = mid;
    } else {
      *out_entry = e;
      return true;
    }
  }
  return false;
}

#if defined(FREIGHT_V3MF_PLUGIN) || defined(FREIGHT_ENABLE_V3MF_BRIDGE_CORE)

void NotifyGuiDirty();
void InvalidateVfsNegCache();
bool IsHostPluginMode();
bool IsProcessExiting();
const V3MF_API* GetHostApi();
std::wstring PluginRootDir();
bool QueryHostIsMultiplayer(bool* out_is_mp);
bool IsHostBlockedByMultiplayer();
uint64_t QueryHostSessionGen();
bool QueryHostProcessMemory(HostProcessMemoryStats* out);
void SetSessionResetCallback(SessionResetCallback cb);
void SetServiceRemovedCallback(ServiceRemovedCallback cb);
void SetProcessExitCallback(ProcessExitCallback cb);
void SetConfigReloadCallback(ConfigReloadCallback cb);
void SetDiagCommandFormatter(DiagCommandFormatter cb);
void SetPluginsLoadedCallback(PluginsLoadedCallback cb);
bool RegisterMainFrameCallback(MainFrameCallback fn, void* user);
bool UnregisterMainFrameCallback(MainFrameCallback fn, void* user);
void PublishShadowValuation(uint64_t tick_week, const ShadowValEntryV1* entries,
                            uint32_t count, uint32_t flags);
void PublishShadowValuation(const ShadowValPublishMeta& meta,
                            const ShadowValEntryV1* entries,
                            uint32_t count, uint32_t flags);
void ClearShadowValuation();
const ShadowValServiceV1* GetShadowValServiceV1();

// Helpers exposed for unit testing without pulling in overlay/dllmain.
struct LifecycleTestHooks {
  bool (*init_early)(const std::wstring& root_dir, const char* precomputed_exe_sha256,
                     bool defer_route_data, std::string* error) = nullptr;
  bool (*init_overlay)(std::string* error) = nullptr;
  void (*rollback_early)() = nullptr;
  void (*rollback_main_phase)() = nullptr;
  void (*on_vfs_service_removed)(const char* service_name) = nullptr;
  void (*flush_log)() = nullptr;
  void (*set_host_log_mirror)(HostLogMirrorBridgeFn fn) = nullptr;
};

std::wstring NormalizePluginDirUtf8(const char* dirUtf8);
void ResetBridgeStateForTest();
void ProbeHostServicesForTest(const V3MF_API* api);
void DispatchServiceRemovedForTest(const char* service_name);
void DispatchSessionResetForTest(const V3SessionResetEventV1* ev);
void DispatchPluginsLoadedForTest(const V3MF_API* api);
void DispatchConfigReloadForTest(const char* target_id);
void DispatchDiagCommandForTest(const char* args);
void DispatchMainPhaseRollbackForTest(const V3MF_API* api);
void DispatchProcessExitForTest(const V3MF_API* api, int32_t exit_code, bool service_registered);
int RunPluginLoadWithHooksForTest(const V3MF_API* api, const LifecycleTestHooks& hooks);
bool IsShadowServiceRegisteredForTest();
bool IsDiagCommandRegisteredForTest();
bool IsMainPhaseInitializedForTest();

#else

inline void NotifyGuiDirty() {}
inline void InvalidateVfsNegCache() {}
inline bool IsHostPluginMode() { return false; }
inline bool IsProcessExiting() { return false; }
inline const V3MF_API* GetHostApi() { return nullptr; }
inline std::wstring PluginRootDir() { return {}; }
inline bool QueryHostIsMultiplayer(bool* out_is_mp) {
  if (out_is_mp) *out_is_mp = false;
  return false;
}
inline bool IsHostBlockedByMultiplayer() { return false; }
inline uint64_t QueryHostSessionGen() { return 0; }
inline bool QueryHostProcessMemory(HostProcessMemoryStats*) { return false; }
inline void SetSessionResetCallback(SessionResetCallback) {}
inline void SetServiceRemovedCallback(ServiceRemovedCallback) {}
inline void SetProcessExitCallback(ProcessExitCallback) {}
inline void SetConfigReloadCallback(ConfigReloadCallback) {}
inline void SetDiagCommandFormatter(DiagCommandFormatter) {}
inline void SetPluginsLoadedCallback(PluginsLoadedCallback) {}
inline bool RegisterMainFrameCallback(MainFrameCallback, void*) { return false; }
inline bool UnregisterMainFrameCallback(MainFrameCallback, void*) { return false; }
inline void PublishShadowValuation(uint64_t, const ShadowValEntryV1*, uint32_t, uint32_t) {}
inline void PublishShadowValuation(const ShadowValPublishMeta&, const ShadowValEntryV1*,
                                   uint32_t, uint32_t) {}
inline void ClearShadowValuation() {}
inline const ShadowValServiceV1* GetShadowValServiceV1() { return nullptr; }

#endif

} // namespace v3::v3mf_bridge

#include "v3mf_plugin.h"
#include "hook_backend.h"

#if defined(FREIGHT_V3MF_PLUGIN) || defined(FREIGHT_ENABLE_V3MF_BRIDGE_CORE)

#include "../third_party/v3mf/v3mf.h"
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>

#ifdef FREIGHT_V3MF_PLUGIN
#include "overlay.h"
#endif

namespace {

// Minimal local POD mirrors of optional V3Performance host services (ABI v1).
struct PerfGuiServiceV1 {
  uint32_t struct_size;
  uint32_t abi_version;
  void (*mark_gui_dirty)(void);
  uint64_t (*gui_dirty_epoch)(void);
};

struct PerfSessionServiceV1 {
  uint32_t struct_size;
  uint32_t abi_version;
  uint64_t (*session_gen)(void);
  int32_t (*mp_role)(void);
  int32_t (*mp_flag_alt)(void);
  int (*is_singleplayer)(void);
};

struct ShadowSlot {
  std::atomic<uint32_t> refs{0};
  std::atomic<uint64_t> gen{0};
  v3::v3mf_bridge::ShadowValSnapshotV1 snap{};
  v3::v3mf_bridge::ShadowValEntryV1 entries[v3::v3mf_bridge::kShadowValMaxEntries]{};
};

// Fixed immortal slot pool (never deleted while process lives; zero heap alloc on read).
ShadowSlot g_shadowPool[v3::v3mf_bridge::kShadowValPoolSize]{};
std::atomic<uint64_t> g_latestPacked{0}; // 0 = empty; else (gen << 8) | (slotIndex + 1)
std::atomic<uint64_t> g_publishGen{0};
std::mutex g_publishMutex;

std::atomic<bool> g_pluginMode{false};
std::atomic<const PerfGuiServiceV1*> g_guiService{nullptr};
std::atomic<const PerfSessionServiceV1*> g_sessionService{nullptr};
std::wstring g_pluginRootDir;
std::mutex g_rootMutex;

const v3::v3mf_bridge::ShadowValSnapshotV1* AcquireLatestShadow(uint64_t expected_session_gen) {
  for (int attempt = 0; attempt < 16; ++attempt) {
    const uint64_t packed = g_latestPacked.load(std::memory_order_seq_cst);
    if (packed == 0) return nullptr;
    const uint32_t slotIdx = uint32_t(packed & 0xFFu) - 1u;
    const uint64_t expectedGen = packed >> 8;
    if (slotIdx >= v3::v3mf_bridge::kShadowValPoolSize) return nullptr;

    ShadowSlot& slot = g_shadowPool[slotIdx];
    slot.refs.fetch_add(1u, std::memory_order_seq_cst);
    if (g_latestPacked.load(std::memory_order_seq_cst) == packed &&
        slot.gen.load(std::memory_order_acquire) == expectedGen) {
      if (expected_session_gen != 0 && slot.snap.session_gen != expected_session_gen) {
        slot.refs.fetch_sub(1u, std::memory_order_seq_cst);
        return nullptr;
      }
      return &slot.snap;
    }
    slot.refs.fetch_sub(1u, std::memory_order_seq_cst);
  }
  return nullptr;
}

void ReleaseShadow(const v3::v3mf_bridge::ShadowValSnapshotV1* snap) {
  if (!snap) return;
  for (uint32_t i = 0; i < v3::v3mf_bridge::kShadowValPoolSize; ++i) {
    ShadowSlot& slot = g_shadowPool[i];
    if (snap == &slot.snap) {
      uint32_t cur = slot.refs.load(std::memory_order_seq_cst);
      while (cur > 0) {
        if (slot.refs.compare_exchange_weak(
                cur, cur - 1u, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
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

void ProbeHostServices(const V3MF_API* api) {
  g_guiService.store(nullptr, std::memory_order_release);
  g_sessionService.store(nullptr, std::memory_order_release);
  if (!api || !V3MF_HAS(api, get_service)) return;

  const auto* rawGui = static_cast<const PerfGuiServiceV1*>(
      api->get_service(v3::v3mf_bridge::kPerfGuiServiceName));
  if (rawGui &&
      rawGui->struct_size >= offsetof(PerfGuiServiceV1, mark_gui_dirty) + sizeof(rawGui->mark_gui_dirty) &&
      rawGui->abi_version == 1u &&
      rawGui->mark_gui_dirty != nullptr) {
    g_guiService.store(rawGui, std::memory_order_release);
  }

  const auto* rawSess = static_cast<const PerfSessionServiceV1*>(
      api->get_service(v3::v3mf_bridge::kPerfSessionServiceName));
  if (rawSess &&
      rawSess->struct_size >= sizeof(PerfSessionServiceV1) &&
      rawSess->abi_version == 1u) {
    g_sessionService.store(rawSess, std::memory_order_release);
  }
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

void ProbeHostServicesForTest(const V3MF_API* api) {
  ProbeHostServices(api);
}

void NotifyGuiDirty() {
  const auto* svc = g_guiService.load(std::memory_order_acquire);
  if (svc && svc->mark_gui_dirty) {
    svc->mark_gui_dirty();
  }
}

bool IsHostPluginMode() {
  return g_pluginMode.load(std::memory_order_acquire);
}

std::wstring PluginRootDir() {
  std::lock_guard<std::mutex> lock(g_rootMutex);
  return g_pluginRootDir;
}

bool QueryHostIsMultiplayer(bool* out_is_mp) {
  if (out_is_mp) *out_is_mp = false;
  const auto* sess = g_sessionService.load(std::memory_order_acquire);
  if (!sess || !sess->is_singleplayer) return false;
  const int sp = sess->is_singleplayer();
  if (out_is_mp) *out_is_mp = (sp == 0);
  return true;
}

void PublishShadowValuation(uint64_t tick_week, const ShadowValEntryV1* entries,
                            uint32_t count, uint32_t flags) {
  std::lock_guard<std::mutex> lock(g_publishMutex);
  const uint64_t curPacked = g_latestPacked.load(std::memory_order_seq_cst);
  const int curSlot = curPacked ? int(curPacked & 0xFFu) - 1 : -1;

  int chosen = -1;
  for (int i = 0; i < int(kShadowValPoolSize); ++i) {
    if (i == curSlot) continue;
    if (g_shadowPool[i].refs.load(std::memory_order_seq_cst) == 0u) {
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

  uint64_t sessionGen = 0;
  if (const auto* sess = g_sessionService.load(std::memory_order_acquire); sess && sess->session_gen) {
    sessionGen = sess->session_gen();
  }

  const uint64_t nextGen = (g_publishGen.fetch_add(1u, std::memory_order_relaxed) + 1u) &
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

  slot.gen.store(nextGen, std::memory_order_release);
  g_latestPacked.store((nextGen << 8) | uint64_t(chosen + 1), std::memory_order_seq_cst);
}

void ClearShadowValuation() {
  std::lock_guard<std::mutex> lock(g_publishMutex);
  g_latestPacked.store(0, std::memory_order_seq_cst);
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
    uint32_t(V3MF_FLAG_REQUIRE_BUILD),
    1u,
    0u,
    "v3_freight",
    FREIGHT_PLUGIN_VERSION,
    "NoFires",
    "Domestic freight visualization and single-player logistics economy model",
    FREIGHT_PLUGIN_GAME_BUILDS,
    nullptr,
    "hook,gfx",
};

static_assert(sizeof(V3MF_PluginManifest) >= 72, "V3MF_PluginManifest must be >= 72 bytes");

extern "C" __declspec(dllexport) int v3mf_plugin_load(const V3MF_API* api) {
  if (!api || api->api_version < 1u ||
      !V3MF_HAS(api, plugin_dir_utf8) ||
      !V3MF_HAS(api, hook_raw) ||
      !V3MF_HAS(api, unhook)) {
    return V3MF_EARG;
  }

  const std::wstring rootDir = v3::v3mf_bridge::NormalizePluginDirUtf8(api->plugin_dir_utf8());
  if (rootDir.empty()) return V3MF_EARG;

  {
    std::lock_guard<std::mutex> lock(g_rootMutex);
    g_pluginRootDir = rootDir;
  }
  g_pluginMode.store(true, std::memory_order_release);
  v3::hooks::SetV3mfApi(api);
  ProbeHostServices(api);

  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&v3mf_plugin_load), &self);

  std::string err;
  if (!v3::FreightInitEarly(self, rootDir, /*installVeh=*/false, &err)) {
    if (V3MF_HAS(api, log)) {
      api->log(V3MF_LOG_ERROR, "v3_freight", "FreightInitEarly failed: %s",
               err.empty() ? "unknown" : err.c_str());
    }
    return V3MF_EFAIL;
  }

  bool earlyOnly = false;
#if defined(V3MF_API_VERSION) && V3MF_API_VERSION >= 2
  if (V3MF_HAS(api, is_early_init_phase)) {
    earlyOnly = (api->is_early_init_phase() != 0);
  }
#endif
  if (!earlyOnly && !v3::FreightInitOverlay(&err)) {
    if (V3MF_HAS(api, log)) {
      api->log(V3MF_LOG_ERROR, "v3_freight", "FreightInitOverlay failed: %s",
               err.empty() ? "unknown" : err.c_str());
    }
    return V3MF_EFAIL;
  }

  if (V3MF_HAS(api, register_service)) {
    api->register_service(v3::v3mf_bridge::kShadowValServiceName,
                          v3::v3mf_bridge::GetShadowValServiceV1());
  }

  // Pin this module ONLY right before reporting success (never on failure).
  HMODULE pinned = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                     reinterpret_cast<LPCWSTR>(&v3mf_plugin_load), &pinned);
  return V3MF_OK;
}
#endif

#endif // FREIGHT_V3MF_PLUGIN || FREIGHT_ENABLE_V3MF_BRIDGE_CORE

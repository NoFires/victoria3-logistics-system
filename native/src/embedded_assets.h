#pragma once
#include <windows.h>
#include "../third_party/v3mf/v3mf_vfs.h"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace v3 {

enum class EmbeddedVfsBackend {
  None,
  V3mfVfsService,
  LocalMountHook,
};

namespace embedded_vfs {
inline constexpr const char* kAssetsMountId = "v3_freight.assets";
inline constexpr const char* kGuiMountId = "v3_freight.gui";
inline constexpr const char* kGoraMountId = "v3_freight.gora";
} // namespace embedded_vfs

struct EmbeddedVfsLocalHooks {
  // Installs Path B fallback hooks (MountData post + PreEnumerateAssets pre).
  // Must roll back the first hook if the second fails.
  std::function<bool(std::string* error)> installLocalHooks;
  // Optional fallback negative-cache invalidation (e.g. v3perf.game.v1::invalidate_vfs_neg_cache).
  std::function<void()> invalidateFallbackNegCache;
};

// Coordinates Wave 2 Path A (v3mf.vfs.v1 cooperative pre-registration + negative-cache
// bridge) alongside local MountData + PreEnumerateAssets engine mount hooks.
// Note: v3mf.vfs.v1 registers normalized archive paths so PR #33 startup.c:cp_window()
// allows them without breaking vfs_ready/v3mf.settings, while the local MountData hook
// performs the actual Vic3 engine MountAssetPath + RefreshAssetRoots calls (including
// dynamic 1.15.3 GORA detection). Always installs local hooks regardless of v3mf.vfs.v1
// availability, and cleanly rolls back v3mf.vfs.v1 registrations if local hook install fails.
// Never invokes external V3MF_Vfs or local hook callbacks while holding m_mutex.
class EmbeddedVfsMountController {
 public:
  EmbeddedVfsMountController() = default;
  ~EmbeddedVfsMountController() = default;

  EmbeddedVfsMountController(const EmbeddedVfsMountController&) = delete;
  EmbeddedVfsMountController& operator=(const EmbeddedVfsMountController&) = delete;

  bool Activate(const V3MF_API* api, const std::string& assetsArchiveUtf8,
                const std::string& guiArchiveUtf8, EmbeddedVfsLocalHooks localHooks,
                std::string* error = nullptr) {
    if (assetsArchiveUtf8.empty()) {
      if (error) *error = "embedded assets archive path is empty";
      return false;
    }

    const V3MF_Vfs* vfs = api ? v3mf_vfs_get(api) : nullptr;
    uint64_t gen = 0;
    uint64_t negEpoch = 0;
    bool vfsRegistered = false;

    if (vfs != nullptr) {
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_assetsArchiveUtf8 = assetsArchiveUtf8;
        m_guiArchiveUtf8 = guiArchiveUtf8;
        m_localHooks = localHooks;
        m_vfs = vfs;
        gen = ++m_serviceGen;
      }

      const bool assetsOk = MountAndVerifyArchive(vfs, embedded_vfs::kAssetsMountId, assetsArchiveUtf8);
      bool guiOk = guiArchiveUtf8.empty();
      if (assetsOk && !guiArchiveUtf8.empty()) {
        guiOk = MountAndVerifyArchive(vfs, embedded_vfs::kGuiMountId, guiArchiveUtf8);
      }

      if (assetsOk && guiOk) {
        try {
          negEpoch = vfs->invalidate_neg_cache();
        } catch (...) {
        }
        vfsRegistered = true;
      } else {
        // Roll back any partial registration before proceeding with pure Path B local hooks.
        bool stillValid = false;
        {
          std::lock_guard<std::mutex> lock(m_mutex);
          stillValid = (m_serviceGen == gen && m_vfs == vfs);
          if (stillValid) {
            m_vfs = nullptr;
            ++m_serviceGen;
            m_assetsMountedViaVfs = false;
            m_guiMountedViaVfs = false;
            m_goraMountedViaVfs = false;
            if (m_backend == EmbeddedVfsBackend::V3mfVfsService) {
              m_backend = EmbeddedVfsBackend::None;
            }
          }
        }
        if (assetsOk && stillValid) {
          try {
            (void)vfs->unmount_owner();
          } catch (...) {
          }
        }
      }
    } else {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_assetsArchiveUtf8 = assetsArchiveUtf8;
      m_guiArchiveUtf8 = guiArchiveUtf8;
      m_localHooks = localHooks;
      m_vfs = nullptr;
      ++m_serviceGen;
      m_assetsMountedViaVfs = false;
      m_guiMountedViaVfs = false;
      m_goraMountedViaVfs = false;
    }

    // Always install local MountData + PreEnumerateAssets hooks so Vic3 PhysFS receives
    // real MountAssetPath/RefreshAssetRoots mounts and 1.15.3 GORA detection remains live.
    if (!EnsureLocalHooksInstalled(localHooks.installLocalHooks, error)) {
      if (vfsRegistered) {
        bool stillValid = false;
        {
          std::lock_guard<std::mutex> lock(m_mutex);
          stillValid = (m_serviceGen == gen && m_vfs == vfs);
          if (stillValid) {
            m_vfs = nullptr;
            ++m_serviceGen;
            m_assetsMountedViaVfs = false;
            m_guiMountedViaVfs = false;
            m_goraMountedViaVfs = false;
            m_backend = EmbeddedVfsBackend::None;
          }
        }
        if (stillValid) {
          try {
            (void)vfs->unmount_owner();
          } catch (...) {
          }
        }
      }
      return false;
    }

    {
      std::lock_guard<std::mutex> lock(m_mutex);
      if (vfsRegistered && m_serviceGen == gen && m_vfs == vfs) {
        m_backend = EmbeddedVfsBackend::V3mfVfsService;
        m_assetsMountedViaVfs = true;
        m_guiMountedViaVfs = !guiArchiveUtf8.empty();
        m_goraMountedViaVfs = false;
        m_lastNegCacheEpoch = std::max(m_lastNegCacheEpoch, negEpoch);
      } else {
        m_backend = EmbeddedVfsBackend::LocalMountHook;
      }
    }
    if (error) error->clear();
    return true;
  }

  // Attempts to mount an additional archive (e.g. GORA 1.4.9 compatibility archive)
  // via the active v3mf.vfs.v1 service. Returns false when Path A is inactive or fails
  // so callers can cleanly fall back to local mounting.
  bool TryMountArchiveViaVfs(const char* mountId, const std::string& archiveUtf8) {
    if (!mountId || !mountId[0] || archiveUtf8.empty()) return false;
    const V3MF_Vfs* vfs = nullptr;
    uint64_t gen = 0;
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      if (m_backend != EmbeddedVfsBackend::V3mfVfsService || !m_vfs) return false;
      vfs = m_vfs;
      gen = m_serviceGen;
    }

    if (!MountAndVerifyArchive(vfs, mountId, archiveUtf8)) return false;

    uint64_t epoch = 0;
    try {
      epoch = vfs->invalidate_neg_cache();
    } catch (...) {
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_serviceGen != gen || m_vfs != vfs) return false;
    m_lastNegCacheEpoch = std::max(m_lastNegCacheEpoch, epoch);
    if (AsciiIEquals(mountId, embedded_vfs::kGoraMountId)) {
      m_goraMountedViaVfs = true;
    }
    return true;
  }

  // Invalidates VFS negative cache via v3mf.vfs.v1 when active, or falls back to
  // v3perf.game.v1::invalidate_vfs_neg_cache() when Path A is absent/withdrawn.
  void InvalidateNegCache() noexcept {
    const V3MF_Vfs* vfs = nullptr;
    uint64_t gen = 0;
    std::function<void()> fallback;
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      vfs = m_vfs;
      gen = m_serviceGen;
      fallback = m_localHooks.invalidateFallbackNegCache;
    }
    if (vfs != nullptr) {
      uint64_t epoch = 0;
      try {
        epoch = vfs->invalidate_neg_cache();
      } catch (...) {
        return;
      }
      std::lock_guard<std::mutex> lock(m_mutex);
      if (m_serviceGen == gen && m_vfs == vfs) {
        m_lastNegCacheEpoch = std::max(m_lastNegCacheEpoch, epoch);
      }
      return;
    }
    if (fallback) {
      try {
        fallback();
      } catch (...) {
      }
    }
  }

  // Handles V3MF_EVENT_SERVICE_REMOVED. Returns true when v3mf.vfs.v1 was matched.
  // Immediately clears the borrowed V3MF_Vfs* pointer and activates Path B fallback
  // hooks outside m_mutex if Path A was previously active.
  bool OnServiceRemoved(const char* serviceName, std::string* fallbackError = nullptr) {
    if (!serviceName || !AsciiIEquals(serviceName, V3MF_VFS_SERVICE)) return false;

    bool needFallbackHooks = false;
    std::function<bool(std::string*)> installFn;
    std::function<void()> fallbackNeg;
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      const bool wasUsingVfs = (m_backend == EmbeddedVfsBackend::V3mfVfsService) || (m_vfs != nullptr);
      m_vfs = nullptr;
      ++m_serviceGen;
      m_assetsMountedViaVfs = false;
      m_guiMountedViaVfs = false;
      m_goraMountedViaVfs = false;
      fallbackNeg = m_localHooks.invalidateFallbackNegCache;
      if (wasUsingVfs) {
        if (m_localHooksInstalled) {
          m_backend = EmbeddedVfsBackend::LocalMountHook;
        } else {
          m_backend = EmbeddedVfsBackend::None;
          installFn = m_localHooks.installLocalHooks;
          needFallbackHooks = static_cast<bool>(installFn);
        }
      }
    }

    if (needFallbackHooks) {
      (void)EnsureLocalHooksInstalled(installFn, fallbackError);
    }

    if (fallbackNeg) {
      try {
        fallbackNeg();
      } catch (...) {
      }
    }
    return true;
  }

  void ResetForTest() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_vfs = nullptr;
    m_backend = EmbeddedVfsBackend::None;
    m_assetsMountedViaVfs = false;
    m_guiMountedViaVfs = false;
    m_goraMountedViaVfs = false;
    m_localHooksInstalled = false;
    m_lastNegCacheEpoch = 0;
    ++m_serviceGen;
    m_assetsArchiveUtf8.clear();
    m_guiArchiveUtf8.clear();
    m_localHooks = {};
  }

  EmbeddedVfsBackend Backend() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_backend;
  }

  bool AssetsMountedViaVfs() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_assetsMountedViaVfs;
  }

  bool GuiMountedViaVfs() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_guiMountedViaVfs;
  }

  bool GoraMountedViaVfs() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_goraMountedViaVfs;
  }

  bool LocalHooksInstalled() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_localHooksInstalled;
  }

  uint64_t LastNegCacheEpoch() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastNegCacheEpoch;
  }

 private:
  static bool AsciiIEquals(std::string_view a, std::string_view b) noexcept {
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

  static bool MountAndVerifyArchive(const V3MF_Vfs* vfs, const char* mountId,
                                    const std::string& archiveUtf8) noexcept {
    if (!vfs || !mountId || archiveUtf8.empty()) return false;
    try {
      const int rc = vfs->mount_archive_path(mountId, archiveUtf8.c_str(), V3MF_VFS_FLAG_READONLY);
      if (rc != V3MF_OK && rc != V3MF_EEXIST) return false;
      V3MF_VfsMountInfo info{};
      info.struct_size = static_cast<uint32_t>(sizeof(V3MF_VfsMountInfo));
      const int qrc = vfs->query_mount(mountId, &info);
      return qrc == V3MF_OK && info.mounted != 0u;
    } catch (...) {
      return false;
    }
  }

  // Serializes Path B hook installation with strict lock order: m_installMutex -> m_mutex.
  bool EnsureLocalHooksInstalled(const std::function<bool(std::string*)>& installFn,
                                 std::string* error) {
    std::lock_guard<std::mutex> installGuard(m_installMutex);
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      if (m_localHooksInstalled) {
        if (m_vfs == nullptr) m_backend = EmbeddedVfsBackend::LocalMountHook;
        if (error) error->clear();
        return true;
      }
    }
    if (!installFn) {
      if (error) *error = "local VFS fallback hook installer unavailable";
      return false;
    }
    bool ok = false;
    try {
      ok = installFn(error);
    } catch (...) {
      ok = false;
      if (error) *error = "local VFS fallback hook installation threw exception";
    }
    if (!ok) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_localHooksInstalled = true;
    if (m_vfs == nullptr) m_backend = EmbeddedVfsBackend::LocalMountHook;
    return true;
  }

  mutable std::mutex m_installMutex;
  mutable std::mutex m_mutex;
  const V3MF_Vfs* m_vfs = nullptr;
  EmbeddedVfsBackend m_backend = EmbeddedVfsBackend::None;
  bool m_assetsMountedViaVfs = false;
  bool m_guiMountedViaVfs = false;
  bool m_goraMountedViaVfs = false;
  bool m_localHooksInstalled = false;
  uint64_t m_lastNegCacheEpoch = 0;
  uint64_t m_serviceGen = 0;
  std::string m_assetsArchiveUtf8;
  std::string m_guiArchiveUtf8;
  EmbeddedVfsLocalHooks m_localHooks;
};

// The installed DLL is self-contained. These are automatically managed caches,
// never launcher mods, and contain no copies of the game's textures/shaders.
void SetRuntimeRootOverride(const std::wstring& rootDir);
const std::wstring& RuntimeRootDirectory();
// Phase 1 (early init, <50ms budget): directory setup, read-only legacy migration,
// EDITING_RESOURCES.txt, assets-*.zip, native-gui-*.zip, and freight.ini readiness.
bool PrepareEmbeddedPreVfs(HMODULE self, std::string* error);
// Phase 2 (main-thread ready): unpack the 3.8MB data/ route geography files.
bool PrepareEmbeddedRouteData(HMODULE self, std::string* error);
// Compatibility entrypoint for standalone mode and legacy tests: runs Phase 1 then Phase 2.
bool PrepareEmbeddedRuntime(HMODULE self, std::string* error);
bool InstallEmbeddedAssetHook(std::string* error);
// Handles V3MF_EVENT_SERVICE_REMOVED for v3mf.vfs.v1: clears cached service pointer
// and transitions cleanly to pure local MountData fallback.
bool OnEmbeddedVfsServiceRemoved(const char* serviceName, std::string* error = nullptr);
EmbeddedVfsBackend ActiveEmbeddedVfsBackend();
bool EmbeddedVfsRegisteredViaService();
const std::wstring& RuntimeDataDirectory();
bool EmbeddedAssetsMounted();
}

#pragma once

#include "arrow_lease.h"
#include "arrow_scope.h"
#include "goods_catalog.h"
#include "ribbon_cache.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace v3::map_overlay {

#ifndef FREIGHT_HAS_V3MF_MAP_OVERLAY_V1
#define FREIGHT_HAS_V3MF_MAP_OVERLAY_V1 1
#endif

inline constexpr size_t kMaxArrowPoolSlots = 8192u;
inline constexpr unsigned kDefaultMaxColdBuildsPerFrame = 16u;
inline constexpr double kDefaultFrameBudgetSeconds = 0.002;
inline constexpr const char* kV3mfMapOverlayServiceName = "v3mf.map_overlay.v1";

enum class MapOverlayBackendKind : uint8_t {
  LocalRibbonPool = 0,
  V3mfSharedOverlay = 1,
};

// Persistent static pointer slot for hook_raw(..., &slot.RawSlot()).
// Guarantees lock-free acquire/release visibility and permanent storage lifetime
// across MSVC, MinGW GCC, and Zig Clang without UB.
class PersistentRawHookSlot {
 public:
  PersistentRawHookSlot() = default;
  PersistentRawHookSlot(const PersistentRawHookSlot&) = delete;
  PersistentRawHookSlot& operator=(const PersistentRawHookSlot&) = delete;

  void*& RawSlot() noexcept { return m_rawSlot; }
  void** RawSlotAddress() noexcept { return &m_rawSlot; }

  void* LoadAcquire() const noexcept {
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(&m_rawSlot, __ATOMIC_ACQUIRE);
#else
    return std::atomic_ref<void*>(const_cast<void*&>(m_rawSlot))
        .load(std::memory_order_acquire);
#endif
  }

  void StoreRelease(void* fn) noexcept {
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(&m_rawSlot, fn, __ATOMIC_RELEASE);
#else
    std::atomic_ref<void*>(m_rawSlot).store(fn, std::memory_order_release);
#endif
  }

  void Reset() noexcept { StoreRelease(nullptr); }

  template <typename Fn, typename... Args>
  bool InvokeNoThrow(uint64_t* caughtExceptions, Args&&... args) const noexcept {
    void* target = LoadAcquire();
    if (!target) return false;
    try {
      reinterpret_cast<Fn>(target)(std::forward<Args>(args)...);
      return true;
    } catch (...) {
      if (caughtExceptions) ++(*caughtExceptions);
      return false;
    }
  }

 private:
  alignas(alignof(void*)) void* m_rawSlot = nullptr;
};

static_assert(std::atomic_ref<void*>::is_always_lock_free,
              "PersistentRawHookSlot requires lock-free pointer atomics");

// File-scope persistent hook_raw trampoline slots for CArrow hot paths.
PersistentRawHookSlot& RenderPassHookSlot() noexcept;
PersistentRawHookSlot& SetPathHookSlot() noexcept;
PersistentRawHookSlot& BucketAppendHookSlot() noexcept;

// Hot-path diagnostic hook policy: SetPath and BucketAppend stay unhooked during
// normal gameplay and install on demand only when piggyback or IRONROAD_CAPTURE_ARROWS is enabled.
constexpr bool ShouldInstallDiagnosticArrowHooks(bool piggyback, bool envCaptureArrows) noexcept {
  return piggyback || envCaptureArrows;
}

bool IsArrowCaptureEnvEnabled() noexcept;

struct RawHookInstallerOps {
  std::function<bool(const char* name, void* target, void* detour, void** outOriginalSlot,
                     std::string* error)>
      installRaw;
  std::function<bool(void* target, std::string* error)> unhook;
};

struct ArrowHotPathHookTargets {
  void* renderPassTarget = nullptr;
  void* renderPassDetour = nullptr;
  void* setPathTarget = nullptr;
  void* setPathDetour = nullptr;
  void* bucketAppendTarget = nullptr;
  void* bucketAppendDetour = nullptr;
};

struct ArrowHotPathHookPolicy {
  bool piggyback = false;
  bool envCaptureArrows = false;
};

class ArrowHotPathHookSet {
 public:
  ArrowHotPathHookSet() = default;

  bool Install(const RawHookInstallerOps& ops, const ArrowHotPathHookTargets& targets,
               const ArrowHotPathHookPolicy& policy, std::string* error = nullptr);
  void Uninstall(const RawHookInstallerOps& ops) noexcept;

  bool IsRenderPassInstalled() const noexcept { return m_renderPassInstalled; }
  bool AreDiagnosticHooksInstalled() const noexcept {
    return m_setPathInstalled && m_bucketAppendInstalled;
  }

 private:
  bool m_renderPassInstalled = false;
  bool m_setPathInstalled = false;
  bool m_bucketAppendInstalled = false;
  void* m_renderPassTarget = nullptr;
  void* m_setPathTarget = nullptr;
  void* m_bucketAppendTarget = nullptr;
};

// Re-entrancy + try/catch(...) isolation wrapper for the hot RenderPass thunk.
bool InvokeRenderPassHotPath(bool& inPassFlag, const std::function<void()>& onRenderPass,
                             const std::function<void()>& callOriginal,
                             uint64_t* caughtExceptions = nullptr) noexcept;

// Process-lifetime retained slot; CArrow holds &slot.path permanently across device loss.
struct MapOverlayNativeSlot {
  void* arrow = nullptr;
  void* type = nullptr;
  void* vertex = nullptr;
  void* constant = nullptr;
  std::string style;
  ArrowPath path{};
  void* pointBuffer = nullptr;
  bool broken = false;
};

struct MapOverlayFrameBudget {
  unsigned maxColdBuildsPerFrame = kDefaultMaxColdBuildsPerFrame;
  double maxFrameBudgetSeconds = kDefaultFrameBudgetSeconds;

  unsigned EffectiveMaxColdBuilds() const noexcept {
    return maxColdBuildsPerFrame == 0u
               ? kDefaultMaxColdBuildsPerFrame
               : (maxColdBuildsPerFrame > kDefaultMaxColdBuildsPerFrame
                      ? kDefaultMaxColdBuildsPerFrame
                      : maxColdBuildsPerFrame);
  }

  double EffectiveMaxBudgetSeconds() const noexcept {
    if (maxFrameBudgetSeconds <= 0.0) return kDefaultFrameBudgetSeconds;
    return maxFrameBudgetSeconds > kDefaultFrameBudgetSeconds ? kDefaultFrameBudgetSeconds
                                                              : maxFrameBudgetSeconds;
  }
};

struct MapOverlayViewSubmission {
  RibbonBatch ribbons;
  uint64_t viewKey = 0;
  uint64_t worldEpoch = 1;
  uint64_t sessionGen = 0;
  bool visible = true;
  bool nativeEnabled = true;
  bool hideFlows = false;
  bool preSortedAndDeduped = false;
};

struct MapOverlayRenderPassInput {
  uint64_t frame = 0;
  ArrowPassContext passContext{};
  int32_t expectedDomain = -1;
  int32_t expectedStage = -1;
  uint64_t currentWorldEpoch = 1;
  uint64_t currentSessionGen = 0;
  bool deviceReady = false;
  bool poolResetPending = false;
  bool poolDeviceChanged = false;
  void* activeDevice = nullptr;
  void* rawPassContext = nullptr;
  std::function<bool()> cancelled;
  bool* outConsumedPoolReset = nullptr;
};

struct MapOverlayStats {
  uint64_t attempts = 0;
  uint64_t hits = 0;
  uint64_t failures = 0;
  uint64_t dropped = 0;
  uint64_t repeats = 0;
  uint64_t overrunFrames = 0;
  uint64_t submittedArrows = 0;
  uint64_t skippedDuplicatePasses = 0;
  uint64_t skippedInvalidScope = 0;
  uint64_t retiredSlotsCount = 0;
  uint64_t remainingPoolQuota = kMaxArrowPoolSlots;
  uint64_t activeSlotCount = 0;
  uint64_t visibleArrowCount = 0;
  uint64_t pendingUploads = 0;
  uint64_t deviceResets = 0;
  uint64_t worldRecoveries = 0;
  uint64_t worldRecoveryFailures = 0;
  uint64_t destroyWorldEvents = 0;
  uint64_t sessionResetEvents = 0;
  uint64_t duplicateResetIgnored = 0;
  uint64_t serviceRevokedCount = 0;
  uint64_t fallbackCount = 0;
  uint64_t caughtExceptions = 0;
  double buildSeconds = 0.0;
  double peakFrameSeconds = 0.0;
  double peakStepSeconds = 0.0;
  unsigned peakFrameAttempts = 0;
};

struct LocalMapOverlayBackendOps {
  uint64_t moduleBase = 0;
  void* gameAllocator = nullptr;
  GoodsMemoryReader memoryReader;
  std::function<double()> clockSeconds;
  std::function<void*(const char* style, std::string* error)> resolveArrowType;
  std::function<void()> forgetArrowTypes;
  std::function<void*(void* arrowType)> createSupplyArrow;
  std::function<void*(size_t bytes, size_t alignment)> allocateGameMemory;
  std::function<bool(void* arrow, ArrowPath* path)> setPath;
  std::function<void(void* arrow)> ensureConstants;
  std::function<void(void* arrow, void** outVertex, void** outConstant)> readArrowBuffers;
  std::function<void(void* arrow, bool active)> setArrowVisibleFlag;
  std::function<void(void* arrow, void* rawPassContext)> submitArrow;
  std::function<bool(uint64_t worldEpoch, uint64_t sessionGen)> isRecoveryCurrent;
  std::function<void(const char* reason)> onBackendFallback;
};

struct LocalMapOverlayConfig {
  MapOverlayFrameBudget budget{};
  LocalMapOverlayBackendOps ops{};
  uint64_t initialWorldEpoch = 1;
  uint64_t initialSessionGen = 0;
};

class IMapOverlayAdapter {
 public:
  virtual ~IMapOverlayAdapter() = default;

  virtual MapOverlayBackendKind BackendKind() const noexcept = 0;
  virtual const char* BackendName() const noexcept = 0;
  virtual bool IsActive() const noexcept = 0;

  virtual bool Activate(std::string* error = nullptr) = 0;
  virtual void Deactivate() noexcept = 0;

  virtual bool SubmitViewBatch(const MapOverlayViewSubmission& submission) noexcept = 0;
  virtual void ClearView() noexcept = 0;
  virtual size_t OnRenderPass(const MapOverlayRenderPassInput& input) noexcept = 0;

  virtual void OnDeviceLost() noexcept = 0;
  virtual void OnDestroyNativeWorld(uint64_t nativeWorldPtr, uint64_t nextWorldEpoch) noexcept = 0;
  virtual void OnSessionReset(uint64_t nextSessionGen, uint64_t nextWorldEpoch) noexcept = 0;

  virtual bool IsWorldRetired() const noexcept = 0;
  virtual uint64_t ActiveWorldEpoch() const noexcept = 0;
  virtual uint64_t ActiveSessionGen() const noexcept = 0;
  virtual size_t RemainingQuota() const noexcept = 0;
  virtual size_t RetiredSlotCount() const noexcept = 0;

  virtual void OnServiceRemoved(const char* serviceName) noexcept = 0;
  virtual MapOverlayStats Stats() const noexcept = 0;
};

// Thread-safety contract:
// - Render-thread exclusive state: m_cache, m_slots, m_retiredSlots, m_submitGuard,
//   m_poolDevice, m_poolGraphics, m_activeSubmission, and engine CArrow callbacks.
//   Non-render threads (SubmitViewBatch / ClearView / OnDeviceLost / OnDestroyNativeWorld /
//   OnSessionReset / Deactivate) NEVER touch m_cache, m_slots, or invoke DeactivateVisibleFlags().
// - Cross-thread control plane: lock-free atomics + short m_controlMutex mailbox consumed
//   solely by OnRenderPass() on the render thread.
class LocalMapOverlayAdapter final : public IMapOverlayAdapter {
 public:
  explicit LocalMapOverlayAdapter(LocalMapOverlayConfig config = {});
  ~LocalMapOverlayAdapter() override;

  MapOverlayBackendKind BackendKind() const noexcept override {
    return MapOverlayBackendKind::LocalRibbonPool;
  }
  const char* BackendName() const noexcept override { return "local-ribbon-pool"; }
  bool IsActive() const noexcept override { return m_active.load(std::memory_order_acquire); }

  bool Activate(std::string* error = nullptr) override;
  void Deactivate() noexcept override;

  bool SubmitViewBatch(const MapOverlayViewSubmission& submission) noexcept override;
  void ClearView() noexcept override;
  size_t OnRenderPass(const MapOverlayRenderPassInput& input) noexcept override;

  void OnDeviceLost() noexcept override;
  void OnDestroyNativeWorld(uint64_t nativeWorldPtr, uint64_t nextWorldEpoch) noexcept override;
  void OnSessionReset(uint64_t nextSessionGen, uint64_t nextWorldEpoch) noexcept override;

  bool IsWorldRetired() const noexcept override;
  uint64_t ActiveWorldEpoch() const noexcept override {
    return m_targetWorldEpoch.load(std::memory_order_acquire);
  }
  uint64_t ActiveSessionGen() const noexcept override {
    return m_targetSessionGen.load(std::memory_order_acquire);
  }
  size_t RemainingQuota() const noexcept override {
    const size_t retired = m_retiredCount.load(std::memory_order_acquire);
    return retired >= kMaxArrowPoolSlots ? 0u : (kMaxArrowPoolSlots - retired);
  }
  size_t RetiredSlotCount() const noexcept override {
    return m_retiredCount.load(std::memory_order_acquire);
  }

  void OnServiceRemoved(const char* serviceName) noexcept override;
  MapOverlayStats Stats() const noexcept override;

  std::string LastRecoveryError() const;
  bool HasPendingReset() const noexcept {
    return m_poolResetPending.load(std::memory_order_acquire);
  }
  // Render-thread / single-threaded test inspection only.
  const MapOverlayNativeSlot* InspectActiveSlot(size_t index) const noexcept {
    return index < m_slots.size() ? m_slots[index].get() : nullptr;
  }

 private:
  struct CacheStatsSnapshot {
    RibbonCache::Statistics cache{};
    uint64_t activeSlotCount = 0;
    uint64_t visibleArrowCount = 0;
    uint64_t pendingUploads = 0;
  };

  bool ReadLiveGraphicsIdentity(uint64_t* outGraphics) const noexcept;
  void PublishCacheStatsSnapshot() noexcept;
  void SetRecoveryError(std::string err) noexcept;
  // Render-thread only helpers:
  void DeactivateVisibleFlagsOnRenderThread() noexcept;
  void RetirePoolForNewDeviceOnRenderThread() noexcept;
  bool TryRecoverWorldOnRenderThread(const MapOverlayRenderPassInput& input) noexcept;
  bool UploadRibbonSlotOnRenderThread(size_t index, const RibbonGeometry& geometry,
                                      void* activeDevice) noexcept;

  LocalMapOverlayConfig m_config;
  std::atomic<bool> m_active{false};

  // Render-thread exclusive pool & budget state.
  RibbonCache m_cache;
  std::vector<std::unique_ptr<MapOverlayNativeSlot>> m_slots;
  RetiredArrowSlots<MapOverlayNativeSlot> m_retiredSlots;
  ArrowSubmissionGuard m_submitGuard;
  void* m_poolDevice = nullptr;
  uint64_t m_poolGraphics = 0;
  bool m_hasActiveSubmission = false;
  MapOverlayViewSubmission m_activeSubmission{};
  uint64_t m_consumedSubmissionSeq = 0;
  uint64_t m_appliedViewKey = 0;
  bool m_viewAppliedToCache = false;
  uint64_t m_budgetFrame = ~uint64_t(0);
  unsigned m_budgetFrameSteps = 0;
  double m_budgetFrameElapsed = 0.0;

  // Cross-thread atomic control flags & counters.
  std::atomic<size_t> m_retiredCount{0};
  std::atomic<bool> m_poolResetPending{false};
  std::atomic<bool> m_poolDeviceChanged{false};
  std::atomic<bool> m_clearGuardRequested{false};
  std::atomic<bool> m_clearViewRequested{false};

  std::atomic<uint64_t> m_targetWorldEpoch{1};
  std::atomic<uint64_t> m_poolWorldEpoch{1};
  std::atomic<uint64_t> m_targetSessionGen{0};
  std::atomic<uint64_t> m_poolSessionGen{0};

  // Short-held control mailbox mutex (never held across callbacks or engine calls).
  mutable std::mutex m_controlMutex;
  uint64_t m_lastDestroyedNativeWorld = 0;
  bool m_hasPendingSubmission = false;
  MapOverlayViewSubmission m_pendingSubmission{};
  uint64_t m_submissionSeq = 0;
  std::string m_lastRecoveryError;
  CacheStatsSnapshot m_cacheStatsSnapshot{};

  std::atomic<uint64_t> m_submittedArrows{0};
  std::atomic<uint64_t> m_skippedDuplicatePasses{0};
  std::atomic<uint64_t> m_skippedInvalidScope{0};
  std::atomic<uint64_t> m_deviceResets{0};
  std::atomic<uint64_t> m_worldRecoveries{0};
  std::atomic<uint64_t> m_worldRecoveryFailures{0};
  std::atomic<uint64_t> m_destroyWorldEvents{0};
  std::atomic<uint64_t> m_sessionResetEvents{0};
  std::atomic<uint64_t> m_duplicateResetIgnored{0};
  std::atomic<uint64_t> m_serviceRevokedCount{0};
  std::atomic<uint64_t> m_caughtExceptions{0};
};

// Path-A shared map overlay options backed by native/third_party/v3mf/v3mf_map_overlay.h.
struct MapOverlayFactoryOptions {
  // Default false: verified against V3MF PR #39 (c4b329e) that production
  // host_core.c never calls v3mf_map_overlay_set_backend (g_mo.has_backend == 0,
  // synthetic tokens only, no live Victoria 3 1.15.3 CArrowObject renderer).
  // Keeping false guarantees live gameplay uses LocalMapOverlayAdapter's real
  // 8,192-slot engine pool; enable explicitly only in Path-A tests or once a
  // live host CArrow backend ships.
  bool preferV3mfMapOverlayService = false;
  bool hasGfxCapability = false;
  const void* v3mfMapOverlayService = nullptr;  // const V3MF_MapOverlay* when present
  uint32_t v3mfViewId = 1u;
  // PR #39 couples v3mf.gfx.v1 device-lost handling directly to
  // v3mf_map_overlay_on_device_lost() via gfx.c::device_lost_hook. When both
  // Path-A adapters run together on a future live CArrow backend, set true so
  // V3mfMapOverlayAdapter skips calling svc->notify_device_lost() a second time
  // (preventing double overlay generation increments) while still performing
  // local reset/stats sync idempotently.
  bool hostGfxCouplesMapOverlayLost = false;
  LocalMapOverlayConfig localConfig{};
  // Optional injection hook for custom shared-overlay test harnesses.
  std::function<std::unique_ptr<IMapOverlayAdapter>(const MapOverlayFactoryOptions&)>
      customSharedBackendFactory;
};

std::unique_ptr<IMapOverlayAdapter> CreateV3mfMapOverlayAdapter(
    const MapOverlayFactoryOptions& options);

// Thread-safe adaptive facade that swaps shared/fallback backends via std::shared_ptr
// snapshot outside the mutex so runtime service revocation never triggers UAF.
class ResilientMapOverlayAdapter final : public IMapOverlayAdapter {
 public:
  explicit ResilientMapOverlayAdapter(MapOverlayFactoryOptions options = {});
  ~ResilientMapOverlayAdapter() override;

  MapOverlayBackendKind BackendKind() const noexcept override;
  const char* BackendName() const noexcept override;
  bool IsActive() const noexcept override;

  bool Activate(std::string* error = nullptr) override;
  void Deactivate() noexcept override;

  bool SubmitViewBatch(const MapOverlayViewSubmission& submission) noexcept override;
  void ClearView() noexcept override;
  size_t OnRenderPass(const MapOverlayRenderPassInput& input) noexcept override;

  void OnDeviceLost() noexcept override;
  void OnDestroyNativeWorld(uint64_t nativeWorldPtr, uint64_t nextWorldEpoch) noexcept override;
  void OnSessionReset(uint64_t nextSessionGen, uint64_t nextWorldEpoch) noexcept override;

  bool IsWorldRetired() const noexcept override;
  uint64_t ActiveWorldEpoch() const noexcept override;
  uint64_t ActiveSessionGen() const noexcept override;
  size_t RemainingQuota() const noexcept override;
  size_t RetiredSlotCount() const noexcept override;

  void OnServiceRemoved(const char* serviceName) noexcept override;
  MapOverlayStats Stats() const noexcept override;

  bool IsUsingFallback() const noexcept;
  std::string LastFallbackReason() const;
  const void* BorrowedV3mfService() const noexcept {
    return m_v3mfService.load(std::memory_order_acquire);
  }

 private:
  std::shared_ptr<IMapOverlayAdapter> SnapshotBackend() const noexcept;
  bool SwitchToLocalFallback(const char* reason, bool onlyIfCurrentlyShared,
                             std::string* error) noexcept;

  MapOverlayFactoryOptions m_options;
  std::atomic<const void*> m_v3mfService{nullptr};
  mutable std::mutex m_mutex;
  std::mutex m_switchMutex;
  std::shared_ptr<IMapOverlayAdapter> m_activeBackend;
  std::weak_ptr<IMapOverlayAdapter> m_activatingBackend;
  std::string m_fallbackReason;
  std::atomic<bool> m_activated{false};
  bool m_hasCachedSubmission = false;
  MapOverlayViewSubmission m_cachedSubmission{};
  std::atomic<uint64_t> m_serviceRevokedCount{0};
  std::atomic<uint64_t> m_fallbackCount{0};
};

std::unique_ptr<IMapOverlayAdapter> CreateMapOverlayAdapter(
    const MapOverlayFactoryOptions& options = {});

}  // namespace v3::map_overlay

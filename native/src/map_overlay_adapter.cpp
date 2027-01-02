#include "map_overlay_adapter.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "../third_party/v3mf/v3mf_map_overlay.h"

namespace v3::map_overlay {

static_assert(sizeof(V3MF_MapPoint) == 12u, "V3MF_MapPoint ABI size mismatch");
static_assert(sizeof(Vec3) == sizeof(V3MF_MapPoint), "Vec3 / V3MF_MapPoint size mismatch");
static_assert(offsetof(Vec3, x) == offsetof(V3MF_MapPoint, x) &&
                  offsetof(Vec3, y) == offsetof(V3MF_MapPoint, y) &&
                  offsetof(Vec3, z) == offsetof(V3MF_MapPoint, z),
              "Vec3 / V3MF_MapPoint field layout mismatch");
static_assert(sizeof(V3MF_ArrowDesc) == 56u, "V3MF_ArrowDesc ABI size mismatch");
static_assert(sizeof(V3MF_ArrowViewBatch) == 40u, "V3MF_ArrowViewBatch ABI size mismatch");
static_assert(sizeof(V3MF_MapOverlayStats) == 56u, "V3MF_MapOverlayStats ABI size mismatch");
static_assert(sizeof(V3MF_MapOverlay) == 72u, "V3MF_MapOverlay ABI size mismatch");

namespace {

PersistentRawHookSlot g_renderPassHookSlot;
PersistentRawHookSlot g_setPathHookSlot;
PersistentRawHookSlot g_bucketAppendHookSlot;

char ToLowerAscii(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool EqualsAsciiIgnoreCase(const char* a, const char* b) noexcept {
  if (!a || !b) return false;
  while (*a != '\0' && *b != '\0') {
    if (ToLowerAscii(*a) != ToLowerAscii(*b)) return false;
    ++a;
    ++b;
  }
  return *a == '\0' && *b == '\0';
}

bool IsMapOverlayServiceName(const char* serviceName) noexcept {
  return EqualsAsciiIgnoreCase(serviceName, kV3mfMapOverlayServiceName);
}

template <typename Fn, typename... Args>
void CallNoThrow(const Fn& fn, std::atomic<uint64_t>* caughtExceptions, Args&&... args) noexcept {
  if (!fn) return;
  try {
    fn(std::forward<Args>(args)...);
  } catch (...) {
    if (caughtExceptions) caughtExceptions->fetch_add(1, std::memory_order_relaxed);
  }
}

template <typename Fn, typename... Args>
void CallNoThrowRaw(const Fn& fn, uint64_t* caughtExceptions, Args&&... args) noexcept {
  if (!fn) return;
  try {
    fn(std::forward<Args>(args)...);
  } catch (...) {
    if (caughtExceptions) ++(*caughtExceptions);
  }
}

}  // namespace

PersistentRawHookSlot& RenderPassHookSlot() noexcept {
  return g_renderPassHookSlot;
}

PersistentRawHookSlot& SetPathHookSlot() noexcept {
  return g_setPathHookSlot;
}

PersistentRawHookSlot& BucketAppendHookSlot() noexcept {
  return g_bucketAppendHookSlot;
}

bool IsArrowCaptureEnvEnabled() noexcept {
#if defined(_WIN32)
  wchar_t buffer[32]{};
  const DWORD len = ::GetEnvironmentVariableW(L"IRONROAD_CAPTURE_ARROWS", buffer,
                                              static_cast<DWORD>(std::size(buffer)));
  if (len == 0 || len >= std::size(buffer)) return false;
  return !(len == 1 && buffer[0] == L'0');
#else
  const char* val = std::getenv("IRONROAD_CAPTURE_ARROWS");
  return val != nullptr && val[0] != '\0' && std::strcmp(val, "0") != 0;
#endif
}

bool ArrowHotPathHookSet::Install(const RawHookInstallerOps& ops,
                                  const ArrowHotPathHookTargets& targets,
                                  const ArrowHotPathHookPolicy& policy, std::string* error) {
  if (!ops.installRaw) {
    if (error) *error = "raw hook installer callback unavailable";
    return false;
  }
  if (!targets.renderPassTarget || !targets.renderPassDetour) {
    if (error) *error = "render pass hook target/detour unavailable";
    return false;
  }

  Uninstall(ops);

  std::string hookErr;
  if (!ops.installRaw("arrow_render_pass", targets.renderPassTarget, targets.renderPassDetour,
                      RenderPassHookSlot().RawSlotAddress(), &hookErr)) {
    if (error) *error = hookErr.empty() ? "arrow_render_pass hook_raw failed" : hookErr;
    return false;
  }
  m_renderPassInstalled = true;
  m_renderPassTarget = targets.renderPassTarget;

  const bool wantDiagnostics =
      ShouldInstallDiagnosticArrowHooks(policy.piggyback, policy.envCaptureArrows);
  if (!wantDiagnostics) {
    if (error) error->clear();
    return true;
  }

  if (!targets.setPathTarget || !targets.setPathDetour || !targets.bucketAppendTarget ||
      !targets.bucketAppendDetour) {
    Uninstall(ops);
    if (error) *error = "diagnostic arrow hook targets/detours unavailable";
    return false;
  }

  if (!ops.installRaw("arrow_set_path", targets.setPathTarget, targets.setPathDetour,
                      SetPathHookSlot().RawSlotAddress(), &hookErr)) {
    Uninstall(ops);
    if (error) *error = hookErr.empty() ? "arrow_set_path hook_raw failed" : hookErr;
    return false;
  }
  m_setPathInstalled = true;
  m_setPathTarget = targets.setPathTarget;

  if (!ops.installRaw("arrow_bucket_append", targets.bucketAppendTarget, targets.bucketAppendDetour,
                      BucketAppendHookSlot().RawSlotAddress(), &hookErr)) {
    Uninstall(ops);
    if (error) *error = hookErr.empty() ? "arrow_bucket_append hook_raw failed" : hookErr;
    return false;
  }
  m_bucketAppendInstalled = true;
  m_bucketAppendTarget = targets.bucketAppendTarget;

  if (error) error->clear();
  return true;
}

void ArrowHotPathHookSet::Uninstall(const RawHookInstallerOps& ops) noexcept {
  std::string ignored;
  if (m_bucketAppendInstalled) {
    if (ops.unhook && m_bucketAppendTarget) {
      try {
        (void)ops.unhook(m_bucketAppendTarget, &ignored);
      } catch (...) {
      }
    }
    m_bucketAppendInstalled = false;
    m_bucketAppendTarget = nullptr;
  }
  if (m_setPathInstalled) {
    if (ops.unhook && m_setPathTarget) {
      try {
        (void)ops.unhook(m_setPathTarget, &ignored);
      } catch (...) {
      }
    }
    m_setPathInstalled = false;
    m_setPathTarget = nullptr;
  }
  if (m_renderPassInstalled) {
    if (ops.unhook && m_renderPassTarget) {
      try {
        (void)ops.unhook(m_renderPassTarget, &ignored);
      } catch (...) {
      }
    }
    m_renderPassInstalled = false;
    m_renderPassTarget = nullptr;
  }
}

bool InvokeRenderPassHotPath(bool& inPassFlag, const std::function<void()>& onRenderPass,
                             const std::function<void()>& callOriginal,
                             uint64_t* caughtExceptions) noexcept {
  if (inPassFlag) {
    CallNoThrowRaw(callOriginal, caughtExceptions);
    return false;
  }
  inPassFlag = true;
  bool ok = true;
  if (onRenderPass) {
    try {
      onRenderPass();
    } catch (...) {
      ok = false;
      if (caughtExceptions) ++(*caughtExceptions);
    }
  }
  CallNoThrowRaw(callOriginal, caughtExceptions);
  inPassFlag = false;
  return ok;
}

LocalMapOverlayAdapter::LocalMapOverlayAdapter(LocalMapOverlayConfig config)
    : m_config(std::move(config)),
      m_cache(kMaxArrowPoolSlots),
      m_targetWorldEpoch(m_config.initialWorldEpoch),
      m_poolWorldEpoch(m_config.initialWorldEpoch),
      m_targetSessionGen(m_config.initialSessionGen),
      m_poolSessionGen(m_config.initialSessionGen) {}

LocalMapOverlayAdapter::~LocalMapOverlayAdapter() {
  Deactivate();
}

bool LocalMapOverlayAdapter::Activate(std::string* error) {
  m_active.store(true, std::memory_order_release);
  if (error) error->clear();
  return true;
}

void LocalMapOverlayAdapter::Deactivate() noexcept {
  if (!m_active.exchange(false, std::memory_order_acq_rel)) return;
  // Never touch render-thread-owned m_cache/m_slots or call engine arrow flag writes
  // from an arbitrary caller thread; only clear the cross-thread control mailbox.
  {
    std::lock_guard<std::mutex> lock(m_controlMutex);
    m_hasPendingSubmission = false;
    m_pendingSubmission = {};
    ++m_submissionSeq;
  }
  m_clearViewRequested.store(true, std::memory_order_release);
  m_clearGuardRequested.store(true, std::memory_order_release);
}

bool LocalMapOverlayAdapter::IsWorldRetired() const noexcept {
  return m_poolWorldEpoch.load(std::memory_order_acquire) !=
             m_targetWorldEpoch.load(std::memory_order_acquire) ||
         m_poolSessionGen.load(std::memory_order_acquire) !=
             m_targetSessionGen.load(std::memory_order_acquire);
}

std::string LocalMapOverlayAdapter::LastRecoveryError() const {
  std::lock_guard<std::mutex> lock(m_controlMutex);
  return m_lastRecoveryError;
}

void LocalMapOverlayAdapter::SetRecoveryError(std::string err) noexcept {
  try {
    std::lock_guard<std::mutex> lock(m_controlMutex);
    m_lastRecoveryError = std::move(err);
  } catch (...) {
  }
}

void LocalMapOverlayAdapter::PublishCacheStatsSnapshot() noexcept {
  CacheStatsSnapshot snap{};
  snap.cache = m_cache.Stats();
  snap.activeSlotCount = m_slots.size();
  snap.visibleArrowCount = m_cache.Active().size();
  snap.pendingUploads = m_cache.Pending();
  std::lock_guard<std::mutex> lock(m_controlMutex);
  m_cacheStatsSnapshot = snap;
}

bool LocalMapOverlayAdapter::ReadLiveGraphicsIdentity(uint64_t* outGraphics) const noexcept {
  if (!outGraphics || !m_config.ops.memoryReader || !m_config.ops.moduleBase ||
      m_config.ops.moduleBase > std::numeric_limits<uint64_t>::max() - kRvaArrowGraphics) {
    return false;
  }
  uint64_t graphics = 0;
  try {
    if (!m_config.ops.memoryReader(m_config.ops.moduleBase + kRvaArrowGraphics, &graphics,
                                   sizeof(graphics)) ||
        graphics == 0) {
      return false;
    }
  } catch (...) {
    return false;
  }
  *outGraphics = graphics;
  return true;
}

void LocalMapOverlayAdapter::DeactivateVisibleFlagsOnRenderThread() noexcept {
  if (IsWorldRetired() || m_poolResetPending.load(std::memory_order_acquire) ||
      m_poolDeviceChanged.load(std::memory_order_acquire)) {
    return;
  }
  if (!m_config.ops.setArrowVisibleFlag) return;
  for (size_t index : m_cache.Active()) {
    if (index < m_slots.size() && m_slots[index] && m_slots[index]->arrow &&
        !m_slots[index]->broken) {
      CallNoThrow(m_config.ops.setArrowVisibleFlag, &m_caughtExceptions, m_slots[index]->arrow,
                  false);
    }
  }
}

void LocalMapOverlayAdapter::RetirePoolForNewDeviceOnRenderThread() noexcept {
  // Never invoke unverified destructors or reuse dead-device VB/CB handles.
  // Retired slots keep &slot.path permanently alive and permanently deduct from
  // the lifetime 8,192 slot cap.
  size_t retiringWithArrow = 0;
  for (const auto& slot : m_slots) {
    if (slot && slot->arrow != nullptr) ++retiringWithArrow;
  }
  m_retiredSlots.Retire(m_slots, m_cache);
  const size_t newRetired =
      std::min(kMaxArrowPoolSlots, m_retiredCount.load(std::memory_order_acquire) + retiringWithArrow);
  m_retiredCount.store(newRetired, std::memory_order_release);

  m_poolDevice = nullptr;
  m_poolGraphics = 0;
  m_poolWorldEpoch.store(0, std::memory_order_release);
  m_poolResetPending.store(false, std::memory_order_release);
  m_poolDeviceChanged.store(false, std::memory_order_release);
  m_appliedViewKey = 0;
  m_viewAppliedToCache = false;
  m_submitGuard = {};
  SetRecoveryError({});
  CallNoThrow(m_config.ops.forgetArrowTypes, &m_caughtExceptions);
  m_deviceResets.fetch_add(1, std::memory_order_relaxed);
  PublishCacheStatsSnapshot();
}

bool LocalMapOverlayAdapter::TryRecoverWorldOnRenderThread(
    const MapOverlayRenderPassInput& input) noexcept {
  if (!input.deviceReady || m_poolResetPending.load(std::memory_order_acquire) ||
      m_poolDeviceChanged.load(std::memory_order_acquire) || input.activeDevice == nullptr) {
    return false;
  }
  if (!m_config.ops.memoryReader || !m_config.ops.moduleBase) {
    m_worldRecoveryFailures.fetch_add(1, std::memory_order_relaxed);
    SetRecoveryError("native memory reader unavailable");
    return false;
  }

  const uint64_t world = m_targetWorldEpoch.load(std::memory_order_acquire);
  const uint64_t session = m_targetSessionGen.load(std::memory_order_acquire);
  auto current = [&]() -> bool {
    if (world != m_targetWorldEpoch.load(std::memory_order_acquire) ||
        session != m_targetSessionGen.load(std::memory_order_acquire)) {
      return false;
    }
    if (input.currentWorldEpoch != world || input.currentSessionGen != session) return false;
    if (m_config.ops.isRecoveryCurrent) {
      return m_config.ops.isRecoveryCurrent(world, session);
    }
    return true;
  };
  if (!current()) return false;

  uint64_t targetGraphics = m_poolGraphics;
  void* targetDevice = m_poolDevice;
  if (m_slots.empty()) {
    if (!ReadLiveGraphicsIdentity(&targetGraphics)) {
      m_worldRecoveryFailures.fetch_add(1, std::memory_order_relaxed);
      SetRecoveryError("native graphics identity unreadable");
      return false;
    }
    targetDevice = input.activeDevice;
  }

  if (targetDevice != input.activeDevice) {
    m_worldRecoveryFailures.fetch_add(1, std::memory_order_relaxed);
    SetRecoveryError("overlay graphics device changed");
    return false;
  }

  std::vector<NativeArrowLease> leases;
  leases.reserve(m_slots.size());
  for (const auto& slot : m_slots) {
    if (slot && slot->arrow != nullptr && !slot->broken) {
      leases.push_back({
          slot->style,
          reinterpret_cast<uint64_t>(slot->arrow),
          reinterpret_cast<uint64_t>(slot->type),
          reinterpret_cast<uint64_t>(&slot->path),
          reinterpret_cast<uint64_t>(slot->pointBuffer),
          reinterpret_cast<uint64_t>(slot->vertex),
          reinterpret_cast<uint64_t>(slot->constant),
      });
    }
  }

  std::string error;
  bool valid = false;
  try {
    valid = ValidateNativeArrowLeases(m_config.ops.memoryReader, m_config.ops.moduleBase,
                                      targetGraphics, leases, current, &error);
  } catch (...) {
    m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
    error = "exception during native arrow lease validation";
    valid = false;
  }
  if (!valid) {
    m_worldRecoveryFailures.fetch_add(1, std::memory_order_relaxed);
    SetRecoveryError(error.empty() ? "native arrow lease validation failed" : std::move(error));
    return false;
  }

  m_poolDevice = targetDevice;
  m_poolGraphics = targetGraphics;
  // Clear active/requested set while retaining validated cache entries for zero-rebuild reuse.
  m_cache.Clear();
  m_viewAppliedToCache = false;
  m_appliedViewKey = 0;
  m_submitGuard = {};
  CallNoThrow(m_config.ops.forgetArrowTypes, &m_caughtExceptions);

  m_poolWorldEpoch.store(world, std::memory_order_release);
  m_poolSessionGen.store(session, std::memory_order_release);
  if (IsWorldRetired() || !current()) {
    m_worldRecoveryFailures.fetch_add(1, std::memory_order_relaxed);
    SetRecoveryError("world changed before recovery commit");
    PublishCacheStatsSnapshot();
    return false;
  }
  SetRecoveryError({});
  m_worldRecoveries.fetch_add(1, std::memory_order_relaxed);
  PublishCacheStatsSnapshot();
  return true;
}

bool LocalMapOverlayAdapter::UploadRibbonSlotOnRenderThread(size_t index,
                                                            const RibbonGeometry& geometry,
                                                            void* activeDevice) noexcept {
  if (IsWorldRetired() || m_poolResetPending.load(std::memory_order_acquire) ||
      m_poolDeviceChanged.load(std::memory_order_acquire) || !activeDevice) {
    return false;
  }
  if (!m_poolDevice) {
    uint64_t graphics = 0;
    if (!ReadLiveGraphicsIdentity(&graphics)) return false;
    m_poolGraphics = graphics;
    m_poolDevice = activeDevice;
  }
  if (m_poolDevice != activeDevice) return false;
  if (!m_retiredSlots.CanUse(index)) return false;

  try {
    if (index >= m_slots.size()) m_slots.resize(index + 1);
    if (!m_slots[index]) m_slots[index] = std::make_unique<MapOverlayNativeSlot>();
  } catch (...) {
    m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
    return false;
  }

  auto& slot = *m_slots[index];
  if (slot.broken) return false;
  if (!slot.style.empty() && slot.style != geometry.style) return false;

  if (!slot.arrow) {
    if (!m_config.ops.resolveArrowType || !m_config.ops.createSupplyArrow) {
      m_slots[index].reset();
      return false;
    }
    std::string typeErr;
    void* type = nullptr;
    try {
      type = m_config.ops.resolveArrowType(geometry.style.c_str(), &typeErr);
    } catch (...) {
      m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
      type = nullptr;
    }
    if (!type) {
      m_slots[index].reset();
      return false;
    }
    slot.style = geometry.style;
    try {
      slot.arrow = m_config.ops.createSupplyArrow(type);
    } catch (...) {
      m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
      slot.arrow = nullptr;
    }
    if (!slot.arrow) {
      m_slots[index].reset();
      return false;
    }
    slot.type = type;
  }

  if (!slot.pointBuffer) {
    if (!m_config.ops.allocateGameMemory) {
      slot.broken = true;
      return false;
    }
    try {
      slot.pointBuffer = m_config.ops.allocateGameMemory(4096u * sizeof(Vec3), 4u);
    } catch (...) {
      m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
      slot.pointBuffer = nullptr;
    }
    if (!slot.pointBuffer) {
      // CArrow already exists; retain slot permanently to keep &slot.path alive.
      slot.broken = true;
      return false;
    }
  }

  if (geometry.points.size() < 4 || geometry.points.size() > 4096) {
    slot.broken = true;
    return false;
  }
  std::memcpy(slot.pointBuffer, geometry.points.data(), geometry.points.size() * sizeof(Vec3));
  slot.path.moveLength = 1.0e9f;
  slot.path.animationLength = 0.0f;
  slot.path.clipLength = 0.0f;
  slot.path.reserved = 0.0f;
  slot.path.points = {slot.pointBuffer, 4096u, static_cast<uint32_t>(geometry.points.size()),
                      m_config.ops.gameAllocator};

  bool pathOk = false;
  if (m_config.ops.setPath) {
    try {
      pathOk = m_config.ops.setPath(slot.arrow, &slot.path);
    } catch (...) {
      m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
      pathOk = false;
    }
  }
  if (!pathOk) {
    slot.broken = true;
    return false;
  }

  CallNoThrow(m_config.ops.ensureConstants, &m_caughtExceptions, slot.arrow);
  void* vb = nullptr;
  void* cb = nullptr;
  if (m_config.ops.readArrowBuffers) {
    try {
      m_config.ops.readArrowBuffers(slot.arrow, &vb, &cb);
    } catch (...) {
      m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
      vb = nullptr;
      cb = nullptr;
    }
  }
  slot.vertex = vb;
  slot.constant = cb;
  const bool valid = (slot.vertex != nullptr && slot.constant != nullptr);
  if (!valid) {
    slot.broken = true;
  }
  return valid;
}

bool LocalMapOverlayAdapter::SubmitViewBatch(const MapOverlayViewSubmission& submission) noexcept {
  if (!IsActive()) return false;
  try {
    // Normalize outside lock so PrepareRibbonBatch never blocks the render thread.
    MapOverlayViewSubmission normalized = submission;
    if (!normalized.preSortedAndDeduped) {
      normalized.ribbons = PrepareRibbonBatch(std::move(normalized.ribbons));
      normalized.preSortedAndDeduped = true;
    }
    std::lock_guard<std::mutex> lock(m_controlMutex);
    if (normalized.worldEpoch != m_targetWorldEpoch.load(std::memory_order_acquire) ||
        normalized.sessionGen != m_targetSessionGen.load(std::memory_order_acquire)) {
      return false;
    }
    m_pendingSubmission = std::move(normalized);
    m_hasPendingSubmission = true;
    ++m_submissionSeq;
    m_clearViewRequested.store(false, std::memory_order_release);
    return true;
  } catch (...) {
    m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
}

void LocalMapOverlayAdapter::ClearView() noexcept {
  // Non-render threads NEVER touch m_cache, m_slots, or invoke DeactivateVisibleFlags().
  {
    std::lock_guard<std::mutex> lock(m_controlMutex);
    m_hasPendingSubmission = false;
    m_pendingSubmission = {};
    ++m_submissionSeq;
  }
  m_clearViewRequested.store(true, std::memory_order_release);
}

size_t LocalMapOverlayAdapter::OnRenderPass(const MapOverlayRenderPassInput& input) noexcept {
  if (!IsActive()) return 0;
  try {
    if (input.outConsumedPoolReset) *input.outConsumedPoolReset = false;

    if (!MatchesArrowScope(input.passContext, input.expectedDomain, input.expectedStage) ||
        input.passContext.view.index < 0) {
      m_skippedInvalidScope.fetch_add(1, std::memory_order_relaxed);
      return 0;
    }

    if (m_clearGuardRequested.exchange(false, std::memory_order_acq_rel)) {
      m_submitGuard = {};
    }

    if (input.poolResetPending) m_poolResetPending.store(true, std::memory_order_release);
    if (input.poolDeviceChanged) m_poolDeviceChanged.store(true, std::memory_order_release);

    if (m_poolResetPending.load(std::memory_order_acquire)) {
      if (!input.deviceReady || input.activeDevice == nullptr) {
        m_poolWorldEpoch.store(0, std::memory_order_release);
        return 0;
      }
      RetirePoolForNewDeviceOnRenderThread();
      if (input.outConsumedPoolReset) *input.outConsumedPoolReset = true;
    }

    uint64_t liveGraphics = 0;
    const bool graphicsCurrent =
        (m_poolDevice == nullptr) ||
        (ReadLiveGraphicsIdentity(&liveGraphics) && liveGraphics == m_poolGraphics);
    if (m_poolDevice != nullptr &&
        (!graphicsCurrent || m_poolDeviceChanged.load(std::memory_order_acquire) ||
         !input.deviceReady || input.activeDevice == nullptr ||
         m_poolDevice != input.activeDevice)) {
      m_poolWorldEpoch.store(0, std::memory_order_release);
      SetRecoveryError("native pool retired: graphics identity changed, removed or unreadable");
      m_worldRecoveryFailures.fetch_add(1, std::memory_order_relaxed);
      return 0;
    }

    {
      std::lock_guard<std::mutex> lock(m_controlMutex);
      const uint64_t curTargetWorld = m_targetWorldEpoch.load(std::memory_order_acquire);
      if (input.currentWorldEpoch > curTargetWorld) {
        m_targetWorldEpoch.store(input.currentWorldEpoch, std::memory_order_release);
      }
      const uint64_t curTargetSession = m_targetSessionGen.load(std::memory_order_acquire);
      if (input.currentSessionGen > curTargetSession) {
        m_targetSessionGen.store(input.currentSessionGen, std::memory_order_release);
      }
    }

    if (m_clearViewRequested.exchange(false, std::memory_order_acq_rel)) {
      DeactivateVisibleFlagsOnRenderThread();
      m_cache.Clear();
      m_hasActiveSubmission = false;
      m_activeSubmission = {};
      m_viewAppliedToCache = false;
      m_appliedViewKey = 0;
      PublishCacheStatsSnapshot();
    }

    if (IsWorldRetired()) {
      if (!TryRecoverWorldOnRenderThread(input)) {
        return 0;
      }
    }

    // Consume latest pending view mailbox into render-thread-owned active copy.
    {
      std::lock_guard<std::mutex> lock(m_controlMutex);
      if (m_submissionSeq != m_consumedSubmissionSeq) {
        m_consumedSubmissionSeq = m_submissionSeq;
        m_hasActiveSubmission = m_hasPendingSubmission;
        if (m_hasPendingSubmission) {
          m_activeSubmission = m_pendingSubmission;
        } else {
          m_activeSubmission = {};
        }
        m_viewAppliedToCache = false;
      }
    }

    const uint64_t targetWorld = m_targetWorldEpoch.load(std::memory_order_acquire);
    const uint64_t targetSession = m_targetSessionGen.load(std::memory_order_acquire);
    if (!m_hasActiveSubmission || !m_activeSubmission.visible ||
        !m_activeSubmission.nativeEnabled || m_activeSubmission.hideFlows ||
        m_activeSubmission.worldEpoch != targetWorld ||
        m_activeSubmission.sessionGen != targetSession) {
      DeactivateVisibleFlagsOnRenderThread();
      PublishCacheStatsSnapshot();
      return 0;
    }

    if (!m_viewAppliedToCache || m_appliedViewKey != m_activeSubmission.viewKey) {
      DeactivateVisibleFlagsOnRenderThread();
      m_cache.Request(m_activeSubmission.ribbons);
      m_appliedViewKey = m_activeSubmission.viewKey;
      m_viewAppliedToCache = true;
    }

    const unsigned maxBuilds = m_config.budget.EffectiveMaxColdBuilds();
    const double maxSeconds = m_config.budget.EffectiveMaxBudgetSeconds();
    auto clockFn = m_config.ops.clockSeconds ? m_config.ops.clockSeconds : []() { return 0.0; };
    if (m_budgetFrame != input.frame) {
      m_budgetFrame = input.frame;
      m_budgetFrameSteps = 0;
      m_budgetFrameElapsed = 0.0;
    }

    m_cache.Pump(
        input.frame,
        [&](size_t index, const RibbonGeometry& ribbon) {
          const double stepStart = clockFn();
          const bool ok = UploadRibbonSlotOnRenderThread(index, ribbon, input.activeDevice);
          ++m_budgetFrameSteps;
          m_budgetFrameElapsed += std::max(0.0, clockFn() - stepStart);
          return ok;
        },
        clockFn,
        [&]() {
          if (IsWorldRetired() || m_poolResetPending.load(std::memory_order_acquire) ||
              m_poolDeviceChanged.load(std::memory_order_acquire)) {
            return true;
          }
          if (m_budgetFrameSteps >= maxBuilds) return true;
          if (m_budgetFrameElapsed >= maxSeconds) return true;
          if (input.cancelled && input.cancelled()) return true;
          return false;
        });

    PublishCacheStatsSnapshot();

    if (m_cache.Active().empty()) {
      return 0;
    }

    if (!m_submitGuard.Allow(input.frame, input.passContext, input.expectedDomain,
                             input.expectedStage)) {
      m_skippedDuplicatePasses.fetch_add(1, std::memory_order_relaxed);
      return 0;
    }

    size_t submitted = 0;
    for (size_t index : m_cache.Active()) {
      if (IsWorldRetired()) break;
      if (index >= m_slots.size() || !m_slots[index] || !m_slots[index]->arrow ||
          m_slots[index]->broken) {
        continue;
      }
      if (m_config.ops.setArrowVisibleFlag) {
        CallNoThrow(m_config.ops.setArrowVisibleFlag, &m_caughtExceptions, m_slots[index]->arrow,
                    true);
      }
      if (m_config.ops.submitArrow) {
        CallNoThrow(m_config.ops.submitArrow, &m_caughtExceptions, m_slots[index]->arrow,
                    input.rawPassContext);
      }
      ++submitted;
    }
    m_submittedArrows.fetch_add(submitted, std::memory_order_relaxed);
    return submitted;
  } catch (...) {
    m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
    return 0;
  }
}

void LocalMapOverlayAdapter::OnDeviceLost() noexcept {
  // Pure atomic signaling: never touch render-thread m_cache/m_slots/m_submitGuard here.
  m_poolResetPending.store(true, std::memory_order_release);
  m_poolDeviceChanged.store(true, std::memory_order_release);
  m_poolWorldEpoch.store(0, std::memory_order_release);
  m_clearGuardRequested.store(true, std::memory_order_release);
}

void LocalMapOverlayAdapter::OnDestroyNativeWorld(uint64_t nativeWorldPtr,
                                                  uint64_t nextWorldEpoch) noexcept {
  m_destroyWorldEvents.fetch_add(1, std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(m_controlMutex);
  const uint64_t curTargetWorld = m_targetWorldEpoch.load(std::memory_order_acquire);
  const bool samePtrAlreadyRetired =
      (nativeWorldPtr != 0 && nativeWorldPtr == m_lastDestroyedNativeWorld &&
       nextWorldEpoch <= curTargetWorld);
  const bool epochAlreadyReached = (nextWorldEpoch != 0 && nextWorldEpoch <= curTargetWorld);
  if (samePtrAlreadyRetired || epochAlreadyReached) {
    if (nativeWorldPtr != 0) m_lastDestroyedNativeWorld = nativeWorldPtr;
    m_duplicateResetIgnored.fetch_add(1, std::memory_order_relaxed);
    return;
  }

  // Never call DeactivateVisibleFlags() or touch m_cache/m_slots from non-render thread.
  if (nativeWorldPtr != 0) m_lastDestroyedNativeWorld = nativeWorldPtr;
  const uint64_t nextEpoch =
      (nextWorldEpoch > curTargetWorld) ? nextWorldEpoch : (curTargetWorld + 1u);
  m_targetWorldEpoch.store(nextEpoch, std::memory_order_release);
  m_hasPendingSubmission = false;
  m_pendingSubmission = {};
  ++m_submissionSeq;
  m_clearViewRequested.store(true, std::memory_order_release);
  m_clearGuardRequested.store(true, std::memory_order_release);
}

void LocalMapOverlayAdapter::OnSessionReset(uint64_t nextSessionGen,
                                            uint64_t nextWorldEpoch) noexcept {
  m_sessionResetEvents.fetch_add(1, std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(m_controlMutex);
  const uint64_t curTargetSession = m_targetSessionGen.load(std::memory_order_acquire);
  const uint64_t curTargetWorld = m_targetWorldEpoch.load(std::memory_order_acquire);
  const bool sessionAlreadyApplied = (nextSessionGen <= curTargetSession);
  const bool worldAlreadyApplied = (nextWorldEpoch <= curTargetWorld);
  if (sessionAlreadyApplied && worldAlreadyApplied) {
    m_duplicateResetIgnored.fetch_add(1, std::memory_order_relaxed);
    if (m_hasPendingSubmission &&
        (m_pendingSubmission.worldEpoch < curTargetWorld ||
         m_pendingSubmission.sessionGen < curTargetSession)) {
      m_hasPendingSubmission = false;
      m_pendingSubmission = {};
      ++m_submissionSeq;
      m_clearViewRequested.store(true, std::memory_order_release);
    }
    return;
  }

  // Never call DeactivateVisibleFlags() or touch m_cache/m_slots from main thread.
  if (nextSessionGen > curTargetSession) {
    m_targetSessionGen.store(nextSessionGen, std::memory_order_release);
  }
  if (nextWorldEpoch > curTargetWorld) {
    m_targetWorldEpoch.store(nextWorldEpoch, std::memory_order_release);
  }
  m_hasPendingSubmission = false;
  m_pendingSubmission = {};
  ++m_submissionSeq;
  m_clearViewRequested.store(true, std::memory_order_release);
  m_clearGuardRequested.store(true, std::memory_order_release);
}

void LocalMapOverlayAdapter::OnServiceRemoved(const char* serviceName) noexcept {
  if (IsMapOverlayServiceName(serviceName)) {
    m_serviceRevokedCount.fetch_add(1, std::memory_order_relaxed);
  }
}

MapOverlayStats LocalMapOverlayAdapter::Stats() const noexcept {
  CacheStatsSnapshot snap{};
  {
    std::lock_guard<std::mutex> lock(m_controlMutex);
    snap = m_cacheStatsSnapshot;
  }
  MapOverlayStats s{};
  s.attempts = snap.cache.attempts;
  s.hits = snap.cache.hits;
  s.failures = snap.cache.failures;
  s.dropped = snap.cache.dropped;
  s.repeats = snap.cache.repeats;
  s.overrunFrames = snap.cache.overrunFrames;
  s.submittedArrows = m_submittedArrows.load(std::memory_order_relaxed);
  s.skippedDuplicatePasses = m_skippedDuplicatePasses.load(std::memory_order_relaxed);
  s.skippedInvalidScope = m_skippedInvalidScope.load(std::memory_order_relaxed);
  s.retiredSlotsCount = m_retiredCount.load(std::memory_order_acquire);
  s.remainingPoolQuota = RemainingQuota();
  s.activeSlotCount = snap.activeSlotCount;
  s.visibleArrowCount = snap.visibleArrowCount;
  s.pendingUploads = snap.pendingUploads;
  s.deviceResets = m_deviceResets.load(std::memory_order_relaxed);
  s.worldRecoveries = m_worldRecoveries.load(std::memory_order_relaxed);
  s.worldRecoveryFailures = m_worldRecoveryFailures.load(std::memory_order_relaxed);
  s.destroyWorldEvents = m_destroyWorldEvents.load(std::memory_order_relaxed);
  s.sessionResetEvents = m_sessionResetEvents.load(std::memory_order_relaxed);
  s.duplicateResetIgnored = m_duplicateResetIgnored.load(std::memory_order_relaxed);
  s.serviceRevokedCount = m_serviceRevokedCount.load(std::memory_order_relaxed);
  s.caughtExceptions = m_caughtExceptions.load(std::memory_order_relaxed);
  s.buildSeconds = snap.cache.seconds;
  s.peakFrameSeconds = snap.cache.peakFrameSeconds;
  s.peakStepSeconds = snap.cache.peakStepSeconds;
  s.peakFrameAttempts = snap.cache.peakFrameAttempts;
  return s;
}

namespace {

// Path-A adapter consuming the official C-ABI v3mf.map_overlay.v1 service.
// Preserves the single-writer render-thread dispatch contract, dual-track reset
// idempotency, progressive frame-budget submission, and zero-dangling revocation.
class V3mfMapOverlayAdapter final : public IMapOverlayAdapter {
 public:
  V3mfMapOverlayAdapter(const V3MF_MapOverlay* service, MapOverlayFrameBudget budget,
                        uint64_t initialWorldEpoch, uint64_t initialSessionGen, uint32_t viewId,
                        bool hostGfxCouplesMapOverlayLost = false)
      : m_service(service),
        m_budget(budget),
        m_viewId(viewId == 0u ? 1u : viewId),
        m_hostGfxCouplesMapOverlayLost(hostGfxCouplesMapOverlayLost),
        m_targetWorldEpoch(initialWorldEpoch),
        m_syncedWorldEpoch(initialWorldEpoch),
        m_targetSessionGen(initialSessionGen),
        m_syncedSessionGen(initialSessionGen) {}

  ~V3mfMapOverlayAdapter() override { Deactivate(); }

  MapOverlayBackendKind BackendKind() const noexcept override {
    return MapOverlayBackendKind::V3mfSharedOverlay;
  }
  const char* BackendName() const noexcept override { return V3MF_MAP_OVERLAY_SERVICE; }
  bool IsActive() const noexcept override {
    return m_active.load(std::memory_order_acquire) &&
           !m_serviceRevoked.load(std::memory_order_acquire) &&
           m_service.load(std::memory_order_acquire) != nullptr;
  }

  bool Activate(std::string* error = nullptr) override {
    if (m_active.load(std::memory_order_acquire)) {
      if (error) error->clear();
      return true;
    }
    const V3MF_MapOverlay* svc = m_service.load(std::memory_order_acquire);
    if (!v3mf_map_overlay_valid(svc) || m_serviceRevoked.load(std::memory_order_acquire)) {
      if (error) *error = "v3mf.map_overlay.v1 service table is invalid or revoked";
      return false;
    }
    // Lightweight stats probe (per v3mf_map_overlay.h: does not allocate the 8,192 pool).
    V3MF_MapOverlayStats probe{};
    probe.struct_size = sizeof(probe);
    int rc = V3MF_EFAIL;
    try {
      rc = svc->query_stats(&probe);
    } catch (...) {
      m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
      rc = V3MF_EFAIL;
    }
    if (rc != V3MF_OK || probe.capacity == 0u) {
      if (error) {
        *error = "v3mf.map_overlay.v1 query_stats probe failed (rc=" + std::to_string(rc) + ")";
      }
      return false;
    }
    SaveHostStatsSnapshot(probe);
    m_active.store(true, std::memory_order_release);
    if (error) error->clear();
    return true;
  }

  void Deactivate() noexcept override {
    if (!m_active.exchange(false, std::memory_order_acq_rel)) return;
    const V3MF_MapOverlay* svc = m_service.exchange(nullptr, std::memory_order_acq_rel);
    if (svc && !m_serviceRevoked.load(std::memory_order_acquire)) {
      try {
        (void)svc->clear_owner();
      } catch (...) {
        m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
      }
    }
    {
      std::lock_guard<std::mutex> lock(m_controlMutex);
      m_hasPendingSubmission = false;
      m_pendingSubmission = {};
      ++m_submissionSeq;
    }
    m_clearViewRequested.store(true, std::memory_order_release);
    m_clearGuardRequested.store(true, std::memory_order_release);
  }

  bool SubmitViewBatch(const MapOverlayViewSubmission& submission) noexcept override {
    if (!IsActive()) return false;
    try {
      MapOverlayViewSubmission normalized = submission;
      if (!normalized.preSortedAndDeduped) {
        normalized.ribbons = PrepareRibbonBatch(std::move(normalized.ribbons));
        normalized.preSortedAndDeduped = true;
      }
      std::lock_guard<std::mutex> lock(m_controlMutex);
      if (normalized.worldEpoch != m_targetWorldEpoch.load(std::memory_order_acquire) ||
          normalized.sessionGen != m_targetSessionGen.load(std::memory_order_acquire)) {
        return false;
      }
      m_pendingSubmission = std::move(normalized);
      m_hasPendingSubmission = true;
      ++m_submissionSeq;
      m_clearViewRequested.store(false, std::memory_order_release);
      return true;
    } catch (...) {
      m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
  }

  void ClearView() noexcept override {
    {
      std::lock_guard<std::mutex> lock(m_controlMutex);
      m_hasPendingSubmission = false;
      m_pendingSubmission = {};
      ++m_submissionSeq;
    }
    m_clearViewRequested.store(true, std::memory_order_release);
  }

  size_t OnRenderPass(const MapOverlayRenderPassInput& input) noexcept override {
    if (!IsActive()) return 0u;
    const V3MF_MapOverlay* svc = m_service.load(std::memory_order_acquire);
    if (!svc || m_serviceRevoked.load(std::memory_order_acquire)) return 0u;

    try {
      if (input.outConsumedPoolReset) *input.outConsumedPoolReset = false;

      if (!MatchesArrowScope(input.passContext, input.expectedDomain, input.expectedStage) ||
          input.passContext.view.index < 0) {
        m_skippedInvalidScope.fetch_add(1, std::memory_order_relaxed);
        return 0u;
      }

      if (m_clearGuardRequested.exchange(false, std::memory_order_acq_rel)) {
        m_submitGuard = {};
      }

      if (input.poolResetPending) m_deviceLostPending.store(true, std::memory_order_release);

      if (m_deviceLostPending.load(std::memory_order_acquire)) {
        if (!m_deviceLostNotifiedToHost.exchange(true, std::memory_order_acq_rel)) {
          if (!m_hostGfxCouplesMapOverlayLost) {
            (void)svc->notify_device_lost();
          }
          m_deviceResets.fetch_add(1, std::memory_order_relaxed);
          m_lastMaterializedCount = 0;
          m_lastPendingCount = 0;
          m_viewSyncedToHost = false;
          m_visibleArrowCount.store(0, std::memory_order_relaxed);
          RefreshHostStats(svc);
        }
        if (!input.deviceReady || input.activeDevice == nullptr) {
          return 0u;
        }
        // New healthy device arrived: consume reset and prepare fresh submission.
        m_deviceLostPending.store(false, std::memory_order_release);
        m_deviceLostNotifiedToHost.store(false, std::memory_order_release);
        m_submitGuard = {};
        m_viewSyncedToHost = false;
        if (input.outConsumedPoolReset) *input.outConsumedPoolReset = true;
      } else if (!input.deviceReady || input.activeDevice == nullptr) {
        return 0u;
      }

      {
        std::lock_guard<std::mutex> lock(m_controlMutex);
        const uint64_t curTargetWorld = m_targetWorldEpoch.load(std::memory_order_acquire);
        if (input.currentWorldEpoch > curTargetWorld) {
          m_targetWorldEpoch.store(input.currentWorldEpoch, std::memory_order_release);
        }
        const uint64_t curTargetSession = m_targetSessionGen.load(std::memory_order_acquire);
        if (input.currentSessionGen > curTargetSession) {
          m_targetSessionGen.store(input.currentSessionGen, std::memory_order_release);
        }
      }

      const uint64_t targetWorld = m_targetWorldEpoch.load(std::memory_order_acquire);
      const uint64_t targetSession = m_targetSessionGen.load(std::memory_order_acquire);
      const uint64_t prevSyncedWorld = m_syncedWorldEpoch.load(std::memory_order_acquire);
      const uint64_t prevSyncedSession = m_syncedSessionGen.load(std::memory_order_acquire);
      if (prevSyncedWorld != targetWorld || prevSyncedSession != targetSession) {
        if (input.currentWorldEpoch != targetWorld || input.currentSessionGen != targetSession) {
          return 0u;
        }
        (void)svc->clear_owner();
        if (targetSession > prevSyncedSession) {
          const int resetRc = svc->notify_session_reset(targetSession);
          if (resetRc == V3MF_EBUSY) {
            // Host already advanced global session_gen past targetSession; do NOT copy
            // stats.generation (which reports host overlay_gen, not session_gen). Pass
            // session_gen = 0 ("current session" per v3mf_map_overlay.h) until a future
            // notify_session_reset succeeds.
            m_useCurrentHostSessionGen = true;
            RefreshHostStats(svc);
          } else if (resetRc == V3MF_OK) {
            m_useCurrentHostSessionGen = false;
          } else {
            m_worldRecoveryFailures.fetch_add(1, std::memory_order_relaxed);
            return 0u;
          }
        }
        m_syncedWorldEpoch.store(targetWorld, std::memory_order_release);
        m_syncedSessionGen.store(targetSession, std::memory_order_release);
        m_worldRecoveries.fetch_add(1, std::memory_order_relaxed);
        m_viewSyncedToHost = false;
        m_lastMaterializedCount = 0;
        m_lastPendingCount = 0;
        m_submitGuard = {};
        m_clearViewRequested.store(false, std::memory_order_release);
        RefreshHostStats(svc);
      }

      if (m_clearViewRequested.exchange(false, std::memory_order_acq_rel)) {
        (void)svc->clear_owner();
        m_hasActiveSubmission = false;
        m_activeSubmission = {};
        m_viewSyncedToHost = false;
        m_lastMaterializedCount = 0;
        m_lastPendingCount = 0;
        RefreshHostStats(svc);
      }

      {
        std::lock_guard<std::mutex> lock(m_controlMutex);
        if (m_submissionSeq != m_consumedSubmissionSeq) {
          m_consumedSubmissionSeq = m_submissionSeq;
          m_hasActiveSubmission = m_hasPendingSubmission;
          if (m_hasPendingSubmission) {
            m_activeSubmission = m_pendingSubmission;
          } else {
            m_activeSubmission = {};
          }
          m_viewSyncedToHost = false;
        }
      }

      if (!m_hasActiveSubmission || !m_activeSubmission.visible ||
          !m_activeSubmission.nativeEnabled || m_activeSubmission.hideFlows ||
          m_activeSubmission.worldEpoch != targetWorld ||
          m_activeSubmission.sessionGen != targetSession) {
        if (m_viewSyncedToHost || m_lastMaterializedCount > 0) {
          (void)svc->clear_owner();
          m_viewSyncedToHost = false;
          m_lastMaterializedCount = 0;
          m_lastPendingCount = 0;
          RefreshHostStats(svc);
        }
        return 0u;
      }

      if (!m_submitGuard.Allow(input.frame, input.passContext, input.expectedDomain,
                               input.expectedStage)) {
        m_skippedDuplicatePasses.fetch_add(1, std::memory_order_relaxed);
        return 0u;
      }

      // Only invoke submit_view_batch when the view changed or previous frames still
      // have budget-deferred arrows pending; steady-state frames avoid redundant copies.
      const bool needSubmit = (!m_viewSyncedToHost) ||
                              (m_lastPendingCount > 0 && m_lastSubmittedFrame != input.frame);
      if (needSubmit) {
        m_lastSubmittedFrame = input.frame;
        if (input.cancelled && input.cancelled()) {
          return 0u;
        }
        if (!DispatchViewBatchOnRenderThread(svc, m_activeSubmission)) {
          return 0u;
        }
      }

      m_submittedArrows.fetch_add(m_lastMaterializedCount, std::memory_order_relaxed);
      return m_lastMaterializedCount;
    } catch (...) {
      m_caughtExceptions.fetch_add(1, std::memory_order_relaxed);
      return 0u;
    }
  }

  void OnDeviceLost() noexcept override {
    m_deviceLostPending.store(true, std::memory_order_release);
    m_deviceLostNotifiedToHost.store(false, std::memory_order_release);
    m_clearGuardRequested.store(true, std::memory_order_release);
  }

  void OnDestroyNativeWorld(uint64_t nativeWorldPtr, uint64_t nextWorldEpoch) noexcept override {
    m_destroyWorldEvents.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(m_controlMutex);
    const uint64_t curTargetWorld = m_targetWorldEpoch.load(std::memory_order_acquire);
    const bool samePtrAlreadyRetired =
        (nativeWorldPtr != 0 && nativeWorldPtr == m_lastDestroyedNativeWorld &&
         nextWorldEpoch <= curTargetWorld);
    const bool epochAlreadyReached = (nextWorldEpoch != 0 && nextWorldEpoch <= curTargetWorld);
    if (samePtrAlreadyRetired || epochAlreadyReached) {
      if (nativeWorldPtr != 0) m_lastDestroyedNativeWorld = nativeWorldPtr;
      m_duplicateResetIgnored.fetch_add(1, std::memory_order_relaxed);
      return;
    }

    if (nativeWorldPtr != 0) m_lastDestroyedNativeWorld = nativeWorldPtr;
    const uint64_t nextEpoch =
        (nextWorldEpoch > curTargetWorld) ? nextWorldEpoch : (curTargetWorld + 1u);
    m_targetWorldEpoch.store(nextEpoch, std::memory_order_release);
    m_hasPendingSubmission = false;
    m_pendingSubmission = {};
    ++m_submissionSeq;
    m_clearViewRequested.store(true, std::memory_order_release);
    m_clearGuardRequested.store(true, std::memory_order_release);
  }

  void OnSessionReset(uint64_t nextSessionGen, uint64_t nextWorldEpoch) noexcept override {
    m_sessionResetEvents.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(m_controlMutex);
    const uint64_t curTargetSession = m_targetSessionGen.load(std::memory_order_acquire);
    const uint64_t curTargetWorld = m_targetWorldEpoch.load(std::memory_order_acquire);
    const bool sessionAlreadyApplied = (nextSessionGen <= curTargetSession);
    const bool worldAlreadyApplied = (nextWorldEpoch <= curTargetWorld);
    if (sessionAlreadyApplied && worldAlreadyApplied) {
      m_duplicateResetIgnored.fetch_add(1, std::memory_order_relaxed);
      if (m_hasPendingSubmission &&
          (m_pendingSubmission.worldEpoch < curTargetWorld ||
           m_pendingSubmission.sessionGen < curTargetSession)) {
        m_hasPendingSubmission = false;
        m_pendingSubmission = {};
        ++m_submissionSeq;
        m_clearViewRequested.store(true, std::memory_order_release);
      }
      return;
    }

    if (nextSessionGen > curTargetSession) {
      m_targetSessionGen.store(nextSessionGen, std::memory_order_release);
    }
    if (nextWorldEpoch > curTargetWorld) {
      m_targetWorldEpoch.store(nextWorldEpoch, std::memory_order_release);
    }
    m_hasPendingSubmission = false;
    m_pendingSubmission = {};
    ++m_submissionSeq;
    m_clearViewRequested.store(true, std::memory_order_release);
    m_clearGuardRequested.store(true, std::memory_order_release);
  }

  bool IsWorldRetired() const noexcept override {
    return m_syncedWorldEpoch.load(std::memory_order_acquire) !=
               m_targetWorldEpoch.load(std::memory_order_acquire) ||
           m_syncedSessionGen.load(std::memory_order_acquire) !=
               m_targetSessionGen.load(std::memory_order_acquire);
  }

  uint64_t ActiveWorldEpoch() const noexcept override {
    return m_targetWorldEpoch.load(std::memory_order_acquire);
  }

  uint64_t ActiveSessionGen() const noexcept override {
    return m_targetSessionGen.load(std::memory_order_acquire);
  }

  size_t RemainingQuota() const noexcept override {
    V3MF_MapOverlayStats host{};
    QueryLatestHostStats(&host);
    const size_t cap = host.capacity > 0u ? size_t(host.capacity) : kMaxArrowPoolSlots;
    const size_t retired = size_t(host.retired_slots);
    return retired >= cap ? 0u : (cap - retired);
  }

  size_t RetiredSlotCount() const noexcept override {
    V3MF_MapOverlayStats host{};
    QueryLatestHostStats(&host);
    return size_t(host.retired_slots);
  }

  void OnServiceRemoved(const char* serviceName) noexcept override {
    if (!IsMapOverlayServiceName(serviceName)) return;
    m_serviceRevoked.store(true, std::memory_order_release);
    m_service.store(nullptr, std::memory_order_release);
    m_serviceRevokedCount.fetch_add(1, std::memory_order_relaxed);
  }

  MapOverlayStats Stats() const noexcept override {
    V3MF_MapOverlayStats host{};
    QueryLatestHostStats(&host);
    const uint64_t cap = host.capacity > 0u ? uint64_t(host.capacity) : uint64_t(kMaxArrowPoolSlots);
    const uint64_t retired = uint64_t(host.retired_slots);
    MapOverlayStats s{};
    s.hits = host.hits;
    s.failures = host.failures;
    s.dropped = host.dropped + m_localDropped.load(std::memory_order_relaxed);
    s.submittedArrows = m_submittedArrows.load(std::memory_order_relaxed);
    s.skippedDuplicatePasses = m_skippedDuplicatePasses.load(std::memory_order_relaxed);
    s.skippedInvalidScope = m_skippedInvalidScope.load(std::memory_order_relaxed);
    s.retiredSlotsCount = retired;
    s.remainingPoolQuota = retired >= cap ? 0u : (cap - retired);
    s.activeSlotCount = host.active_slots;
    s.visibleArrowCount = m_visibleArrowCount.load(std::memory_order_relaxed);
    s.pendingUploads = host.pending;
    s.deviceResets = m_deviceResets.load(std::memory_order_relaxed);
    s.worldRecoveries = m_worldRecoveries.load(std::memory_order_relaxed);
    s.worldRecoveryFailures = m_worldRecoveryFailures.load(std::memory_order_relaxed);
    s.destroyWorldEvents = m_destroyWorldEvents.load(std::memory_order_relaxed);
    s.sessionResetEvents = m_sessionResetEvents.load(std::memory_order_relaxed);
    s.duplicateResetIgnored = m_duplicateResetIgnored.load(std::memory_order_relaxed);
    s.serviceRevokedCount = m_serviceRevokedCount.load(std::memory_order_relaxed);
    s.caughtExceptions = m_caughtExceptions.load(std::memory_order_relaxed);
    return s;
  }

 private:
  void SaveHostStatsSnapshot(const V3MF_MapOverlayStats& snap) const noexcept {
    std::lock_guard<std::mutex> lock(m_statsMutex);
    m_lastHostStats = snap;
  }

  void RefreshHostStats(const V3MF_MapOverlay* svc) const noexcept {
    if (!svc || m_serviceRevoked.load(std::memory_order_acquire)) return;
    V3MF_MapOverlayStats st{};
    st.struct_size = sizeof(st);
    try {
      if (svc->query_stats(&st) == V3MF_OK) {
        SaveHostStatsSnapshot(st);
      }
    } catch (...) {
    }
  }

  void QueryLatestHostStats(V3MF_MapOverlayStats* out) const noexcept {
    const V3MF_MapOverlay* svc = m_service.load(std::memory_order_acquire);
    if (svc && !m_serviceRevoked.load(std::memory_order_acquire)) {
      V3MF_MapOverlayStats live{};
      live.struct_size = sizeof(live);
      try {
        if (svc->query_stats(&live) == V3MF_OK) {
          SaveHostStatsSnapshot(live);
          *out = live;
          return;
        }
      } catch (...) {
      }
    }
    std::lock_guard<std::mutex> lock(m_statsMutex);
    *out = m_lastHostStats;
  }

  bool DispatchViewBatchOnRenderThread(const V3MF_MapOverlay* svc,
                                       const MapOverlayViewSubmission& submission) {
    size_t totalPoints = 0;
    for (const auto& r : submission.ribbons) {
      if (r && !r->style.empty() && r->style.size() < V3MF_MAP_MAX_STYLE_NAME &&
          r->points.size() >= 2 && r->points.size() <= 4096) {
        totalPoints += r->points.size();
      }
    }

    std::vector<V3MF_MapPoint> flatPoints;
    flatPoints.reserve(totalPoints);
    std::vector<V3MF_ArrowDesc> descs;
    descs.reserve(submission.ribbons.size());
    std::vector<size_t> pointOffsets;
    pointOffsets.reserve(submission.ribbons.size());

    // Per v3mf_map_overlay.h, session_gen == 0 denotes the host's active session.
    // Use 0 whenever notify_session_reset returned V3MF_EBUSY so device-lost
    // overlay_gen increments never cause spurious V3MF_EBUSY rejections.
    const uint64_t hostSessionGen = m_useCurrentHostSessionGen ? 0u : submission.sessionGen;

    uint64_t invalidSkipped = 0;
    for (const auto& r : submission.ribbons) {
      if (!r || r->style.empty() || r->style.size() >= V3MF_MAP_MAX_STYLE_NAME ||
          r->points.size() < 2 || r->points.size() > 4096) {
        ++invalidSkipped;
        continue;
      }
      pointOffsets.push_back(flatPoints.size());
      for (const Vec3& p : r->points) {
        flatPoints.push_back({p.x, p.y, p.z});
      }
      V3MF_ArrowDesc desc{};
      desc.struct_size = sizeof(V3MF_ArrowDesc);
      desc.flags = V3MF_ARROW_FLAG_VISIBLE;
      desc.style_name = r->style.c_str();
      desc.rgba = 0xFFFFFFFFu;
      desc.width = 1.0f;
      desc.move_length = 1.0e9f;
      desc.animation_length = 0.0f;
      desc.clip_length = 0.0f;
      desc.point_count = static_cast<uint32_t>(r->points.size());
      desc.points = nullptr;
      desc.session_gen = hostSessionGen;
      descs.push_back(desc);
    }
    if (invalidSkipped > 0) {
      m_localDropped.fetch_add(invalidSkipped, std::memory_order_relaxed);
    }
    for (size_t i = 0; i < descs.size(); ++i) {
      descs[i].points = flatPoints.data() + pointOffsets[i];
    }

    const uint32_t maxBuilds = static_cast<uint32_t>(m_budget.EffectiveMaxColdBuilds());
    const uint32_t budgetUs = static_cast<uint32_t>(
        std::max<long>(1L, std::lround(m_budget.EffectiveMaxBudgetSeconds() * 1e6)));

    V3MF_ArrowViewBatch batch{};
    batch.struct_size = sizeof(V3MF_ArrowViewBatch);
    batch.view_id = m_viewId;
    batch.count = static_cast<uint32_t>(descs.size());
    batch.max_cold_builds = maxBuilds;
    batch.frame_budget_us = budgetUs;
    batch.reserved = 0u;
    batch.descs = descs.empty() ? nullptr : descs.data();
    batch.session_gen = hostSessionGen;

    std::vector<V3MF_ArrowHandle> handles(descs.size(), 0u);
    const int rc = svc->submit_view_batch(&batch, handles.empty() ? nullptr : handles.data());
    RefreshHostStats(svc);

    if (rc == V3MF_EQUOTA) {
      // Host fills handles[] for already-cached hits even when returning V3MF_EQUOTA;
      // preserve materialized count rather than wiping out live rendered arrows.
      size_t materialized = 0;
      for (V3MF_ArrowHandle h : handles) {
        if (h != 0u) ++materialized;
      }
      m_lastMaterializedCount = materialized;
      m_lastPendingCount = 0;
      m_viewSyncedToHost = true;
      m_visibleArrowCount.store(materialized, std::memory_order_relaxed);
      return materialized > 0;
    }
    if (rc != V3MF_OK) {
      m_lastMaterializedCount = 0;
      m_lastPendingCount = 0;
      m_visibleArrowCount.store(0, std::memory_order_relaxed);
      return false;
    }

    size_t materialized = 0;
    size_t deferred = 0;
    for (V3MF_ArrowHandle h : handles) {
      if (h != 0u) {
        ++materialized;
      } else {
        ++deferred;
      }
    }
    size_t hostPending = deferred;
    {
      std::lock_guard<std::mutex> lock(m_statsMutex);
      hostPending = size_t(m_lastHostStats.pending);
    }
    m_lastMaterializedCount = materialized;
    m_lastPendingCount = std::min(deferred, hostPending);
    m_viewSyncedToHost = true;
    m_visibleArrowCount.store(materialized, std::memory_order_relaxed);
    return materialized > 0;
  }

  std::atomic<const V3MF_MapOverlay*> m_service{nullptr};
  std::atomic<bool> m_serviceRevoked{false};
  std::atomic<bool> m_active{false};
  MapOverlayFrameBudget m_budget{};
  uint32_t m_viewId = 1u;
  bool m_hostGfxCouplesMapOverlayLost = false;

  // Render-thread exclusive state.
  ArrowSubmissionGuard m_submitGuard;
  bool m_hasActiveSubmission = false;
  MapOverlayViewSubmission m_activeSubmission{};
  uint64_t m_consumedSubmissionSeq = 0;
  bool m_viewSyncedToHost = false;
  size_t m_lastMaterializedCount = 0;
  size_t m_lastPendingCount = 0;
  uint64_t m_lastSubmittedFrame = ~uint64_t(0);
  bool m_useCurrentHostSessionGen = false;

  // Cross-thread control plane.
  std::atomic<bool> m_deviceLostPending{false};
  std::atomic<bool> m_deviceLostNotifiedToHost{false};
  std::atomic<bool> m_clearGuardRequested{false};
  std::atomic<bool> m_clearViewRequested{false};
  std::atomic<uint64_t> m_targetWorldEpoch{1};
  std::atomic<uint64_t> m_syncedWorldEpoch{1};
  std::atomic<uint64_t> m_targetSessionGen{0};
  std::atomic<uint64_t> m_syncedSessionGen{0};

  mutable std::mutex m_controlMutex;
  uint64_t m_lastDestroyedNativeWorld = 0;
  bool m_hasPendingSubmission = false;
  MapOverlayViewSubmission m_pendingSubmission{};
  uint64_t m_submissionSeq = 0;

  mutable std::mutex m_statsMutex;
  mutable V3MF_MapOverlayStats m_lastHostStats{};

  std::atomic<uint64_t> m_submittedArrows{0};
  std::atomic<uint64_t> m_visibleArrowCount{0};
  std::atomic<uint64_t> m_localDropped{0};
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

}  // namespace

std::unique_ptr<IMapOverlayAdapter> CreateV3mfMapOverlayAdapter(
    const MapOverlayFactoryOptions& options) {
  if (!options.preferV3mfMapOverlayService || !options.hasGfxCapability ||
      options.v3mfMapOverlayService == nullptr) {
    return nullptr;
  }
  if (options.customSharedBackendFactory) {
    return options.customSharedBackendFactory(options);
  }
  const auto* svc = static_cast<const V3MF_MapOverlay*>(options.v3mfMapOverlayService);
  if (!v3mf_map_overlay_valid(svc)) {
    return nullptr;
  }
  return std::make_unique<V3mfMapOverlayAdapter>(
      svc, options.localConfig.budget, options.localConfig.initialWorldEpoch,
      options.localConfig.initialSessionGen, options.v3mfViewId,
      options.hostGfxCouplesMapOverlayLost);
}

ResilientMapOverlayAdapter::ResilientMapOverlayAdapter(MapOverlayFactoryOptions options)
    : m_options(std::move(options)), m_v3mfService(m_options.v3mfMapOverlayService) {}

ResilientMapOverlayAdapter::~ResilientMapOverlayAdapter() {
  Deactivate();
}

std::shared_ptr<IMapOverlayAdapter> ResilientMapOverlayAdapter::SnapshotBackend() const noexcept {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_activeBackend;
}

MapOverlayBackendKind ResilientMapOverlayAdapter::BackendKind() const noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->BackendKind() : MapOverlayBackendKind::LocalRibbonPool;
}

const char* ResilientMapOverlayAdapter::BackendName() const noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->BackendName() : "inactive";
}

bool ResilientMapOverlayAdapter::IsActive() const noexcept {
  if (!m_activated.load(std::memory_order_acquire)) return false;
  auto backend = SnapshotBackend();
  return backend && backend->IsActive();
}

bool ResilientMapOverlayAdapter::IsUsingFallback() const noexcept {
  auto backend = SnapshotBackend();
  return backend && backend->BackendKind() == MapOverlayBackendKind::LocalRibbonPool;
}

std::string ResilientMapOverlayAdapter::LastFallbackReason() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_fallbackReason;
}

bool ResilientMapOverlayAdapter::SwitchToLocalFallback(const char* reason,
                                                       bool onlyIfCurrentlyShared,
                                                       std::string* error) noexcept {
  std::lock_guard<std::mutex> switchLock(m_switchMutex);

  uint64_t worldEpoch = m_options.localConfig.initialWorldEpoch;
  uint64_t sessionGen = m_options.localConfig.initialSessionGen;
  bool hasCached = false;
  MapOverlayViewSubmission cachedCopy{};
  std::shared_ptr<IMapOverlayAdapter> oldBackend;

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (onlyIfCurrentlyShared) {
      if (!m_activated.load(std::memory_order_acquire) || !m_activeBackend ||
          m_activeBackend->BackendKind() != MapOverlayBackendKind::V3mfSharedOverlay) {
        return true;
      }
    }
    if (m_activeBackend) {
      worldEpoch = std::max(worldEpoch, m_activeBackend->ActiveWorldEpoch());
      sessionGen = std::max(sessionGen, m_activeBackend->ActiveSessionGen());
      oldBackend = m_activeBackend;
    }
    hasCached = m_hasCachedSubmission;
    if (hasCached) cachedCopy = m_cachedSubmission;
  }

  if (oldBackend) {
    oldBackend->ClearView();
    oldBackend->Deactivate();
  }

  std::shared_ptr<LocalMapOverlayAdapter> local;
  try {
    LocalMapOverlayConfig cfg = m_options.localConfig;
    cfg.initialWorldEpoch = worldEpoch;
    cfg.initialSessionGen = sessionGen;
    local = std::make_shared<LocalMapOverlayAdapter>(std::move(cfg));
    std::string localErr;
    if (!local->Activate(&localErr)) {
      if (error) *error = localErr;
      m_activated.store(false, std::memory_order_release);
      return false;
    }
    if (hasCached && cachedCopy.worldEpoch == worldEpoch &&
        cachedCopy.sessionGen == sessionGen) {
      (void)local->SubmitViewBatch(cachedCopy);
    }
  } catch (...) {
    if (error) *error = "exception while activating LocalMapOverlayAdapter fallback";
    m_activated.store(false, std::memory_order_release);
    return false;
  }

  bool hasUpdatedCached = false;
  MapOverlayViewSubmission updatedCopy{};
  std::string reasonStr = reason ? reason : "fallback";
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (onlyIfCurrentlyShared && !m_activated.load(std::memory_order_acquire)) {
      local->Deactivate();
      return true;
    }
    if (m_hasCachedSubmission) {
      hasUpdatedCached = true;
      updatedCopy = m_cachedSubmission;
    }
    m_activeBackend = local;
    m_fallbackReason = reasonStr;
    m_fallbackCount.fetch_add(1, std::memory_order_relaxed);
    m_activated.store(true, std::memory_order_release);
  }

  if (hasUpdatedCached && updatedCopy.worldEpoch == worldEpoch &&
      updatedCopy.sessionGen == sessionGen) {
    (void)local->SubmitViewBatch(updatedCopy);
  }

  if (m_options.localConfig.ops.onBackendFallback) {
    try {
      m_options.localConfig.ops.onBackendFallback(reasonStr.c_str());
    } catch (...) {
    }
  }
  if (error) error->clear();
  return true;
}

bool ResilientMapOverlayAdapter::Activate(std::string* error) {
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_fallbackReason.clear();
  }
  MapOverlayFactoryOptions effective = m_options;
  effective.v3mfMapOverlayService = m_v3mfService.load(std::memory_order_acquire);

  const char* fallbackReason = nullptr;
  if (!effective.preferV3mfMapOverlayService) {
    fallbackReason = "v3mf.map_overlay.v1 disabled by configuration";
  } else if (!effective.hasGfxCapability) {
    fallbackReason = "missing V3MF_CAP_GFX capability";
  } else if (effective.v3mfMapOverlayService == nullptr) {
    fallbackReason = "v3mf.map_overlay.v1 service absent";
  } else {
    auto sharedUnique = CreateV3mfMapOverlayAdapter(effective);
    if (!sharedUnique) {
      fallbackReason = "v3mf.map_overlay.v1 adapter unavailable in current build";
    } else {
      std::shared_ptr<IMapOverlayAdapter> shared(std::move(sharedUnique));
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_activatingBackend = shared;
      }
      std::string sharedErr;
      const bool sharedOk = shared->Activate(&sharedErr);
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_activatingBackend.reset();
      }
      if (sharedOk && m_v3mfService.load(std::memory_order_acquire) != nullptr) {
        std::shared_ptr<IMapOverlayAdapter> previous;
        {
          std::lock_guard<std::mutex> lock(m_mutex);
          if (m_v3mfService.load(std::memory_order_acquire) != nullptr) {
            previous = std::move(m_activeBackend);
            m_activeBackend = std::move(shared);
            m_activated.store(true, std::memory_order_release);
          }
        }
        if (m_activated.load(std::memory_order_acquire)) {
          if (previous) previous->Deactivate();
          if (error) error->clear();
          return true;
        }
      }
      if (sharedOk) {
        shared->OnServiceRemoved(kV3mfMapOverlayServiceName);
        shared->Deactivate();
        fallbackReason = "v3mf.map_overlay.v1 revoked during activation";
      } else {
        fallbackReason =
            sharedErr.empty() ? "v3mf.map_overlay.v1 activation failed" : sharedErr.c_str();
      }
      return SwitchToLocalFallback(fallbackReason, false, error);
    }
  }
  return SwitchToLocalFallback(fallbackReason, false, error);
}

void ResilientMapOverlayAdapter::Deactivate() noexcept {
  m_activated.store(false, std::memory_order_release);
  m_v3mfService.store(nullptr, std::memory_order_release);
  std::shared_ptr<IMapOverlayAdapter> oldBackend;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_hasCachedSubmission = false;
    m_cachedSubmission = {};
    oldBackend = std::move(m_activeBackend);
  }
  if (oldBackend) {
    oldBackend->Deactivate();
  }
}

bool ResilientMapOverlayAdapter::SubmitViewBatch(
    const MapOverlayViewSubmission& submission) noexcept {
  std::shared_ptr<IMapOverlayAdapter> backend;
  try {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cachedSubmission = submission;
    m_hasCachedSubmission = true;
    backend = m_activeBackend;
  } catch (...) {
    return false;
  }
  return backend ? backend->SubmitViewBatch(submission) : false;
}

void ResilientMapOverlayAdapter::ClearView() noexcept {
  std::shared_ptr<IMapOverlayAdapter> backend;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_hasCachedSubmission = false;
    m_cachedSubmission = {};
    backend = m_activeBackend;
  }
  if (backend) backend->ClearView();
}

size_t ResilientMapOverlayAdapter::OnRenderPass(const MapOverlayRenderPassInput& input) noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->OnRenderPass(input) : 0u;
}

void ResilientMapOverlayAdapter::OnDeviceLost() noexcept {
  if (auto backend = SnapshotBackend()) backend->OnDeviceLost();
}

void ResilientMapOverlayAdapter::OnDestroyNativeWorld(uint64_t nativeWorldPtr,
                                                      uint64_t nextWorldEpoch) noexcept {
  std::shared_ptr<IMapOverlayAdapter> backend;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_hasCachedSubmission = false;
    m_cachedSubmission = {};
    backend = m_activeBackend;
  }
  if (backend) backend->OnDestroyNativeWorld(nativeWorldPtr, nextWorldEpoch);
}

void ResilientMapOverlayAdapter::OnSessionReset(uint64_t nextSessionGen,
                                                uint64_t nextWorldEpoch) noexcept {
  std::shared_ptr<IMapOverlayAdapter> backend;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_hasCachedSubmission = false;
    m_cachedSubmission = {};
    backend = m_activeBackend;
  }
  if (backend) backend->OnSessionReset(nextSessionGen, nextWorldEpoch);
}

bool ResilientMapOverlayAdapter::IsWorldRetired() const noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->IsWorldRetired() : false;
}

uint64_t ResilientMapOverlayAdapter::ActiveWorldEpoch() const noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->ActiveWorldEpoch() : m_options.localConfig.initialWorldEpoch;
}

uint64_t ResilientMapOverlayAdapter::ActiveSessionGen() const noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->ActiveSessionGen() : m_options.localConfig.initialSessionGen;
}

size_t ResilientMapOverlayAdapter::RemainingQuota() const noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->RemainingQuota() : kMaxArrowPoolSlots;
}

size_t ResilientMapOverlayAdapter::RetiredSlotCount() const noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->RetiredSlotCount() : 0u;
}

void ResilientMapOverlayAdapter::OnServiceRemoved(const char* serviceName) noexcept {
  if (!IsMapOverlayServiceName(serviceName)) return;
  m_serviceRevokedCount.fetch_add(1, std::memory_order_relaxed);
  m_v3mfService.store(nullptr, std::memory_order_release);
  std::shared_ptr<IMapOverlayAdapter> backend;
  std::shared_ptr<IMapOverlayAdapter> activating;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    backend = m_activeBackend;
    activating = m_activatingBackend.lock();
  }
  if (activating && activating != backend) {
    activating->OnServiceRemoved(serviceName);
  }
  if (backend) {
    backend->OnServiceRemoved(serviceName);
    if (backend->BackendKind() == MapOverlayBackendKind::V3mfSharedOverlay) {
      std::string err;
      (void)SwitchToLocalFallback("v3mf.map_overlay.v1 service revoked", true, &err);
    }
  }
}

MapOverlayStats ResilientMapOverlayAdapter::Stats() const noexcept {
  auto backend = SnapshotBackend();
  MapOverlayStats s = backend ? backend->Stats() : MapOverlayStats{};
  s.serviceRevokedCount += m_serviceRevokedCount.load(std::memory_order_relaxed);
  s.fallbackCount += m_fallbackCount.load(std::memory_order_relaxed);
  return s;
}

std::unique_ptr<IMapOverlayAdapter> CreateMapOverlayAdapter(
    const MapOverlayFactoryOptions& options) {
  return std::make_unique<ResilientMapOverlayAdapter>(options);
}

}  // namespace v3::map_overlay

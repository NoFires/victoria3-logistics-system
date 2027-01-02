#pragma once

#include "../third_party/v3mf/v3mf_panel.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>

namespace v3 {

static_assert(sizeof(V3MF_PanelRow) == 32u, "V3MF_PanelRow ABI size mismatch");
static_assert(sizeof(V3MF_PanelEvent) == 16u, "V3MF_PanelEvent ABI size mismatch");
static_assert(sizeof(V3MF_Panel) == 56u, "V3MF_Panel ABI size mismatch");

namespace panel_ids {
inline constexpr uint32_t kGroupRuntime = 100u;
inline constexpr uint32_t kGroupLogistics = 200u;
inline constexpr uint32_t kGroupEconomy = 300u;
inline constexpr uint32_t kGroupControls = 400u;
inline constexpr uint32_t kCheckAutoRefresh = 401u;
inline constexpr uint32_t kButtonRefreshNow = 402u;
inline constexpr uint32_t kButtonFlushLog = 403u;
} // namespace panel_ids

enum class PanelAdapterState {
  Detached,
  Unavailable,
  Attached,
};

// Pure value snapshot pushed from Overlay/worker threads to the main-thread panel adapter.
// Never carries engine or renderer pointers across the panel ABI boundary.
struct FreightPanelSummarySnapshot {
  uint64_t seq = 0;

  // Group 1: Runtime & Render Status
  char gameProfile[32] = "1.15.3";
  uint64_t worldEpoch = 0;
  uint64_t sessionGen = 0;
  char gfxBackend[32] = "local-dxgi";
  uint64_t deviceLostCount = 0;
  uint64_t deviceRebuiltCount = 0;
  uint32_t arrowActiveSlots = 0;
  uint32_t arrowCapacity = 8192u;
  uint32_t arrowRetiredSlots = 0;
  uint64_t arrowCacheHits = 0;
  bool multiplayerBlocked = false;
  bool nativePanelReady = false;
  bool standaloneMode = false;

  // Group 2: Active Logistics View Summary
  char focusLabel[96] = "None";
  bool syntheticTestSnapshot = false;
  double totalGoodsVolume = 0.0;
  double laidTrackLength = 0.0;
  double domesticVolume = 0.0;
  double internationalVolume = 0.0;
  bool hasLaMetrics = false;
  double rawLa = 0.0;
  double dampedLa = 0.0;
  double demandTarget = 0.0;
  double demandAllocated = 0.0;
  double demandUnmet = 0.0;

  // Group 3: Single-Player Economy Status (Read-Only)
  // 0 = READ-ONLY, 1 = ACTIVE, 2 = MP BLOCKED
  int economyWriteState = 0;
  float economyBeta = 0.0f;
  bool economySettle = false;
  uint64_t priceWriteCalls = 0;
  uint64_t settleWriteCalls = 0;
};

struct V3mfPanelCallbacks {
  // Invoked on the host main-thread callback window when the user clicks "Refresh snapshot now".
  std::function<void()> onRefreshRequested;
  // Invoked on the host main-thread callback window when the user clicks "Flush diagnostics log".
  std::function<void()> onFlushLogRequested;
};

// Copies valid UTF-8 from `src` into `dst` (up to min(cap - 1, V3MF_PANEL_MAX_TEXT) bytes),
// never splitting a multi-byte UTF-8 code point and replacing invalid byte sequences with '?'
// so v3mf-overlay's MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ...) never rejects a row.
// Returns the number of bytes written (excluding NUL).
size_t TruncateUtf8Safe(const char* src, char* dst, size_t cap) noexcept;

// Optional read-only diagnostic and economy summary panel adapter for PR #40 v3mf.panel.v1.
// Contract:
//   - Attach ONLY during V3MF_EVENT_PLUGINS_LOADED on the host main thread
//     (v3mf-overlay is early_init: false, so v3mf_panel_get() is NULL during MAIN_READY).
//   - All v3mf.panel.v1 calls execute strictly inside host main-thread callbacks
//     (PLUGINS_LOADED / on_frame), NEVER from DXGI Present, WndProc, or worker threads.
//   - Re-queries v3mf_panel_get(api) on every OnMainFrame() tick; never caches a stale table.
//   - OnServiceRemoved("v3mf.panel.v1") and OnProcessExit() clear the handle immediately and
//     NEVER call destroy() or off_frame().
//   - Compiles cleanly in both standalone and plugin builds with zero static graphics imports.
class V3mfPanelAdapter {
 public:
  static constexpr uint32_t kDefaultRefreshIntervalMs = 1000u;
  static constexpr uint32_t kMaxPollPerFrame = 64u;
  static constexpr size_t kPanelRowCount = 20u;

  V3mfPanelAdapter() = default;
  ~V3mfPanelAdapter() = default;

  V3mfPanelAdapter(const V3mfPanelAdapter&) = delete;
  V3mfPanelAdapter& operator=(const V3mfPanelAdapter&) = delete;

  // Sets optional read-only diagnostic button callbacks. Safe to call before or after attach.
  void SetCallbacks(V3mfPanelCallbacks callbacks);

  // Thread-safe: updates the cached read-only summary snapshot from any thread (Overlay/worker).
  // Never invokes v3mf.panel.v1 directly.
  void UpdateSnapshot(const FreightPanelSummarySnapshot& snapshot);

  // Thread-safe visibility control requests (e.g. from console command or ImGui diagnostics).
  // Applied on the next host main-thread OnMainFrame() tick.
  void RequestShow() noexcept;
  void RequestHide() noexcept;
  void RequestToggleVisibility() noexcept;

  // Host main-thread ONLY (call inside V3MF_EVENT_PLUGINS_LOADED).
  // Silently degrades to Unavailable (returning false, zero on_frame subscription) when
  // v3mf-overlay is absent, gui capability is denied, or panel creation fails.
  bool TryAttachOnPluginsLoaded(const V3MF_API* api, bool initialVisible = false);

  // Host main-thread ONLY (invoked by registered api->on_frame callback or directly in tests).
  void OnMainFrame();

  // Handles V3MF_EVENT_SERVICE_REMOVED. Clears handle without calling destroy() or off_frame().
  // Returns true when serviceName matches v3mf.panel.v1 (ASCII case-insensitive).
  bool OnServiceRemoved(const char* serviceName);

  // Handles V3MF_EVENT_SESSION_RESET. Marks session generation for refresh on next visible tick.
  void OnSessionReset(uint64_t sessionGen) noexcept;

  // Handles V3MF_EVENT_PROCESS_EXIT. Sets shutdown flag and clears handle without calling
  // destroy() or off_frame() and without blocking.
  void OnProcessExit() noexcept;

  PanelAdapterState State() const noexcept {
    return m_state.load(std::memory_order_acquire);
  }
  bool IsAttached() const noexcept {
    return State() == PanelAdapterState::Attached;
  }
  bool IsVisible() const noexcept {
    return m_visible.load(std::memory_order_acquire);
  }
  bool AutoRefreshEnabled() const noexcept {
    return m_autoRefresh.load(std::memory_order_acquire);
  }
  V3MF_PanelHandle Handle() const noexcept {
    return m_handle.load(std::memory_order_acquire);
  }
  uint64_t PublishedRowPushCount() const noexcept {
    return m_rowPushCount.load(std::memory_order_acquire);
  }
  uint64_t HiddenClearCount() const noexcept {
    return m_hiddenClearCount.load(std::memory_order_acquire);
  }

 private:
  enum class PendingVisibility : uint8_t {
    None = 0,
    Show = 1,
    Hide = 2,
    Toggle = 3,
  };

  struct RowBuffers {
    std::array<std::array<char, V3MF_PANEL_MAX_TEXT + 1u>, kPanelRowCount> labels{};
    std::array<std::array<char, V3MF_PANEL_MAX_TEXT + 1u>, kPanelRowCount> values{};
    std::array<V3MF_PanelRow, kPanelRowCount> rows{};
  };

  static void OnFrameTrampoline(void* user);
  void DetachWithoutDestroy() noexcept;
  void BuildRows(const FreightPanelSummarySnapshot& snap, bool waitingForSessionSnapshot,
                 RowBuffers& out) const noexcept;
  bool PushRows(const V3MF_Panel* svc, V3MF_PanelHandle handle,
                bool waitingForSessionSnapshot);
  void HandleControlChanged(const V3MF_Panel* svc, V3MF_PanelHandle handle,
                            uint32_t id, bool checked, bool& needPushRows);
  void HandleControlClicked(uint32_t id, bool& needPushRows);

  const V3MF_API* m_api = nullptr;
  std::atomic<V3MF_PanelHandle> m_handle{0};
  std::atomic<PanelAdapterState> m_state{PanelAdapterState::Detached};
  std::atomic<bool> m_visible{false};
  std::atomic<bool> m_autoRefresh{true};
  std::atomic<bool> m_frameRegistered{false};
  std::atomic<bool> m_processExiting{false};
  std::atomic<uint8_t> m_pendingVisibility{static_cast<uint8_t>(PendingVisibility::None)};
  std::atomic<bool> m_sessionResetPending{false};
  std::atomic<uint64_t> m_lastSessionGen{0};
  std::atomic<uint64_t> m_rowPushCount{0};
  std::atomic<uint64_t> m_hiddenClearCount{0};

  // Group expansion state (main-thread owned): G1..G3 expanded by default, G4 collapsed.
  std::array<bool, 4> m_groupExpanded{true, true, true, false};
  uint64_t m_sessionGenAtReset = 0;
  uint64_t m_snapshotSeqAtReset = 0;
  bool m_awaitingPostResetSnapshot = false;

  mutable std::mutex m_snapshotMutex;
  FreightPanelSummarySnapshot m_snapshot{};

  mutable std::mutex m_callbackMutex;
  V3mfPanelCallbacks m_callbacks{};
};

} // namespace v3

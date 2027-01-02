#include "v3mf_panel_adapter.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace v3 {
namespace {

constexpr const char* kPanelTitle = "V3 Freight Logistics";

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

// Validates a UTF-8 sequence starting at p[0] with at least `avail` bytes remaining.
// Returns the sequence length (1..4) if strictly valid per RFC 3629, or 0 if invalid.
size_t ValidUtf8SequenceLen(const unsigned char* p, size_t avail) noexcept {
  if (!p || avail == 0) return 0;
  const unsigned char b0 = p[0];
  if (b0 < 0x80u) return 1u;
  if (b0 >= 0xC2u && b0 <= 0xDFu) {
    if (avail < 2u) return 0;
    if ((p[1] & 0xC0u) != 0x80u) return 0;
    return 2u;
  }
  if (b0 >= 0xE0u && b0 <= 0xEFu) {
    if (avail < 3u) return 0;
    const unsigned char b1 = p[1];
    const unsigned char b2 = p[2];
    if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return 0;
    // Reject overlong encodings (E0 80..9F) and UTF-16 surrogates (ED A0..BF).
    if (b0 == 0xE0u && b1 < 0xA0u) return 0;
    if (b0 == 0xEDu && b1 >= 0xA0u) return 0;
    return 3u;
  }
  if (b0 >= 0xF0u && b0 <= 0xF4u) {
    if (avail < 4u) return 0;
    const unsigned char b1 = p[1];
    const unsigned char b2 = p[2];
    const unsigned char b3 = p[3];
    if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return 0;
    // Reject overlong (F0 80..8F) and > U+10FFFF (F4 90..BF).
    if (b0 == 0xF0u && b1 < 0x90u) return 0;
    if (b0 == 0xF4u && b1 >= 0x90u) return 0;
    return 4u;
  }
  return 0;
}

double SafeFinite(double v) noexcept {
  return std::isfinite(v) ? v : 0.0;
}

float SafeFiniteFloat(float v) noexcept {
  return std::isfinite(v) ? v : 0.0f;
}

const char* SafeCString(const char* s, size_t maxLen, const char* fallback) noexcept {
  if (!s) return fallback;
  const size_t len = ::strnlen(s, maxLen);
  if (len == 0) return fallback;
  return s;
}

const char* EconomyWriteStateText(int state) noexcept {
  switch (state) {
    case 1: return "ACTIVE";
    case 2: return "MP BLOCKED";
    default: return "READ-ONLY";
  }
}

void FillTextRow(V3MF_PanelRow& row,
                 std::array<char, V3MF_PANEL_MAX_TEXT + 1u>& labelBuf,
                 std::array<char, V3MF_PANEL_MAX_TEXT + 1u>& valueBuf,
                 const char* label, const char* value) noexcept {
  TruncateUtf8Safe(label, labelBuf.data(), labelBuf.size());
  if (labelBuf[0] == '\0') {
    TruncateUtf8Safe("-", labelBuf.data(), labelBuf.size());
  }
  TruncateUtf8Safe(value ? value : "-", valueBuf.data(), valueBuf.size());
  row = V3MF_PanelRow{};
  row.struct_size = static_cast<uint32_t>(sizeof(V3MF_PanelRow));
  row.kind = V3MF_PANEL_TEXT;
  row.id = 0u;
  row.checked = 0u;
  row.label = labelBuf.data();
  row.value = valueBuf.data();
}

void FillActionRow(V3MF_PanelRow& row,
                   std::array<char, V3MF_PANEL_MAX_TEXT + 1u>& labelBuf,
                   uint32_t kind, uint32_t id, uint32_t checked,
                   const char* label) noexcept {
  TruncateUtf8Safe(label, labelBuf.data(), labelBuf.size());
  if (labelBuf[0] == '\0') {
    TruncateUtf8Safe("-", labelBuf.data(), labelBuf.size());
  }
  row = V3MF_PanelRow{};
  row.struct_size = static_cast<uint32_t>(sizeof(V3MF_PanelRow));
  row.kind = kind;
  row.id = id;
  row.checked = checked;
  row.label = labelBuf.data();
  row.value = nullptr;
}

} // namespace

size_t TruncateUtf8Safe(const char* src, char* dst, size_t cap) noexcept {
  if (!dst || cap == 0u) return 0u;
  if (!src || cap == 1u) {
    dst[0] = '\0';
    return 0u;
  }

  const size_t maxBytes = std::min<size_t>(cap - 1u, V3MF_PANEL_MAX_TEXT);
  const auto* bytes = reinterpret_cast<const unsigned char*>(src);
  size_t srcLen = 0u;
  // Bound scanning so malformed/unbounded input still terminates safely; we only
  // need enough lookahead to decode up to maxBytes plus one 4-byte sequence.
  while (bytes[srcLen] != 0u && srcLen < maxBytes + 4u) {
    ++srcLen;
  }

  size_t inPos = 0u;
  size_t outPos = 0u;
  while (inPos < srcLen && outPos < maxBytes) {
    const size_t seqLen = ValidUtf8SequenceLen(bytes + inPos, srcLen - inPos);
    if (seqLen > 0u) {
      if (outPos + seqLen > maxBytes) {
        // Multi-byte code point straddles the cap boundary: stop cleanly before it.
        break;
      }
      std::memcpy(dst + outPos, bytes + inPos, seqLen);
      outPos += seqLen;
      inPos += seqLen;
    } else {
      // Replace invalid UTF-8 byte with ASCII '?' so output stays strictly valid UTF-8.
      dst[outPos++] = '?';
      ++inPos;
    }
  }
  dst[outPos] = '\0';
  return outPos;
}

void V3mfPanelAdapter::SetCallbacks(V3mfPanelCallbacks callbacks) {
  std::lock_guard<std::mutex> lock(m_callbackMutex);
  m_callbacks = std::move(callbacks);
}

void V3mfPanelAdapter::UpdateSnapshot(const FreightPanelSummarySnapshot& snapshot) {
  std::lock_guard<std::mutex> lock(m_snapshotMutex);
  m_snapshot = snapshot;
}

void V3mfPanelAdapter::RequestShow() noexcept {
  m_pendingVisibility.store(static_cast<uint8_t>(PendingVisibility::Show),
                            std::memory_order_release);
}

void V3mfPanelAdapter::RequestHide() noexcept {
  m_pendingVisibility.store(static_cast<uint8_t>(PendingVisibility::Hide),
                            std::memory_order_release);
}

void V3mfPanelAdapter::RequestToggleVisibility() noexcept {
  m_pendingVisibility.store(static_cast<uint8_t>(PendingVisibility::Toggle),
                            std::memory_order_release);
}

void V3mfPanelAdapter::DetachWithoutDestroy() noexcept {
  m_handle.store(0, std::memory_order_release);
  m_visible.store(false, std::memory_order_release);
  m_state.store(PanelAdapterState::Detached, std::memory_order_release);
}

bool V3mfPanelAdapter::TryAttachOnPluginsLoaded(const V3MF_API* api, bool initialVisible) {
  if (m_processExiting.load(std::memory_order_acquire)) {
    DetachWithoutDestroy();
    return false;
  }
  if (m_state.load(std::memory_order_acquire) == PanelAdapterState::Attached &&
      m_handle.load(std::memory_order_acquire) != 0) {
    return true;
  }
  if (!api) {
    m_state.store(PanelAdapterState::Unavailable, std::memory_order_release);
    return false;
  }

  const V3MF_Panel* svc = v3mf_panel_get(api);
  if (!svc) {
    // v3mf-overlay not installed or not loaded: silent zero-overhead fallback.
    m_state.store(PanelAdapterState::Unavailable, std::memory_order_release);
    return false;
  }

  V3MF_PanelHandle handle = 0;
  const int createRc = svc->create(kPanelTitle, &handle);
  if (createRc != V3MF_OK || handle == 0) {
    // gui capability denied (V3MF_EPERM), quota reached, or provider unavailable.
    m_state.store(PanelAdapterState::Unavailable, std::memory_order_release);
    return false;
  }

  // Register lightweight host on_frame driver only after panel creation succeeds.
  if (!m_frameRegistered.load(std::memory_order_acquire)) {
    if (!V3MF_HAS(api, on_frame) ||
        api->on_frame(&V3mfPanelAdapter::OnFrameTrampoline, this) != V3MF_OK) {
      // Safe rollback during normal PLUGINS_LOADED attach failure (never during exit/removal).
      (void)svc->destroy(handle);
      m_state.store(PanelAdapterState::Unavailable, std::memory_order_release);
      return false;
    }
    m_frameRegistered.store(true, std::memory_order_release);
  }

  m_api = api;
  m_handle.store(handle, std::memory_order_release);
  m_visible.store(false, std::memory_order_release);
  m_state.store(PanelAdapterState::Attached, std::memory_order_release);

  const uint32_t intervalMs = m_autoRefresh.load(std::memory_order_acquire)
                                  ? kDefaultRefreshIntervalMs
                                  : 0u;
  (void)svc->set_refresh_interval(handle, intervalMs);

  if (initialVisible) {
    const int showRc = svc->show(handle, 1);
    if (showRc == V3MF_OK) {
      m_visible.store(true, std::memory_order_release);
      (void)PushRows(svc, handle, m_awaitingPostResetSnapshot);
    }
  }
  return true;
}

void V3mfPanelAdapter::OnFrameTrampoline(void* user) {
  try {
    auto* self = static_cast<V3mfPanelAdapter*>(user);
    if (!self) return;
    self->OnMainFrame();
  } catch (...) {
  }
}

void V3mfPanelAdapter::OnMainFrame() {
  if (m_processExiting.load(std::memory_order_acquire)) return;
  if (m_state.load(std::memory_order_acquire) != PanelAdapterState::Attached) return;
  const V3MF_PanelHandle handle = m_handle.load(std::memory_order_acquire);
  if (handle == 0 || !m_api) return;

  // Always re-query v3mf.panel.v1 on every tick (never retain a borrowed table pointer).
  const V3MF_Panel* svc = v3mf_panel_get(m_api);
  if (!svc) {
    DetachWithoutDestroy();
    return;
  }

  // Apply any cross-thread visibility request inside this main-thread host callback window.
  const auto visReq = static_cast<PendingVisibility>(
      m_pendingVisibility.exchange(static_cast<uint8_t>(PendingVisibility::None),
                                   std::memory_order_acq_rel));
  if (visReq != PendingVisibility::None) {
    int targetVisible = 0;
    if (visReq == PendingVisibility::Show) {
      targetVisible = 1;
    } else if (visReq == PendingVisibility::Hide) {
      targetVisible = 0;
    } else {
      targetVisible = m_visible.load(std::memory_order_acquire) ? 0 : 1;
    }
    const int showRc = svc->show(handle, targetVisible);
    if (showRc == V3MF_EPERM) {
      DetachWithoutDestroy();
      return;
    }
  }

  bool needPushRows = false;
  if (m_sessionResetPending.exchange(false, std::memory_order_acq_rel)) {
    const uint64_t newGen = m_lastSessionGen.load(std::memory_order_acquire);
    uint64_t currentSeq = 0;
    {
      std::lock_guard<std::mutex> lock(m_snapshotMutex);
      currentSeq = m_snapshot.seq;
    }
    m_sessionGenAtReset = newGen;
    m_snapshotSeqAtReset = currentSeq;
    m_awaitingPostResetSnapshot = true;
    if (m_visible.load(std::memory_order_acquire)) {
      needPushRows = true;
    }
  }

  // Drain pending panel events using the real 2-arg V3MF_Panel::poll signature,
  // bounded by kMaxPollPerFrame to guarantee main-thread progress.
  for (uint32_t i = 0; i < kMaxPollPerFrame; ++i) {
    V3MF_PanelEvent ev{};
    ev.struct_size = static_cast<uint32_t>(sizeof(V3MF_PanelEvent));
    const int rc = svc->poll(handle, &ev);
    if (rc == V3MF_ENOTFOUND) break;
    if (rc != V3MF_OK) {
      if (rc == V3MF_EPERM) {
        DetachWithoutDestroy();
        return;
      }
      break;
    }

    switch (ev.kind) {
      case V3MF_PANEL_SHOWN:
        m_visible.store(true, std::memory_order_release);
        needPushRows = true;
        break;
      case V3MF_PANEL_HIDDEN:
        m_visible.store(false, std::memory_order_release);
        needPushRows = false;
        (void)svc->set_rows(handle, nullptr, 0u, static_cast<uint32_t>(sizeof(V3MF_PanelRow)));
        m_hiddenClearCount.fetch_add(1u, std::memory_order_relaxed);
        break;
      case V3MF_PANEL_REFRESH:
        if (m_visible.load(std::memory_order_acquire)) {
          needPushRows = true;
        }
        break;
      case V3MF_PANEL_CHANGED:
        HandleControlChanged(svc, handle, ev.id, ev.checked != 0u, needPushRows);
        break;
      case V3MF_PANEL_CLICKED:
        HandleControlClicked(ev.id, needPushRows);
        break;
      case V3MF_PANEL_UNAVAILABLE:
        m_handle.store(0, std::memory_order_release);
        m_visible.store(false, std::memory_order_release);
        m_state.store(PanelAdapterState::Unavailable, std::memory_order_release);
        return;
      default:
        break;
    }
  }

  if (m_visible.load(std::memory_order_acquire) && needPushRows) {
    (void)PushRows(svc, handle, m_awaitingPostResetSnapshot);
  }
}

bool V3mfPanelAdapter::OnServiceRemoved(const char* serviceName) {
  if (!serviceName || !AsciiIEquals(serviceName, V3MF_PANEL_SERVICE)) return false;
  // Clear handle immediately; NEVER call destroy() or off_frame().
  DetachWithoutDestroy();
  return true;
}

void V3mfPanelAdapter::OnSessionReset(uint64_t sessionGen) noexcept {
  m_lastSessionGen.store(sessionGen, std::memory_order_release);
  m_sessionResetPending.store(true, std::memory_order_release);
}

void V3mfPanelAdapter::OnProcessExit() noexcept {
  // Mark exiting and clear handle immediately; NEVER call destroy(), off_frame(), or block.
  m_processExiting.store(true, std::memory_order_release);
  DetachWithoutDestroy();
}

void V3mfPanelAdapter::HandleControlChanged(const V3MF_Panel* svc, V3MF_PanelHandle handle,
                                            uint32_t id, bool checked, bool& needPushRows) {
  switch (id) {
    case panel_ids::kGroupRuntime:
      m_groupExpanded[0] = checked;
      if (m_visible.load(std::memory_order_acquire)) needPushRows = true;
      break;
    case panel_ids::kGroupLogistics:
      m_groupExpanded[1] = checked;
      if (m_visible.load(std::memory_order_acquire)) needPushRows = true;
      break;
    case panel_ids::kGroupEconomy:
      m_groupExpanded[2] = checked;
      if (m_visible.load(std::memory_order_acquire)) needPushRows = true;
      break;
    case panel_ids::kGroupControls:
      m_groupExpanded[3] = checked;
      if (m_visible.load(std::memory_order_acquire)) needPushRows = true;
      break;
    case panel_ids::kCheckAutoRefresh:
      m_autoRefresh.store(checked, std::memory_order_release);
      if (svc && handle != 0) {
        (void)svc->set_refresh_interval(handle, checked ? kDefaultRefreshIntervalMs : 0u);
      }
      if (m_visible.load(std::memory_order_acquire)) needPushRows = true;
      break;
    default:
      break;
  }
}

void V3mfPanelAdapter::HandleControlClicked(uint32_t id, bool& needPushRows) {
  std::function<void()> cb;
  if (id == panel_ids::kButtonRefreshNow) {
    {
      std::lock_guard<std::mutex> lock(m_callbackMutex);
      cb = m_callbacks.onRefreshRequested;
    }
    if (cb) {
      try {
        cb();
      } catch (...) {
      }
    }
    if (m_visible.load(std::memory_order_acquire)) needPushRows = true;
  } else if (id == panel_ids::kButtonFlushLog) {
    {
      std::lock_guard<std::mutex> lock(m_callbackMutex);
      cb = m_callbacks.onFlushLogRequested;
    }
    if (cb) {
      try {
        cb();
      } catch (...) {
      }
    }
    if (m_visible.load(std::memory_order_acquire)) needPushRows = true;
  }
}

void V3mfPanelAdapter::BuildRows(const FreightPanelSummarySnapshot& snap,
                                 bool waitingForSessionSnapshot,
                                 RowBuffers& out) const noexcept {
  size_t idx = 0u;
  char fmtBuf[256]{};

  const uint64_t displaySessionGen = waitingForSessionSnapshot
                                         ? m_sessionGenAtReset
                                         : snap.sessionGen;

  // Group 1: Runtime & Render Status
  FillActionRow(out.rows[idx], out.labels[idx], V3MF_PANEL_GROUP, panel_ids::kGroupRuntime,
                m_groupExpanded[0] ? 1u : 0u, "Runtime & Render");
  ++idx;

  std::snprintf(fmtBuf, sizeof(fmtBuf), "%s | W%llu S%llu",
                SafeCString(snap.gameProfile, sizeof(snap.gameProfile), "unknown"),
                static_cast<unsigned long long>(snap.worldEpoch),
                static_cast<unsigned long long>(displaySessionGen));
  FillTextRow(out.rows[idx], out.labels[idx], out.values[idx], "Build / Gen", fmtBuf);
  ++idx;

  std::snprintf(fmtBuf, sizeof(fmtBuf), "%s (lost:%llu rebuilt:%llu)",
                SafeCString(snap.gfxBackend, sizeof(snap.gfxBackend), "local-dxgi"),
                static_cast<unsigned long long>(snap.deviceLostCount),
                static_cast<unsigned long long>(snap.deviceRebuiltCount));
  FillTextRow(out.rows[idx], out.labels[idx], out.values[idx], "Graphics", fmtBuf);
  ++idx;

  std::snprintf(fmtBuf, sizeof(fmtBuf), "%u/%u ret:%u hits:%llu",
                snap.arrowActiveSlots, snap.arrowCapacity, snap.arrowRetiredSlots,
                static_cast<unsigned long long>(snap.arrowCacheHits));
  FillTextRow(out.rows[idx], out.labels[idx], out.values[idx], "Arrow Pool", fmtBuf);
  ++idx;

  std::snprintf(fmtBuf, sizeof(fmtBuf), "%s | %s | UI:%s",
                snap.standaloneMode ? "Standalone" : "Plugin",
                snap.multiplayerBlocked ? "MP Blocked" : "Single-Player",
                snap.nativePanelReady ? "Ready" : "Unavailable");
  FillTextRow(out.rows[idx], out.labels[idx], out.values[idx], "Mode / Guard", fmtBuf);
  ++idx;

  // Group 2: Active Logistics View Summary
  FillActionRow(out.rows[idx], out.labels[idx], V3MF_PANEL_GROUP, panel_ids::kGroupLogistics,
                m_groupExpanded[1] ? 1u : 0u, "Logistics Summary");
  ++idx;

  if (waitingForSessionSnapshot) {
    std::snprintf(fmtBuf, sizeof(fmtBuf), "Waiting for new session snapshot (S%llu)",
                  static_cast<unsigned long long>(m_sessionGenAtReset));
  } else {
    const char* rawFocus = SafeCString(snap.focusLabel, sizeof(snap.focusLabel), "None");
    if (snap.syntheticTestSnapshot) {
      std::snprintf(fmtBuf, sizeof(fmtBuf), "[TEST] %s", rawFocus);
    } else {
      std::snprintf(fmtBuf, sizeof(fmtBuf), "%s", rawFocus);
    }
  }
  FillTextRow(out.rows[idx], out.labels[idx], out.values[idx], "Focus", fmtBuf);
  ++idx;

  std::snprintf(fmtBuf, sizeof(fmtBuf), "Vol:%.1f | Track:%.1f MU",
                SafeFinite(snap.totalGoodsVolume), SafeFinite(snap.laidTrackLength));
  FillTextRow(out.rows[idx], out.labels[idx], out.values[idx], "Volume / Track", fmtBuf);
  ++idx;

  std::snprintf(fmtBuf, sizeof(fmtBuf), "Dom:%.1f | Intl:%.1f",
                SafeFinite(snap.domesticVolume), SafeFinite(snap.internationalVolume));
  FillTextRow(out.rows[idx], out.labels[idx], out.values[idx], "Dom / Intl", fmtBuf);
  ++idx;

  if (snap.hasLaMetrics && !waitingForSessionSnapshot) {
    std::snprintf(fmtBuf, sizeof(fmtBuf), "raw:%.3f damp:%.3f",
                  SafeFinite(snap.rawLa), SafeFinite(snap.dampedLa));
  } else {
    std::snprintf(fmtBuf, sizeof(fmtBuf), "N/A");
  }
  FillTextRow(out.rows[idx], out.labels[idx], out.values[idx], "Logistics LA", fmtBuf);
  ++idx;

  std::snprintf(fmtBuf, sizeof(fmtBuf), "tgt:%.1f alloc:%.1f unmet:%.1f",
                SafeFinite(snap.demandTarget), SafeFinite(snap.demandAllocated),
                SafeFinite(snap.demandUnmet));
  FillTextRow(out.rows[idx], out.labels[idx], out.values[idx], "Demand Ledger", fmtBuf);
  ++idx;

  // Group 3: Single-Player Economy Status (Read-Only)
  FillActionRow(out.rows[idx], out.labels[idx], V3MF_PANEL_GROUP, panel_ids::kGroupEconomy,
                m_groupExpanded[2] ? 1u : 0u, "Economy Status (Read-Only)");
  ++idx;

  FillTextRow(out.rows[idx], out.labels[idx], out.values[idx], "V1 Write State",
              EconomyWriteStateText(snap.economyWriteState));
  ++idx;

  std::snprintf(fmtBuf, sizeof(fmtBuf), "beta=%.2f settle=%d",
                double(SafeFiniteFloat(snap.economyBeta)), snap.economySettle ? 1 : 0);
  FillTextRow(out.rows[idx], out.labels[idx], out.values[idx], "V1 Params", fmtBuf);
  ++idx;

  std::snprintf(fmtBuf, sizeof(fmtBuf), "price=%llu settle=%llu",
                static_cast<unsigned long long>(snap.priceWriteCalls),
                static_cast<unsigned long long>(snap.settleWriteCalls));
  FillTextRow(out.rows[idx], out.labels[idx], out.values[idx], "V1 Commits", fmtBuf);
  ++idx;

  FillTextRow(out.rows[idx], out.labels[idx], out.values[idx], "V2 Pricing",
              "Frozen (read-only shadow eval)");
  ++idx;

  // Group 4: Diagnostics Controls (collapsed by default)
  FillActionRow(out.rows[idx], out.labels[idx], V3MF_PANEL_GROUP, panel_ids::kGroupControls,
                m_groupExpanded[3] ? 1u : 0u, "Diagnostics Controls");
  ++idx;

  FillActionRow(out.rows[idx], out.labels[idx], V3MF_PANEL_CHECKBOX,
                panel_ids::kCheckAutoRefresh,
                m_autoRefresh.load(std::memory_order_acquire) ? 1u : 0u,
                "Auto-refresh (1s)");
  ++idx;

  FillActionRow(out.rows[idx], out.labels[idx], V3MF_PANEL_BUTTON,
                panel_ids::kButtonRefreshNow, 0u, "Refresh snapshot now");
  ++idx;

  FillActionRow(out.rows[idx], out.labels[idx], V3MF_PANEL_BUTTON,
                panel_ids::kButtonFlushLog, 0u, "Flush diagnostics log");
  ++idx;

  (void)idx;
}

bool V3mfPanelAdapter::PushRows(const V3MF_Panel* svc, V3MF_PanelHandle handle,
                                bool waitingForSessionSnapshot) {
  if (!svc || handle == 0) return false;
  FreightPanelSummarySnapshot snap{};
  {
    std::lock_guard<std::mutex> lock(m_snapshotMutex);
    snap = m_snapshot;
  }
  if (waitingForSessionSnapshot && snap.seq > m_snapshotSeqAtReset) {
    m_awaitingPostResetSnapshot = false;
    waitingForSessionSnapshot = false;
  }

  RowBuffers buffers{};
  BuildRows(snap, waitingForSessionSnapshot, buffers);
  static_assert(kPanelRowCount <= V3MF_PANEL_MAX_ROWS, "panel row count exceeds V3MF_PANEL_MAX_ROWS");
  const int rc = svc->set_rows(handle, buffers.rows.data(),
                               static_cast<uint32_t>(kPanelRowCount),
                               static_cast<uint32_t>(sizeof(V3MF_PanelRow)));
  if (rc == V3MF_OK) {
    m_rowPushCount.fetch_add(1u, std::memory_order_relaxed);
    return true;
  }
  if (rc == V3MF_EPERM) {
    DetachWithoutDestroy();
  }
  return false;
}

} // namespace v3

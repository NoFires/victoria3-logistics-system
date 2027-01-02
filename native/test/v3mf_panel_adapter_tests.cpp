#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "v3mf_panel_adapter.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace v3;

#define CHECK(expr)                                                                 \
  do {                                                                              \
    if (!(expr)) {                                                                  \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr);                  \
      std::exit(1);                                                                 \
    }                                                                               \
  } while (0)

namespace {

struct StoredRow {
  uint32_t kind = 0;
  uint32_t id = 0;
  uint32_t checked = 0;
  std::string label;
  bool hasValue = false;
  std::string value;
};

// Strict in-memory mock mirroring v3perf-ref-main/src/framework/plugins/v3mf-overlay/panels.c.
struct MockPanelHost {
  DWORD mainThreadId = 0;
  bool enforceMainThread = true;
  bool servicePresent = true;
  int forcedCreateRc = V3MF_OK;
  int forcedOnFrameRc = V3MF_OK;
  int createCalls = 0;
  int destroyCalls = 0;
  int setRowsCalls = 0;
  int showCalls = 0;
  int intervalCalls = 0;
  int pollCalls = 0;
  int onFrameRegCalls = 0;
  int offFrameCalls = 0;
  int offThreadViolations = 0;
  uint32_t lastIntervalMs = 0xFFFFFFFFu;
  int lastShowArg = -1;
  V3MF_PanelHandle activeHandle = 0;
  std::string title;
  std::vector<StoredRow> lastRows;
  std::deque<V3MF_PanelEvent> pendingEvents;
  v3mf_frame_fn registeredFrameFn = nullptr;
  void* registeredFrameUser = nullptr;

  void Reset() {
    mainThreadId = GetCurrentThreadId();
    enforceMainThread = true;
    servicePresent = true;
    forcedCreateRc = V3MF_OK;
    forcedOnFrameRc = V3MF_OK;
    createCalls = 0;
    destroyCalls = 0;
    setRowsCalls = 0;
    showCalls = 0;
    intervalCalls = 0;
    pollCalls = 0;
    onFrameRegCalls = 0;
    offFrameCalls = 0;
    offThreadViolations = 0;
    lastIntervalMs = 0xFFFFFFFFu;
    lastShowArg = -1;
    activeHandle = 0;
    title.clear();
    lastRows.clear();
    pendingEvents.clear();
    registeredFrameFn = nullptr;
    registeredFrameUser = nullptr;
  }

  bool CheckMainThread() {
    if (enforceMainThread && GetCurrentThreadId() != mainThreadId) {
      ++offThreadViolations;
      return false;
    }
    return true;
  }

  static bool ValidUtf8Text(const char* src) {
    if (!src) return false;
    const size_t len = ::strnlen(src, V3MF_PANEL_MAX_TEXT + 1u);
    if (len > V3MF_PANEL_MAX_TEXT) return false;
    wchar_t wide[V3MF_PANEL_MAX_TEXT + 1u]{};
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, -1,
                               wide, int(V3MF_PANEL_MAX_TEXT + 1u)) > 0;
  }

  void PushEvent(uint32_t kind, uint32_t id = 0u, uint32_t checked = 0u) {
    V3MF_PanelEvent ev{};
    ev.struct_size = static_cast<uint32_t>(sizeof(V3MF_PanelEvent));
    ev.kind = kind;
    ev.id = id;
    ev.checked = checked;
    pendingEvents.push_back(ev);
  }

  void StepFrame() {
    if (registeredFrameFn) registeredFrameFn(registeredFrameUser);
  }
};

MockPanelHost g_host;

int MockCreate(const char* title, V3MF_PanelHandle* out) {
  ++g_host.createCalls;
  if (!g_host.CheckMainThread()) return V3MF_EPERM;
  if (!out) return V3MF_EARG;
  *out = 0;
  if (g_host.forcedCreateRc != V3MF_OK) return g_host.forcedCreateRc;
  if (!MockPanelHost::ValidUtf8Text(title) || !title[0]) return V3MF_EARG;
  g_host.title = title;
  g_host.activeHandle = 0x101u;
  *out = g_host.activeHandle;
  return V3MF_OK;
}

int MockDestroy(V3MF_PanelHandle panel) {
  ++g_host.destroyCalls;
  if (!g_host.CheckMainThread()) return V3MF_EPERM;
  if (panel == 0 || panel != g_host.activeHandle) return V3MF_EPERM;
  g_host.activeHandle = 0;
  return V3MF_OK;
}

int MockSetRows(V3MF_PanelHandle panel, const V3MF_PanelRow* rows,
                uint32_t count, uint32_t stride) {
  ++g_host.setRowsCalls;
  if (!g_host.CheckMainThread()) return V3MF_EPERM;
  if (panel == 0 || panel != g_host.activeHandle) return V3MF_EPERM;
  if (count > V3MF_PANEL_MAX_ROWS ||
      (count && (!rows || stride < sizeof(V3MF_PanelRow) || stride > 4096u))) {
    return V3MF_EARG;
  }

  // Enforce exact panels.c:150-165 row validation rules.
  std::set<uint32_t> seenIds;
  std::vector<StoredRow> parsed;
  parsed.reserve(count);
  for (uint32_t i = 0; i < count; ++i) {
    V3MF_PanelRow r{};
    std::memcpy(&r, reinterpret_cast<const char*>(rows) + size_t(stride) * i, sizeof(r));
    if (r.struct_size < sizeof(r) || r.struct_size > stride) return V3MF_EARG;
    if (r.kind < V3MF_PANEL_TEXT || r.kind > V3MF_PANEL_GROUP) return V3MF_EARG;
    if (r.kind == V3MF_PANEL_TEXT) {
      if (r.id != 0u || r.checked != 0u) return V3MF_EARG;
    } else {
      if (r.id == 0u || r.value != nullptr) return V3MF_EARG;
      if (!seenIds.insert(r.id).second) return V3MF_EARG;
      const uint32_t maxChecked =
          (r.kind == V3MF_PANEL_CHECKBOX || r.kind == V3MF_PANEL_GROUP) ? 1u : 0u;
      if (r.checked > maxChecked) return V3MF_EARG;
    }
    if (!MockPanelHost::ValidUtf8Text(r.label) || !r.label[0]) return V3MF_EARG;
    if (r.value && !MockPanelHost::ValidUtf8Text(r.value)) return V3MF_EARG;

    StoredRow sr;
    sr.kind = r.kind;
    sr.id = r.id;
    sr.checked = r.checked;
    sr.label = r.label;
    if (r.value) {
      sr.hasValue = true;
      sr.value = r.value;
    }
    parsed.push_back(std::move(sr));
  }

  g_host.lastRows = std::move(parsed);
  return V3MF_OK;
}

int MockShow(V3MF_PanelHandle panel, int visible) {
  ++g_host.showCalls;
  if (!g_host.CheckMainThread()) return V3MF_EPERM;
  if (visible != 0 && visible != 1) return V3MF_EARG;
  if (panel == 0 || panel != g_host.activeHandle) return V3MF_EPERM;
  g_host.lastShowArg = visible;
  g_host.PushEvent(visible ? V3MF_PANEL_SHOWN : V3MF_PANEL_HIDDEN);
  return V3MF_OK;
}

int MockSetInterval(V3MF_PanelHandle panel, uint32_t ms) {
  ++g_host.intervalCalls;
  if (!g_host.CheckMainThread()) return V3MF_EPERM;
  if (ms && (ms < 50u || ms > 60000u)) return V3MF_EARG;
  if (panel == 0 || panel != g_host.activeHandle) return V3MF_EPERM;
  g_host.lastIntervalMs = ms;
  return V3MF_OK;
}

int MockPoll(V3MF_PanelHandle panel, V3MF_PanelEvent* out) {
  ++g_host.pollCalls;
  if (!g_host.CheckMainThread()) return V3MF_EPERM;
  if (!out || out->struct_size < sizeof(V3MF_PanelEvent)) return V3MF_EARG;
  if (panel == 0 || panel != g_host.activeHandle) return V3MF_EPERM;
  if (g_host.pendingEvents.empty()) return V3MF_ENOTFOUND;
  *out = g_host.pendingEvents.front();
  g_host.pendingEvents.pop_front();
  return V3MF_OK;
}

const V3MF_Panel g_mockPanelSvc = {
    static_cast<uint32_t>(sizeof(V3MF_Panel)),
    V3MF_PANEL_VERSION,
    &MockCreate,
    &MockDestroy,
    &MockSetRows,
    &MockShow,
    &MockSetInterval,
    &MockPoll,
};

const void* MockGetServiceFrom(const char* pluginId, const char* serviceName) {
  if (!g_host.servicePresent) return nullptr;
  if (!pluginId || !serviceName) return nullptr;
  if (std::strcmp(pluginId, V3MF_PANEL_PROVIDER) != 0) return nullptr;
  if (std::strcmp(serviceName, V3MF_PANEL_SERVICE) != 0) return nullptr;
  return &g_mockPanelSvc;
}

int MockOnFrame(v3mf_frame_fn fn, void* user) {
  ++g_host.onFrameRegCalls;
  if (g_host.forcedOnFrameRc != V3MF_OK) return g_host.forcedOnFrameRc;
  g_host.registeredFrameFn = fn;
  g_host.registeredFrameUser = user;
  return V3MF_OK;
}

int MockOffFrame(v3mf_frame_fn, void*) {
  ++g_host.offFrameCalls;
  return V3MF_OK;
}

V3MF_API MakeMockApi() {
  V3MF_API api{};
  api.api_version = V3MF_API_VERSION;
  api.struct_size = static_cast<uint32_t>(sizeof(V3MF_API));
  api.get_service_from = &MockGetServiceFrom;
  api.on_frame = &MockOnFrame;
  api.off_frame = &MockOffFrame;
  return api;
}

// 1. Silent zero-overhead degradation when v3mf-overlay is absent or gui capability is denied.
void TestSilentFallbackWhenAbsentOrDenied() {
  // Case A: null API (standalone mode)
  {
    V3mfPanelAdapter adapter;
    CHECK(!adapter.TryAttachOnPluginsLoaded(nullptr));
    CHECK(adapter.State() == PanelAdapterState::Unavailable);
    CHECK(adapter.Handle() == 0);
  }

  // Case B: v3mf-overlay not installed
  {
    g_host.Reset();
    g_host.servicePresent = false;
    V3MF_API api = MakeMockApi();
    V3mfPanelAdapter adapter;
    CHECK(!adapter.TryAttachOnPluginsLoaded(&api));
    CHECK(adapter.State() == PanelAdapterState::Unavailable);
    CHECK(g_host.createCalls == 0 && g_host.onFrameRegCalls == 0);
    adapter.OnMainFrame();
    CHECK(g_host.pollCalls == 0 && g_host.setRowsCalls == 0);
  }

  // Case C: create() returns V3MF_EPERM (gui capability denied)
  {
    g_host.Reset();
    g_host.forcedCreateRc = V3MF_EPERM;
    V3MF_API api = MakeMockApi();
    V3mfPanelAdapter adapter;
    CHECK(!adapter.TryAttachOnPluginsLoaded(&api));
    CHECK(adapter.State() == PanelAdapterState::Unavailable);
    CHECK(g_host.createCalls == 1 && g_host.onFrameRegCalls == 0 && g_host.destroyCalls == 0);
  }

  // Case D: on_frame registration fails -> cleanly destroys handle and degrades
  {
    g_host.Reset();
    g_host.forcedOnFrameRc = V3MF_EQUOTA;
    V3MF_API api = MakeMockApi();
    V3mfPanelAdapter adapter;
    CHECK(!adapter.TryAttachOnPluginsLoaded(&api));
    CHECK(adapter.State() == PanelAdapterState::Unavailable);
    CHECK(g_host.createCalls == 1 && g_host.destroyCalls == 1 && g_host.activeHandle == 0);
  }
}

// 2. PLUGINS_LOADED deferred attach + strict main-thread enforcement (worker calls never touch service).
void TestMainThreadContractAndCrossThreadSnapshot() {
  g_host.Reset();
  V3MF_API api = MakeMockApi();
  V3mfPanelAdapter adapter;

  CHECK(adapter.TryAttachOnPluginsLoaded(&api, /*initialVisible=*/false));
  CHECK(adapter.IsAttached() && !adapter.IsVisible());
  CHECK(g_host.createCalls == 1 && g_host.onFrameRegCalls == 1 && g_host.lastIntervalMs == 1000u);
  // Starts hidden: zero rows pushed until shown.
  CHECK(g_host.setRowsCalls == 0);

  // Worker thread updates snapshot & requests Show: MUST NOT invoke v3mf.panel.v1 off main thread.
  std::thread worker([&]() {
    FreightPanelSummarySnapshot snap{};
    snap.seq = 1u;
    std::snprintf(snap.gameProfile, sizeof(snap.gameProfile), "1.15.3");
    snap.worldEpoch = 4u;
    snap.sessionGen = 9u;
    std::snprintf(snap.gfxBackend, sizeof(snap.gfxBackend), "v3mf.gfx.v1");
    snap.deviceLostCount = 1u;
    snap.deviceRebuiltCount = 1u;
    snap.arrowActiveSlots = 320u;
    snap.arrowRetiredSlots = 12u;
    snap.arrowCacheHits = 4500u;
    snap.nativePanelReady = true;
    std::snprintf(snap.focusLabel, sizeof(snap.focusLabel), "British Market");
    snap.totalGoodsVolume = 1234.5;
    snap.laidTrackLength = 88.2;
    snap.domesticVolume = 700.0;
    snap.internationalVolume = 534.5;
    snap.hasLaMetrics = true;
    snap.rawLa = 0.875;
    snap.dampedLa = 0.850;
    snap.demandTarget = 500.0;
    snap.demandAllocated = 460.0;
    snap.demandUnmet = 40.0;
    snap.economyWriteState = 1;
    snap.economyBeta = 1.0f;
    snap.economySettle = true;
    snap.priceWriteCalls = 42u;
    snap.settleWriteCalls = 21u;
    adapter.UpdateSnapshot(snap);
    adapter.RequestShow();
  });
  worker.join();

  CHECK(g_host.offThreadViolations == 0);
  CHECK(g_host.showCalls == 0 && g_host.setRowsCalls == 0);

  // Main-thread frame tick applies visibility request, drains SHOWN event, pushes valid 20 rows.
  g_host.StepFrame();
  CHECK(g_host.offThreadViolations == 0);
  CHECK(g_host.showCalls == 1 && g_host.lastShowArg == 1);
  CHECK(adapter.IsVisible());
  CHECK(g_host.setRowsCalls == 1 && g_host.lastRows.size() == V3mfPanelAdapter::kPanelRowCount);

  // Verify V2 Pricing row explicitly reports frozen read-only status.
  bool foundV2Frozen = false;
  for (const auto& r : g_host.lastRows) {
    if (r.kind == V3MF_PANEL_TEXT && r.label == "V2 Pricing") {
      CHECK(r.hasValue && r.value.find("Frozen") != std::string::npos);
      foundV2Frozen = true;
    }
  }
  CHECK(foundV2Frozen);
}

// 3. TruncateUtf8Safe on ASCII, 3-byte CJK, 4-byte UTF-8 straddling 127B boundary, and invalid bytes.
void TestTruncateUtf8Safe() {
  char buf[V3MF_PANEL_MAX_TEXT + 1u]{};

  // Pure ASCII > 127 bytes truncates cleanly to exactly 127 bytes.
  const std::string longAscii(180u, 'A');
  const size_t nAscii = TruncateUtf8Safe(longAscii.c_str(), buf, sizeof(buf));
  CHECK(nAscii == V3MF_PANEL_MAX_TEXT && buf[nAscii] == '\0');
  CHECK(MockPanelHost::ValidUtf8Text(buf));

  // 3-byte UTF-8 sequence ("\xE7\x89\xA9" = U+7269) repeated 50 times (150 bytes):
  // 127 / 3 = 42 remainder 1 -> must stop cleanly at 126 bytes, never splitting byte 127.
  std::string longCjk;
  for (int i = 0; i < 50; ++i) longCjk += "\xE7\x89\xA9";
  const size_t nCjk = TruncateUtf8Safe(longCjk.c_str(), buf, sizeof(buf));
  CHECK(nCjk == 126u && buf[nCjk] == '\0');
  CHECK(MockPanelHost::ValidUtf8Text(buf));

  // 125 ASCII bytes + 3-byte UTF-8 (total 128 bytes, straddling 127B boundary) -> stops at 125.
  const std::string mixed3 = std::string(125u, 'x') + "\xE7\x89\xA9";
  const size_t nMixed3 = TruncateUtf8Safe(mixed3.c_str(), buf, sizeof(buf));
  CHECK(nMixed3 == 125u && MockPanelHost::ValidUtf8Text(buf));

  // 4-byte UTF-8 sequence ("\xF0\x9F\x9A\x82" = U+1F682) straddling 127B at offsets 124/125/126.
  for (size_t prefixLen : {124u, 125u, 126u}) {
    const std::string mixed4 = std::string(prefixLen, 'z') + "\xF0\x9F\x9A\x82";
    const size_t n4 = TruncateUtf8Safe(mixed4.c_str(), buf, sizeof(buf));
    CHECK(n4 == prefixLen && buf[n4] == '\0');
    CHECK(MockPanelHost::ValidUtf8Text(buf));
  }
  // 123 ASCII bytes + 4-byte UTF-8 fits exactly in 127 bytes.
  const std::string exact4 = std::string(123u, 'z') + "\xF0\x9F\x9A\x82";
  const size_t nExact4 = TruncateUtf8Safe(exact4.c_str(), buf, sizeof(buf));
  CHECK(nExact4 == 127u && MockPanelHost::ValidUtf8Text(buf));

  // Invalid UTF-8 bytes are sanitized to '?' and pass MB_ERR_INVALID_CHARS.
  const char malformed[] = {'o', 'k', '\xFF', '\x80', '\xC0', '\xAF', '.', '\0'};
  const size_t nBad = TruncateUtf8Safe(malformed, buf, sizeof(buf));
  CHECK(nBad == 7u && std::strcmp(buf, "ok????.") == 0 && MockPanelHost::ValidUtf8Text(buf));

  // Tiny buffer edge cases.
  char tiny[1] = {'X'};
  CHECK(TruncateUtf8Safe("abc", tiny, sizeof(tiny)) == 0u && tiny[0] == '\0');
  CHECK(TruncateUtf8Safe(nullptr, buf, sizeof(buf)) == 0u && buf[0] == '\0');
}

// 4. HIDDEN immediately clears rows & halts updates; SHOWN reloads full row set.
void TestHiddenClearsRowsAndShownReloads() {
  g_host.Reset();
  V3MF_API api = MakeMockApi();
  V3mfPanelAdapter adapter;
  CHECK(adapter.TryAttachOnPluginsLoaded(&api, /*initialVisible=*/true));
  CHECK(adapter.IsVisible() && g_host.setRowsCalls == 1 && !g_host.lastRows.empty());

  // Emit HIDDEN -> immediately clears rows (count=0).
  g_host.PushEvent(V3MF_PANEL_HIDDEN);
  g_host.StepFrame();
  CHECK(!adapter.IsVisible());
  CHECK(g_host.lastRows.empty() && adapter.HiddenClearCount() == 1u);

  // While hidden, REFRESH ticks do not trigger set_rows formatting.
  const int rowsCallsWhileHidden = g_host.setRowsCalls;
  g_host.PushEvent(V3MF_PANEL_REFRESH);
  g_host.StepFrame();
  CHECK(g_host.setRowsCalls == rowsCallsWhileHidden);

  // Emit SHOWN -> immediately reloads all 20 rows.
  g_host.PushEvent(V3MF_PANEL_SHOWN);
  g_host.StepFrame();
  CHECK(adapter.IsVisible());
  CHECK(g_host.setRowsCalls == rowsCallsWhileHidden + 1);
  CHECK(g_host.lastRows.size() == V3mfPanelAdapter::kPanelRowCount);
}

// 5. Three read-only diagnostic controls + group collapse/expand persistence.
void TestDiagnosticControlsAndGroupToggle() {
  g_host.Reset();
  V3MF_API api = MakeMockApi();
  V3mfPanelAdapter adapter;

  int refreshClicks = 0;
  int flushClicks = 0;
  adapter.SetCallbacks({
      [&]() { ++refreshClicks; },
      [&]() { ++flushClicks; },
  });
  CHECK(adapter.TryAttachOnPluginsLoaded(&api, /*initialVisible=*/true));
  const int initialPushes = g_host.setRowsCalls;

  // Toggle auto-refresh CHECKBOX off -> set_refresh_interval(0).
  g_host.PushEvent(V3MF_PANEL_CHANGED, panel_ids::kCheckAutoRefresh, 0u);
  g_host.StepFrame();
  CHECK(!adapter.AutoRefreshEnabled() && g_host.lastIntervalMs == 0u);
  CHECK(g_host.setRowsCalls == initialPushes + 1);

  // Toggle auto-refresh CHECKBOX back on -> set_refresh_interval(1000).
  g_host.PushEvent(V3MF_PANEL_CHANGED, panel_ids::kCheckAutoRefresh, 1u);
  g_host.StepFrame();
  CHECK(adapter.AutoRefreshEnabled() && g_host.lastIntervalMs == 1000u);

  // Click "Refresh snapshot now" and "Flush diagnostics log".
  g_host.PushEvent(V3MF_PANEL_CLICKED, panel_ids::kButtonRefreshNow, 0u);
  g_host.PushEvent(V3MF_PANEL_CLICKED, panel_ids::kButtonFlushLog, 0u);
  g_host.StepFrame();
  CHECK(refreshClicks == 1 && flushClicks == 1);

  // Expand G4 Diagnostics Controls group and verify checked=1 is republished.
  g_host.PushEvent(V3MF_PANEL_CHANGED, panel_ids::kGroupControls, 1u);
  g_host.StepFrame();
  bool g4Expanded = false;
  for (const auto& r : g_host.lastRows) {
    if (r.kind == V3MF_PANEL_GROUP && r.id == panel_ids::kGroupControls) {
      g4Expanded = (r.checked == 1u);
    }
  }
  CHECK(g4Expanded);
}

// 6. SERVICE_REMOVED / SESSION_RESET / OnProcessExit: zero dangling handles, zero destroy()/off_frame().
void TestServiceRemovedSessionResetAndProcessExit() {
  // Case A: SESSION_RESET refreshes visible panel with waiting message & new sessionGen.
  {
    g_host.Reset();
    V3MF_API api = MakeMockApi();
    V3mfPanelAdapter adapter;
    CHECK(adapter.TryAttachOnPluginsLoaded(&api, /*initialVisible=*/true));

    adapter.OnSessionReset(77u);
    g_host.StepFrame();
    bool foundWaiting = false;
    for (const auto& r : g_host.lastRows) {
      if (r.kind == V3MF_PANEL_TEXT && r.label == "Focus" &&
          r.value.find("S77") != std::string::npos) {
        foundWaiting = true;
      }
    }
    CHECK(foundWaiting);

    // Unrelated service removal ignored.
    CHECK(!adapter.OnServiceRemoved("v3mf.config.v1"));
    CHECK(adapter.IsAttached());

    // Case-insensitive SERVICE_REMOVED("V3MF.PANEL.V1") clears handle without calling destroy()/off_frame().
    const int callsBefore = g_host.pollCalls + g_host.setRowsCalls + g_host.showCalls;
    CHECK(adapter.OnServiceRemoved("V3MF.PANEL.V1"));
    CHECK(adapter.State() == PanelAdapterState::Detached && adapter.Handle() == 0);
    CHECK(g_host.destroyCalls == 0 && g_host.offFrameCalls == 0);

    // Subsequent OnMainFrame() performs zero calls on the removed service table.
    g_host.StepFrame();
    const int callsAfter = g_host.pollCalls + g_host.setRowsCalls + g_host.showCalls;
    CHECK(callsAfter == callsBefore);
    CHECK(g_host.destroyCalls == 0 && g_host.offFrameCalls == 0);
  }

  // Case B: OnProcessExit clears handle without calling destroy() or off_frame().
  {
    g_host.Reset();
    V3MF_API api = MakeMockApi();
    V3mfPanelAdapter adapter;
    CHECK(adapter.TryAttachOnPluginsLoaded(&api, /*initialVisible=*/true));

    const int callsBefore = g_host.pollCalls + g_host.setRowsCalls + g_host.showCalls;
    adapter.OnProcessExit();
    CHECK(adapter.State() == PanelAdapterState::Detached && adapter.Handle() == 0);
    CHECK(g_host.destroyCalls == 0 && g_host.offFrameCalls == 0);

    // Even if host invokes frame callback late, it immediately no-ops.
    g_host.StepFrame();
    CHECK((g_host.pollCalls + g_host.setRowsCalls + g_host.showCalls) == callsBefore);
    CHECK(g_host.destroyCalls == 0 && g_host.offFrameCalls == 0);
  }

  // Case C: V3MF_PANEL_UNAVAILABLE event transitions cleanly without destroy()/off_frame().
  {
    g_host.Reset();
    V3MF_API api = MakeMockApi();
    V3mfPanelAdapter adapter;
    CHECK(adapter.TryAttachOnPluginsLoaded(&api, /*initialVisible=*/true));
    g_host.PushEvent(V3MF_PANEL_UNAVAILABLE);
    g_host.StepFrame();
    CHECK(adapter.State() == PanelAdapterState::Unavailable && !adapter.IsVisible() &&
          adapter.Handle() == 0);
    CHECK(g_host.destroyCalls == 0 && g_host.offFrameCalls == 0);
  }
}

} // namespace

int main() {
  TestSilentFallbackWhenAbsentOrDenied();
  TestMainThreadContractAndCrossThreadSnapshot();
  TestTruncateUtf8Safe();
  TestHiddenClearsRowsAndShownReloads();
  TestDiagnosticControlsAndGroupToggle();
  TestServiceRemovedSessionResetAndProcessExit();
  std::puts("PASS: v3mf_panel_adapter (fallback, main-thread contract, UTF-8 127B truncation, visibility, controls, service removal/reset/exit)");
  return 0;
}

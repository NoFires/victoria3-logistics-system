#pragma once
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <atomic>
#include <mutex>
#include <cstdint>
#include "mutex.h"
#include <string>
#include <vector>
#include <memory>
#include <set>
#include <array>

#include "game.h"
#include "arrow_lease.h"
#include "arrow_scope.h"
#include "gfx_host_adapter.h"
#include "map_overlay_adapter.h"
#include "publish_key.h"
#include "route_data.h"
#include "preview_worker.h"
#include "ribbon_cache.h"
#include "logistics_panel.h"
#include "logistics_session.h"
#include "native_market_owner.h"
#include "native_state_owner.h"
#include "state_region.h"
#include "native_snapshot.h"
#include "native_economy_write.h"
#include "shadow_state_store.h"
#include "v3mf_config_bridge.h"
#include "v3mf_panel_adapter.h"
#include "v3mf_plugin.h"
#include <condition_variable>
#include <deque>
#include <thread>

struct V3MF_API;
struct V3MF_HookCall;

namespace v3 {
class ShadowStateStore;

bool FreightInitEarly(HMODULE self, const std::wstring& rootDir, bool installVeh,
                      std::string* error, const char* precomputedExeSha256 = nullptr,
                      bool deferRouteData = false);
bool FreightInitOverlay(std::string* error);
void FreightRollbackEarly();
void FreightRollbackMainPhase();

struct Settings : EconomySettings {
  std::string arrowType = "ironroadBuildingOutput";
  float heightScale = 0.0f;
  float heightOffset = 0.0f;
  float coordScale = 1.0f;
  bool showWorldCheck = false;
  bool nativeEnabled = true;
  int routeMode = 2;  // 0 = chord, 1 = province approximation, 2 = authored splines
  bool autoTest = true;
  float previewConsumption = 100;
  // Debug-only synthetic freight snapshot; never presented as live data.
  bool testSnapshot = false;
  // Debug-only read-only probe of the engine GUI variable map (D17).
  bool probeVariables = false;
  // Debug-only write experiment (single SSO key/value); never for live data.
  bool probeWrite = false;
  // Publish native-panel text labels into GUI variables for the formal tab.
  // Verified in R18: long keys + values >=16 chars use the heap path and are
  // written from the UI thread via WndProcThunk. Values remain labels/-- until a
  // real (non-synthetic) document exists.
  bool nativeVariables = true;
  // Debug-only: write ironroad_hide_flows once from the UI thread so the native
  // tab's Show/Hide enabled states can be verified without a mouse click.
  bool testHideVariable = false;
  // Debug-only: observe the GetStateProduction script callback (no value use).
  bool probeEconomy = false;
  // Debug-only bounded observations before/after the native partial tick.
  // Does not enable a new economy snapshot access window.
  bool probeAccess = false;
  // Debug-only: force the world-change invalidation once (safe lifecycle drill
  // without driving the pause/load menu).
  bool testWorldChange = false;
  // Debug-only: log the production/consumption container headers of a few known
  // states so a shared market pointer (if any) can be identified.
  bool probeMarket = false;
  // Optional market id override (ini only). 0 = pick the market with the most
  // states (heuristic); set to the player's market id to pin it.
  int marketOverride = 0;
  // Debug-only: log script function registrations whose names mention market.
  bool probeRegister = false;
  // Debug-only: enumerate the script function registry (0x1459FD648) once and
  // log entries whose names mention market.
  bool probeRegistry = false;
  // Debug-only observation of the verified MarketPanel::GetMarket getter.
  // Default off until panel identity/thread/lifetime are verified in game.
  bool probePanelMarket = false;
  // Advanced INI-only V3MF graphics host policy: auto | on | off (default auto).
  // In plugin mode, auto/on prefers v3mf.gfx.v1 so Present hooks do not collide with
  // v3mf-overlay; off forces local DXGI hooks (Path B) as an emergency fallback.
  std::string v3mfGfxHost = "auto";
  // Advanced INI-only toggle for optional PR #40 v3mf.panel.v1 initial visibility (default off).
  bool v3mfPanel = false;
};

class Overlay {
 public:
  static Overlay& Instance();

  bool Install(std::string* error);          // installs native entry-point hooks
  void RollbackMainPhase() noexcept;         // tears down Phase-2 hooks/adapters on failure (no join)
  void OnHostSessionReset(uint64_t sessionGen, uint32_t reason) noexcept;
  void OnHostServiceRemoved(const char* serviceName) noexcept;
  void OnProcessExit(int32_t exitCode) noexcept;
  void RequestRoute(int from, int to);        // small copied request -> worker
  void ClearRoute();
  void SetArrowType(const char* name);
  void PublishLogisticsDocument(std::shared_ptr<const LogisticsDocument> document);
  // Debug/economy probe: feed a real engine-read snapshot into the logistics
  // session (synthetic=false). The formal UI labels it "model allocation".
  void PublishRealEconomy(std::shared_ptr<const EconomySnapshot> snapshot,
      std::shared_ptr<const std::atomic<uint64_t>> laneEpoch = {}, uint64_t laneGeneration = 0,
      std::shared_ptr<const NativeTradeFacts> facts = {});
  std::optional<LogisticsSelection> TakeLogisticsRequest();

 private:
  Overlay() = default;
  ~Overlay();

  bool InstallLocalDxgiHooks(std::string* error);
  void EnsureDiagnosticArrowHooks();
  void InstallConfigBridge(const V3MF_API* api);
  void ApplyLiveConfigBridgeValues(const ConfigBridgeValues& updated, bool syncIniToDisk = true);
  void QueueLiveConfigBridgeValues(const ConfigBridgeValues& updated);
  void DrainPendingConfigBridgeValues();
  void DrainPendingConfigReload();
  void ScheduleConfigPushToHost();
  void OnHostPluginsLoaded(const V3MF_API* api) noexcept;
  void OnHostConfigReload() noexcept;
  std::string FormatDiagCommand(const char* args) noexcept;
  void PushPanelSummarySnapshot(const std::shared_ptr<const LogisticsDocument>& document) noexcept;
  void RefreshPanelSummarySnapshotFromCurrentState() noexcept;
  void WriteDiagnosticsSummaryToLog() noexcept;
  static void OnPluginsLoadedConfigEvent(const char* eventName, void* data, void* user);
  static void OnConfigChangedEvent(const char* eventName, void* data, void* user);
  static void PushConfigOnMainThunk(void* user);
  static void HostSessionResetDispatch(uint64_t sessionGen, uint32_t reason);
  static void HostServiceRemovedDispatch(const char* serviceName);
  static void HostProcessExitDispatch(int32_t exitCode);
  static void HostPluginsLoadedDispatch(const V3MF_API* api);
  static void HostConfigReloadDispatch();
  static std::string HostDiagCommandDispatch(const char* args);

  v3::gfx::GfxFrameContext BuildFrameContextFromSwapChain(IDXGISwapChain* swap, UINT flags,
                                                          HRESULT hr = S_OK) const noexcept;
  bool InitImGuiForFrame(const v3::gfx::GfxFrameContext& frame);
  void RenderOverlayFrame(const v3::gfx::GfxFrameContext& frame);
  void RunMaintenanceOverlayFrame(const v3::gfx::GfxFrameContext& frame);
  void RunPendingCapture();
  void OnPresentPostFrame(const v3::gfx::GfxFrameContext& frame);
  void OnHiddenOverlayTransition();
  bool ForwardHostWndProc(const v3::gfx::GfxWndProcEvent& ev);
  void DrawUi();
  void DrawPreviewControls();
  void DrawDiagnostics();
  void QueueLogisticsSelection(bool active);
  void OnRenderPass(void* passContext);
  void ApplyPendingRoute();
  void ApplyPendingFreight();
  void ProbeVariablesIfEnabled(bool force = false);
  void PublishLogisticsVariables(const std::shared_ptr<const LogisticsDocument>& document);
  void QueueLogisticsVariables(const std::shared_ptr<const LogisticsDocument>& document);
  void OnUiThreadPublish();
  void LoadSettings();
  void SaveSettings();
  void DrawStatus();
  bool PickState(const char* label, int* value, const char* filterId);
  void EnsureBackbufferRtv(IDXGISwapChain* swap);
  void ReleaseBackbuffer();
  void ShutdownImGuiState();
  void HandleDeviceLost(IDXGISwapChain* swap, HRESULT reasonHr = DXGI_ERROR_DEVICE_REMOVED);
  void LogVideoMemory(const char* tag, IDXGISwapChain* swap);
  void DebugReadbackOnce();
  bool IsMainSwapchain(IDXGISwapChain* swap) const;
  void RecordFrameTiming(IDXGISwapChain* swap, UINT flags, bool mapPass = false);
  void HandleDestroyNativeWorld(void* nativeWorld) noexcept;

  static HRESULT WINAPI PresentThunk(IDXGISwapChain* self, UINT sync, UINT flags);
  static HRESULT WINAPI Present1Thunk(IDXGISwapChain1* self, UINT sync, UINT flags,
                                      const DXGI_PRESENT_PARAMETERS* params);
  static HRESULT WINAPI ResizeBuffersThunk(IDXGISwapChain* self, UINT bufferCount, UINT width,
                                             UINT height, DXGI_FORMAT format, UINT flags);
  static void __fastcall PassThunk(void* ctx);
  static void __fastcall SetPathThunk(void* arrow, void* path);
  static void __fastcall AppendThunk(void* arrow, void* ctx);
  static void __fastcall AccessScopeEndThunk(void* scope);
  static void __fastcall DestroyNativeWorldThunk(void* world);
#ifdef FREIGHT_V3MF_PLUGIN
  static void DestroyNativeWorldSafePre(V3MF_HookCall* call);
  static void ResizeBuffersSafePre(V3MF_HookCall* call);
  static void ResizeBuffersSafePost(V3MF_HookCall* call);
  static void PresentSafePre(V3MF_HookCall* call);
  static void PresentSafePost(V3MF_HookCall* call);
  static void Present1SafePre(V3MF_HookCall* call);
  static void Present1SafePost(V3MF_HookCall* call);
#endif
  static void __fastcall StateUpdateAccessAndImpactThunk(void* stateMarketData);
  static void __fastcall StateRebuildOrdersThunk(void* stateMarketData, uint8_t flag);
  void EnsureEconomyWriteHooks();
  void RefreshEconomyWritePlan(const std::shared_ptr<const EconomySnapshot>& snapshot,
                               const EconomySettings& settings, uint64_t generation,
                               uint32_t gameHour,
                               uint64_t* outFactsUs = nullptr,
                               uint64_t* outWritePlanUs = nullptr,
                               uint64_t* outSidecarUs = nullptr,
                               std::shared_ptr<const NativeTradeFacts>* outFacts = nullptr);
  void ResetCaptureSidecarState();
  void ResetShadowWeeks();
  void EnqueueShadowWeek(const std::shared_ptr<const EconomySnapshot>& snapshot, uint32_t hour,
                         uint64_t generation, std::map<uint32_t, double> la) noexcept;
  void StopSidecarWriter();
  void SidecarWriterLoop();
  static LRESULT CALLBACK WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

  // D3D & Graphics Host Adapter
  v3::gfx::GfxPoolSyncFlags m_gfxPoolSync{};
  std::unique_ptr<v3::gfx::ResilientGfxHostAdapter> m_gfxAdapter;
  std::atomic<bool> m_useSharedGfxHost{false};
  std::atomic<bool> m_localDxgiHooksInstalled{false};
  std::atomic<bool> m_installCompleted{false};
  std::mutex m_localDxgiInstallMutex;
  void* m_dxgiPresentTarget = nullptr;
  void* m_dxgiPresent1Target = nullptr;
  void* m_dxgiResizeTarget = nullptr;

  ID3D11Device* m_device = nullptr;
  ID3D11DeviceContext* m_context = nullptr;
  IDXGISwapChain* m_swap = nullptr;
  ID3D11RenderTargetView* m_rtv = nullptr;
  ID3D11Texture2D* m_backbuffer = nullptr;
  UINT m_rtvWidth = 0, m_rtvHeight = 0;
  HWND m_hwnd = nullptr;
  WNDPROC m_origWndProc = nullptr;
  bool m_imguiReady = false;
  std::atomic<bool> m_visible{false};
  bool m_presentHooked = false;
  bool m_emptyUi = false;
  bool m_noRender = false;
  bool m_clearTest = false;
  bool m_frameTiming = false; // diagnostic IRONROAD_FRAME_TIMING=1, default off
  uint64_t m_frameTimingFrequency = 0;
  uint32_t m_debugFrames = 0;
  D3D11_VIEWPORT m_viewport{0.f, 0.f, 0.f, 0.f, 0.f, 1.f};
  bool m_imguiDisabled = false;
  uint64_t m_lastVramLogAt = 0;
  bool m_passWarned = false;
  bool m_captureFrameRequested = false;
  uint64_t m_autoCaptureAt = 0;
  bool m_readbackWanted = false;
  bool m_readbackDone = false;

  // Hooks & Economy Write State
  std::atomic<bool> m_retireHookInstalled{false};
  std::atomic<bool> m_accessScopeHookInstalled{false};
  std::atomic<void*> m_origStateUpdateAccessAndImpact{nullptr};
  std::atomic<void*> m_origStateRebuildOrders{nullptr};
  std::atomic<bool> m_economyHooksInstalled{false};
  EconomyWriteRegistry m_economyWrites;
  NativeEconomyClock m_economyClock;
  std::atomic<uint64_t> m_priceWriteCalls{0}, m_settleWriteCalls{0};
  std::atomic<bool> m_nativeCaptureHooked{false};
  bool m_inAppend = false;
  bool m_piggyback = false;
  uint32_t m_appendLog = 0;
  bool m_inPass = false;
  bool m_inSetPath = false;
  bool m_submittingOwn = false;

  // Map Overlay Adapter & Hot-path Hooks
  bool m_nativeHooks = false;
  std::atomic<bool> m_diagArrowHooksInstalled{false};
  v3::map_overlay::ArrowHotPathHookSet m_arrowHotPathHooks;
  std::unique_ptr<v3::map_overlay::ResilientMapOverlayAdapter> m_mapOverlayAdapter;
  void* m_type = nullptr;
  bool m_deviceLostLogged = false;
  std::string m_renderStyle;
  uint64_t m_cacheHits = 0;
  bool m_routeActive = false;
  // Identity of the freight frame currently requested into the overlay adapter.
  std::atomic<uint64_t> m_freightKey{0};
  std::atomic<bool> m_wantsRoute{false};
  uint64_t m_builtGeneration = 0;
  std::atomic<uint64_t> m_generation{0};
  uint64_t m_lastTypeAttempt = 0;
  std::string m_typeFailedFor;
  int m_from = -1, m_to = -1;

  uint64_t m_seenGeneration = 0;
  std::unique_ptr<PreviewWorker> m_preview;

  // Submission bookkeeping
  uint64_t m_lastSubmitFrame = 0;
  void* m_lastSubmitCtx = nullptr;
  uint64_t m_passCalls = 0;
  uint64_t m_matchingPassCalls = 0;
  uint64_t m_lastPassSummary = 0;
  uint64_t m_submitted = 0;
  uint64_t m_uploadedRoutes = 0;
  double m_lastBuildMs = 0.0;

  // Config Bridge (v3mf.config.v1)
  V3mfConfigBridge m_configBridge;
  ConfigBridgeValues m_configBridgeValues{};
  bool m_configEventsSubscribed = false;
  std::mutex m_configPushMutex;
  ConfigBridgeValues m_pendingConfigPush{};
  std::atomic<bool> m_configPushPending{false};
  std::mutex m_pendingConfigBridgeMutex;
  ConfigBridgeValues m_pendingConfigBridge{};
  std::atomic<bool> m_pendingConfigBridgeDirty{false};
  std::atomic<bool> m_configReloadPending{false};

  // Optional PR #40 v3mf.panel.v1 read-only diagnostic panel & memory diagnostics cache.
  V3mfPanelAdapter m_panelAdapter;
  std::atomic<uint64_t> m_panelSnapshotSeq{0};
  uint64_t m_lastPanelPushAt = 0;
  uint64_t m_lastRamDiagAt = 0;
  bool m_hasCachedRamDiag = false;
  v3::v3mf_bridge::HostProcessMemoryStats m_cachedRamDiag{};
  std::atomic<uint8_t> m_diagGfxHostMode{0}; // 0=auto, 1=on, 2=off

  // GUI variable probe state (read-only, debug only).
  uint64_t m_lastVarProbe = 0;
  size_t m_varProbeCount = size_t(-1);
  std::set<uint32_t> m_varProbeSeen;
  std::string m_varProbeSummary = "not probed";
  size_t m_globalProbeCount = size_t(-1);
  std::set<uint32_t> m_globalProbeSeen;
  std::string m_globalProbeSummary = "not probed";
  size_t m_varProbeLogged = 0, m_globalProbeLogged = 0;
  bool m_writeTestDone = false;
  uint64_t m_passStableSince = 0;
  bool m_postLoadWriteDone = false;
  Mutex m_publishMutex;
  std::array<std::string, 9> m_pendingPublish;
  bool m_publishPending = false;
  std::array<std::string, 9> m_lastPublished;
  std::vector<std::pair<std::string,std::string>> m_pendingGoods,m_lastGoods;
  std::shared_ptr<const FreightFrame> m_pendingPublishFrame;
  std::shared_ptr<const LogisticsDocument> m_pendingStateDocument;
  std::shared_ptr<const LogisticsDocument> m_pendingSortDocument;
  std::string m_pendingStateId,m_lastStateId;
  uint64_t m_pendingPublishApplied=0;
  std::vector<std::string> m_writtenGoodsKeys; // UI thread only; clear removed rows

  // Capture for calibration
  bool m_autoTestDone = false;
  int FindState(const char* key) const;
  uint32_t m_captureRemaining = 40;
  uint32_t m_presentLog = 0;

  Settings m_settings;
  std::shared_ptr<const RouteGeography> m_geography = std::make_shared<RouteGeography>();
  int m_originState = 0;
  int m_destState = 1;
  int m_viewMode = 3;
  LogisticsPanel m_logisticsPanel;
  std::unique_ptr<LogisticsSession> m_logisticsSession;
  Mutex m_logisticsMutex;
  bool m_hideTestWritten = false;
  // True while the native panel's ironroad_hide_flows variable exists; the
  // render thread hides the debug freight ribbons without touching data.
  std::atomic<bool> m_hideFlows{false};
  bool m_economyCollected = false;
  std::atomic<bool> m_goodsMetadataUnavailable{true};
  NativeMarketOwner m_nativeMarketOwner;
  NativeStateOwner m_nativeStateOwner;
  NativeStateRoster m_nativeStateRoster; // numeric snapshot only; UI thread
  std::atomic<bool> m_nativePanelUnavailable{true};
  std::atomic<bool> m_nativeFiltersPending{false};
  std::string m_nativePanelError; // UI thread only; errors logged on change
  std::unordered_set<uint32_t> m_realMarketIds; // UI thread only, latest accepted collection
  std::unordered_map<std::string,uint32_t> m_realGoodsByKey; // copied metadata, UI thread only
  std::vector<std::string> m_hoverVariableKeys; // exact keys from that same current catalog
  std::string m_hoverContext; // last attempted native hover context, UI thread only
  bool m_hoverContextReady=false;
  void PollNativeMarketPanel();
  int m_economyAttempts = 0;
  void* m_economyAnchor = nullptr;
  uint32_t m_economyAnchorId = 0;
  int m_lifecycleTicks = 0;
  void CheckWorldLifecycle(bool force = false);
  void InvalidateEconomy(const char* why);
  std::mutex m_marketSummaryMutex;
  std::string m_marketSummary;
  std::atomic<uint64_t> m_economyWorld{1};
  std::atomic<uint64_t> m_lastHandledHostSessionGen{0};
  std::atomic<uint64_t> m_lastDestroyRetiredWorldEpoch{0};
  uint64_t m_uiEconomyWorld=1; // UI thread only, last applied native epoch
  void ApplyEconomyWorld(uint64_t world,const char* why);
  std::atomic<uint64_t> m_economyRevision{0};
  std::atomic<uint64_t> m_nativePoolWorld{1};
  std::atomic<bool> m_lastObservedWorldRetired{false};
  bool NativeWorldRetired() const {
    if (m_mapOverlayAdapter) return m_mapOverlayAdapter->IsWorldRetired();
    return m_nativePoolWorld.load() != m_economyWorld.load();
  }
  std::atomic<bool> m_nativeRecoveryStatusDirty{false};
  void PollHideFlows();
  NativeSnapshotMailbox m_snapshotMailbox;
  std::atomic<uint64_t> m_lastNativeAttemptAt{0},m_lastNativeRequestRevision{0},
      m_lastNativeAttemptWorld{0};
  std::atomic<bool> m_lastNativeCommandPaused{false},m_lastNativeAttemptPublished{false};
  Mutex m_precomputedMutex;
  std::string m_lastNativeCaptureError;
  std::unique_ptr<ShadowStateStore> m_shadowStore;
  uint64_t m_sidecarWorld = 0, m_sidecarFirstWorld = 0;
  std::atomic<uint64_t> m_sidecarEpoch{1};
  uint32_t m_sidecarLastHour = 0;
  struct ShadowWeekJob {
    std::shared_ptr<const EconomySnapshot> snapshot;
    uint32_t hour;
    uint64_t epoch;
    bool firstWorld;
    std::map<uint32_t, double> la;
  };
  std::mutex m_sidecarQueueMutex;
  std::condition_variable m_sidecarQueueCv;
  std::deque<ShadowWeekJob> m_sidecarQueue;
  std::thread m_sidecarThread;
  bool m_sidecarStopping = false;
  void RequestNativeSnapshot(bool refresh = false);
  void CopyAtNativeScopeEnd(uint64_t caller);
  void CollectRealEconomy();
  std::shared_ptr<const LogisticsDocument> m_logisticsDocument;
  PublishedKey m_publishedKey;
  std::optional<LogisticsSelection> m_logisticsRequest;
  bool m_logisticsWasActive=false;
  char m_filter[64] = {0};
  char m_filterDest[64] = {0};
  bool m_stateDataLoaded = false;
  std::string m_stateError;
  char m_lastResult[160] = "idle";
  std::wstring m_dataDir;
  std::wstring m_settingsPath;
};

}  // namespace v3

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>

namespace v3::gfx {

#ifndef FREIGHT_HAS_V3MF_GFX_V1
#define FREIGHT_HAS_V3MF_GFX_V1 1
#endif

inline constexpr uint32_t kVkInsert = 0x2Du;
inline constexpr uint32_t kDxgiPresentTest = 0x00000001u;
inline constexpr int32_t kDxgiErrorDeviceRemoved = static_cast<int32_t>(0x887A0005u);
inline constexpr int32_t kDxgiErrorDeviceReset = static_cast<int32_t>(0x887A0007u);
inline constexpr uint32_t kLoadLibrarySearchSystem32 = 0x00000800u;

inline constexpr uint32_t kWmKeyDown = 0x0100u;
inline constexpr uint32_t kWmKeyUp = 0x0101u;
inline constexpr uint32_t kWmChar = 0x0102u;
inline constexpr uint32_t kWmSysKeyDown = 0x0104u;
inline constexpr uint32_t kWmSysKeyUp = 0x0105u;
inline constexpr uint32_t kWmNcMouseFirst = 0x00A0u;
inline constexpr uint32_t kWmNcMouseLast = 0x00ADu;
inline constexpr uint32_t kWmMouseFirst = 0x0200u;
inline constexpr uint32_t kWmMouseLast = 0x020Eu;

inline constexpr const char* kV3mfGfxServiceName = "v3mf.gfx.v1";

constexpr bool IsDeviceLostResult(int32_t hr) noexcept {
  return hr == kDxgiErrorDeviceRemoved || hr == kDxgiErrorDeviceReset;
}

constexpr bool IsMouseMessageCode(uint32_t msg) noexcept {
  return (msg >= kWmMouseFirst && msg <= kWmMouseLast) ||
         (msg >= kWmNcMouseFirst && msg <= kWmNcMouseLast);
}

constexpr bool IsKeyboardMessageCode(uint32_t msg) noexcept {
  return msg == kWmKeyDown || msg == kWmKeyUp || msg == kWmChar ||
         msg == kWmSysKeyDown || msg == kWmSysKeyUp;
}

enum class GfxBackendKind : uint8_t {
  LocalDxgi = 0,
  V3mfSharedHost = 1,
};

enum class GfxDeviceState : uint8_t {
  Uninitialized = 0,
  Ready = 1,
  Resizing = 2,
  DeviceLost = 3,
  ShutDown = 4,
};

struct GfxFrameContext {
  void* swapChain = nullptr;
  void* device = nullptr;
  void* deviceContext = nullptr;
  void* hwnd = nullptr;
  uint32_t presentFlags = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  int32_t presentResult = 0;

  bool IsPresentTest() const noexcept {
    return (presentFlags & kDxgiPresentTest) != 0u;
  }
};

struct GfxResizeContext {
  void* swapChain = nullptr;
  uint32_t bufferCount = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t format = 0;
  uint32_t flags = 0;
  int32_t resizeResult = 0;
};

struct GfxWndProcEvent {
  void* hwnd = nullptr;
  uint32_t msg = 0;
  uintptr_t wparam = 0;
  intptr_t lparam = 0;
};

struct GfxWndProcResult {
  bool handled = false;
  bool hotkeyToggled = false;
  intptr_t lresult = 0;
};

// Cross-thread synchronization flags shared between DXGI Present/Resize thread,
// map render thread (CArrow pool), and Win32 UI thread.
struct GfxPoolSyncFlags {
  std::atomic<bool> deviceReadyForPool{false};
  std::atomic<bool> nativePoolResetPending{false};
  std::atomic<bool> nativePoolDeviceChanged{false};
  std::atomic<bool> needUiResync{false};
  std::atomic<void*> activeDevice{nullptr};

  void MarkDeviceReady(void* device) noexcept {
    activeDevice.store(device, std::memory_order_release);
    deviceReadyForPool.store(device != nullptr, std::memory_order_release);
  }

  void MarkDeviceLost() noexcept {
    deviceReadyForPool.store(false, std::memory_order_release);
    activeDevice.store(nullptr, std::memory_order_release);
    nativePoolResetPending.store(true, std::memory_order_release);
    nativePoolDeviceChanged.store(true, std::memory_order_release);
    needUiResync.store(true, std::memory_order_release);
  }
};

// Dynamic library loader using LOAD_LIBRARY_SEARCH_SYSTEM32 exclusively so the
// plugin binary retains zero static graphics DLL imports (d3d11/d3dcompiler/dwmapi).
struct DynamicLibraryLoaderOps {
  std::function<void*(const wchar_t* dllName, uint32_t flags)> loadLibrary;
  std::function<void*(void* moduleHandle, const char* symbolName)> getProcAddress;
};

DynamicLibraryLoaderOps MakeSystem32LibraryLoaderOps();

struct DynamicGfxLibraryStatus {
  bool d3d11Loaded = false;
  bool d3dCompilerLoaded = false;
  bool dwmapiLoaded = false;
  uint32_t d3d11Flags = 0;
  uint32_t d3dCompilerFlags = 0;
  uint32_t dwmapiFlags = 0;
  void* d3d11Module = nullptr;
  void* d3dCompilerModule = nullptr;
  void* dwmapiModule = nullptr;
  void* fnD3D11CreateDeviceAndSwapChain = nullptr;
  void* fnD3DCompile = nullptr;
  void* fnDwmIsCompositionEnabled = nullptr;
};

class DynamicGfxLoader {
 public:
  explicit DynamicGfxLoader(DynamicLibraryLoaderOps ops = {});

  bool LoadAll(std::string* error = nullptr);
  const DynamicGfxLibraryStatus& Status() const noexcept { return m_status; }
  bool IsD3D11Ready() const noexcept {
    return m_status.d3d11Loaded && m_status.fnD3D11CreateDeviceAndSwapChain != nullptr;
  }
  bool IsD3DCompilerReady() const noexcept {
    return m_status.d3dCompilerLoaded && m_status.fnD3DCompile != nullptr;
  }
  bool IsDwmapiReady() const noexcept {
    return m_status.dwmapiLoaded && m_status.fnDwmIsCompositionEnabled != nullptr;
  }

 private:
  DynamicLibraryLoaderOps m_ops;
  DynamicGfxLibraryStatus m_status;
};

struct GfxHostCallbacks {
  std::function<bool(const GfxFrameContext&)> onInitDevice;
  std::function<void()> onReleaseRtv;
  std::function<void()> onShutdownImGui;
  std::function<void(const GfxFrameContext&)> onNewFrameAndRender;
  std::function<void(const GfxFrameContext&)> onHiddenMaintenance;
  std::function<void()> onHiddenTransition;
  std::function<void(const GfxFrameContext&)> onPresentPost;
  std::function<bool(const GfxWndProcEvent&)> onForwardImGuiInput;
  std::function<bool(const GfxFrameContext&)> isMainSwapChain;
  std::function<void(void* swapChain, int32_t reasonHr)> onDeviceLost;
  std::function<bool()> queryWantCaptureMouse;
  std::function<bool()> queryWantCaptureKeyboard;
  std::function<void(bool visible)> onVisibilityChanged;
  std::function<bool(void* device)> isDeviceRemoved;
  std::function<void(const char* reason)> onBackendFallback;
};

struct GfxHostStats {
  uint64_t presentPreCalls = 0;
  uint64_t presentPostCalls = 0;
  uint64_t presentTestSkipped = 0;
  uint64_t renderedFrames = 0;
  uint64_t hiddenFramesSkipped = 0;
  uint64_t rtvReleases = 0;
  uint64_t resizeBeforeCalls = 0;
  uint64_t resizeAfterCalls = 0;
  uint64_t deviceLostCount = 0;
  uint64_t deviceResetCount = 0;
  uint64_t hostDeviceResetReadyCount = 0;
  uint64_t deadDeviceRejectedCount = 0;
  uint64_t hotkeyToggleCount = 0;
  uint64_t mouseCapturedCount = 0;
  uint64_t keyboardCapturedCount = 0;
  uint64_t serviceRevokedCount = 0;
  uint64_t fallbackCount = 0;
};

class IGfxHostAdapter {
 public:
  virtual ~IGfxHostAdapter() = default;

  virtual GfxBackendKind BackendKind() const noexcept = 0;
  virtual const char* BackendName() const noexcept = 0;
  virtual bool IsActive() const noexcept = 0;
  virtual GfxDeviceState DeviceState() const noexcept = 0;
  virtual bool IsVisible() const noexcept = 0;
  virtual void SetVisible(bool visible) noexcept = 0;
  virtual bool WantCaptureMouse() const noexcept = 0;
  virtual bool WantCaptureKeyboard() const noexcept = 0;

  // Callers must ensure poolSync and any callback-captured state outlive this
  // adapter, or call Deactivate() before destroying them.
  virtual bool Activate(GfxHostCallbacks callbacks, GfxPoolSyncFlags* poolSync,
                        std::string* error = nullptr) = 0;
  virtual void Deactivate() noexcept = 0;

  virtual void OnPresentPre(const GfxFrameContext& frame) noexcept = 0;
  virtual void OnPresentPost(const GfxFrameContext& frame) noexcept = 0;
  virtual void OnResizeBefore(const GfxResizeContext& resize) noexcept = 0;
  virtual void OnResizeAfter(const GfxResizeContext& resize) noexcept = 0;
  virtual void OnDeviceLost(void* swapChain, int32_t reasonHr) noexcept = 0;
  virtual bool OnDeviceReset(const GfxFrameContext& newFrame) noexcept = 0;
  virtual GfxWndProcResult OnWndProc(const GfxWndProcEvent& ev) noexcept = 0;
  virtual bool OnHotkey(uint32_t vkCode) noexcept = 0;
  virtual void OnServiceRemoved(const char* serviceName) noexcept = 0;
  virtual GfxHostStats Stats() const noexcept = 0;
};

struct LocalDxgiGfxConfig {
  uint32_t toggleHotkey = kVkInsert;
  bool initialVisible = false;
  bool noRender = false;
  bool loadSystemLibrariesOnActivate = true;
  bool requireD3DCompiler = true;
  bool handleHotkeyInWndProc = true;
  DynamicLibraryLoaderOps libraryLoaderOps{};
};

class LocalDxgiGfxAdapter final : public IGfxHostAdapter {
 public:
  explicit LocalDxgiGfxAdapter(LocalDxgiGfxConfig config = {});
  ~LocalDxgiGfxAdapter() override;

  GfxBackendKind BackendKind() const noexcept override { return GfxBackendKind::LocalDxgi; }
  const char* BackendName() const noexcept override { return "local-dxgi"; }
  bool IsActive() const noexcept override { return m_active.load(std::memory_order_acquire); }
  GfxDeviceState DeviceState() const noexcept override {
    return m_deviceState.load(std::memory_order_acquire);
  }
  bool IsVisible() const noexcept override { return m_visible.load(std::memory_order_acquire); }
  void SetVisible(bool visible) noexcept override;
  bool WantCaptureMouse() const noexcept override;
  bool WantCaptureKeyboard() const noexcept override;

  bool Activate(GfxHostCallbacks callbacks, GfxPoolSyncFlags* poolSync,
                std::string* error = nullptr) override;
  void Deactivate() noexcept override;

  void OnPresentPre(const GfxFrameContext& frame) noexcept override;
  void OnPresentPost(const GfxFrameContext& frame) noexcept override;
  void OnResizeBefore(const GfxResizeContext& resize) noexcept override;
  void OnResizeAfter(const GfxResizeContext& resize) noexcept override;
  void OnDeviceLost(void* swapChain, int32_t reasonHr) noexcept override;
  bool OnDeviceReset(const GfxFrameContext& newFrame) noexcept override;
  GfxWndProcResult OnWndProc(const GfxWndProcEvent& ev) noexcept override;
  bool OnHotkey(uint32_t vkCode) noexcept override;
  void OnServiceRemoved(const char* serviceName) noexcept override;
  GfxHostStats Stats() const noexcept override;

  const DynamicGfxLibraryStatus& LibraryStatus() const noexcept { return m_loader.Status(); }
  bool IsRtvReleased() const noexcept { return !m_rtvLive.load(std::memory_order_acquire); }
  bool AcceptsFrame(const GfxFrameContext& frame) const noexcept;
  // Clears stale dead-device address entries once the shared host signals device
  // rebuild completion (device_reset is_lost == 0), so a fresh healthy COM device
  // reusing a previously lost address can initialize while live isDeviceRemoved()
  // still rejects genuinely removed devices.
  void OnHostDeviceRebuilt() noexcept;
  // Queries live device health (isDeviceRemoved) after ResizeBuffers in paths
  // where the host does not forward ResizeBuffers HRESULT, avoiding a 1-frame lag.
  void ProbeCurrentDeviceHealth() noexcept;
  void* CurrentDevice() const noexcept { return m_device; }
  void* CurrentSwapChain() const noexcept { return m_swapChain; }

 private:
  struct AtomicStats {
    std::atomic<uint64_t> presentPreCalls{0};
    std::atomic<uint64_t> presentPostCalls{0};
    std::atomic<uint64_t> presentTestSkipped{0};
    std::atomic<uint64_t> renderedFrames{0};
    std::atomic<uint64_t> hiddenFramesSkipped{0};
    std::atomic<uint64_t> rtvReleases{0};
    std::atomic<uint64_t> resizeBeforeCalls{0};
    std::atomic<uint64_t> resizeAfterCalls{0};
    std::atomic<uint64_t> deviceLostCount{0};
    std::atomic<uint64_t> deviceResetCount{0};
    std::atomic<uint64_t> hostDeviceResetReadyCount{0};
    std::atomic<uint64_t> deadDeviceRejectedCount{0};
    std::atomic<uint64_t> hotkeyToggleCount{0};
    std::atomic<uint64_t> mouseCapturedCount{0};
    std::atomic<uint64_t> keyboardCapturedCount{0};
    std::atomic<uint64_t> serviceRevokedCount{0};
    std::atomic<uint64_t> fallbackCount{0};
  };

  bool IsDeviceDeadOrRemoved(void* device) const noexcept;
  bool InitializeDevice(const GfxFrameContext& frame) noexcept;
  void ReleaseRtvSafe() noexcept;
  void ShutdownImGuiSafe() noexcept;
  void MarkPoolDeviceLost() noexcept;

  LocalDxgiGfxConfig m_config;
  DynamicGfxLoader m_loader;
  GfxHostCallbacks m_callbacks;
  GfxPoolSyncFlags* m_poolSync = nullptr;

  std::atomic<bool> m_active{false};
  std::atomic<GfxDeviceState> m_deviceState{GfxDeviceState::Uninitialized};
  std::atomic<bool> m_visible{false};
  std::atomic<bool> m_imguiInitialized{false};
  std::atomic<bool> m_rtvLive{false};

  // DXGI Present/Resize thread state; dead-device set guarded for safe cross-thread Deactivate/Reset.
  mutable std::mutex m_stateMutex;
  void* m_swapChain = nullptr;
  void* m_device = nullptr;
  void* m_hwnd = nullptr;
  bool m_wasVisible = false;
  std::unordered_set<void*> m_deadDevices;
  AtomicStats m_stats{};
};

// Path-A shared host options backed by native/third_party/v3mf/v3mf_gfx.h.
struct GfxHostFactoryOptions {
  bool preferV3mfGfxService = true;
  bool hasGfxCapability = false;
  const void* v3mfGfxService = nullptr;  // const V3MF_Gfx* when present
  int32_t v3mfPresentOrder = 0;
  int32_t v3mfWndProcOrder = 0;
  LocalDxgiGfxConfig localConfig{};
  // Optional injection hook for custom shared-host test harnesses.
  std::function<std::unique_ptr<IGfxHostAdapter>(const GfxHostFactoryOptions&)>
      customSharedBackendFactory;
};

// Returns a V3mfGfxHostAdapter bound to v3mf.gfx.v1 when valid and authorized,
// or nullptr so callers cleanly fall back to LocalDxgiGfxAdapter.
std::unique_ptr<IGfxHostAdapter> CreateV3mfGfxHostAdapter(const GfxHostFactoryOptions& options);

// Thread-safe adaptive facade that prefers v3mf.gfx.v1 when present + authorized and
// transparently falls back to LocalDxgiGfxAdapter on absence, activation failure,
// or runtime V3MF_EVENT_SERVICE_REMOVED("v3mf.gfx.v1") revocation without UAF.
class ResilientGfxHostAdapter final : public IGfxHostAdapter {
 public:
  explicit ResilientGfxHostAdapter(GfxHostFactoryOptions options = {});
  ~ResilientGfxHostAdapter() override;

  GfxBackendKind BackendKind() const noexcept override;
  const char* BackendName() const noexcept override;
  bool IsActive() const noexcept override;
  GfxDeviceState DeviceState() const noexcept override;
  bool IsVisible() const noexcept override;
  void SetVisible(bool visible) noexcept override;
  bool WantCaptureMouse() const noexcept override;
  bool WantCaptureKeyboard() const noexcept override;

  bool Activate(GfxHostCallbacks callbacks, GfxPoolSyncFlags* poolSync,
                std::string* error = nullptr) override;
  void Deactivate() noexcept override;

  void OnPresentPre(const GfxFrameContext& frame) noexcept override;
  void OnPresentPost(const GfxFrameContext& frame) noexcept override;
  void OnResizeBefore(const GfxResizeContext& resize) noexcept override;
  void OnResizeAfter(const GfxResizeContext& resize) noexcept override;
  void OnDeviceLost(void* swapChain, int32_t reasonHr) noexcept override;
  bool OnDeviceReset(const GfxFrameContext& newFrame) noexcept override;
  GfxWndProcResult OnWndProc(const GfxWndProcEvent& ev) noexcept override;
  bool OnHotkey(uint32_t vkCode) noexcept override;
  void OnServiceRemoved(const char* serviceName) noexcept override;
  GfxHostStats Stats() const noexcept override;

  bool IsUsingFallback() const noexcept;
  std::string LastFallbackReason() const;
  const void* BorrowedV3mfService() const noexcept {
    return m_v3mfService.load(std::memory_order_acquire);
  }

 private:
  std::shared_ptr<IGfxHostAdapter> SnapshotBackend() const noexcept;
  bool SwitchToLocalFallback(const char* reason, bool onlyIfCurrentlyShared,
                             std::string* error) noexcept;

  GfxHostFactoryOptions m_options;
  std::atomic<const void*> m_v3mfService{nullptr};
  mutable std::mutex m_mutex;
  std::mutex m_switchMutex;
  GfxHostCallbacks m_callbacks;
  GfxPoolSyncFlags* m_poolSync = nullptr;
  std::shared_ptr<IGfxHostAdapter> m_activeBackend;
  std::weak_ptr<IGfxHostAdapter> m_activatingBackend;
  std::string m_fallbackReason;
  std::atomic<uint64_t> m_serviceRevokedCount{0};
  std::atomic<uint64_t> m_fallbackCount{0};
  std::atomic<bool> m_activated{false};
};

std::unique_ptr<IGfxHostAdapter> CreateGfxHostAdapter(const GfxHostFactoryOptions& options = {});

}  // namespace v3::gfx

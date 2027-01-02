#include "gfx_host_adapter.h"

#include <cstring>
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

#include "../third_party/v3mf/v3mf_gfx.h"

namespace v3::gfx {

static_assert(sizeof(V3MF_GfxFrame) == 64u, "V3MF_GfxFrame ABI size mismatch");
static_assert(sizeof(V3MF_GfxInputResult) == 12u, "V3MF_GfxInputResult ABI size mismatch");
static_assert(sizeof(V3MF_Gfx) == 96u, "V3MF_Gfx ABI size mismatch");

namespace {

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

bool IsGfxServiceName(const char* serviceName) noexcept {
  return EqualsAsciiIgnoreCase(serviceName, kV3mfGfxServiceName);
}

template <typename Fn, typename... Args>
void InvokeNoThrow(const Fn& fn, Args&&... args) noexcept {
  if (!fn) return;
  try {
    fn(std::forward<Args>(args)...);
  } catch (...) {
  }
}

template <typename Fn, typename... Args>
bool InvokeBoolNoThrow(const Fn& fn, bool defaultValue, Args&&... args) noexcept {
  if (!fn) return defaultValue;
  try {
    return fn(std::forward<Args>(args)...);
  } catch (...) {
    return defaultValue;
  }
}

}  // namespace

DynamicLibraryLoaderOps MakeSystem32LibraryLoaderOps() {
  DynamicLibraryLoaderOps ops;
#if defined(_WIN32)
  ops.loadLibrary = [](const wchar_t* dllName, uint32_t flags) -> void* {
    if (!dllName || !dllName[0]) return nullptr;
    // Enforce LOAD_LIBRARY_SEARCH_SYSTEM32 for PE security and zero static graphics imports.
    const DWORD effectiveFlags = static_cast<DWORD>(flags | LOAD_LIBRARY_SEARCH_SYSTEM32);
    return reinterpret_cast<void*>(::LoadLibraryExW(dllName, nullptr, effectiveFlags));
  };
  ops.getProcAddress = [](void* moduleHandle, const char* symbolName) -> void* {
    if (!moduleHandle || !symbolName || !symbolName[0]) return nullptr;
    return reinterpret_cast<void*>(
        ::GetProcAddress(reinterpret_cast<HMODULE>(moduleHandle), symbolName));
  };
#else
  ops.loadLibrary = [](const wchar_t*, uint32_t) -> void* { return nullptr; };
  ops.getProcAddress = [](void*, const char*) -> void* { return nullptr; };
#endif
  return ops;
}

DynamicGfxLoader::DynamicGfxLoader(DynamicLibraryLoaderOps ops) : m_ops(std::move(ops)) {
  if (!m_ops.loadLibrary || !m_ops.getProcAddress) {
    DynamicLibraryLoaderOps defaults = MakeSystem32LibraryLoaderOps();
    if (!m_ops.loadLibrary) m_ops.loadLibrary = std::move(defaults.loadLibrary);
    if (!m_ops.getProcAddress) m_ops.getProcAddress = std::move(defaults.getProcAddress);
  }
}

bool DynamicGfxLoader::LoadAll(std::string* error) {
  m_status = {};
  if (!m_ops.loadLibrary || !m_ops.getProcAddress) {
    if (error) *error = "dynamic graphics library loader ops unavailable";
    return false;
  }

  m_status.d3d11Flags = kLoadLibrarySearchSystem32;
  m_status.d3d11Module = m_ops.loadLibrary(L"d3d11.dll", kLoadLibrarySearchSystem32);
  if (m_status.d3d11Module) {
    m_status.fnD3D11CreateDeviceAndSwapChain =
        m_ops.getProcAddress(m_status.d3d11Module, "D3D11CreateDeviceAndSwapChain");
    m_status.d3d11Loaded = (m_status.fnD3D11CreateDeviceAndSwapChain != nullptr);
  }

  m_status.d3dCompilerFlags = kLoadLibrarySearchSystem32;
  m_status.d3dCompilerModule =
      m_ops.loadLibrary(L"D3DCOMPILER_47.dll", kLoadLibrarySearchSystem32);
  if (m_status.d3dCompilerModule) {
    m_status.fnD3DCompile = m_ops.getProcAddress(m_status.d3dCompilerModule, "D3DCompile");
    m_status.d3dCompilerLoaded = (m_status.fnD3DCompile != nullptr);
  }

  m_status.dwmapiFlags = kLoadLibrarySearchSystem32;
  m_status.dwmapiModule = m_ops.loadLibrary(L"dwmapi.dll", kLoadLibrarySearchSystem32);
  if (m_status.dwmapiModule) {
    m_status.fnDwmIsCompositionEnabled =
        m_ops.getProcAddress(m_status.dwmapiModule, "DwmIsCompositionEnabled");
    m_status.dwmapiLoaded = (m_status.fnDwmIsCompositionEnabled != nullptr);
  }

  if (!IsD3D11Ready()) {
    if (error) *error = "failed to dynamically load d3d11.dll via LOAD_LIBRARY_SEARCH_SYSTEM32";
    return false;
  }
  if (error) error->clear();
  return true;
}

LocalDxgiGfxAdapter::LocalDxgiGfxAdapter(LocalDxgiGfxConfig config)
    : m_config(std::move(config)), m_loader(m_config.libraryLoaderOps) {
  m_visible.store(m_config.initialVisible, std::memory_order_release);
}

LocalDxgiGfxAdapter::~LocalDxgiGfxAdapter() {
  Deactivate();
}

void LocalDxgiGfxAdapter::SetVisible(bool visible) noexcept {
  const bool previous = m_visible.exchange(visible, std::memory_order_acq_rel);
  if (previous != visible) {
    InvokeNoThrow(m_callbacks.onVisibilityChanged, visible);
  }
}

bool LocalDxgiGfxAdapter::WantCaptureMouse() const noexcept {
  if (!IsActive() || DeviceState() != GfxDeviceState::Ready ||
      !m_imguiInitialized.load(std::memory_order_acquire) ||
      !m_visible.load(std::memory_order_acquire)) {
    return false;
  }
  return InvokeBoolNoThrow(m_callbacks.queryWantCaptureMouse, false);
}

bool LocalDxgiGfxAdapter::WantCaptureKeyboard() const noexcept {
  if (!IsActive() || DeviceState() != GfxDeviceState::Ready ||
      !m_imguiInitialized.load(std::memory_order_acquire) ||
      !m_visible.load(std::memory_order_acquire)) {
    return false;
  }
  return InvokeBoolNoThrow(m_callbacks.queryWantCaptureKeyboard, false);
}

bool LocalDxgiGfxAdapter::Activate(GfxHostCallbacks callbacks, GfxPoolSyncFlags* poolSync,
                                   std::string* error) {
  if (m_active.load(std::memory_order_acquire)) {
    if (error) error->clear();
    return true;
  }
  if (m_config.loadSystemLibrariesOnActivate) {
    std::string loadErr;
    if (!m_loader.LoadAll(&loadErr)) {
      if (error) *error = loadErr;
      return false;
    }
    if (m_config.requireD3DCompiler && !m_loader.IsD3DCompilerReady()) {
      if (error) {
        *error = "failed to dynamically load D3DCOMPILER_47.dll via LOAD_LIBRARY_SEARCH_SYSTEM32";
      }
      return false;
    }
  }
  m_callbacks = std::move(callbacks);
  m_poolSync = poolSync;
  if (m_poolSync) {
    m_poolSync->deviceReadyForPool.store(false, std::memory_order_release);
    m_poolSync->activeDevice.store(nullptr, std::memory_order_release);
  }
  m_deviceState.store(GfxDeviceState::Uninitialized, std::memory_order_release);
  m_active.store(true, std::memory_order_release);
  if (error) error->clear();
  return true;
}

void LocalDxgiGfxAdapter::Deactivate() noexcept {
  if (!m_active.exchange(false, std::memory_order_acq_rel)) {
    return;
  }
  ReleaseRtvSafe();
  ShutdownImGuiSafe();
  if (m_poolSync) {
    m_poolSync->deviceReadyForPool.store(false, std::memory_order_release);
    m_poolSync->activeDevice.store(nullptr, std::memory_order_release);
  }
  {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_swapChain = nullptr;
    m_device = nullptr;
    m_hwnd = nullptr;
    m_wasVisible = false;
  }
  m_deviceState.store(GfxDeviceState::ShutDown, std::memory_order_release);
}

bool LocalDxgiGfxAdapter::IsDeviceDeadOrRemoved(void* device) const noexcept {
  if (!device) return true;
  {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if (m_deadDevices.find(device) != m_deadDevices.end()) return true;
  }
  return InvokeBoolNoThrow(m_callbacks.isDeviceRemoved, false, device);
}

void LocalDxgiGfxAdapter::ReleaseRtvSafe() noexcept {
  const bool hadRtvOrSwap =
      m_rtvLive.load(std::memory_order_acquire) || m_imguiInitialized.load(std::memory_order_acquire);
  bool hasSwapChain = false;
  {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    hasSwapChain = (m_swapChain != nullptr);
  }
  if (!hadRtvOrSwap && !hasSwapChain) {
    return;
  }
  InvokeNoThrow(m_callbacks.onReleaseRtv);
  m_rtvLive.store(false, std::memory_order_release);
  m_stats.rtvReleases.fetch_add(1, std::memory_order_relaxed);
}

void LocalDxgiGfxAdapter::ShutdownImGuiSafe() noexcept {
  if (!m_imguiInitialized.exchange(false, std::memory_order_acq_rel)) return;
  InvokeNoThrow(m_callbacks.onShutdownImGui);
}

void LocalDxgiGfxAdapter::MarkPoolDeviceLost() noexcept {
  if (!m_poolSync) return;
  m_poolSync->MarkDeviceLost();
}

bool LocalDxgiGfxAdapter::InitializeDevice(const GfxFrameContext& frame) noexcept {
  if (!frame.swapChain || !frame.device) return false;
  if (IsDeviceDeadOrRemoved(frame.device)) {
    m_stats.deadDeviceRejectedCount.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  const bool ok = InvokeBoolNoThrow(m_callbacks.onInitDevice, true, frame);
  if (!ok) {
    if (m_poolSync) {
      m_poolSync->deviceReadyForPool.store(false, std::memory_order_release);
      m_poolSync->activeDevice.store(nullptr, std::memory_order_release);
    }
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_swapChain = frame.swapChain;
    m_device = frame.device;
    m_hwnd = frame.hwnd;
  }
  m_imguiInitialized.store(true, std::memory_order_release);
  m_rtvLive.store(false, std::memory_order_release);
  m_deviceState.store(GfxDeviceState::Ready, std::memory_order_release);
  if (m_poolSync) {
    m_poolSync->MarkDeviceReady(frame.device);
  }
  return true;
}

bool LocalDxgiGfxAdapter::AcceptsFrame(const GfxFrameContext& frame) const noexcept {
  if (!IsActive()) return false;
  if (!m_callbacks.isMainSwapChain) return true;
  return InvokeBoolNoThrow(m_callbacks.isMainSwapChain, false, frame);
}

void LocalDxgiGfxAdapter::OnHostDeviceRebuilt() noexcept {
  if (!IsActive()) return;
  {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_deadDevices.clear();
  }
  m_stats.hostDeviceResetReadyCount.fetch_add(1, std::memory_order_relaxed);
}

void LocalDxgiGfxAdapter::ProbeCurrentDeviceHealth() noexcept {
  if (!IsActive()) return;
  const GfxDeviceState state = DeviceState();
  if (state == GfxDeviceState::DeviceLost || state == GfxDeviceState::ShutDown) {
    return;
  }
  void* currentDev = nullptr;
  void* currentSwap = nullptr;
  {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    currentDev = m_device;
    currentSwap = m_swapChain;
  }
  if (currentDev != nullptr && IsDeviceDeadOrRemoved(currentDev)) {
    OnDeviceLost(currentSwap, kDxgiErrorDeviceRemoved);
  }
}

void LocalDxgiGfxAdapter::OnPresentPre(const GfxFrameContext& frame) noexcept {
  if (!IsActive()) return;
  m_stats.presentPreCalls.fetch_add(1, std::memory_order_relaxed);

  const GfxDeviceState state = DeviceState();
  if (state == GfxDeviceState::Resizing || state == GfxDeviceState::ShutDown) {
    return;
  }

  if (state == GfxDeviceState::DeviceLost) {
    if (!OnDeviceReset(frame)) {
      return;
    }
  } else if (state == GfxDeviceState::Uninitialized) {
    if (!InitializeDevice(frame)) {
      return;
    }
  } else if (state == GfxDeviceState::Ready) {
    void* currentDev = nullptr;
    void* currentSwap = nullptr;
    {
      std::lock_guard<std::mutex> lock(m_stateMutex);
      currentDev = m_device;
      currentSwap = m_swapChain;
    }
    if (IsDeviceDeadOrRemoved(currentDev)) {
      OnDeviceLost(currentSwap, kDxgiErrorDeviceRemoved);
      if (frame.device && frame.device != currentDev && !IsDeviceDeadOrRemoved(frame.device)) {
        (void)OnDeviceReset(frame);
      }
      return;
    }
    if (frame.device != nullptr && frame.device != currentDev) {
      OnDeviceLost(currentSwap, kDxgiErrorDeviceReset);
      (void)OnDeviceReset(frame);
      return;
    }
    if (frame.swapChain != nullptr && frame.swapChain != currentSwap) {
      // Same live device with a new swap chain: drop old backbuffer RTV first.
      ReleaseRtvSafe();
      std::lock_guard<std::mutex> lock(m_stateMutex);
      m_swapChain = frame.swapChain;
      if (frame.hwnd) m_hwnd = frame.hwnd;
    }
  }

  if (DeviceState() != GfxDeviceState::Ready ||
      !m_imguiInitialized.load(std::memory_order_acquire)) {
    return;
  }

  if (frame.IsPresentTest()) {
    // Isolated desktops may only emit DXGI_PRESENT_TEST: allow device init and
    // maintenance (clear test / readback / capture) while skipping ImGui draw.
    m_stats.presentTestSkipped.fetch_add(1, std::memory_order_relaxed);
    InvokeNoThrow(m_callbacks.onHiddenMaintenance, frame);
    return;
  }

  if (!m_visible.load(std::memory_order_acquire)) {
    bool triggerTransition = false;
    {
      std::lock_guard<std::mutex> lock(m_stateMutex);
      if (m_wasVisible) {
        m_wasVisible = false;
        triggerTransition = true;
      }
    }
    if (triggerTransition) {
      InvokeNoThrow(m_callbacks.onHiddenTransition);
    }
    InvokeNoThrow(m_callbacks.onHiddenMaintenance, frame);
    m_stats.hiddenFramesSkipped.fetch_add(1, std::memory_order_relaxed);
    return;
  }

  {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_wasVisible = true;
  }
  if (!m_config.noRender && m_callbacks.onNewFrameAndRender) {
    m_rtvLive.store(true, std::memory_order_release);
    InvokeNoThrow(m_callbacks.onNewFrameAndRender, frame);
    m_stats.renderedFrames.fetch_add(1, std::memory_order_relaxed);
  } else {
    InvokeNoThrow(m_callbacks.onHiddenMaintenance, frame);
  }
}

void LocalDxgiGfxAdapter::OnPresentPost(const GfxFrameContext& frame) noexcept {
  if (!IsActive()) return;
  m_stats.presentPostCalls.fetch_add(1, std::memory_order_relaxed);
  if (IsDeviceLostResult(frame.presentResult)) {
    void* currentSwap = nullptr;
    {
      std::lock_guard<std::mutex> lock(m_stateMutex);
      currentSwap = m_swapChain;
    }
    if (frame.swapChain == nullptr || currentSwap == nullptr || frame.swapChain == currentSwap) {
      OnDeviceLost(frame.swapChain ? frame.swapChain : currentSwap, frame.presentResult);
    }
  }
  InvokeNoThrow(m_callbacks.onPresentPost, frame);
}

void LocalDxgiGfxAdapter::OnResizeBefore(const GfxResizeContext& resize) noexcept {
  if (!IsActive()) return;
  m_stats.resizeBeforeCalls.fetch_add(1, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if (resize.swapChain != nullptr && m_swapChain != nullptr && resize.swapChain != m_swapChain) {
      return;
    }
  }
  ReleaseRtvSafe();
  if (DeviceState() == GfxDeviceState::Ready) {
    m_deviceState.store(GfxDeviceState::Resizing, std::memory_order_release);
  }
}

void LocalDxgiGfxAdapter::OnResizeAfter(const GfxResizeContext& resize) noexcept {
  if (!IsActive()) return;
  m_stats.resizeAfterCalls.fetch_add(1, std::memory_order_relaxed);
  void* currentSwap = nullptr;
  {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    currentSwap = m_swapChain;
    if (resize.swapChain != nullptr && currentSwap != nullptr && resize.swapChain != currentSwap) {
      return;
    }
  }
  if (IsDeviceLostResult(resize.resizeResult)) {
    OnDeviceLost(resize.swapChain ? resize.swapChain : currentSwap, resize.resizeResult);
    return;
  }
  if (DeviceState() == GfxDeviceState::Resizing) {
    // Non-DeviceLost negative HRESULT (e.g. DXGI_ERROR_WAS_STILL_DRAWING or
    // DXGI_ERROR_INVALID_CALL) must still leave Resizing so Present never stalls
    // permanently; RTV was already released in OnResizeBefore and rebuilds on next draw.
    m_deviceState.store(GfxDeviceState::Ready, std::memory_order_release);
  }
}

void LocalDxgiGfxAdapter::OnDeviceLost(void* swapChain, int32_t reasonHr) noexcept {
  if (!IsActive()) return;

  {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if (m_device != nullptr) {
      try {
        m_deadDevices.insert(m_device);
      } catch (...) {
      }
    }
  }
  // Always release backbuffer RTV before tearing down ImGui/device state.
  ReleaseRtvSafe();
  ShutdownImGuiSafe();
  MarkPoolDeviceLost();

  {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_swapChain = nullptr;
    m_device = nullptr;
    m_hwnd = nullptr;
    m_wasVisible = false;
  }
  m_deviceState.store(GfxDeviceState::DeviceLost, std::memory_order_release);
  m_stats.deviceLostCount.fetch_add(1, std::memory_order_relaxed);
  InvokeNoThrow(m_callbacks.onDeviceLost, swapChain, reasonHr);
}

bool LocalDxgiGfxAdapter::OnDeviceReset(const GfxFrameContext& newFrame) noexcept {
  if (!IsActive()) return false;
  if (!newFrame.swapChain || !newFrame.device) return false;
  if (IsDeviceDeadOrRemoved(newFrame.device)) {
    m_stats.deadDeviceRejectedCount.fetch_add(1, std::memory_order_relaxed);
    if (m_poolSync) {
      m_poolSync->deviceReadyForPool.store(false, std::memory_order_release);
      m_poolSync->activeDevice.store(nullptr, std::memory_order_release);
    }
    return false;
  }

  void* prevDevice = nullptr;
  void* prevSwap = nullptr;
  {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    prevDevice = m_device;
    prevSwap = m_swapChain;
  }

  // Always release any existing RTV/ImGui state before reinitializing, including
  // explicit same-device reset calls, to prevent duplicate ImGui initialization leaks.
  const bool deviceSwitched = (prevDevice != nullptr && prevDevice != newFrame.device);
  const bool hadLiveResources =
      deviceSwitched || m_imguiInitialized.load(std::memory_order_acquire) ||
      m_rtvLive.load(std::memory_order_acquire) || prevSwap != nullptr;

  if (hadLiveResources) {
    if (deviceSwitched) {
      std::lock_guard<std::mutex> lock(m_stateMutex);
      try {
        m_deadDevices.insert(prevDevice);
      } catch (...) {
      }
    }
    ReleaseRtvSafe();
    ShutdownImGuiSafe();
    if (deviceSwitched) {
      MarkPoolDeviceLost();
    } else if (m_poolSync) {
      m_poolSync->deviceReadyForPool.store(false, std::memory_order_release);
      m_poolSync->needUiResync.store(true, std::memory_order_release);
    }
    {
      std::lock_guard<std::mutex> lock(m_stateMutex);
      m_swapChain = nullptr;
      m_device = nullptr;
      m_hwnd = nullptr;
      m_wasVisible = false;
    }
  }

  if (!InitializeDevice(newFrame)) {
    m_deviceState.store(GfxDeviceState::DeviceLost, std::memory_order_release);
    return false;
  }
  m_stats.deviceResetCount.fetch_add(1, std::memory_order_relaxed);
  return true;
}

bool LocalDxgiGfxAdapter::OnHotkey(uint32_t vkCode) noexcept {
  if (!IsActive() || vkCode != m_config.toggleHotkey) return false;
  const bool nextVisible = !m_visible.load(std::memory_order_acquire);
  m_visible.store(nextVisible, std::memory_order_release);
  m_stats.hotkeyToggleCount.fetch_add(1, std::memory_order_relaxed);
  InvokeNoThrow(m_callbacks.onVisibilityChanged, nextVisible);
  return true;
}

GfxWndProcResult LocalDxgiGfxAdapter::OnWndProc(const GfxWndProcEvent& ev) noexcept {
  GfxWndProcResult result{};
  if (!IsActive()) return result;

  // Always forward host messages unconditionally (panel timers, WM_APP publish,
  // desktop_test commands) regardless of ImGui/device state; consume if handled.
  if (InvokeBoolNoThrow(m_callbacks.onForwardImGuiInput, false, ev)) {
    result.handled = true;
    result.lresult = 0;
    return result;
  }

  if (m_config.handleHotkeyInWndProc && ev.msg == kWmKeyDown &&
      static_cast<uint32_t>(ev.wparam) == m_config.toggleHotkey) {
    if (OnHotkey(static_cast<uint32_t>(ev.wparam))) {
      result.handled = true;
      result.hotkeyToggled = true;
      result.lresult = 0;
      return result;
    }
  }

  if (IsMouseMessageCode(ev.msg) && WantCaptureMouse()) {
    m_stats.mouseCapturedCount.fetch_add(1, std::memory_order_relaxed);
    result.handled = true;
    result.lresult = 0;
    return result;
  }
  if (IsKeyboardMessageCode(ev.msg) && WantCaptureKeyboard()) {
    m_stats.keyboardCapturedCount.fetch_add(1, std::memory_order_relaxed);
    result.handled = true;
    result.lresult = 0;
    return result;
  }
  return result;
}

void LocalDxgiGfxAdapter::OnServiceRemoved(const char* serviceName) noexcept {
  if (IsGfxServiceName(serviceName)) {
    m_stats.serviceRevokedCount.fetch_add(1, std::memory_order_relaxed);
  }
}

GfxHostStats LocalDxgiGfxAdapter::Stats() const noexcept {
  GfxHostStats s{};
  s.presentPreCalls = m_stats.presentPreCalls.load(std::memory_order_relaxed);
  s.presentPostCalls = m_stats.presentPostCalls.load(std::memory_order_relaxed);
  s.presentTestSkipped = m_stats.presentTestSkipped.load(std::memory_order_relaxed);
  s.renderedFrames = m_stats.renderedFrames.load(std::memory_order_relaxed);
  s.hiddenFramesSkipped = m_stats.hiddenFramesSkipped.load(std::memory_order_relaxed);
  s.rtvReleases = m_stats.rtvReleases.load(std::memory_order_relaxed);
  s.resizeBeforeCalls = m_stats.resizeBeforeCalls.load(std::memory_order_relaxed);
  s.resizeAfterCalls = m_stats.resizeAfterCalls.load(std::memory_order_relaxed);
  s.deviceLostCount = m_stats.deviceLostCount.load(std::memory_order_relaxed);
  s.deviceResetCount = m_stats.deviceResetCount.load(std::memory_order_relaxed);
  s.hostDeviceResetReadyCount =
      m_stats.hostDeviceResetReadyCount.load(std::memory_order_relaxed);
  s.deadDeviceRejectedCount = m_stats.deadDeviceRejectedCount.load(std::memory_order_relaxed);
  s.hotkeyToggleCount = m_stats.hotkeyToggleCount.load(std::memory_order_relaxed);
  s.mouseCapturedCount = m_stats.mouseCapturedCount.load(std::memory_order_relaxed);
  s.keyboardCapturedCount = m_stats.keyboardCapturedCount.load(std::memory_order_relaxed);
  s.serviceRevokedCount = m_stats.serviceRevokedCount.load(std::memory_order_relaxed);
  s.fallbackCount = m_stats.fallbackCount.load(std::memory_order_relaxed);
  return s;
}

namespace {

// Path-A adapter consuming the official C-ABI v3mf.gfx.v1 service.
// Never probes DXGI or subclasses GWLP_WNDPROC; delegates local ImGui/RTV/device
// state management to an internal LocalDxgiGfxAdapter with library loading disabled.
class V3mfGfxHostAdapter final : public IGfxHostAdapter {
 public:
  V3mfGfxHostAdapter(const V3MF_Gfx* service, LocalDxgiGfxConfig coreConfig, int32_t presentOrder,
                     int32_t wndProcOrder)
      : m_service(service),
        m_toggleHotkey(coreConfig.toggleHotkey),
        m_presentOrder(presentOrder),
        m_wndProcOrder(wndProcOrder),
        m_core(MakeCoreConfig(std::move(coreConfig))) {}

  ~V3mfGfxHostAdapter() override { Deactivate(); }

  GfxBackendKind BackendKind() const noexcept override { return GfxBackendKind::V3mfSharedHost; }
  const char* BackendName() const noexcept override { return V3MF_GFX_SERVICE; }

  bool IsActive() const noexcept override {
    if (!m_active.load(std::memory_order_acquire) ||
        m_serviceRevoked.load(std::memory_order_acquire)) {
      return false;
    }
    const V3MF_Gfx* svc = m_service.load(std::memory_order_acquire);
    if (!svc || !svc->is_active) return false;
    try {
      return svc->is_active() != 0;
    } catch (...) {
      return false;
    }
  }

  GfxDeviceState DeviceState() const noexcept override { return m_core.DeviceState(); }
  bool IsVisible() const noexcept override { return m_core.IsVisible(); }
  void SetVisible(bool visible) noexcept override { m_core.SetVisible(visible); }
  bool WantCaptureMouse() const noexcept override {
    // Hot-path WndProc query uses local atomics only (zero cross-DLL is_active() calls).
    return m_active.load(std::memory_order_acquire) &&
           !m_serviceRevoked.load(std::memory_order_acquire) && m_core.WantCaptureMouse();
  }
  bool WantCaptureKeyboard() const noexcept override {
    return m_active.load(std::memory_order_acquire) &&
           !m_serviceRevoked.load(std::memory_order_acquire) && m_core.WantCaptureKeyboard();
  }

  bool Activate(GfxHostCallbacks callbacks, GfxPoolSyncFlags* poolSync,
                std::string* error = nullptr) override {
    if (m_active.load(std::memory_order_acquire)) {
      if (error) error->clear();
      return true;
    }
    auto isRevoked = [&]() noexcept {
      return m_serviceRevoked.load(std::memory_order_acquire) ||
             m_service.load(std::memory_order_acquire) == nullptr;
    };
    const V3MF_Gfx* svc = m_service.load(std::memory_order_acquire);
    if (!v3mf_gfx_valid(svc) || isRevoked()) {
      if (error) *error = "v3mf.gfx.v1 service table is invalid or revoked";
      return false;
    }

    std::string coreErr;
    if (!m_core.Activate(std::move(callbacks), poolSync, &coreErr)) {
      if (error) *error = coreErr;
      return false;
    }

    // Set m_active before registering callbacks so synchronous first-frame host
    // dispatches are observed cleanly; rollback clears it on any registration failure.
    m_active.store(true, std::memory_order_release);

    auto rollback = [&](const char* stage, int rc) {
      m_active.store(false, std::memory_order_release);
      if (!isRevoked()) {
        UnsubscribeAllLocked(svc);
      } else {
        ClearSubscriptionFlags();
      }
      m_core.Deactivate();
      if (error) {
        *error = std::string("v3mf.gfx.v1 ") + stage + " failed (rc=" + std::to_string(rc) + ")";
      }
      return false;
    };

    if (isRevoked()) return rollback("revoked_before_subscribe_present_pre", V3MF_EFAIL);
    int rc = svc->subscribe_present(&OnPresentPreThunk, this, m_presentOrder, V3MF_GFX_PHASE_PRE);
    if (rc != V3MF_OK) return rollback("subscribe_present(PRE)", rc);
    m_subPresentPre = true;

    if (isRevoked()) return rollback("revoked_before_subscribe_present_post", V3MF_EFAIL);
    rc = svc->subscribe_present(&OnPresentPostThunk, this, m_presentOrder, V3MF_GFX_PHASE_POST);
    if (rc != V3MF_OK) return rollback("subscribe_present(POST)", rc);
    m_subPresentPost = true;

    if (isRevoked()) return rollback("revoked_before_subscribe_resize", V3MF_EFAIL);
    rc = svc->subscribe_resize(&OnResizeThunk, this);
    if (rc != V3MF_OK) return rollback("subscribe_resize", rc);
    m_subResize = true;

    if (isRevoked()) return rollback("revoked_before_subscribe_device_reset", V3MF_EFAIL);
    rc = svc->subscribe_device_reset(&OnDeviceResetThunk, this);
    if (rc != V3MF_OK) return rollback("subscribe_device_reset", rc);
    m_subDeviceReset = true;

    if (isRevoked()) return rollback("revoked_before_subscribe_wndproc", V3MF_EFAIL);
    rc = svc->subscribe_wndproc(&OnWndProcThunk, this, m_wndProcOrder);
    if (rc != V3MF_OK) return rollback("subscribe_wndproc", rc);
    m_subWndProc = true;

    if (isRevoked()) return rollback("revoked_before_register_hotkey", V3MF_EFAIL);
    rc = svc->register_hotkey(m_toggleHotkey, V3MF_GFX_MOD_NONE, &OnHotkeyThunk, this);
    if (rc != V3MF_OK) return rollback("register_hotkey", rc);
    m_subHotkey = true;

    if (isRevoked()) return rollback("revoked_after_register_hotkey", V3MF_EFAIL);

    if (error) error->clear();
    return true;
  }

  void Deactivate() noexcept override {
    if (!m_active.exchange(false, std::memory_order_acq_rel)) {
      return;
    }
    const V3MF_Gfx* svc = m_service.exchange(nullptr, std::memory_order_acq_rel);
    if (svc && !m_serviceRevoked.load(std::memory_order_acquire)) {
      UnsubscribeAllLocked(svc);
    } else {
      ClearSubscriptionFlags();
    }
    m_core.Deactivate();
  }

  void OnPresentPre(const GfxFrameContext& frame) noexcept override {
    if (!m_active.load(std::memory_order_acquire) ||
        m_serviceRevoked.load(std::memory_order_acquire)) {
      return;
    }
    m_core.OnPresentPre(frame);
  }

  void OnPresentPost(const GfxFrameContext& frame) noexcept override {
    if (!m_active.load(std::memory_order_acquire) ||
        m_serviceRevoked.load(std::memory_order_acquire)) {
      return;
    }
    m_core.OnPresentPost(frame);
  }

  void OnResizeBefore(const GfxResizeContext& resize) noexcept override {
    if (!m_active.load(std::memory_order_acquire) ||
        m_serviceRevoked.load(std::memory_order_acquire)) {
      return;
    }
    m_core.OnResizeBefore(resize);
  }

  void OnResizeAfter(const GfxResizeContext& resize) noexcept override {
    if (!m_active.load(std::memory_order_acquire) ||
        m_serviceRevoked.load(std::memory_order_acquire)) {
      return;
    }
    m_core.OnResizeAfter(resize);
  }

  void OnDeviceLost(void* swapChain, int32_t reasonHr) noexcept override {
    m_core.OnDeviceLost(swapChain, reasonHr);
  }

  bool OnDeviceReset(const GfxFrameContext& newFrame) noexcept override {
    if (!m_active.load(std::memory_order_acquire) ||
        m_serviceRevoked.load(std::memory_order_acquire)) {
      return false;
    }
    return m_core.OnDeviceReset(newFrame);
  }

  GfxWndProcResult OnWndProc(const GfxWndProcEvent& ev) noexcept override {
    if (!m_active.load(std::memory_order_acquire) ||
        m_serviceRevoked.load(std::memory_order_acquire)) {
      return {};
    }
    return m_core.OnWndProc(ev);
  }

  bool OnHotkey(uint32_t vkCode) noexcept override {
    if (!m_active.load(std::memory_order_acquire) ||
        m_serviceRevoked.load(std::memory_order_acquire)) {
      return false;
    }
    return m_core.OnHotkey(vkCode);
  }

  void OnServiceRemoved(const char* serviceName) noexcept override {
    if (!IsGfxServiceName(serviceName)) return;
    // Atomically sever borrowed service table so Deactivate() never dereferences
    // an unloaded provider.
    m_serviceRevoked.store(true, std::memory_order_release);
    m_service.store(nullptr, std::memory_order_release);
    m_core.OnServiceRemoved(serviceName);
  }

  GfxHostStats Stats() const noexcept override { return m_core.Stats(); }

 private:
  static LocalDxgiGfxConfig MakeCoreConfig(LocalDxgiGfxConfig cfg) {
    // Shared host already owns DXGI/WndProc/hotkey hooks: zero local DLL probing
    // and hotkey toggles are routed exclusively through register_hotkey().
    cfg.loadSystemLibrariesOnActivate = false;
    cfg.handleHotkeyInWndProc = false;
    return cfg;
  }

  void ClearSubscriptionFlags() noexcept {
    m_subHotkey = false;
    m_subWndProc = false;
    m_subDeviceReset = false;
    m_subResize = false;
    m_subPresentPost = false;
    m_subPresentPre = false;
  }

  void UnsubscribeAllLocked(const V3MF_Gfx* svc) noexcept {
    if (!svc || m_serviceRevoked.load(std::memory_order_acquire)) {
      ClearSubscriptionFlags();
      return;
    }
    try {
      if (m_subHotkey) {
        (void)svc->unregister_hotkey(m_toggleHotkey, V3MF_GFX_MOD_NONE, &OnHotkeyThunk, this);
        m_subHotkey = false;
      }
      if (m_subWndProc) {
        (void)svc->unsubscribe_wndproc(&OnWndProcThunk, this);
        m_subWndProc = false;
      }
      if (m_subDeviceReset) {
        (void)svc->unsubscribe_device_reset(&OnDeviceResetThunk, this);
        m_subDeviceReset = false;
      }
      if (m_subResize) {
        (void)svc->unsubscribe_resize(&OnResizeThunk, this);
        m_subResize = false;
      }
      if (m_subPresentPost) {
        (void)svc->unsubscribe_present(&OnPresentPostThunk, this);
        m_subPresentPost = false;
      }
      if (m_subPresentPre) {
        (void)svc->unsubscribe_present(&OnPresentPreThunk, this);
        m_subPresentPre = false;
      }
    } catch (...) {
    }
  }

  static GfxFrameContext TranslateFrame(const V3MF_GfxFrame& frame) noexcept {
    GfxFrameContext ctx{};
    ctx.swapChain = frame.swap_chain;
    ctx.device = frame.device;
    ctx.deviceContext = frame.device_context;
    ctx.hwnd = frame.hwnd;
    ctx.presentFlags = frame.present_flags;
    ctx.width = frame.width;
    ctx.height = frame.height;
    ctx.presentResult = frame.last_hresult;
    return ctx;
  }

  static void OnPresentPreThunk(const V3MF_GfxFrame* frame, void* user) noexcept {
    try {
      if (!frame || !user || frame->struct_size < sizeof(V3MF_GfxFrame)) return;
      auto* self = static_cast<V3mfGfxHostAdapter*>(user);
      if (frame->phase != V3MF_GFX_PHASE_PRE) return;
      const GfxFrameContext ctx = TranslateFrame(*frame);
      if (!self->m_core.AcceptsFrame(ctx)) return;
      self->OnPresentPre(ctx);
    } catch (...) {
    }
  }

  static void OnPresentPostThunk(const V3MF_GfxFrame* frame, void* user) noexcept {
    try {
      if (!frame || !user || frame->struct_size < sizeof(V3MF_GfxFrame)) return;
      auto* self = static_cast<V3mfGfxHostAdapter*>(user);
      if (frame->phase != V3MF_GFX_PHASE_POST) return;
      const GfxFrameContext ctx = TranslateFrame(*frame);
      if (!self->m_core.AcceptsFrame(ctx)) return;
      self->OnPresentPost(ctx);
    } catch (...) {
    }
  }

  static void OnResizeThunk(uint32_t width, uint32_t height, int is_before, void* user) noexcept {
    try {
      if (!user) return;
      auto* self = static_cast<V3mfGfxHostAdapter*>(user);
      if (!self->m_active.load(std::memory_order_acquire) ||
          self->m_serviceRevoked.load(std::memory_order_acquire)) {
        return;
      }
      GfxResizeContext ctx{};
      ctx.width = width;
      ctx.height = height;
      if (is_before != 0) {
        self->OnResizeBefore(ctx);
      } else {
        self->OnResizeAfter(ctx);
        // PR #39 gfx_hook_resize does not forward ResizeBuffers HRESULT; probe live
        // device health immediately so DEVICE_REMOVED/RESET is caught without a 1-frame lag.
        self->m_core.ProbeCurrentDeviceHealth();
      }
    } catch (...) {
    }
  }

  static void OnDeviceResetThunk(int is_lost, void* user) noexcept {
    try {
      if (!user) return;
      auto* self = static_cast<V3mfGfxHostAdapter*>(user);
      if (!self->m_active.load(std::memory_order_acquire) ||
          self->m_serviceRevoked.load(std::memory_order_acquire)) {
        return;
      }
      if (is_lost != 0) {
        self->OnDeviceLost(nullptr, kDxgiErrorDeviceReset);
      } else {
        // Host signaled rebuild complete (including PR #39 silent [1, 0] device swap):
        // clear stale dead-device address blacklist so a healthy COM device reusing
        // the same address can rebuild on the next healthy Present frame.
        self->m_core.OnHostDeviceRebuilt();
      }
    } catch (...) {
    }
  }

  static void OnWndProcThunk(void* hwnd, uint32_t msg, uintptr_t wparam, intptr_t lparam,
                             V3MF_GfxInputResult* result, void* user) noexcept {
    try {
      if (!user) return;
      auto* self = static_cast<V3mfGfxHostAdapter*>(user);
      if (!self->m_active.load(std::memory_order_acquire) ||
          self->m_serviceRevoked.load(std::memory_order_acquire)) {
        return;
      }
      const GfxWndProcResult localRes = self->m_core.OnWndProc({hwnd, msg, wparam, lparam});
      if (!result) return;
      if (self->m_core.WantCaptureMouse()) {
        result->want_capture_mouse = 1;
      }
      if (self->m_core.WantCaptureKeyboard()) {
        result->want_capture_keyboard = 1;
      }
      if (localRes.handled) {
        result->consumed = 1;
      }
    } catch (...) {
    }
  }

  static int OnHotkeyThunk(uint32_t vk, uint32_t modifiers, int is_down, void* user) noexcept {
    try {
      if (!user || is_down == 0 || modifiers != V3MF_GFX_MOD_NONE) return 0;
      auto* self = static_cast<V3mfGfxHostAdapter*>(user);
      return self->OnHotkey(vk) ? 1 : 0;
    } catch (...) {
      return 0;
    }
  }

  std::atomic<const V3MF_Gfx*> m_service{nullptr};
  std::atomic<bool> m_serviceRevoked{false};
  std::atomic<bool> m_active{false};
  uint32_t m_toggleHotkey = kVkInsert;
  int32_t m_presentOrder = 0;
  int32_t m_wndProcOrder = 0;
  bool m_subPresentPre = false;
  bool m_subPresentPost = false;
  bool m_subResize = false;
  bool m_subDeviceReset = false;
  bool m_subWndProc = false;
  bool m_subHotkey = false;
  LocalDxgiGfxAdapter m_core;
};

}  // namespace

std::unique_ptr<IGfxHostAdapter> CreateV3mfGfxHostAdapter(const GfxHostFactoryOptions& options) {
  if (!options.preferV3mfGfxService || !options.hasGfxCapability ||
      options.v3mfGfxService == nullptr) {
    return nullptr;
  }
  if (options.customSharedBackendFactory) {
    return options.customSharedBackendFactory(options);
  }
  const auto* svc = static_cast<const V3MF_Gfx*>(options.v3mfGfxService);
  if (!v3mf_gfx_valid(svc)) {
    return nullptr;
  }
  return std::make_unique<V3mfGfxHostAdapter>(svc, options.localConfig, options.v3mfPresentOrder,
                                              options.v3mfWndProcOrder);
}

ResilientGfxHostAdapter::ResilientGfxHostAdapter(GfxHostFactoryOptions options)
    : m_options(std::move(options)), m_v3mfService(m_options.v3mfGfxService) {}

ResilientGfxHostAdapter::~ResilientGfxHostAdapter() {
  Deactivate();
}

std::shared_ptr<IGfxHostAdapter> ResilientGfxHostAdapter::SnapshotBackend() const noexcept {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_activeBackend;
}

GfxBackendKind ResilientGfxHostAdapter::BackendKind() const noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->BackendKind() : GfxBackendKind::LocalDxgi;
}

const char* ResilientGfxHostAdapter::BackendName() const noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->BackendName() : "inactive";
}

bool ResilientGfxHostAdapter::IsActive() const noexcept {
  if (!m_activated.load(std::memory_order_acquire)) return false;
  auto backend = SnapshotBackend();
  return backend && backend->IsActive();
}

GfxDeviceState ResilientGfxHostAdapter::DeviceState() const noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->DeviceState() : GfxDeviceState::Uninitialized;
}

bool ResilientGfxHostAdapter::IsVisible() const noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->IsVisible() : m_options.localConfig.initialVisible;
}

void ResilientGfxHostAdapter::SetVisible(bool visible) noexcept {
  if (auto backend = SnapshotBackend()) backend->SetVisible(visible);
}

bool ResilientGfxHostAdapter::WantCaptureMouse() const noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->WantCaptureMouse() : false;
}

bool ResilientGfxHostAdapter::WantCaptureKeyboard() const noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->WantCaptureKeyboard() : false;
}

bool ResilientGfxHostAdapter::IsUsingFallback() const noexcept {
  auto backend = SnapshotBackend();
  return backend && backend->BackendKind() == GfxBackendKind::LocalDxgi;
}

std::string ResilientGfxHostAdapter::LastFallbackReason() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_fallbackReason;
}

bool ResilientGfxHostAdapter::SwitchToLocalFallback(const char* reason, bool onlyIfCurrentlyShared,
                                                    std::string* error) noexcept {
  // Serialize backend transitions so old shared teardown strictly happens before
  // exposing the fallback backend to concurrent Present/UI threads.
  std::lock_guard<std::mutex> switchLock(m_switchMutex);

  std::shared_ptr<IGfxHostAdapter> oldBackend;
  GfxHostCallbacks callbacksCopy;
  GfxPoolSyncFlags* poolSyncCopy = nullptr;
  bool preserveVisible = m_options.localConfig.initialVisible;
  bool wasShared = false;

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (onlyIfCurrentlyShared) {
      if (!m_activated.load(std::memory_order_acquire) || !m_activeBackend ||
          m_activeBackend->BackendKind() != GfxBackendKind::V3mfSharedHost) {
        return true;
      }
    }
    if (m_activeBackend) {
      preserveVisible = m_activeBackend->IsVisible();
      wasShared = (m_activeBackend->BackendKind() == GfxBackendKind::V3mfSharedHost);
      oldBackend = m_activeBackend;
    }
    callbacksCopy = m_callbacks;
    poolSyncCopy = m_poolSync;
  }

  // Tear down the revoked shared backend first (outside m_mutex so concurrent callers
  // holding shared_ptr snapshots finish cleanly without UAF or deadlock) and mark the
  // pool lost BEFORE the new local fallback can observe any healthy device.
  if (oldBackend) {
    if (wasShared) {
      oldBackend->OnDeviceLost(nullptr, kDxgiErrorDeviceReset);
      oldBackend->Deactivate();
      if (poolSyncCopy) {
        poolSyncCopy->MarkDeviceLost();
      }
    } else {
      oldBackend->Deactivate();
    }
  }

  std::shared_ptr<LocalDxgiGfxAdapter> local;
  try {
    LocalDxgiGfxConfig localCfg = m_options.localConfig;
    localCfg.initialVisible = preserveVisible;
    local = std::make_shared<LocalDxgiGfxAdapter>(std::move(localCfg));
    std::string localErr;
    if (!local->Activate(callbacksCopy, poolSyncCopy, &localErr)) {
      if (error) *error = localErr;
      m_activated.store(false, std::memory_order_release);
      return false;
    }
  } catch (...) {
    if (error) *error = "exception while activating LocalDxgiGfxAdapter fallback";
    m_activated.store(false, std::memory_order_release);
    return false;
  }

  std::string reasonStr = reason ? reason : "fallback";
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (onlyIfCurrentlyShared && !m_activated.load(std::memory_order_acquire)) {
      // Deactivate() was called concurrently while switching; discard the replacement.
      local->Deactivate();
      return true;
    }
    m_activeBackend = std::move(local);
    m_fallbackReason = reasonStr;
    m_fallbackCount.fetch_add(1, std::memory_order_relaxed);
    m_activated.store(true, std::memory_order_release);
  }

  InvokeNoThrow(callbacksCopy.onBackendFallback, reasonStr.c_str());
  if (error) error->clear();
  return true;
}

bool ResilientGfxHostAdapter::Activate(GfxHostCallbacks callbacks, GfxPoolSyncFlags* poolSync,
                                       std::string* error) {
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_callbacks = callbacks;
    m_poolSync = poolSync;
    m_fallbackReason.clear();
  }

  GfxHostFactoryOptions effectiveOptions = m_options;
  effectiveOptions.v3mfGfxService = m_v3mfService.load(std::memory_order_acquire);

  const char* fallbackReason = nullptr;
  if (!effectiveOptions.preferV3mfGfxService) {
    fallbackReason = "v3mf.gfx.v1 disabled by configuration";
  } else if (!effectiveOptions.hasGfxCapability) {
    fallbackReason = "missing V3MF_CAP_GFX capability";
  } else if (effectiveOptions.v3mfGfxService == nullptr) {
    fallbackReason = "v3mf.gfx.v1 service absent";
  } else {
    auto sharedUnique = CreateV3mfGfxHostAdapter(effectiveOptions);
    if (!sharedUnique) {
      fallbackReason = "v3mf.gfx.v1 adapter unavailable in current build";
    } else {
      std::shared_ptr<IGfxHostAdapter> shared(std::move(sharedUnique));
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_activatingBackend = shared;
      }
      std::string sharedErr;
      const bool sharedOk = shared->Activate(callbacks, poolSync, &sharedErr);
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_activatingBackend.reset();
      }
      if (sharedOk && m_v3mfService.load(std::memory_order_acquire) != nullptr) {
        std::shared_ptr<IGfxHostAdapter> previous;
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
        shared->OnServiceRemoved(kV3mfGfxServiceName);
        shared->Deactivate();
        fallbackReason = "v3mf.gfx.v1 revoked during activation";
      } else {
        fallbackReason = sharedErr.empty() ? "v3mf.gfx.v1 activation failed" : sharedErr.c_str();
      }
      return SwitchToLocalFallback(fallbackReason, false, error);
    }
  }

  return SwitchToLocalFallback(fallbackReason, false, error);
}

void ResilientGfxHostAdapter::Deactivate() noexcept {
  m_activated.store(false, std::memory_order_release);
  m_v3mfService.store(nullptr, std::memory_order_release);
  std::shared_ptr<IGfxHostAdapter> oldBackend;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    oldBackend = std::move(m_activeBackend);
  }
  if (oldBackend) {
    oldBackend->Deactivate();
  }
}

void ResilientGfxHostAdapter::OnPresentPre(const GfxFrameContext& frame) noexcept {
  if (auto backend = SnapshotBackend()) backend->OnPresentPre(frame);
}

void ResilientGfxHostAdapter::OnPresentPost(const GfxFrameContext& frame) noexcept {
  if (auto backend = SnapshotBackend()) backend->OnPresentPost(frame);
}

void ResilientGfxHostAdapter::OnResizeBefore(const GfxResizeContext& resize) noexcept {
  if (auto backend = SnapshotBackend()) backend->OnResizeBefore(resize);
}

void ResilientGfxHostAdapter::OnResizeAfter(const GfxResizeContext& resize) noexcept {
  if (auto backend = SnapshotBackend()) backend->OnResizeAfter(resize);
}

void ResilientGfxHostAdapter::OnDeviceLost(void* swapChain, int32_t reasonHr) noexcept {
  if (auto backend = SnapshotBackend()) backend->OnDeviceLost(swapChain, reasonHr);
}

bool ResilientGfxHostAdapter::OnDeviceReset(const GfxFrameContext& newFrame) noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->OnDeviceReset(newFrame) : false;
}

GfxWndProcResult ResilientGfxHostAdapter::OnWndProc(const GfxWndProcEvent& ev) noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->OnWndProc(ev) : GfxWndProcResult{};
}

bool ResilientGfxHostAdapter::OnHotkey(uint32_t vkCode) noexcept {
  auto backend = SnapshotBackend();
  return backend ? backend->OnHotkey(vkCode) : false;
}

void ResilientGfxHostAdapter::OnServiceRemoved(const char* serviceName) noexcept {
  if (!IsGfxServiceName(serviceName)) return;
  m_serviceRevokedCount.fetch_add(1, std::memory_order_relaxed);
  m_v3mfService.store(nullptr, std::memory_order_release);
  std::shared_ptr<IGfxHostAdapter> backend;
  std::shared_ptr<IGfxHostAdapter> activating;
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
    if (backend->BackendKind() == GfxBackendKind::V3mfSharedHost) {
      std::string fallbackErr;
      (void)SwitchToLocalFallback("v3mf.gfx.v1 service revoked", true, &fallbackErr);
    }
  }
}

GfxHostStats ResilientGfxHostAdapter::Stats() const noexcept {
  auto backend = SnapshotBackend();
  GfxHostStats s = backend ? backend->Stats() : GfxHostStats{};
  s.serviceRevokedCount += m_serviceRevokedCount.load(std::memory_order_relaxed);
  s.fallbackCount += m_fallbackCount.load(std::memory_order_relaxed);
  return s;
}

std::unique_ptr<IGfxHostAdapter> CreateGfxHostAdapter(const GfxHostFactoryOptions& options) {
  return std::make_unique<ResilientGfxHostAdapter>(options);
}

}  // namespace v3::gfx

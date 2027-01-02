#include "gfx_host_adapter.h"
#include "../third_party/v3mf/v3mf_gfx.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace v3::gfx;

namespace {

void Require(bool condition, const char* message) {
  if (!condition) {
    std::printf("FAIL: %s\n", message);
    std::exit(1);
  }
}

struct MockLibraryEnv {
  bool failD3d11 = false;
  bool failCompiler = false;
  bool failDwmapi = false;
  std::vector<std::pair<std::wstring, uint32_t>> loadCalls;

  DynamicLibraryLoaderOps MakeOps() {
    DynamicLibraryLoaderOps ops;
    ops.loadLibrary = [this](const wchar_t* name, uint32_t flags) -> void* {
      loadCalls.emplace_back(name ? name : L"", flags);
      if (!name) return nullptr;
      const std::wstring w(name);
      if (w == L"d3d11.dll") return failD3d11 ? nullptr : reinterpret_cast<void*>(0x1001);
      if (w == L"D3DCOMPILER_47.dll") {
        return failCompiler ? nullptr : reinterpret_cast<void*>(0x1002);
      }
      if (w == L"dwmapi.dll") return failDwmapi ? nullptr : reinterpret_cast<void*>(0x1003);
      return nullptr;
    };
    ops.getProcAddress = [](void* mod, const char* sym) -> void* {
      if (!mod || !sym) return nullptr;
      const std::string s(sym);
      if (mod == reinterpret_cast<void*>(0x1001) && s == "D3D11CreateDeviceAndSwapChain") {
        return reinterpret_cast<void*>(0x2001);
      }
      if (mod == reinterpret_cast<void*>(0x1002) && s == "D3DCompile") {
        return reinterpret_cast<void*>(0x2002);
      }
      if (mod == reinterpret_cast<void*>(0x1003) && s == "DwmIsCompositionEnabled") {
        return reinterpret_cast<void*>(0x2003);
      }
      return nullptr;
    };
    return ops;
  }
};

// Mock shared host backend to validate Wave-2 extension point and runtime service revocation.
class MockSharedGfxBackend final : public IGfxHostAdapter {
 public:
  explicit MockSharedGfxBackend(bool failActivate = false) : m_failActivate(failActivate) {}

  GfxBackendKind BackendKind() const noexcept override { return GfxBackendKind::V3mfSharedHost; }
  const char* BackendName() const noexcept override { return "v3mf.gfx.v1"; }
  bool IsActive() const noexcept override { return m_active.load(std::memory_order_acquire); }
  GfxDeviceState DeviceState() const noexcept override {
    return m_state.load(std::memory_order_acquire);
  }
  bool IsVisible() const noexcept override { return m_visible.load(std::memory_order_acquire); }
  void SetVisible(bool visible) noexcept override {
    m_visible.store(visible, std::memory_order_release);
  }
  bool WantCaptureMouse() const noexcept override {
    return m_active.load(std::memory_order_acquire) && m_visible.load(std::memory_order_acquire);
  }
  bool WantCaptureKeyboard() const noexcept override {
    return m_active.load(std::memory_order_acquire) && m_visible.load(std::memory_order_acquire);
  }

  bool Activate(GfxHostCallbacks callbacks, GfxPoolSyncFlags* poolSync,
                std::string* error = nullptr) override {
    if (m_failActivate) {
      if (error) *error = "mock shared activation refused";
      return false;
    }
    m_callbacks = std::move(callbacks);
    m_poolSync = poolSync;
    m_state.store(GfxDeviceState::Ready, std::memory_order_release);
    m_active.store(true, std::memory_order_release);
    return true;
  }

  void Deactivate() noexcept override {
    m_active.store(false, std::memory_order_release);
    m_state.store(GfxDeviceState::ShutDown, std::memory_order_release);
  }

  void OnPresentPre(const GfxFrameContext& frame) noexcept override {
    m_presentPreCalls.fetch_add(1, std::memory_order_relaxed);
    if (m_active.load(std::memory_order_acquire) && m_visible.load(std::memory_order_acquire) &&
        m_callbacks.onNewFrameAndRender) {
      m_callbacks.onNewFrameAndRender(frame);
      m_renderedFrames.fetch_add(1, std::memory_order_relaxed);
    }
  }
  void OnPresentPost(const GfxFrameContext&) noexcept override {
    m_presentPostCalls.fetch_add(1, std::memory_order_relaxed);
  }
  void OnResizeBefore(const GfxResizeContext&) noexcept override {
    m_resizeBeforeCalls.fetch_add(1, std::memory_order_relaxed);
    if (m_callbacks.onReleaseRtv) m_callbacks.onReleaseRtv();
  }
  void OnResizeAfter(const GfxResizeContext&) noexcept override {
    m_resizeAfterCalls.fetch_add(1, std::memory_order_relaxed);
  }
  void OnDeviceLost(void*, int32_t) noexcept override {
    m_deviceLostCount.fetch_add(1, std::memory_order_relaxed);
    if (m_callbacks.onReleaseRtv) m_callbacks.onReleaseRtv();
    if (m_callbacks.onShutdownImGui) m_callbacks.onShutdownImGui();
    if (m_poolSync) m_poolSync->MarkDeviceLost();
    m_state.store(GfxDeviceState::DeviceLost, std::memory_order_release);
  }
  bool OnDeviceReset(const GfxFrameContext& newFrame) noexcept override {
    m_deviceResetCount.fetch_add(1, std::memory_order_relaxed);
    if (m_poolSync) m_poolSync->MarkDeviceReady(newFrame.device);
    m_state.store(GfxDeviceState::Ready, std::memory_order_release);
    return true;
  }
  GfxWndProcResult OnWndProc(const GfxWndProcEvent&) noexcept override { return {}; }
  bool OnHotkey(uint32_t vkCode) noexcept override {
    if (vkCode != kVkInsert) return false;
    m_visible.store(!m_visible.load(std::memory_order_acquire), std::memory_order_release);
    m_hotkeyToggleCount.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  void OnServiceRemoved(const char*) noexcept override {
    m_serviceRevokedCount.fetch_add(1, std::memory_order_relaxed);
  }
  GfxHostStats Stats() const noexcept override {
    GfxHostStats s{};
    s.presentPreCalls = m_presentPreCalls.load(std::memory_order_relaxed);
    s.presentPostCalls = m_presentPostCalls.load(std::memory_order_relaxed);
    s.renderedFrames = m_renderedFrames.load(std::memory_order_relaxed);
    s.resizeBeforeCalls = m_resizeBeforeCalls.load(std::memory_order_relaxed);
    s.resizeAfterCalls = m_resizeAfterCalls.load(std::memory_order_relaxed);
    s.deviceLostCount = m_deviceLostCount.load(std::memory_order_relaxed);
    s.deviceResetCount = m_deviceResetCount.load(std::memory_order_relaxed);
    s.hotkeyToggleCount = m_hotkeyToggleCount.load(std::memory_order_relaxed);
    s.serviceRevokedCount = m_serviceRevokedCount.load(std::memory_order_relaxed);
    return s;
  }

 private:
  bool m_failActivate = false;
  std::atomic<bool> m_active{false};
  std::atomic<bool> m_visible{false};
  std::atomic<GfxDeviceState> m_state{GfxDeviceState::Uninitialized};
  GfxHostCallbacks m_callbacks{};
  GfxPoolSyncFlags* m_poolSync = nullptr;
  std::atomic<uint64_t> m_presentPreCalls{0};
  std::atomic<uint64_t> m_presentPostCalls{0};
  std::atomic<uint64_t> m_renderedFrames{0};
  std::atomic<uint64_t> m_resizeBeforeCalls{0};
  std::atomic<uint64_t> m_resizeAfterCalls{0};
  std::atomic<uint64_t> m_deviceLostCount{0};
  std::atomic<uint64_t> m_deviceResetCount{0};
  std::atomic<uint64_t> m_hotkeyToggleCount{0};
  std::atomic<uint64_t> m_serviceRevokedCount{0};
};

void TestDynamicSystem32Loader() {
  MockLibraryEnv env;
  DynamicGfxLoader loader(env.MakeOps());
  std::string err;
  Require(loader.LoadAll(&err) && err.empty(), "mock dynamic gfx loader loads all 3 DLLs");
  Require(loader.IsD3D11Ready() && loader.IsD3DCompilerReady() && loader.IsDwmapiReady(),
          "d3d11, D3DCOMPILER_47 and dwmapi symbols resolved");
  Require(env.loadCalls.size() == 3, "exactly 3 system graphics DLLs loaded");
  for (const auto& [name, flags] : env.loadCalls) {
    Require(flags == kLoadLibrarySearchSystem32,
            "every dynamic graphics DLL load enforces LOAD_LIBRARY_SEARCH_SYSTEM32");
  }

  // Missing d3d11.dll fails closed.
  MockLibraryEnv missingD3d;
  missingD3d.failD3d11 = true;
  DynamicGfxLoader failLoader(missingD3d.MakeOps());
  Require(!failLoader.LoadAll(&err) && !err.empty(), "missing d3d11.dll must fail activation");

  // Real System32 dynamic resolution on Windows (0 static graphics imports).
#if defined(_WIN32)
  DynamicGfxLoader realLoader(MakeSystem32LibraryLoaderOps());
  std::string realErr;
  Require(realLoader.LoadAll(&realErr),
          "real System32 dynamic loader resolves d3d11.dll without static imports");
  Require(realLoader.IsD3D11Ready() && realLoader.IsDwmapiReady(),
          "real System32 d3d11.dll and dwmapi.dll entry points resolved");
  Require(realLoader.Status().d3d11Flags == kLoadLibrarySearchSystem32 &&
              realLoader.Status().d3dCompilerFlags == kLoadLibrarySearchSystem32 &&
              realLoader.Status().dwmapiFlags == kLoadLibrarySearchSystem32,
          "real loader records LOAD_LIBRARY_SEARCH_SYSTEM32 flag");
#endif
}

void TestHiddenZeroFrameAndTransition() {
  MockLibraryEnv env;
  GfxPoolSyncFlags poolSync;
  int initCalls = 0, renderCalls = 0, hiddenTransitions = 0;

  LocalDxgiGfxConfig cfg;
  cfg.libraryLoaderOps = env.MakeOps();
  cfg.initialVisible = false;
  LocalDxgiGfxAdapter adapter(cfg);

  GfxHostCallbacks cb;
  cb.onInitDevice = [&](const GfxFrameContext&) {
    ++initCalls;
    return true;
  };
  cb.onNewFrameAndRender = [&](const GfxFrameContext&) { ++renderCalls; };
  cb.onHiddenTransition = [&]() { ++hiddenTransitions; };

  std::string err;
  Require(adapter.Activate(cb, &poolSync, &err), "local adapter activates");
  Require(adapter.IsActive(), "adapter reports active after Activate");

  GfxFrameContext frame{};
  frame.swapChain = reinterpret_cast<void*>(0x3001);
  frame.device = reinterpret_cast<void*>(0x4001);
  frame.deviceContext = reinterpret_cast<void*>(0x5001);
  frame.hwnd = reinterpret_cast<void*>(0x6001);

  for (int i = 0; i < 64; ++i) {
    adapter.OnPresentPre(frame);
    adapter.OnPresentPost(frame);
  }
  Require(initCalls == 1, "device initializes once on first present");
  Require(renderCalls == 0, "hidden overlay performs zero NewFrame/RenderDrawData calls");
  Require(hiddenTransitions == 0, "steady-state hidden overlay triggers no transition cleanup");
  Require(adapter.Stats().hiddenFramesSkipped == 64, "all hidden frames accounted for");
  Require(poolSync.deviceReadyForPool.load() && poolSync.activeDevice.load() == frame.device,
          "healthy device marks pool ready");

  // DXGI_PRESENT_TEST frame is skipped even when visible.
  adapter.SetVisible(true);
  GfxFrameContext testFrame = frame;
  testFrame.presentFlags = kDxgiPresentTest;
  adapter.OnPresentPre(testFrame);
  Require(renderCalls == 0 && adapter.Stats().presentTestSkipped == 1,
          "DXGI_PRESENT_TEST skips ImGui frame rendering");

  // Visible frames render normally.
  adapter.OnPresentPre(frame);
  adapter.OnPresentPre(frame);
  Require(renderCalls == 2, "visible frames invoke NewFrame/RenderDrawData");

  // Transition visible -> hidden triggers cleanup exactly once, then steady zero work.
  adapter.SetVisible(false);
  adapter.OnPresentPre(frame);
  adapter.OnPresentPre(frame);
  adapter.OnPresentPre(frame);
  Require(hiddenTransitions == 1, "visible->hidden transition cleanup runs exactly once");
  Require(renderCalls == 2, "subsequent hidden frames perform zero rendering");
}

void TestResizeReleaseOrderAndDeviceLoss() {
  MockLibraryEnv env;
  GfxPoolSyncFlags poolSync;
  std::vector<std::string> events;

  LocalDxgiGfxConfig cfg;
  cfg.libraryLoaderOps = env.MakeOps();
  cfg.initialVisible = true;
  LocalDxgiGfxAdapter adapter(cfg);

  GfxHostCallbacks cb;
  cb.onInitDevice = [&](const GfxFrameContext&) {
    events.push_back("init");
    return true;
  };
  cb.onReleaseRtv = [&]() { events.push_back("release_rtv"); };
  cb.onShutdownImGui = [&]() { events.push_back("shutdown_imgui"); };
  cb.onNewFrameAndRender = [&](const GfxFrameContext&) { events.push_back("render"); };

  Require(adapter.Activate(cb, &poolSync), "adapter activates for resize test");

  void* swap1 = reinterpret_cast<void*>(0xA001);
  void* swapOther = reinterpret_cast<void*>(0xA002);
  void* dev1 = reinterpret_cast<void*>(0xB001);
  GfxFrameContext frame{swap1, dev1, reinterpret_cast<void*>(0xC001),
                        reinterpret_cast<void*>(0xD001), 0, 1920, 1080, 0};

  adapter.OnPresentPre(frame);
  Require(!adapter.IsRtvReleased(), "RTV becomes live after visible render");

  // Unrelated swapchain resize must be ignored.
  GfxResizeContext otherResize{swapOther, 2, 800, 600, 0, 0, 0};
  adapter.OnResizeBefore(otherResize);
  Require(adapter.DeviceState() == GfxDeviceState::Ready && !adapter.IsRtvReleased(),
          "unrelated swapchain ResizeBuffers does not release main RTV");

  // Matching swapchain resize must release RTV immediately BEFORE ResizeBuffers completes.
  GfxResizeContext mainResize{swap1, 2, 2560, 1440, 0, 0, 0};
  adapter.OnResizeBefore(mainResize);
  Require(adapter.IsRtvReleased() && adapter.DeviceState() == GfxDeviceState::Resizing,
          "ResizeBuffersBefore immediately releases RTV and enters Resizing state");

  // Present arriving mid-resize must not render against released RTV.
  const size_t eventsBeforeMidPresent = events.size();
  adapter.OnPresentPre(frame);
  Require(events.size() == eventsBeforeMidPresent, "no rendering while ResizeBuffers is in flight");

  adapter.OnResizeAfter(mainResize);
  Require(adapter.DeviceState() == GfxDeviceState::Ready, "ResizeAfter S_OK restores Ready state");

  adapter.OnPresentPre(frame);
  Require(events.size() == 4 && events[0] == "init" && events[1] == "render" &&
              events[2] == "release_rtv" && events[3] == "render",
          "strict Resize ordering: init -> render -> release_rtv -> render");

  // Non-DeviceLost negative HRESULT (e.g. DXGI_ERROR_WAS_STILL_DRAWING / DXGI_ERROR_INVALID_CALL)
  // MUST leave Resizing and recover Ready so rendering never deadlocks permanently.
  constexpr int32_t kDxgiErrorWasStillDrawing = static_cast<int32_t>(0x887A000Au);
  constexpr int32_t kDxgiErrorInvalidCall = static_cast<int32_t>(0x887A0001u);
  for (int32_t nonFatalHr : {kDxgiErrorWasStillDrawing, kDxgiErrorInvalidCall}) {
    GfxResizeContext failResize = mainResize;
    failResize.resizeResult = nonFatalHr;
    const size_t beforeCount = events.size();
    adapter.OnResizeBefore(failResize);
    Require(adapter.DeviceState() == GfxDeviceState::Resizing && adapter.IsRtvReleased(),
            "ResizeBefore enters Resizing before non-fatal ResizeBuffers failure");
    adapter.OnResizeAfter(failResize);
    Require(adapter.DeviceState() == GfxDeviceState::Ready,
            "non-DeviceLost negative ResizeBuffers HRESULT recovers Ready instead of stalling");
    Require(poolSync.deviceReadyForPool.load() && !poolSync.nativePoolResetPending.load(),
            "non-DeviceLost ResizeBuffers error does not falsely trigger device lost");
    adapter.OnPresentPre(frame);
    Require(events.size() == beforeCount + 2 && events[beforeCount] == "release_rtv" &&
                events[beforeCount + 1] == "render",
            "rendering resumes cleanly after non-DeviceLost ResizeBuffers error");
  }

  // ResizeAfter returning DXGI_ERROR_DEVICE_RESET triggers DeviceLost immediately.
  GfxResizeContext lostResize = mainResize;
  lostResize.resizeResult = kDxgiErrorDeviceReset;
  adapter.OnResizeBefore(lostResize);
  adapter.OnResizeAfter(lostResize);
  Require(adapter.DeviceState() == GfxDeviceState::DeviceLost,
          "DXGI_ERROR_DEVICE_RESET from ResizeAfter transitions to DeviceLost");
  Require(!poolSync.deviceReadyForPool.load() && poolSync.nativePoolResetPending.load() &&
              poolSync.nativePoolDeviceChanged.load() && poolSync.needUiResync.load() &&
              poolSync.activeDevice.load() == nullptr,
          "DeviceLost from Resize sets all 4 pool sync flags and clears activeDevice");
}

void TestDeviceLostToRebuildAndDeadDeviceRejection() {
  MockLibraryEnv env;
  GfxPoolSyncFlags poolSync;
  std::vector<std::string> seq;
  void* swap1 = reinterpret_cast<void*>(0x3101);
  void* swap2 = reinterpret_cast<void*>(0x3102);
  void* dev1 = reinterpret_cast<void*>(0x4101);
  void* devAlreadyRemoved = reinterpret_cast<void*>(0x4102);
  void* dev2 = reinterpret_cast<void*>(0x4103);

  LocalDxgiGfxConfig cfg;
  cfg.libraryLoaderOps = env.MakeOps();
  cfg.initialVisible = true;
  LocalDxgiGfxAdapter adapter(cfg);
  GfxHostCallbacks cb;
  cb.onInitDevice = [&](const GfxFrameContext& f) {
    seq.push_back(f.device == dev1 ? "init_dev1" : "init_dev2");
    return true;
  };
  cb.onReleaseRtv = [&]() { seq.push_back("release_rtv"); };
  cb.onShutdownImGui = [&]() { seq.push_back("shutdown_imgui"); };
  cb.onNewFrameAndRender = [&](const GfxFrameContext&) { seq.push_back("render"); };
  cb.isDeviceRemoved = [&](void* dev) { return dev == devAlreadyRemoved; };

  Require(adapter.Activate(cb, &poolSync), "adapter activates for DeviceLost test");

  GfxFrameContext f1{swap1, dev1, reinterpret_cast<void*>(0x5101), reinterpret_cast<void*>(0x6101),
                     0, 1280, 720, 0};
  adapter.OnPresentPre(f1);
  Require(poolSync.deviceReadyForPool.load() && poolSync.activeDevice.load() == dev1,
          "initial device ready");

  // Simulate DXGI_ERROR_DEVICE_REMOVED returned by Present.
  f1.presentResult = kDxgiErrorDeviceRemoved;
  adapter.OnPresentPost(f1);
  Require(adapter.DeviceState() == GfxDeviceState::DeviceLost,
          "DXGI_ERROR_DEVICE_REMOVED transitions to DeviceLost");
  Require(!poolSync.deviceReadyForPool.load(), "deviceReadyForPool=false on DeviceLost");
  Require(poolSync.nativePoolResetPending.load(), "nativePoolResetPending=true on DeviceLost");
  Require(poolSync.nativePoolDeviceChanged.load(), "nativePoolDeviceChanged=true on DeviceLost");
  Require(poolSync.needUiResync.load(), "needUiResync=true on DeviceLost");
  Require(poolSync.activeDevice.load() == nullptr, "activeDevice cleared on DeviceLost");

  // Verify release_rtv happened strictly before shutdown_imgui.
  Require(seq.size() == 4 && seq[2] == "release_rtv" && seq[3] == "shutdown_imgui",
          "DeviceLost releases RTV before shutting down ImGui");

  // Attempt to reuse the dead device dev1: MUST be rejected.
  f1.presentResult = 0;
  Require(!adapter.OnDeviceReset(f1), "OnDeviceReset must reject dead device reuse");
  adapter.OnPresentPre(f1);
  Require(adapter.DeviceState() == GfxDeviceState::DeviceLost &&
              !poolSync.deviceReadyForPool.load() &&
              adapter.Stats().deadDeviceRejectedCount >= 2,
          "dead device never becomes ready or renders");

  // Attempt to reset onto another device whose GetDeviceRemovedReason failed: MUST be rejected.
  GfxFrameContext fBad{swap2, devAlreadyRemoved, reinterpret_cast<void*>(0x5102),
                       reinterpret_cast<void*>(0x6101), 0, 1280, 720, 0};
  Require(!adapter.OnDeviceReset(fBad), "OnDeviceReset must reject already-removed device");
  Require(!poolSync.deviceReadyForPool.load(), "failed reset keeps pool unready");

  // Rebuild onto a fresh healthy device dev2.
  GfxFrameContext f2{swap2, dev2, reinterpret_cast<void*>(0x5103), reinterpret_cast<void*>(0x6101),
                     0, 1280, 720, 0};
  Require(adapter.OnDeviceReset(f2), "OnDeviceReset succeeds on fresh healthy device");
  Require(adapter.DeviceState() == GfxDeviceState::Ready, "state returns to Ready after rebuild");
  Require(poolSync.deviceReadyForPool.load() && poolSync.activeDevice.load() == dev2,
          "fresh healthy device publishes activeDevice and deviceReadyForPool=true");
  // ResetPending/DeviceChanged/NeedUiResync MUST stay true for render/UI threads to consume.
  Require(poolSync.nativePoolResetPending.load() && poolSync.nativePoolDeviceChanged.load() &&
              poolSync.needUiResync.load(),
          "cross-thread reset flags remain set until render/UI threads consume them");

  adapter.OnPresentPre(f2);
  Require(adapter.Stats().renderedFrames == 2 && adapter.Stats().deviceResetCount == 1,
          "fresh healthy device resumes rendering");

  // Explicit OnDeviceReset on the SAME live healthy device must still release RTV + shutdown ImGui
  // before calling onInitDevice again (zero duplicate initialization leak).
  const size_t beforeSameReset = seq.size();
  Require(adapter.OnDeviceReset(f2), "explicit same-device OnDeviceReset succeeds");
  Require(seq.size() == beforeSameReset + 3 && seq[beforeSameReset] == "release_rtv" &&
              seq[beforeSameReset + 1] == "shutdown_imgui" &&
              seq[beforeSameReset + 2] == "init_dev2",
          "same-device OnDeviceReset strictly runs release_rtv -> shutdown_imgui -> init");
  Require(adapter.DeviceState() == GfxDeviceState::Ready && poolSync.deviceReadyForPool.load() &&
              poolSync.activeDevice.load() == dev2,
          "same-device OnDeviceReset restores Ready state and activeDevice");
}

void TestHotkeyAndInputCaptureArbitration() {
  MockLibraryEnv env;
  GfxPoolSyncFlags poolSync;
  bool imguiWantsMouse = true;
  bool imguiWantsKeyboard = true;
  int visibilityEvents = 0;
  bool lastVisible = false;
  int forwardedEvents = 0;

  LocalDxgiGfxConfig cfg;
  cfg.libraryLoaderOps = env.MakeOps();
  cfg.initialVisible = false;
  LocalDxgiGfxAdapter adapter(cfg);

  GfxHostCallbacks cb;
  cb.onInitDevice = [](const GfxFrameContext&) { return true; };
  cb.queryWantCaptureMouse = [&]() { return imguiWantsMouse; };
  cb.queryWantCaptureKeyboard = [&]() { return imguiWantsKeyboard; };
  cb.onForwardImGuiInput = [&](const GfxWndProcEvent&) {
    ++forwardedEvents;
    return false;
  };
  cb.onVisibilityChanged = [&](bool v) {
    ++visibilityEvents;
    lastVisible = v;
  };

  Require(adapter.Activate(cb, &poolSync), "adapter activates for input arbitration test");

  GfxFrameContext frame{reinterpret_cast<void*>(0x7001), reinterpret_cast<void*>(0x8001),
                        reinterpret_cast<void*>(0x9001), reinterpret_cast<void*>(0xA001),
                        0, 1920, 1080, 0};
  adapter.OnPresentPre(frame);

  // While hidden, ImGui MUST NOT capture mouse or keyboard even if io flags are true.
  Require(!adapter.WantCaptureMouse() && !adapter.WantCaptureKeyboard(),
          "hidden overlay never reports mouse/keyboard capture");
  auto mouseRes = adapter.OnWndProc({frame.hwnd, kWmMouseFirst + 1u, 0, 0});
  auto keyRes = adapter.OnWndProc({frame.hwnd, kWmChar, 'A', 0});
  Require(!mouseRes.handled && !keyRes.handled, "hidden overlay never swallows game input");

  // VK_INSERT via WndProc toggles overlay visible and consumes the hotkey.
  auto hkRes = adapter.OnWndProc({frame.hwnd, kWmKeyDown, kVkInsert, 0});
  Require(hkRes.handled && hkRes.hotkeyToggled && adapter.IsVisible() && visibilityEvents == 1 &&
              lastVisible,
          "VK_INSERT toggles visibility on and consumes event");

  // Unrelated hotkey code is ignored.
  Require(!adapter.OnHotkey(0x70u), "non-configured hotkey code does not toggle");

  // Visible + ImGui wants capture => mouse and keyboard messages intercepted.
  Require(adapter.WantCaptureMouse() && adapter.WantCaptureKeyboard(),
          "visible Ready overlay delegates capture query to ImGui");
  mouseRes = adapter.OnWndProc({frame.hwnd, kWmMouseFirst + 1u, 0, 0});
  keyRes = adapter.OnWndProc({frame.hwnd, kWmChar, 'B', 0});
  Require(mouseRes.handled && keyRes.handled && adapter.Stats().mouseCapturedCount == 1 &&
              adapter.Stats().keyboardCapturedCount == 1,
          "visible overlay intercepts mouse/keyboard when ImGui requests capture");

  // Visible + ImGui does not want capture => game receives input.
  imguiWantsMouse = false;
  imguiWantsKeyboard = false;
  mouseRes = adapter.OnWndProc({frame.hwnd, kWmMouseFirst + 1u, 0, 0});
  keyRes = adapter.OnWndProc({frame.hwnd, kWmKeyDown, 'W', 0});
  Require(!mouseRes.handled && !keyRes.handled,
          "visible overlay passes input through when ImGui does not capture");

  // During ResizeBuffers or DeviceLost, capture must fail open (never swallow game input).
  imguiWantsMouse = true;
  imguiWantsKeyboard = true;
  adapter.OnResizeBefore({frame.swapChain, 2, 1280, 720, 0, 0, 0});
  Require(!adapter.WantCaptureMouse() && !adapter.WantCaptureKeyboard(),
          "Resizing state never captures input");
  adapter.OnDeviceLost(frame.swapChain, kDxgiErrorDeviceRemoved);
  Require(!adapter.WantCaptureMouse() && !adapter.WantCaptureKeyboard(),
          "DeviceLost state never captures input");
  Require(forwardedEvents > 0, "ImGui Win32 handler receives forwarded messages while Ready");

  // Direct OnHotkey toggles visibility off.
  Require(adapter.OnHotkey(kVkInsert) && !adapter.IsVisible() && visibilityEvents == 2 &&
              !lastVisible,
          "direct OnHotkey(VK_INSERT) toggles visibility off");
}

void TestServiceAbsenceAndRuntimeRevocationFallback() {
  MockLibraryEnv env;
  GfxPoolSyncFlags poolSync;
  std::string lastFallback;

  // Case 1: Service absent -> automatic fallback to LocalDxgiGfxAdapter.
  {
    GfxHostFactoryOptions opt;
    opt.preferV3mfGfxService = true;
    opt.hasGfxCapability = true;
    opt.v3mfGfxService = nullptr;
    opt.localConfig.libraryLoaderOps = env.MakeOps();

    ResilientGfxHostAdapter facade(opt);
    GfxHostCallbacks cb;
    cb.onBackendFallback = [&](const char* reason) { lastFallback = reason ? reason : ""; };
    Require(facade.Activate(cb, &poolSync), "facade activates via fallback when service is absent");
    Require(facade.BackendKind() == GfxBackendKind::LocalDxgi && facade.IsUsingFallback(),
            "absent v3mf.gfx.v1 selects LocalDxgiGfxAdapter");
    Require(!lastFallback.empty() && facade.Stats().fallbackCount == 1,
            "fallback reason and count recorded");
  }

  // Case 2: Invalid V3MF_Gfx table (bad struct_size / abi_version / null callback)
  // gracefully returns nullptr from CreateV3mfGfxHostAdapter and falls back locally.
  {
    V3MF_Gfx invalidSvc{};
    invalidSvc.struct_size = sizeof(V3MF_Gfx) - 8u;
    invalidSvc.abi_version = V3MF_GFX_VERSION;

    GfxHostFactoryOptions opt;
    opt.preferV3mfGfxService = true;
    opt.hasGfxCapability = true;
    opt.v3mfGfxService = &invalidSvc;
    opt.localConfig.libraryLoaderOps = env.MakeOps();
    Require(CreateV3mfGfxHostAdapter(opt) == nullptr,
            "invalid V3MF_Gfx table returns nullptr from CreateV3mfGfxHostAdapter");
    auto adapter = CreateGfxHostAdapter(opt);
    Require(adapter->Activate({}, &poolSync), "CreateGfxHostAdapter falls back on invalid V3MF_Gfx");
    Require(adapter->BackendKind() == GfxBackendKind::LocalDxgi,
            "invalid V3MF_Gfx table selects LocalDxgiGfxAdapter fallback");
  }

  // Case 3: Shared backend active -> runtime V3MF_EVENT_SERVICE_REMOVED("v3mf.gfx.v1") ->
  // clears borrowed pointer, releases RTV/ImGui, sets all 4 pool reset flags, switches to LocalDxgi.
  {
    GfxHostFactoryOptions opt;
    opt.preferV3mfGfxService = true;
    opt.hasGfxCapability = true;
    opt.v3mfGfxService = reinterpret_cast<const void*>(0xBEEF);
    opt.localConfig.libraryLoaderOps = env.MakeOps();
    opt.customSharedBackendFactory = [](const GfxHostFactoryOptions&) {
      return std::make_unique<MockSharedGfxBackend>(false);
    };

    GfxPoolSyncFlags revokeSync;
    int rtvReleased = 0, imguiShutdown = 0, rendered = 0;
    lastFallback.clear();
    ResilientGfxHostAdapter facade(opt);
    GfxHostCallbacks cb;
    cb.onInitDevice = [](const GfxFrameContext&) { return true; };
    cb.onReleaseRtv = [&]() { ++rtvReleased; };
    cb.onShutdownImGui = [&]() { ++imguiShutdown; };
    cb.onNewFrameAndRender = [&](const GfxFrameContext&) { ++rendered; };
    cb.onBackendFallback = [&](const char* reason) { lastFallback = reason ? reason : ""; };

    Require(facade.Activate(cb, &revokeSync), "facade activates shared backend");
    Require(facade.BackendKind() == GfxBackendKind::V3mfSharedHost && !facade.IsUsingFallback(),
            "shared backend active before revocation");
    Require(facade.BorrowedV3mfService() == opt.v3mfGfxService, "borrowed pointer tracked");

    facade.OnHotkey(kVkInsert);
    Require(facade.IsVisible(), "overlay toggled visible on shared backend");

    // Unrelated service removal must not trigger fallback.
    facade.OnServiceRemoved("v3perf.session.v1");
    Require(facade.BackendKind() == GfxBackendKind::V3mfSharedHost &&
                facade.BorrowedV3mfService() == opt.v3mfGfxService,
            "unrelated service removal ignored");

    // Revoke v3mf.gfx.v1 using mixed/upper case to verify ASCII case-insensitive matching.
    facade.OnServiceRemoved("V3MF.GFX.V1");
    Require(facade.BorrowedV3mfService() == nullptr,
            "service revocation atomically clears borrowed pointer");
    Require(facade.BackendKind() == GfxBackendKind::LocalDxgi && facade.IsUsingFallback(),
            "service revocation seamlessly falls back to LocalDxgiGfxAdapter");
    Require(facade.IsVisible(), "visibility preserved across service revocation fallback");
    Require(rtvReleased >= 1 && imguiShutdown >= 1,
            "service revocation tears down old RTV and ImGui state");
    Require(!revokeSync.deviceReadyForPool.load() && revokeSync.nativePoolResetPending.load() &&
                revokeSync.nativePoolDeviceChanged.load() && revokeSync.needUiResync.load(),
            "service revocation marks pool for safe reset");
    Require(facade.Stats().serviceRevokedCount >= 1 && facade.Stats().fallbackCount == 1,
            "service revocation and fallback counters incremented");

    // Local fallback can immediately initialize and render on a healthy device.
    GfxFrameContext fresh{reinterpret_cast<void*>(0x9101), reinterpret_cast<void*>(0x9201),
                          reinterpret_cast<void*>(0x9301), reinterpret_cast<void*>(0x9401),
                          0, 1920, 1080, 0};
    facade.OnPresentPre(fresh);
    Require(rendered == 1 && facade.DeviceState() == GfxDeviceState::Ready,
            "local fallback backend renders normally after service revocation");
  }
}

void TestConcurrentServiceRevocationStress() {
  MockLibraryEnv env;
  GfxPoolSyncFlags poolSync;
  std::atomic<uint64_t> renderCalls{0};
  std::atomic<uint64_t> fallbackCallbacks{0};

  GfxHostFactoryOptions opt;
  opt.preferV3mfGfxService = true;
  opt.hasGfxCapability = true;
  opt.v3mfGfxService = reinterpret_cast<const void*>(0xFEED);
  opt.localConfig.libraryLoaderOps = env.MakeOps();
  opt.customSharedBackendFactory = [](const GfxHostFactoryOptions&) {
    return std::make_unique<MockSharedGfxBackend>(false);
  };

  ResilientGfxHostAdapter facade(opt);
  GfxHostCallbacks cb;
  cb.onInitDevice = [](const GfxFrameContext&) { return true; };
  cb.onNewFrameAndRender = [&](const GfxFrameContext&) {
    renderCalls.fetch_add(1, std::memory_order_relaxed);
  };
  cb.queryWantCaptureMouse = []() { return false; };
  cb.queryWantCaptureKeyboard = []() { return false; };
  cb.onBackendFallback = [&](const char*) {
    fallbackCallbacks.fetch_add(1, std::memory_order_relaxed);
  };

  Require(facade.Activate(cb, &poolSync), "stress facade activates shared backend");
  Require(facade.OnHotkey(kVkInsert) && facade.IsVisible(),
          "stress facade toggled visible before concurrent loop");

  std::atomic<bool> stop{false};
  std::atomic<bool> readyToRevoke{false};
  std::atomic<bool> revoked{false};
  GfxFrameContext frame{reinterpret_cast<void*>(0xAA01), reinterpret_cast<void*>(0xBB01),
                        reinterpret_cast<void*>(0xCC01), reinterpret_cast<void*>(0xDD01),
                        0, 1920, 1080, 0};

  std::thread dxgiThread([&]() {
    int postRevokeFrames = 0;
    for (int i = 0; i < 200000; ++i) {
      if (i == 200) readyToRevoke.store(true, std::memory_order_release);
      facade.OnPresentPre(frame);
      facade.OnPresentPost(frame);
      if ((i % 250) == 0) {
        facade.OnResizeBefore({frame.swapChain, 2, 1920, 1080, 0, 0, 0});
        facade.OnResizeAfter({frame.swapChain, 2, 1920, 1080, 0, 0, 0});
      }
      (void)facade.Stats();
      if (revoked.load(std::memory_order_acquire) && ++postRevokeFrames >= 500) {
        break;
      }
    }
    stop.store(true, std::memory_order_release);
  });

  std::thread uiThread([&]() {
    while (!stop.load(std::memory_order_acquire)) {
      (void)facade.WantCaptureMouse();
      (void)facade.WantCaptureKeyboard();
      (void)facade.OnWndProc({frame.hwnd, kWmMouseFirst, 0, 0});
      (void)facade.LastFallbackReason();
    }
  });

  while (!readyToRevoke.load(std::memory_order_acquire)) {
    std::this_thread::yield();
  }
  facade.OnServiceRemoved("V3mf.Gfx.V1");
  facade.OnServiceRemoved("v3mf.gfx.v1");  // duplicate revocation while already on fallback
  revoked.store(true, std::memory_order_release);

  dxgiThread.join();
  uiThread.join();

  Require(facade.BorrowedV3mfService() == nullptr, "concurrent revocation clears service pointer");
  Require(facade.BackendKind() == GfxBackendKind::LocalDxgi && facade.IsUsingFallback(),
          "concurrent revocation lands cleanly on LocalDxgiGfxAdapter");
  Require(fallbackCallbacks.load() == 1 && facade.Stats().fallbackCount == 1,
          "duplicate concurrent revocations switch fallback exactly once");
  Require(renderCalls.load() > 0, "rendering proceeds safely across live backend swap");
}

// Simulated official C-ABI v3mf.gfx.v1 service host for Wave-2 Path-A verification.
struct FakeV3mfGfxHost {
  static FakeV3mfGfxHost* s_current;

  std::mutex mu;
  v3mf_gfx_present_fn presentPreFn = nullptr;
  void* presentPreUser = nullptr;
  v3mf_gfx_present_fn presentPostFn = nullptr;
  void* presentPostUser = nullptr;
  v3mf_gfx_resize_fn resizeFn = nullptr;
  void* resizeUser = nullptr;
  v3mf_gfx_device_fn deviceFn = nullptr;
  void* deviceUser = nullptr;
  v3mf_gfx_wndproc_fn wndprocFn = nullptr;
  void* wndprocUser = nullptr;
  v3mf_gfx_hotkey_fn hotkeyFn = nullptr;
  void* hotkeyUser = nullptr;
  uint32_t hotkeyVk = 0;
  uint32_t hotkeyMods = 0;

  int failOnSubscribeStep = 0;  // 1..6 to inject failure at step N
  int failReturnCode = V3MF_EPERM;
  int subscribeStepCounter = 0;
  int revokeOnSubscribeStep = 0;
  std::function<void()> onMidActivateRevoke;
  std::atomic<int> activeSubscriptions{0};
  std::atomic<int> unsubscribeCalls{0};
  std::atomic<int> isActiveCalls{0};
  std::atomic<int> callsAfterRevoke{0};
  std::atomic<bool> revoked{false};

  V3MF_Gfx table{};

  FakeV3mfGfxHost() {
    table.struct_size = sizeof(V3MF_Gfx);
    table.abi_version = V3MF_GFX_VERSION;
    table.subscribe_present = &SubPresent;
    table.unsubscribe_present = &UnsubPresent;
    table.subscribe_resize = &SubResize;
    table.unsubscribe_resize = &UnsubResize;
    table.subscribe_device_reset = &SubDeviceReset;
    table.unsubscribe_device_reset = &UnsubDeviceReset;
    table.subscribe_wndproc = &SubWndProc;
    table.unsubscribe_wndproc = &UnsubWndProc;
    table.register_hotkey = &RegHotkey;
    table.unregister_hotkey = &UnregHotkey;
    table.is_active = &HostIsActive;
  }

  void Bind() { s_current = this; }
  void Unbind() {
    if (s_current == this) s_current = nullptr;
  }

  static int CheckRevoked(FakeV3mfGfxHost* h) {
    if (h->revoked.load(std::memory_order_acquire)) {
      h->callsAfterRevoke.fetch_add(1, std::memory_order_relaxed);
      return 1;
    }
    return 0;
  }

  static int SubPresent(v3mf_gfx_present_fn fn, void* user, int32_t, uint32_t phase) {
    auto* h = s_current;
    if (!h || !fn) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    std::lock_guard<std::mutex> lock(h->mu);
    if (++h->subscribeStepCounter == h->failOnSubscribeStep) return h->failReturnCode;
    if (phase == V3MF_GFX_PHASE_PRE) {
      h->presentPreFn = fn;
      h->presentPreUser = user;
    } else if (phase == V3MF_GFX_PHASE_POST) {
      h->presentPostFn = fn;
      h->presentPostUser = user;
    } else {
      return V3MF_EARG;
    }
    h->activeSubscriptions.fetch_add(1, std::memory_order_relaxed);
    return V3MF_OK;
  }

  static int UnsubPresent(v3mf_gfx_present_fn fn, void* user) {
    auto* h = s_current;
    if (!h) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    std::lock_guard<std::mutex> lock(h->mu);
    if (h->presentPreFn == fn && h->presentPreUser == user) {
      h->presentPreFn = nullptr;
      h->presentPreUser = nullptr;
      h->activeSubscriptions.fetch_sub(1, std::memory_order_relaxed);
      h->unsubscribeCalls.fetch_add(1, std::memory_order_relaxed);
      return V3MF_OK;
    }
    if (h->presentPostFn == fn && h->presentPostUser == user) {
      h->presentPostFn = nullptr;
      h->presentPostUser = nullptr;
      h->activeSubscriptions.fetch_sub(1, std::memory_order_relaxed);
      h->unsubscribeCalls.fetch_add(1, std::memory_order_relaxed);
      return V3MF_OK;
    }
    return V3MF_ENOTFOUND;
  }

  static int SubResize(v3mf_gfx_resize_fn fn, void* user) {
    auto* h = s_current;
    if (!h || !fn) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    std::function<void()> midHook;
    {
      std::lock_guard<std::mutex> lock(h->mu);
      const int step = ++h->subscribeStepCounter;
      if (step == h->failOnSubscribeStep) return h->failReturnCode;
      h->resizeFn = fn;
      h->resizeUser = user;
      h->activeSubscriptions.fetch_add(1, std::memory_order_relaxed);
      if (step == h->revokeOnSubscribeStep && h->onMidActivateRevoke) {
        midHook = h->onMidActivateRevoke;
      }
    }
    if (midHook) {
      h->revoked.store(true, std::memory_order_release);
      midHook();
    }
    return V3MF_OK;
  }

  static int UnsubResize(v3mf_gfx_resize_fn fn, void* user) {
    auto* h = s_current;
    if (!h) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    std::lock_guard<std::mutex> lock(h->mu);
    if (h->resizeFn == fn && h->resizeUser == user) {
      h->resizeFn = nullptr;
      h->resizeUser = nullptr;
      h->activeSubscriptions.fetch_sub(1, std::memory_order_relaxed);
      h->unsubscribeCalls.fetch_add(1, std::memory_order_relaxed);
      return V3MF_OK;
    }
    return V3MF_ENOTFOUND;
  }

  static int SubDeviceReset(v3mf_gfx_device_fn fn, void* user) {
    auto* h = s_current;
    if (!h || !fn) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    std::lock_guard<std::mutex> lock(h->mu);
    if (++h->subscribeStepCounter == h->failOnSubscribeStep) return h->failReturnCode;
    h->deviceFn = fn;
    h->deviceUser = user;
    h->activeSubscriptions.fetch_add(1, std::memory_order_relaxed);
    return V3MF_OK;
  }

  static int UnsubDeviceReset(v3mf_gfx_device_fn fn, void* user) {
    auto* h = s_current;
    if (!h) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    std::lock_guard<std::mutex> lock(h->mu);
    if (h->deviceFn == fn && h->deviceUser == user) {
      h->deviceFn = nullptr;
      h->deviceUser = nullptr;
      h->activeSubscriptions.fetch_sub(1, std::memory_order_relaxed);
      h->unsubscribeCalls.fetch_add(1, std::memory_order_relaxed);
      return V3MF_OK;
    }
    return V3MF_ENOTFOUND;
  }

  static int SubWndProc(v3mf_gfx_wndproc_fn fn, void* user, int32_t) {
    auto* h = s_current;
    if (!h || !fn) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    std::lock_guard<std::mutex> lock(h->mu);
    if (++h->subscribeStepCounter == h->failOnSubscribeStep) return h->failReturnCode;
    h->wndprocFn = fn;
    h->wndprocUser = user;
    h->activeSubscriptions.fetch_add(1, std::memory_order_relaxed);
    return V3MF_OK;
  }

  static int UnsubWndProc(v3mf_gfx_wndproc_fn fn, void* user) {
    auto* h = s_current;
    if (!h) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    std::lock_guard<std::mutex> lock(h->mu);
    if (h->wndprocFn == fn && h->wndprocUser == user) {
      h->wndprocFn = nullptr;
      h->wndprocUser = nullptr;
      h->activeSubscriptions.fetch_sub(1, std::memory_order_relaxed);
      h->unsubscribeCalls.fetch_add(1, std::memory_order_relaxed);
      return V3MF_OK;
    }
    return V3MF_ENOTFOUND;
  }

  static int RegHotkey(uint32_t vk, uint32_t mods, v3mf_gfx_hotkey_fn fn, void* user) {
    auto* h = s_current;
    if (!h || !fn) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    std::lock_guard<std::mutex> lock(h->mu);
    if (++h->subscribeStepCounter == h->failOnSubscribeStep) return h->failReturnCode;
    h->hotkeyVk = vk;
    h->hotkeyMods = mods;
    h->hotkeyFn = fn;
    h->hotkeyUser = user;
    h->activeSubscriptions.fetch_add(1, std::memory_order_relaxed);
    return V3MF_OK;
  }

  static int UnregHotkey(uint32_t vk, uint32_t mods, v3mf_gfx_hotkey_fn fn, void* user) {
    auto* h = s_current;
    if (!h) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    std::lock_guard<std::mutex> lock(h->mu);
    if (h->hotkeyFn == fn && h->hotkeyUser == user && h->hotkeyVk == vk && h->hotkeyMods == mods) {
      h->hotkeyFn = nullptr;
      h->hotkeyUser = nullptr;
      h->activeSubscriptions.fetch_sub(1, std::memory_order_relaxed);
      h->unsubscribeCalls.fetch_add(1, std::memory_order_relaxed);
      return V3MF_OK;
    }
    return V3MF_ENOTFOUND;
  }

  static int HostIsActive() {
    auto* h = s_current;
    if (!h) return 0;
    if (CheckRevoked(h)) return 0;
    h->isActiveCalls.fetch_add(1, std::memory_order_relaxed);
    return h->activeSubscriptions.load(std::memory_order_acquire) > 0 ? 1 : 0;
  }

  void DispatchPresent(void* swap, void* dev, void* ctx, void* hwnd, uint32_t flags, int32_t hr,
                       uint64_t frameIndex) {
    v3mf_gfx_present_fn pre = nullptr, post = nullptr;
    void *preU = nullptr, *postU = nullptr;
    {
      std::lock_guard<std::mutex> lock(mu);
      pre = presentPreFn;
      preU = presentPreUser;
      post = presentPostFn;
      postU = presentPostUser;
    }
    V3MF_GfxFrame f{};
    f.struct_size = sizeof(V3MF_GfxFrame);
    f.width = 1920;
    f.height = 1080;
    f.present_flags = flags;
    f.hwnd = hwnd;
    f.swap_chain = swap;
    f.device = dev;
    f.device_context = ctx;
    f.last_hresult = 0;
    f.phase = V3MF_GFX_PHASE_PRE;
    f.frame_index = frameIndex;
    if (pre) pre(&f, preU);
    f.last_hresult = hr;
    f.phase = V3MF_GFX_PHASE_POST;
    if (post) post(&f, postU);
  }
};

FakeV3mfGfxHost* FakeV3mfGfxHost::s_current = nullptr;

void TestWave2PathAV3mfGfxLifecycleAndFallback() {
  // Part 1: Partial subscription failure rolls back prior subscriptions and falls back cleanly.
  {
    FakeV3mfGfxHost host;
    host.failOnSubscribeStep = 5;  // fail on subscribe_wndproc after 4 successes
    host.failReturnCode = V3MF_EPERM;
    host.Bind();

    MockLibraryEnv env;
    GfxPoolSyncFlags poolSync;
    std::string fallbackReason;

    GfxHostFactoryOptions opt;
    opt.preferV3mfGfxService = true;
    opt.hasGfxCapability = true;
    opt.v3mfGfxService = &host.table;
    opt.localConfig.libraryLoaderOps = env.MakeOps();

    ResilientGfxHostAdapter facade(opt);
    GfxHostCallbacks cb;
    cb.onBackendFallback = [&](const char* r) { fallbackReason = r ? r : ""; };

    Require(facade.Activate(cb, &poolSync),
            "partial v3mf.gfx.v1 subscribe failure falls back to LocalDxgiGfxAdapter");
    Require(host.activeSubscriptions.load() == 0 && host.unsubscribeCalls.load() == 4,
            "failed V3mfGfxHostAdapter activation rolls back all 4 prior subscriptions cleanly");
    Require(facade.BackendKind() == GfxBackendKind::LocalDxgi && facade.IsUsingFallback() &&
                !fallbackReason.empty(),
            "fallback backend takes over after v3mf.gfx.v1 V3MF_EPERM");
    facade.Deactivate();
    host.Unbind();
  }

  // Part 2: Full real V3MF_Gfx Path-A lifecycle (zero local DLL probing, no double-toggle hotkey,
  // WndProc input capture arbitration, Resize RTV order, DeviceLost->Rebuild, clean unsubscribe).
  {
    FakeV3mfGfxHost host;
    host.Bind();

    MockLibraryEnv env;
    GfxPoolSyncFlags poolSync;
    bool imguiWantsMouse = true;
    bool imguiWantsKeyboard = true;
    bool dev1Removed = false;
    std::vector<std::string> events;
    void* swap1 = reinterpret_cast<void*>(0xE101);
    void* dev1 = reinterpret_cast<void*>(0xE201);
    void* ctx1 = reinterpret_cast<void*>(0xE301);
    void* hwnd1 = reinterpret_cast<void*>(0xE401);

    GfxHostFactoryOptions opt;
    opt.preferV3mfGfxService = true;
    opt.hasGfxCapability = true;
    opt.v3mfGfxService = &host.table;
    opt.localConfig.libraryLoaderOps = env.MakeOps();

    ResilientGfxHostAdapter facade(opt);
    GfxHostCallbacks cb;
    cb.onInitDevice = [&](const GfxFrameContext&) {
      events.push_back("init");
      return true;
    };
    cb.onReleaseRtv = [&]() { events.push_back("release_rtv"); };
    cb.onShutdownImGui = [&]() { events.push_back("shutdown_imgui"); };
    cb.onNewFrameAndRender = [&](const GfxFrameContext&) { events.push_back("render"); };
    cb.queryWantCaptureMouse = [&]() { return imguiWantsMouse; };
    cb.queryWantCaptureKeyboard = [&]() { return imguiWantsKeyboard; };
    cb.isDeviceRemoved = [&](void* dev) { return dev == dev1 && dev1Removed; };

    Require(facade.Activate(cb, &poolSync), "Path-A V3mfGfxHostAdapter activates");
    Require(facade.BackendKind() == GfxBackendKind::V3mfSharedHost && facade.IsActive() &&
                !facade.IsUsingFallback(),
            "Path-A V3mfGfxHostAdapter is active");
    Require(host.activeSubscriptions.load() == 6, "all 6 v3mf.gfx.v1 subscriptions registered");
    Require(env.loadCalls.empty(), "Path-A performs ZERO local d3d11/d3dcompiler/dwmapi probes");

    // Hidden frame: initializes device, zero NewFrame/RenderDrawData.
    host.DispatchPresent(swap1, dev1, ctx1, hwnd1, 0, 0, 1);
    Require(facade.DeviceState() == GfxDeviceState::Ready && poolSync.deviceReadyForPool.load() &&
                facade.Stats().renderedFrames == 0 && facade.Stats().hiddenFramesSkipped == 1,
            "Path-A hidden frame performs zero rendering");

    // Hotkey release (is_down=0) and modified key (CTRL+INSERT) must NOT toggle.
    Require(host.hotkeyFn(kVkInsert, V3MF_GFX_MOD_NONE, 0, host.hotkeyUser) == 0 &&
                !facade.IsVisible(),
            "Path-A key-up does not toggle visibility");
    Require(host.hotkeyFn(kVkInsert, V3MF_GFX_MOD_CTRL, 1, host.hotkeyUser) == 0 &&
                !facade.IsVisible(),
            "Path-A modified hotkey does not toggle visibility");

    // Real VK_INSERT press toggles visible once; forwarding WM_KEYDOWN+VK_INSERT to WndProc
    // MUST NOT double-toggle it back off!
    Require(host.hotkeyFn(kVkInsert, V3MF_GFX_MOD_NONE, 1, host.hotkeyUser) == 1 &&
                facade.IsVisible(),
            "Path-A VK_INSERT hotkey toggles overlay visible and consumes key");
    V3MF_GfxInputResult wndRes{};
    host.wndprocFn(hwnd1, kWmKeyDown, kVkInsert, 0, &wndRes, host.wndprocUser);
    Require(facade.IsVisible(),
            "Path-A WndProc forwarding WM_KEYDOWN(VK_INSERT) never double-toggles visibility");

    // Visible frame renders; DXGI_PRESENT_TEST frame skips rendering.
    host.DispatchPresent(swap1, dev1, ctx1, hwnd1, kDxgiPresentTest, 0, 2);
    Require(facade.Stats().renderedFrames == 0 && facade.Stats().presentTestSkipped == 1,
            "Path-A skips DXGI_PRESENT_TEST");
    host.DispatchPresent(swap1, dev1, ctx1, hwnd1, 0, 0, 3);
    Require(facade.Stats().renderedFrames == 1, "Path-A visible frame renders via shared Present");

    // WndProc input capture arbitration populates V3MF_GfxInputResult accurately and
    // WantCaptureMouse/Keyboard MUST NOT perform cross-DLL is_active() calls on the hot path.
    const int isActiveBefore = host.isActiveCalls.load();
    for (int i = 0; i < 64; ++i) {
      Require(facade.WantCaptureMouse() && facade.WantCaptureKeyboard(),
              "Path-A hot-path WantCaptureMouse/Keyboard returns true while visible and capturing");
    }
    Require(host.isActiveCalls.load() == isActiveBefore,
            "Path-A WantCaptureMouse/Keyboard avoids cross-DLL svc->is_active() on hot path");
    V3MF_GfxInputResult mouseRes{};
    host.wndprocFn(hwnd1, kWmMouseFirst + 1u, 0, 0, &mouseRes, host.wndprocUser);
    Require(mouseRes.want_capture_mouse == 1 && mouseRes.want_capture_keyboard == 1 &&
                mouseRes.consumed == 1,
            "Path-A WndProc reports want_capture_* and consumed when visible and capturing");

    // Resize callback releases RTV immediately before ResizeBuffers, restores Ready after.
    const size_t preResizeEvents = events.size();
    host.resizeFn(2560, 1440, 1, host.resizeUser);
    Require(facade.DeviceState() == GfxDeviceState::Resizing &&
                events.size() == preResizeEvents + 1 && events.back() == "release_rtv",
            "Path-A resize(is_before=1) immediately releases RTV and enters Resizing");
    host.resizeFn(2560, 1440, 0, host.resizeUser);
    Require(facade.DeviceState() == GfxDeviceState::Ready,
            "Path-A resize(is_before=0) restores Ready");

    // Device lost callback tears down RTV/ImGui and sets all 4 pool sync flags.
    dev1Removed = true;
    host.deviceFn(1, host.deviceUser);
    Require(facade.DeviceState() == GfxDeviceState::DeviceLost &&
                !poolSync.deviceReadyForPool.load() && poolSync.nativePoolResetPending.load() &&
                poolSync.nativePoolDeviceChanged.load() && poolSync.needUiResync.load(),
            "Path-A device_reset(is_lost=1) sets all 4 pool reset flags");
    host.deviceFn(0, host.deviceUser);
    Require(facade.Stats().hostDeviceResetReadyCount == 1,
            "Path-A device_reset(is_lost=0) increments hostDeviceResetReadyCount");
    // Genuinely removed dev1 must still be rejected; fresh dev2 rebuilds cleanly on next Present.
    host.DispatchPresent(swap1, dev1, ctx1, hwnd1, 0, 0, 4);
    Require(facade.DeviceState() == GfxDeviceState::DeviceLost && !poolSync.deviceReadyForPool.load(),
            "Path-A refuses to reuse genuinely removed device even after device_reset(0)");
    void* dev2 = reinterpret_cast<void*>(0xE202);
    host.DispatchPresent(swap1, dev2, ctx1, hwnd1, 0, 0, 5);
    Require(facade.DeviceState() == GfxDeviceState::Ready && poolSync.deviceReadyForPool.load() &&
                poolSync.activeDevice.load() == dev2 && facade.Stats().renderedFrames == 2,
            "Path-A rebuilds seamlessly on fresh healthy device");

    // Clean Deactivate unsubscribes all 6 callbacks.
    facade.Deactivate();
    Require(host.activeSubscriptions.load() == 0 && host.unsubscribeCalls.load() == 6,
            "Path-A Deactivate cleanly unsubscribes all 6 callbacks");
    host.Unbind();
  }

  // Part 3: Runtime service revocation on real Path-A V3mfGfxHostAdapter makes ZERO calls
  // into the revoked service table and falls back safely to LocalDxgiGfxAdapter.
  {
    FakeV3mfGfxHost host;
    host.Bind();

    MockLibraryEnv env;
    GfxPoolSyncFlags poolSync;
    int rendered = 0;

    GfxHostFactoryOptions opt;
    opt.preferV3mfGfxService = true;
    opt.hasGfxCapability = true;
    opt.v3mfGfxService = &host.table;
    opt.localConfig.libraryLoaderOps = env.MakeOps();

    ResilientGfxHostAdapter facade(opt);
    GfxHostCallbacks cb;
    cb.onInitDevice = [](const GfxFrameContext&) { return true; };
    cb.onNewFrameAndRender = [&](const GfxFrameContext&) { ++rendered; };

    Require(facade.Activate(cb, &poolSync), "Path-A activates for revocation test");
    Require(host.hotkeyFn(kVkInsert, V3MF_GFX_MOD_NONE, 1, host.hotkeyUser) == 1 &&
                facade.IsVisible(),
            "overlay visible before revocation");

    // Simulate host revoking/unloading v3mf.gfx.v1.
    host.revoked.store(true, std::memory_order_release);
    facade.OnServiceRemoved("V3MF.GFX.V1");

    Require(host.callsAfterRevoke.load() == 0,
            "Path-A revocation performs ZERO dangling calls into revoked V3MF_Gfx table");
    Require(facade.BorrowedV3mfService() == nullptr &&
                facade.BackendKind() == GfxBackendKind::LocalDxgi && facade.IsUsingFallback() &&
                facade.IsVisible(),
            "Path-A revocation seamlessly switches to LocalDxgiGfxAdapter preserving visibility");
    Require(!poolSync.deviceReadyForPool.load() && poolSync.nativePoolResetPending.load() &&
                poolSync.nativePoolDeviceChanged.load() && poolSync.needUiResync.load(),
            "Path-A revocation marks pool for safe reset");

    GfxFrameContext fresh{reinterpret_cast<void*>(0xF101), reinterpret_cast<void*>(0xF201),
                          reinterpret_cast<void*>(0xF301), reinterpret_cast<void*>(0xF401),
                          0, 1920, 1080, 0};
    facade.OnPresentPre(fresh);
    Require(rendered == 1 && facade.DeviceState() == GfxDeviceState::Ready,
            "LocalDxgiGfxAdapter fallback renders after Path-A revocation");
    facade.Deactivate();
    host.Unbind();
  }

  // Part 4: Service revoked MID-Activate (during subscribe_resize) -> stops registering
  // remaining callbacks, makes ZERO calls into revoked unsubscribe_* functions, and falls back.
  {
    FakeV3mfGfxHost host;
    host.revokeOnSubscribeStep = 3;  // trigger revocation inside subscribe_resize
    host.Bind();

    MockLibraryEnv env;
    GfxPoolSyncFlags poolSync;
    std::string fallbackReason;
    std::unique_ptr<IGfxHostAdapter> directAdapter;

    // First test direct V3mfGfxHostAdapter mid-activate revocation.
    {
      GfxHostFactoryOptions opt;
      opt.preferV3mfGfxService = true;
      opt.hasGfxCapability = true;
      opt.v3mfGfxService = &host.table;
      opt.localConfig.libraryLoaderOps = env.MakeOps();
      directAdapter = CreateV3mfGfxHostAdapter(opt);
      Require(directAdapter != nullptr, "direct Path-A adapter constructed");
      host.onMidActivateRevoke = [&]() {
        directAdapter->OnServiceRemoved("v3mf.gfx.v1");
      };
      std::string err;
      Require(!directAdapter->Activate({}, &poolSync, &err),
              "mid-Activate revocation fails Activate cleanly");
      Require(host.callsAfterRevoke.load() == 0 && host.unsubscribeCalls.load() == 0,
              "mid-Activate revocation makes ZERO calls into revoked V3MF_Gfx table or unsubscribe");
      directAdapter->Deactivate();
    }

    // Now verify ResilientGfxHostAdapter falls back to LocalDxgiGfxAdapter automatically.
    host.revoked.store(false, std::memory_order_release);
    host.subscribeStepCounter = 0;
    host.activeSubscriptions.store(0, std::memory_order_release);
    host.unsubscribeCalls.store(0, std::memory_order_release);
    host.callsAfterRevoke.store(0, std::memory_order_release);

    GfxHostFactoryOptions opt;
    opt.preferV3mfGfxService = true;
    opt.hasGfxCapability = true;
    opt.v3mfGfxService = &host.table;
    opt.localConfig.libraryLoaderOps = env.MakeOps();
    ResilientGfxHostAdapter facade(opt);
    host.onMidActivateRevoke = [&]() { facade.OnServiceRemoved("V3MF.GFX.V1"); };
    GfxHostCallbacks cb;
    cb.onBackendFallback = [&](const char* r) { fallbackReason = r ? r : ""; };
    Require(facade.Activate(cb, &poolSync),
            "ResilientGfxHostAdapter falls back cleanly when v3mf.gfx.v1 is revoked mid-Activate");
    Require(host.callsAfterRevoke.load() == 0 && host.unsubscribeCalls.load() == 0,
            "facade mid-Activate revocation performs ZERO dangling calls into revoked host table");
    Require(facade.BackendKind() == GfxBackendKind::LocalDxgi && facade.IsUsingFallback() &&
                !fallbackReason.empty(),
            "facade lands on LocalDxgiGfxAdapter after mid-Activate revocation");
    facade.Deactivate();
    host.Unbind();
  }
}

void TestPr2Regressions() {
  // 1. Hidden overlay still executes onHiddenMaintenance (clear/readback/capture)
  //    while keeping ImGui NewFrame/RenderDrawData at 0.
  {
    MockLibraryEnv env;
    GfxPoolSyncFlags poolSync;
    int initCalls = 0, renderCalls = 0, maintenanceCalls = 0;

    LocalDxgiGfxConfig cfg;
    cfg.libraryLoaderOps = env.MakeOps();
    cfg.initialVisible = false;
    LocalDxgiGfxAdapter adapter(cfg);
    GfxHostCallbacks cb;
    cb.onInitDevice = [&](const GfxFrameContext&) {
      ++initCalls;
      return true;
    };
    cb.onNewFrameAndRender = [&](const GfxFrameContext&) { ++renderCalls; };
    cb.onHiddenMaintenance = [&](const GfxFrameContext&) { ++maintenanceCalls; };
    Require(adapter.Activate(cb, &poolSync), "PR2 hidden maintenance adapter activates");

    GfxFrameContext frame{reinterpret_cast<void*>(0x1101), reinterpret_cast<void*>(0x1201),
                          reinterpret_cast<void*>(0x1301), reinterpret_cast<void*>(0x1401),
                          0, 1280, 720, 0};
    for (int i = 0; i < 4; ++i) {
      adapter.OnPresentPre(frame);
      adapter.OnPresentPost(frame);
    }
    Require(initCalls == 1 && renderCalls == 0 && maintenanceCalls == 4 &&
                adapter.Stats().hiddenFramesSkipped == 4,
            "hidden frames run maintenance callbacks with zero ImGui rendering");
  }

  // 2. Isolated desktop DXGI_PRESENT_TEST initializes uninitialized device, invokes
  //    onHiddenMaintenance, and skips UI geometry submission.
  {
    MockLibraryEnv env;
    GfxPoolSyncFlags poolSync;
    int initCalls = 0, renderCalls = 0, maintenanceCalls = 0;

    LocalDxgiGfxConfig cfg;
    cfg.libraryLoaderOps = env.MakeOps();
    cfg.initialVisible = true;
    LocalDxgiGfxAdapter adapter(cfg);
    GfxHostCallbacks cb;
    cb.onInitDevice = [&](const GfxFrameContext&) {
      ++initCalls;
      return true;
    };
    cb.onNewFrameAndRender = [&](const GfxFrameContext&) { ++renderCalls; };
    cb.onHiddenMaintenance = [&](const GfxFrameContext&) { ++maintenanceCalls; };
    Require(adapter.Activate(cb, &poolSync), "PR2 DXGI_PRESENT_TEST adapter activates");

    GfxFrameContext testFrame{reinterpret_cast<void*>(0x2101), reinterpret_cast<void*>(0x2201),
                              reinterpret_cast<void*>(0x2301), reinterpret_cast<void*>(0x2401),
                              kDxgiPresentTest, 1280, 720, 0};
    adapter.OnPresentPre(testFrame);
    adapter.OnPresentPost(testFrame);
    Require(initCalls == 1 && adapter.DeviceState() == GfxDeviceState::Ready &&
                poolSync.deviceReadyForPool.load(),
            "DXGI_PRESENT_TEST initializes device on isolated desktop");
    Require(renderCalls == 0 && maintenanceCalls == 1 &&
                adapter.Stats().presentTestSkipped == 1,
            "DXGI_PRESENT_TEST runs maintenance callback while skipping UI rendering");
  }

  // 3. OnWndProc forwards host messages unconditionally (even when not Ready) and
  //    consumes them (result->consumed == 1) without passing to game WndProc.
  {
    FakeV3mfGfxHost host;
    host.Bind();
    MockLibraryEnv env;
    GfxPoolSyncFlags poolSync;
    int forwardedCalls = 0;
    int captureQueries = 0;

    GfxHostFactoryOptions opt;
    opt.preferV3mfGfxService = true;
    opt.hasGfxCapability = true;
    opt.v3mfGfxService = &host.table;
    opt.localConfig.libraryLoaderOps = env.MakeOps();
    ResilientGfxHostAdapter facade(opt);
    GfxHostCallbacks cb;
    cb.onInitDevice = [](const GfxFrameContext&) { return true; };
    cb.onForwardImGuiInput = [&](const GfxWndProcEvent& ev) {
      ++forwardedCalls;
      return ev.msg == 0x8051u;  // WM_APP + 0x51
    };
    cb.queryWantCaptureMouse = [&]() {
      ++captureQueries;
      return true;
    };
    Require(facade.Activate(cb, &poolSync), "PR2 Path-A WndProc facade activates");

    // Uninitialized state.
    V3MF_GfxInputResult r1{};
    host.wndprocFn(reinterpret_cast<void*>(0x3401), 0x8051u, 0, 0, &r1, host.wndprocUser);
    Require(forwardedCalls == 1 && r1.consumed == 1 && captureQueries == 0,
            "Path-A WndProc forwards & consumes WM_APP+0x51 while Uninitialized");

    // Initialize -> Resizing state.
    host.DispatchPresent(reinterpret_cast<void*>(0x3101), reinterpret_cast<void*>(0x3201),
                         reinterpret_cast<void*>(0x3301), reinterpret_cast<void*>(0x3401), 0, 0, 1);
    host.resizeFn(1280, 720, 1, host.resizeUser);
    V3MF_GfxInputResult r2{};
    host.wndprocFn(reinterpret_cast<void*>(0x3401), 0x8051u, 0, 0, &r2, host.wndprocUser);
    Require(facade.DeviceState() == GfxDeviceState::Resizing && forwardedCalls == 2 &&
                r2.consumed == 1,
            "Path-A WndProc forwards & consumes WM_APP+0x51 while Resizing");

    // DeviceLost state.
    host.deviceFn(1, host.deviceUser);
    V3MF_GfxInputResult r3{};
    host.wndprocFn(reinterpret_cast<void*>(0x3401), 0x8051u, 0, 0, &r3, host.wndprocUser);
    Require(facade.DeviceState() == GfxDeviceState::DeviceLost && forwardedCalls == 3 &&
                r3.consumed == 1,
            "Path-A WndProc forwards & consumes WM_APP+0x51 while DeviceLost");

    facade.Deactivate();
    host.Unbind();
  }

  // 4. Single-point ResizeBuffers & PresentPost device loss: auxiliary swap chain
  //    never triggers main onDeviceLost; main swap chain triggers it exactly once.
  {
    MockLibraryEnv env;
    GfxPoolSyncFlags poolSync;
    int lostCount = 0;
    void* lastLostSwap = nullptr;
    int32_t lastLostHr = 0;
    void* mainSwap = reinterpret_cast<void*>(0x4101);
    void* auxSwap = reinterpret_cast<void*>(0x4102);

    LocalDxgiGfxConfig cfg;
    cfg.libraryLoaderOps = env.MakeOps();
    cfg.initialVisible = false;
    LocalDxgiGfxAdapter adapter(cfg);
    GfxHostCallbacks cb;
    cb.onInitDevice = [](const GfxFrameContext&) { return true; };
    cb.onDeviceLost = [&](void* sc, int32_t hr) {
      ++lostCount;
      lastLostSwap = sc;
      lastLostHr = hr;
    };
    Require(adapter.Activate(cb, &poolSync), "PR2 single-point DeviceLost adapter activates");

    GfxFrameContext mainFrame{mainSwap, reinterpret_cast<void*>(0x4201),
                              reinterpret_cast<void*>(0x4301), reinterpret_cast<void*>(0x4401),
                              0, 1920, 1080, 0};
    adapter.OnPresentPre(mainFrame);
    Require(adapter.DeviceState() == GfxDeviceState::Ready, "main swap chain initialized");

    // Auxiliary swap chain ResizeBuffers failure -> 0 lost callbacks.
    GfxResizeContext auxResize{auxSwap, 2, 320, 240, 0, 0, kDxgiErrorDeviceRemoved};
    adapter.OnResizeBefore(auxResize);
    adapter.OnResizeAfter(auxResize);
    Require(lostCount == 0 && adapter.DeviceState() == GfxDeviceState::Ready &&
                poolSync.deviceReadyForPool.load(),
            "auxiliary swap chain ResizeBuffers error does not trigger main DeviceLost");

    // Auxiliary swap chain PresentPost failure -> 0 lost callbacks.
    GfxFrameContext auxFrame{auxSwap, reinterpret_cast<void*>(0x4202),
                             reinterpret_cast<void*>(0x4302), reinterpret_cast<void*>(0x4402),
                             0, 320, 240, kDxgiErrorDeviceRemoved};
    adapter.OnPresentPost(auxFrame);
    Require(lostCount == 0 && adapter.DeviceState() == GfxDeviceState::Ready,
            "auxiliary swap chain PresentPost error does not trigger main DeviceLost");

    // Main swap chain ResizeBuffers failure -> exactly 1 lost callback.
    GfxResizeContext mainResize{mainSwap, 2, 1920, 1080, 0, 0, kDxgiErrorDeviceReset};
    adapter.OnResizeBefore(mainResize);
    adapter.OnResizeAfter(mainResize);
    Require(lostCount == 1 && lastLostSwap == mainSwap && lastLostHr == kDxgiErrorDeviceReset &&
                adapter.DeviceState() == GfxDeviceState::DeviceLost &&
                !poolSync.deviceReadyForPool.load(),
            "main swap chain ResizeBuffers failure triggers onDeviceLost exactly once");
  }

  // 5. Path-A V3mfGfxHostAdapter rejects non-main swap chains on Present PRE & POST.
  {
    FakeV3mfGfxHost host;
    host.Bind();
    MockLibraryEnv env;
    GfxPoolSyncFlags poolSync;
    void* mainSwap = reinterpret_cast<void*>(0x5101);
    void* auxSwap = reinterpret_cast<void*>(0x5102);
    int initCalls = 0;

    GfxHostFactoryOptions opt;
    opt.preferV3mfGfxService = true;
    opt.hasGfxCapability = true;
    opt.v3mfGfxService = &host.table;
    opt.localConfig.libraryLoaderOps = env.MakeOps();
    ResilientGfxHostAdapter facade(opt);
    GfxHostCallbacks cb;
    cb.onInitDevice = [&](const GfxFrameContext&) {
      ++initCalls;
      return true;
    };
    cb.isMainSwapChain = [&](const GfxFrameContext& f) { return f.swapChain == mainSwap; };
    Require(facade.Activate(cb, &poolSync), "PR2 Path-A swapchain filter facade activates");

    host.DispatchPresent(auxSwap, reinterpret_cast<void*>(0x5202), reinterpret_cast<void*>(0x5302),
                         reinterpret_cast<void*>(0x5402), 0, kDxgiErrorDeviceRemoved, 1);
    Require(initCalls == 0 && facade.Stats().presentPreCalls == 0 &&
                facade.Stats().presentPostCalls == 0,
            "Path-A rejects non-main swap chain on Present PRE and POST");

    host.DispatchPresent(mainSwap, reinterpret_cast<void*>(0x5201), reinterpret_cast<void*>(0x5301),
                         reinterpret_cast<void*>(0x5401), 0, 0, 2);
    Require(initCalls == 1 && facade.Stats().presentPreCalls == 1 &&
                facade.Stats().presentPostCalls == 1,
            "Path-A accepts main swap chain normally");
    facade.Deactivate();
    host.Unbind();
  }
}

void TestPr39GfxCoexistenceAndRecovery() {
  // A2-4.1: PR #39 silent same-frame [1, 0] device swap + COM heap address reuse revival.
  // Also verifies a genuinely removed device (isDeviceRemoved == true) is still rejected.
  {
    FakeV3mfGfxHost host;
    host.Bind();
    MockLibraryEnv env;
    GfxPoolSyncFlags poolSync;
    void* swap1 = reinterpret_cast<void*>(0x6101);
    void* devSameAddr = reinterpret_cast<void*>(0x6201);
    void* ctx1 = reinterpret_cast<void*>(0x6301);
    void* hwnd1 = reinterpret_cast<void*>(0x6401);
    bool deviceCurrentlyRemoved = false;
    int initCalls = 0;
    int renderCalls = 0;

    GfxHostFactoryOptions opt;
    opt.preferV3mfGfxService = true;
    opt.hasGfxCapability = true;
    opt.v3mfGfxService = &host.table;
    opt.localConfig.initialVisible = true;
    opt.localConfig.libraryLoaderOps = env.MakeOps();

    ResilientGfxHostAdapter facade(opt);
    GfxHostCallbacks cb;
    cb.onInitDevice = [&](const GfxFrameContext&) {
      ++initCalls;
      return true;
    };
    cb.onNewFrameAndRender = [&](const GfxFrameContext&) { ++renderCalls; };
    cb.isDeviceRemoved = [&](void* dev) { return dev == devSameAddr && deviceCurrentlyRemoved; };
    Require(facade.Activate(cb, &poolSync), "A2-4.1 facade activates");

    host.DispatchPresent(swap1, devSameAddr, ctx1, hwnd1, 0, 0, 1);
    Require(initCalls == 1 && renderCalls == 1 && poolSync.deviceReadyForPool.load() &&
                poolSync.activeDevice.load() == devSameAddr,
            "A2-4.1 initial device ready and rendering");

    // Silent [1, 0] back-to-back where devSameAddr is still genuinely removed -> MUST reject.
    deviceCurrentlyRemoved = true;
    host.deviceFn(1, host.deviceUser);
    host.deviceFn(0, host.deviceUser);
    Require(facade.Stats().hostDeviceResetReadyCount == 1,
            "A2-4.1 silent [1, 0] records OnHostDeviceRebuilt");
    host.DispatchPresent(swap1, devSameAddr, ctx1, hwnd1, 0, 0, 2);
    Require(facade.DeviceState() == GfxDeviceState::DeviceLost &&
                !poolSync.deviceReadyForPool.load() && renderCalls == 1 &&
                facade.Stats().deadDeviceRejectedCount >= 1,
            "A2-4.1 genuinely removed device is still rejected after OnHostDeviceRebuilt");

    // New healthy COM device allocated at the exact same address devSameAddr -> MUST revive.
    deviceCurrentlyRemoved = false;
    host.deviceFn(1, host.deviceUser);
    host.deviceFn(0, host.deviceUser);
    Require(facade.Stats().hostDeviceResetReadyCount == 2,
            "A2-4.1 second silent [1, 0] increments hostDeviceResetReadyCount");
    host.DispatchPresent(swap1, devSameAddr, ctx1, hwnd1, 0, 0, 3);
    Require(facade.DeviceState() == GfxDeviceState::Ready && initCalls == 2 && renderCalls == 2 &&
                poolSync.deviceReadyForPool.load() && poolSync.activeDevice.load() == devSameAddr &&
                facade.Stats().deviceResetCount == 1,
            "A2-4.1 fresh healthy device reusing COM pointer address revives on same frame");

    facade.Deactivate();
    host.Unbind();
  }

  // A2-4.2: Explicit POST DXGI_ERROR_DEVICE_REMOVED -> device_reset(1) -> subsequent frame hr>=0
  // -> device_reset(0) -> healthy same-address device rebuilds cleanly.
  {
    FakeV3mfGfxHost host;
    host.Bind();
    MockLibraryEnv env;
    GfxPoolSyncFlags poolSync;
    void* swap1 = reinterpret_cast<void*>(0x6501);
    void* devAddr = reinterpret_cast<void*>(0x6601);
    void* ctx1 = reinterpret_cast<void*>(0x6701);
    void* hwnd1 = reinterpret_cast<void*>(0x6801);
    bool removed = false;
    int renderCalls = 0;

    GfxHostFactoryOptions opt;
    opt.preferV3mfGfxService = true;
    opt.hasGfxCapability = true;
    opt.v3mfGfxService = &host.table;
    opt.localConfig.initialVisible = true;
    opt.localConfig.libraryLoaderOps = env.MakeOps();

    ResilientGfxHostAdapter facade(opt);
    GfxHostCallbacks cb;
    cb.onInitDevice = [](const GfxFrameContext&) { return true; };
    cb.onNewFrameAndRender = [&](const GfxFrameContext&) { ++renderCalls; };
    cb.isDeviceRemoved = [&](void* d) { return d == devAddr && removed; };
    Require(facade.Activate(cb, &poolSync), "A2-4.2 facade activates");

    host.DispatchPresent(swap1, devAddr, ctx1, hwnd1, 0, 0, 1);
    Require(renderCalls == 1 && facade.DeviceState() == GfxDeviceState::Ready,
            "A2-4.2 healthy before explicit POST device removal");

    // Frame 2: Present POST reports DXGI_ERROR_DEVICE_REMOVED and host pumps device_reset(1).
    removed = true;
    host.DispatchPresent(swap1, devAddr, ctx1, hwnd1, 0, kDxgiErrorDeviceRemoved, 2);
    host.deviceFn(1, host.deviceUser);
    Require(facade.DeviceState() == GfxDeviceState::DeviceLost &&
                !poolSync.deviceReadyForPool.load() && poolSync.nativePoolResetPending.load() &&
                poolSync.nativePoolDeviceChanged.load() && poolSync.needUiResync.load(),
            "A2-4.2 explicit POST DEVICE_REMOVED enters DeviceLost and marks pool sync flags");

    // Frame 3: Still removed before device_reset(0) -> rejected.
    host.DispatchPresent(swap1, devAddr, ctx1, hwnd1, 0, kDxgiErrorDeviceRemoved, 3);
    Require(facade.DeviceState() == GfxDeviceState::DeviceLost &&
                !poolSync.deviceReadyForPool.load(),
            "A2-4.2 stays in DeviceLost while device remains removed");

    // Frame 4: New healthy device rebuilt at devAddr; POST succeeds (hr==0) and host emits [0].
    removed = false;
    host.DispatchPresent(swap1, devAddr, ctx1, hwnd1, 0, 0, 4);
    Require(facade.DeviceState() == GfxDeviceState::DeviceLost,
            "A2-4.2 before host device_reset(0), blacklisted address stays blocked");
    host.deviceFn(0, host.deviceUser);
    Require(facade.Stats().hostDeviceResetReadyCount == 1,
            "A2-4.2 explicit recovery frame emits device_reset(0)");

    // Frame 5: Next PRE rebuilds and renders immediately on the same address.
    const int rendersBeforeRevive = renderCalls;
    host.DispatchPresent(swap1, devAddr, ctx1, hwnd1, 0, 0, 5);
    Require(facade.DeviceState() == GfxDeviceState::Ready && poolSync.deviceReadyForPool.load() &&
                poolSync.activeDevice.load() == devAddr && renderCalls == rendersBeforeRevive + 1,
            "A2-4.2 explicit POST removal recovers cleanly after device_reset(0)");

    facade.Deactivate();
    host.Unbind();
  }

  // A2-4.3: OnResizeThunk(is_before == 0) catches DEVICE_REMOVED via ProbeCurrentDeviceHealth()
  // immediately with zero 1-frame lag even though PR #39 does not pass ResizeBuffers HRESULT.
  {
    FakeV3mfGfxHost host;
    host.Bind();
    MockLibraryEnv env;
    GfxPoolSyncFlags poolSync;
    void* swap1 = reinterpret_cast<void*>(0x6901);
    void* dev1 = reinterpret_cast<void*>(0x6A01);
    void* ctx1 = reinterpret_cast<void*>(0x6B01);
    void* hwnd1 = reinterpret_cast<void*>(0x6C01);
    bool removed = false;
    int lostCbCalls = 0;

    GfxHostFactoryOptions opt;
    opt.preferV3mfGfxService = true;
    opt.hasGfxCapability = true;
    opt.v3mfGfxService = &host.table;
    opt.localConfig.initialVisible = true;
    opt.localConfig.libraryLoaderOps = env.MakeOps();

    ResilientGfxHostAdapter facade(opt);
    GfxHostCallbacks cb;
    cb.onInitDevice = [](const GfxFrameContext&) { return true; };
    cb.onDeviceLost = [&](void*, int32_t) { ++lostCbCalls; };
    cb.isDeviceRemoved = [&](void* d) { return d == dev1 && removed; };
    Require(facade.Activate(cb, &poolSync), "A2-4.3 facade activates");

    host.DispatchPresent(swap1, dev1, ctx1, hwnd1, 0, 0, 1);
    Require(facade.DeviceState() == GfxDeviceState::Ready, "A2-4.3 initialized Ready");

    // Healthy resize keeps Ready and triggers zero false DeviceLost.
    host.resizeFn(1920, 1080, 1, host.resizeUser);
    host.resizeFn(1920, 1080, 0, host.resizeUser);
    Require(facade.DeviceState() == GfxDeviceState::Ready && lostCbCalls == 0 &&
                poolSync.deviceReadyForPool.load(),
            "A2-4.3 healthy resize stays Ready without false DeviceLost");

    // Device gets removed during ResizeBuffers while PR #39 resize callback carries no HRESULT.
    host.resizeFn(2560, 1440, 1, host.resizeUser);
    Require(facade.DeviceState() == GfxDeviceState::Resizing, "A2-4.3 enters Resizing");
    removed = true;
    host.resizeFn(2560, 1440, 0, host.resizeUser);
    Require(facade.DeviceState() == GfxDeviceState::DeviceLost && lostCbCalls == 1 &&
                !poolSync.deviceReadyForPool.load() && poolSync.nativePoolResetPending.load() &&
                poolSync.nativePoolDeviceChanged.load() && poolSync.needUiResync.load(),
            "A2-4.3 OnResizeThunk(is_before==0) probes device health and enters DeviceLost immediately");

    facade.Deactivate();
    host.Unbind();
  }

  // A2-4.4: Path-A hidden overlay leaves WM_MOUSEMOVE and unrelated messages unconsumed so a
  // lower-priority downstream subscriber (order=100, e.g. PR #40 v3mf-overlay) receives input.
  {
    FakeV3mfGfxHost host;
    host.Bind();
    MockLibraryEnv env;
    GfxPoolSyncFlags poolSync;
    void* swap1 = reinterpret_cast<void*>(0x6D01);
    void* dev1 = reinterpret_cast<void*>(0x6E01);
    void* ctx1 = reinterpret_cast<void*>(0x6F01);
    void* hwnd1 = reinterpret_cast<void*>(0x7001);
    bool freightImGuiWantsCapture = true;

    GfxHostFactoryOptions opt;
    opt.preferV3mfGfxService = true;
    opt.hasGfxCapability = true;
    opt.v3mfGfxService = &host.table;
    opt.v3mfPresentOrder = 0;
    opt.v3mfWndProcOrder = 0;
    opt.localConfig.initialVisible = false;
    opt.localConfig.libraryLoaderOps = env.MakeOps();

    ResilientGfxHostAdapter facade(opt);
    GfxHostCallbacks cb;
    cb.onInitDevice = [](const GfxFrameContext&) { return true; };
    cb.onForwardImGuiInput = [](const GfxWndProcEvent& ev) {
      // Only consume Freight's own WM_APP+0x51 message; never consume mouse/keyboard here.
      return ev.msg == 0x8051u;
    };
    cb.queryWantCaptureMouse = [&]() { return freightImGuiWantsCapture; };
    cb.queryWantCaptureKeyboard = [&]() { return freightImGuiWantsCapture; };
    Require(facade.Activate(cb, &poolSync), "A2-4.4 facade activates");
    host.DispatchPresent(swap1, dev1, ctx1, hwnd1, 0, 0, 1);

    int downstreamReceived = 0;
    auto routeWithDownstream = [&](uint32_t msg, uintptr_t wp) {
      V3MF_GfxInputResult res{};
      // Order 0: Freight Path-A subscriber.
      host.wndprocFn(hwnd1, msg, wp, 0, &res, host.wndprocUser);
      // Order 100: Simulated v3mf-overlay subscriber runs only if order 0 did not set consumed.
      if (!res.consumed) {
        ++downstreamReceived;
      }
      return res;
    };

    // Hidden Freight must leave WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_CHAR unconsumed.
    auto rMove = routeWithDownstream(kWmMouseFirst, 0);
    auto rClick = routeWithDownstream(kWmMouseFirst + 1u, 0);
    auto rChar = routeWithDownstream(kWmChar, 'x');
    Require(!rMove.consumed && !rMove.want_capture_mouse && !rMove.want_capture_keyboard,
            "A2-4.4 hidden Path-A does not consume WM_MOUSEMOVE");
    Require(!rClick.consumed && !rChar.consumed && downstreamReceived == 3,
            "A2-4.4 hidden Path-A forwards WM_MOUSEMOVE/click/char to order=100 v3mf-overlay");

    // Freight's own WM_APP+0x51 is consumed before downstream.
    auto rApp = routeWithDownstream(0x8051u, 0);
    Require(rApp.consumed == 1 && downstreamReceived == 3,
            "A2-4.4 Freight private WM_APP+0x51 is consumed without leaking downstream");

    // Visible Freight with ImGui capture disabled still lets downstream v3mf-overlay see input.
    Require(host.hotkeyFn(kVkInsert, V3MF_GFX_MOD_NONE, 1, host.hotkeyUser) == 1 &&
                facade.IsVisible(),
            "A2-4.4 toggle Freight visible");
    freightImGuiWantsCapture = false;
    auto rVisiblePass = routeWithDownstream(kWmMouseFirst, 0);
    Require(!rVisiblePass.consumed && downstreamReceived == 4,
            "A2-4.4 visible Freight not capturing mouse still passes WM_MOUSEMOVE downstream");

    // Visible Freight with ImGui actively capturing consumes input as expected.
    freightImGuiWantsCapture = true;
    auto rVisibleCap = routeWithDownstream(kWmMouseFirst + 1u, 0);
    Require(rVisibleCap.consumed == 1 && rVisibleCap.want_capture_mouse == 1 &&
                downstreamReceived == 4,
            "A2-4.4 visible capturing Freight consumes mouse click");

    facade.Deactivate();
    host.Unbind();
  }
}

}  // namespace

int main() {
  TestDynamicSystem32Loader();
  TestHiddenZeroFrameAndTransition();
  TestResizeReleaseOrderAndDeviceLoss();
  TestDeviceLostToRebuildAndDeadDeviceRejection();
  TestHotkeyAndInputCaptureArbitration();
  TestServiceAbsenceAndRuntimeRevocationFallback();
  TestConcurrentServiceRevocationStress();
  TestWave2PathAV3mfGfxLifecycleAndFallback();
  TestPr2Regressions();
  TestPr39GfxCoexistenceAndRecovery();
  std::puts("PASS: gfx_host_adapter dynamic System32 loading, resize order/non-fatal recovery, DeviceLost->Rebuild, PR39 [1,0] same-address revival & resize health probe, same-device reset, hidden zero-frame, hotkey/capture coexistence arbitration, Wave-2 Path-A v3mf.gfx.v1 lifecycle/revocation fallback, and concurrency stress");
  return 0;
}

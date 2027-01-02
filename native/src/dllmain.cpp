// freight.dll core, loaded by the version.dll bootstrap from freight/ or by V3MF as v3_freight.dll.
#include <windows.h>

#include <mutex>
#include <string>

#include "embedded_assets.h"
#include "game.h"
#include "hook_backend.h"
#include "log.h"
#include "offsets.h"
#include "overlay.h"
#include "util.h"

namespace {
HMODULE g_self = nullptr;
std::mutex g_initMutex;
bool g_earlyReady = false;
bool g_routeDataPrepared = false;
bool g_embeddedAssetHookInstalled = false;
bool g_overlayReady = false;

// Diagnostic only: log the first access violation, then let Windows handle it as
// usual. Used to tell a bad native call apart from a rendering problem.
LONG CALLBACK AccessViolationLogger(EXCEPTION_POINTERS* info) {
  static LONG once = 0;
  if (!info || !info->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
  DWORD code = info->ExceptionRecord->ExceptionCode;
  if (code != 0xC0000005 && code != 0xC0000409) return EXCEPTION_CONTINUE_SEARCH;
  if (InterlockedExchange(&once, 1) != 0) return EXCEPTION_CONTINUE_SEARCH;
  void* address = info->ExceptionRecord->ExceptionAddress;
  HMODULE module = nullptr;
  wchar_t name[MAX_PATH] = L"?";
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         (LPCWSTR)address, &module) &&
      module) {
    GetModuleFileNameW(module, name, MAX_PATH);
  }
  V3_ERR("VEH code=0x%08lx address=%p module=%ls", (unsigned long)code, address,
         name);
  V3_INFO("VEH access=%p read=%d write=%d",
          (void*)info->ExceptionRecord->ExceptionInformation[1],
          (int)info->ExceptionRecord->ExceptionInformation[0] == 0,
          (int)info->ExceptionRecord->ExceptionInformation[0] == 1);
  v3::LogFlush(true);
  return EXCEPTION_CONTINUE_SEARCH;
}

#ifndef FREIGHT_V3MF_PLUGIN
DWORD WINAPI BootstrapThread(LPVOID) {
  // Windows starts this thread after loader notifications finish. Install the
  // asset hook promptly, before model loading; no work occurs under loader lock.
  // Active native hooks and workers retain DLL code for the process lifetime.
  // Rollback is performed with the game closed, never by hot-unloading hooks.
  HMODULE pinned = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
      reinterpret_cast<LPCWSTR>(&BootstrapThread), &pinned);
  std::string err;
  if (!v3::FreightInitEarly(g_self, L"", true, &err)) {
    v3::LogFlush(true);
    return 0;
  }
  v3::FreightInitOverlay(&err);
  return 0;
}
#endif
}  // namespace

namespace v3 {

bool FreightInitEarly(HMODULE self, const std::wstring& rootDir, bool installVeh,
                      std::string* error, const char* precomputedExeSha256,
                      bool deferRouteData) {
  std::lock_guard<std::mutex> lock(g_initMutex);
  if (g_earlyReady) return true;
  if (self) g_self = self;
  if (!rootDir.empty()) SetRuntimeRootOverride(rootDir);
  std::wstring logDir = !rootDir.empty() ? rootDir : DirectoryOf(ModulePath(g_self));
  LogInit(logDir);
  V3_INFO("loader attached: pid=%lu base=%p early_defer=%d host_sha=%d",
          (unsigned long)GetCurrentProcessId(), GetModuleHandleW(nullptr),
          int(deferRouteData), int(precomputedExeSha256 != nullptr && precomputedExeSha256[0] != '\0'));

  std::wstring exePath = ModulePath(nullptr);
  std::string err;
  bool ok = Game::Instance().Initialize(exePath, &err, precomputedExeSha256);
  if (!ok) V3_WARN("native profile disabled: %s", err.c_str());

  // Phase 1 (<50ms budget, no D3D11/GUI): prepare Pre-VFS resources only when deferring
  // route geography unpacking to V3MF_EVENT_MAIN_READY; standalone/single-phase prepares both.
  const bool prepared = deferRouteData
                            ? PrepareEmbeddedPreVfs(g_self, &err)
                            : PrepareEmbeddedRuntime(g_self, &err);
  if (!prepared) {
    V3_ERR("embedded runtime unavailable: %s", err.c_str());
    if (error) *error = err;
    LogFlush(true);
    return false;
  }
  g_routeDataPrepared = !deferRouteData;

  // The loader tests also prepare resources in Python. Only the standalone
  // graphics harness needs Present hooks without a verified game profile.
  const auto exeName = exePath.substr(exePath.find_last_of(L"\\/") + 1);
  if (!ok && _wcsicmp(exeName.c_str(), L"harness.exe") != 0) {
    V3_WARN("unsupported executable; overlay and native hooks disabled");
    if (error) *error = "unsupported executable";
    LogFlush(true);
    return false;
  }
  if (installVeh) AddVectoredExceptionHandler(1, &AccessViolationLogger);
  if (ok) {
    if (InstallEmbeddedAssetHook(&err)) {
      g_embeddedAssetHookInstalled = true;
    } else {
      V3_ERR("embedded asset hook unavailable: %s", err.c_str());
    }
  }
  g_earlyReady = true;
  LogFlush(true);
  return true;
}

bool FreightInitOverlay(std::string* error) {
  std::lock_guard<std::mutex> lock(g_initMutex);
  if (!g_earlyReady) {
    if (error) *error = "early init not completed";
    return false;
  }
  if (g_overlayReady) return true;
  std::string err;
  if (!g_routeDataPrepared) {
    if (!PrepareEmbeddedRouteData(g_self, &err)) {
      V3_ERR("embedded route data unavailable: %s", err.c_str());
      if (error) *error = err;
      LogFlush(true);
      return false;
    }
    g_routeDataPrepared = true;
  }
  if (!Overlay::Instance().Install(&err)) {
    V3_ERR("overlay install failed: %s", err.c_str());
    Overlay::Instance().RollbackMainPhase();
    if (error) *error = err;
    LogFlush(true);
    return false;
  }
  V3_INFO("overlay installed");
  g_overlayReady = true;
  LogFlush(true);
  return true;
}

void FreightRollbackEarly() {
  std::lock_guard<std::mutex> lock(g_initMutex);
  if (g_overlayReady) return;
  if (g_earlyReady && g_embeddedAssetHookInstalled &&
      Game::Instance().Ready() && Game::Instance().Base()) {
    uint8_t* base = Game::Instance().Base();
    std::string ignored;
    (void)v3::hooks::Disable(base + kRvaPreEnumerateAssets, &ignored);
    (void)v3::hooks::Disable(base + kRvaMountData, &ignored);
  }
  g_embeddedAssetHookInstalled = false;
  g_earlyReady = false;
  g_routeDataPrepared = false;
  LogFlush(true);
}

void FreightRollbackMainPhase() {
  std::lock_guard<std::mutex> lock(g_initMutex);
  Overlay::Instance().RollbackMainPhase();
  g_overlayReady = false;
  LogFlush(true);
}

}  // namespace v3

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_self = self;
    DisableThreadLibraryCalls(self);
#ifndef FREIGHT_V3MF_PLUGIN
    HANDLE t = CreateThread(nullptr, 0, &BootstrapThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
#endif
  }
  return TRUE;
}

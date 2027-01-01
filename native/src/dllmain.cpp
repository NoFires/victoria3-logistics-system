// freight.dll core, loaded by the version.dll bootstrap from freight/.
#include <windows.h>

#include <mutex>
#include <string>

#include "game.h"
#include "embedded_assets.h"
#include "log.h"
#include "overlay.h"
#include "util.h"

namespace {
HMODULE g_self = nullptr;
std::mutex g_initMutex;
bool g_earlyReady = false;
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

bool FreightInitEarly(HMODULE self, const std::wstring& rootDir, bool installVeh, std::string* error) {
  std::lock_guard<std::mutex> lock(g_initMutex);
  if (g_earlyReady) return true;
  if (self) g_self = self;
  if (!rootDir.empty()) SetRuntimeRootOverride(rootDir);
  std::wstring logDir = !rootDir.empty() ? rootDir : DirectoryOf(ModulePath(g_self));
  LogInit(logDir);
  V3_INFO("loader attached: pid=%lu base=%p", (unsigned long)GetCurrentProcessId(),
          GetModuleHandleW(nullptr));

  std::wstring exePath = ModulePath(nullptr);
  std::string err;
  bool ok = Game::Instance().Initialize(exePath, &err);
  if (!ok) V3_WARN("native profile disabled: %s", err.c_str());
  if (!PrepareEmbeddedRuntime(g_self, &err)) {
    V3_ERR("embedded runtime unavailable: %s", err.c_str());
    if (error) *error = err;
    LogFlush(true);
    return false;
  }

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
  if (ok && !InstallEmbeddedAssetHook(&err)) {
    V3_ERR("embedded asset hook unavailable: %s", err.c_str());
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
  if (!Overlay::Instance().Install(&err)) {
    V3_ERR("overlay install failed: %s", err.c_str());
    if (error) *error = err;
    LogFlush(true);
    return false;
  }
  V3_INFO("overlay installed");
  g_overlayReady = true;
  LogFlush(true);
  return true;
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

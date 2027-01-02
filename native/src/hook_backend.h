#pragma once
#include <atomic>
#include <cstdint>
#include <string>

#if defined(FREIGHT_V3MF_PLUGIN) || defined(FREIGHT_ENABLE_V3MF_BRIDGE_CORE)
#include "../third_party/v3mf/v3mf.h"
#else
extern "C" {
struct V3MF_API;
struct V3MF_HookCall;
typedef void (*v3mf_hook_fn)(V3MF_HookCall*);
}
#include "MinHook.h"
#endif

namespace v3::hooks {

enum class Kind {
  Raw,
  Safe
};

inline const char* StatusName(int rc) {
#if defined(FREIGHT_V3MF_PLUGIN) || defined(FREIGHT_ENABLE_V3MF_BRIDGE_CORE)
  switch (rc) {
    case V3MF_OK: return "V3MF_OK";
    case V3MF_EHOOK_CONFLICT: return "V3MF_EHOOK_CONFLICT";
    case V3MF_EQUOTA: return "V3MF_EQUOTA";
    case V3MF_EPERM: return "V3MF_EPERM";
    case V3MF_EBUSY: return "V3MF_EBUSY";
    case V3MF_ENOTFOUND: return "V3MF_ENOTFOUND";
    case V3MF_EEXIST: return "V3MF_EEXIST";
    case V3MF_EARG: return "V3MF_EARG";
    default: return "V3MF_UNKNOWN";
  }
#else
  switch (rc) {
    case 0: return "V3MF_OK";
    case 100: return "V3MF_EHOOK_CONFLICT";
    case -6: return "V3MF_EQUOTA";
    case -4: return "V3MF_EPERM";
    case -5: return "V3MF_EBUSY";
    case -3: return "V3MF_ENOTFOUND";
    case -2: return "V3MF_EEXIST";
    case -1: return "V3MF_EARG";
    default: return "V3MF_UNKNOWN";
  }
#endif
}

namespace detail {

inline std::atomic<const V3MF_API*>& ApiSlot() {
  static std::atomic<const V3MF_API*> s_api{nullptr};
  return s_api;
}

inline std::atomic<bool>& MhInitializedSlot() {
  static std::atomic<bool> s_inited{false};
  return s_inited;
}

inline void SetErr(std::string* error, const std::string& msg) {
  if (error) *error = msg;
}

inline const char* SafeName(const char* name) {
  return (name && name[0]) ? name : "<unnamed>";
}

} // namespace detail

inline void SetV3mfApi(const V3MF_API* api) {
  detail::ApiSlot().store(api, std::memory_order_release);
}

inline const V3MF_API* GetV3mfApi() {
  return detail::ApiSlot().load(std::memory_order_acquire);
}

inline bool IsPluginMode() {
#if defined(FREIGHT_V3MF_PLUGIN)
  return true;
#else
  return GetV3mfApi() != nullptr;
#endif
}

inline bool IsV3mfBackend() {
#if defined(FREIGHT_V3MF_PLUGIN) || defined(FREIGHT_ENABLE_V3MF_BRIDGE_CORE)
  return GetV3mfApi() != nullptr;
#else
  return false;
#endif
}

inline bool Initialize(std::string* error = nullptr) {
#if defined(FREIGHT_V3MF_PLUGIN) || defined(FREIGHT_ENABLE_V3MF_BRIDGE_CORE)
  const V3MF_API* api = GetV3mfApi();
  if (api) {
    if (!V3MF_HAS(api, hook_raw) || !V3MF_HAS(api, unhook)) {
      detail::SetErr(error, "V3MF_API missing required hook_raw/unhook functions");
      return false;
    }
    if (error) error->clear();
    return true;
  }
#if defined(FREIGHT_V3MF_PLUGIN)
  detail::SetErr(error, "V3MF_API not set in plugin mode");
  return false;
#else
  detail::SetErr(error, "V3MF_API not set in bridge test mode");
  return false;
#endif
#else
  if (detail::MhInitializedSlot().load(std::memory_order_acquire)) {
    if (error) error->clear();
    return true;
  }
  const MH_STATUS st = MH_Initialize();
  if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) {
    detail::SetErr(error, std::string("MH_Initialize failed: ") + MH_StatusToString(st));
    return false;
  }
  detail::MhInitializedSlot().store(true, std::memory_order_release);
  if (error) error->clear();
  return true;
#endif
}

// Installs a V3MF multi-subscriber safe hook with pre and/or post callbacks.
// Requires active V3MF backend and api->hook_safe; at least one of pre/post must be non-null.
inline bool InstallSafe(const char* name, void* target,
                        v3mf_hook_fn pre, v3mf_hook_fn post, void* user,
                        std::string* error = nullptr) {
  if (!target || (!pre && !post)) {
    detail::SetErr(error, std::string("invalid safe hook target/callbacks for ") + detail::SafeName(name));
    return false;
  }
#if defined(FREIGHT_V3MF_PLUGIN) || defined(FREIGHT_ENABLE_V3MF_BRIDGE_CORE)
  const V3MF_API* api = GetV3mfApi();
  if (!api) {
    detail::SetErr(error, std::string("V3MF_API unavailable for ") + detail::SafeName(name));
    return false;
  }
  if (!V3MF_HAS(api, hook_safe)) {
    detail::SetErr(error, std::string("V3MF_API missing hook_safe for ") + detail::SafeName(name));
    return false;
  }
  const int rc = api->hook_safe(target, pre, post, user);
  if (rc != V3MF_OK) {
    detail::SetErr(error, std::string("hook_safe failed for ") + detail::SafeName(name) +
                              " (" + StatusName(rc) + ", rc=" + std::to_string(rc) + ")");
    return false;
  }
  if (error) error->clear();
  return true;
#else
  (void)user;
  detail::SetErr(error, std::string("InstallSafe requires V3MF backend for ") + detail::SafeName(name));
  return false;
#endif
}

// Installs and enables a single target hook.
// Never invokes MH_EnableHook(MH_ALL_HOOKS) or MH_RemoveHook.
// Static persistent-slot contract for Kind::Raw (and outOriginal != nullptr):
// - In production hot paths, outOriginal must point to a process-lifetime static/global
//   slot (never a stack local or destructible member) and detours must read it via
//   acquire-load because V3MF unhook retains the trampoline for in-flight callers.
// In V3MF plugin mode:
// - Kind::Raw dispatches to api->hook_raw(target, detour, outOriginal).
// - Kind::Safe dispatches to InstallSafe(name, target, pre=detour, post=nullptr, user=nullptr)
//   when outOriginal == nullptr (true v3mf_hook_fn callback), or safely falls back to
//   api->hook_raw(target, detour, outOriginal) when outOriginal != nullptr so raw
//   trampoline detours never suffer a V3MF_HookCall ABI mismatch.
inline bool Install(const char* name, void* target, void* detour,
                    void** outOriginal, Kind kind, std::string* error = nullptr) {
  if (!target || !detour) {
    detail::SetErr(error, std::string("invalid hook target/detour for ") + detail::SafeName(name));
    return false;
  }
#if defined(FREIGHT_V3MF_PLUGIN) || defined(FREIGHT_ENABLE_V3MF_BRIDGE_CORE)
  if (kind == Kind::Safe && outOriginal == nullptr) {
    return InstallSafe(name, target, reinterpret_cast<v3mf_hook_fn>(detour), nullptr, nullptr, error);
  }
  const V3MF_API* api = GetV3mfApi();
  if (!api) {
    detail::SetErr(error, std::string("V3MF_API unavailable for ") + detail::SafeName(name));
    return false;
  }
  if (!V3MF_HAS(api, hook_raw)) {
    detail::SetErr(error, std::string("V3MF_API missing hook_raw for ") + detail::SafeName(name));
    return false;
  }
  const int rc = api->hook_raw(target, detour, outOriginal);
  if (rc != V3MF_OK) {
    detail::SetErr(error, std::string("hook_raw failed for ") + detail::SafeName(name) +
                              " (" + StatusName(rc) + ", rc=" + std::to_string(rc) + ")");
    return false;
  }
  if (error) error->clear();
  return true;
#else
  (void)kind;
  if (!Initialize(error)) return false;
  MH_STATUS st = MH_CreateHook(target, detour, outOriginal);
  if (st != MH_OK && st != MH_ERROR_ALREADY_CREATED) {
    detail::SetErr(error, std::string("MH_CreateHook failed for ") + detail::SafeName(name) +
                              ": " + MH_StatusToString(st));
    return false;
  }
  st = MH_EnableHook(target);
  if (st != MH_OK && st != MH_ERROR_ENABLED) {
    detail::SetErr(error, std::string("MH_EnableHook failed for ") + detail::SafeName(name) +
                              ": " + MH_StatusToString(st));
    return false;
  }
  if (error) error->clear();
  return true;
#endif
}

inline bool Disable(void* target, std::string* error = nullptr) {
  if (!target) {
    detail::SetErr(error, "invalid hook target for disable");
    return false;
  }
#if defined(FREIGHT_V3MF_PLUGIN) || defined(FREIGHT_ENABLE_V3MF_BRIDGE_CORE)
  const V3MF_API* api = GetV3mfApi();
  if (!api || !V3MF_HAS(api, unhook)) {
    detail::SetErr(error, "V3MF_API unhook unavailable");
    return false;
  }
  const int rc = api->unhook(target);
  if (rc != V3MF_OK) {
    detail::SetErr(error, std::string("unhook failed (") + StatusName(rc) +
                              ", rc=" + std::to_string(rc) + ")");
    return false;
  }
  if (error) error->clear();
  return true;
#else
  const MH_STATUS st = MH_DisableHook(target);
  if (st != MH_OK && st != MH_ERROR_DISABLED) {
    detail::SetErr(error, std::string("MH_DisableHook failed: ") + MH_StatusToString(st));
    return false;
  }
  if (error) error->clear();
  return true;
#endif
}

inline bool Enable(void* target, std::string* error = nullptr) {
  if (!target) {
    detail::SetErr(error, "invalid hook target for enable");
    return false;
  }
#if defined(FREIGHT_V3MF_PLUGIN) || defined(FREIGHT_ENABLE_V3MF_BRIDGE_CORE)
  detail::SetErr(error, "V3MF has no separate re-enable API; call Install()/InstallSafe() to reuse retained trampoline");
  return false;
#else
  const MH_STATUS st = MH_EnableHook(target);
  if (st != MH_OK && st != MH_ERROR_ENABLED) {
    detail::SetErr(error, std::string("MH_EnableHook failed: ") + MH_StatusToString(st));
    return false;
  }
  if (error) error->clear();
  return true;
#endif
}

} // namespace v3::hooks

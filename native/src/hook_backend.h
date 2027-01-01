#pragma once
#include <atomic>
#include <cstdint>
#include <string>

#if defined(FREIGHT_V3MF_PLUGIN) || defined(FREIGHT_ENABLE_V3MF_BRIDGE_CORE)
#include "../third_party/v3mf/v3mf.h"
#else
struct V3MF_API;
#include "MinHook.h"
#endif

namespace v3::hooks {

enum class Kind {
  Raw,
  Safe
};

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

// Installs and enables a single target hook.
// Never invokes MH_EnableHook(MH_ALL_HOOKS) or MH_RemoveHook.
// In V3MF plugin mode:
// - Kind::Raw dispatches to api->hook_raw(target, detour, outOriginal).
// - Kind::Safe dispatches to api->hook_safe(target, detour, nullptr, nullptr) when
//   outOriginal == nullptr (true v3mf_hook_fn callback), or safely falls back to
//   api->hook_raw(target, detour, outOriginal) when outOriginal != nullptr so raw
//   trampoline detours never suffer a V3MF_HookCall ABI mismatch.
inline bool Install(const char* name, void* target, void* detour,
                    void** outOriginal, Kind kind, std::string* error = nullptr) {
  if (!target || !detour) {
    detail::SetErr(error, std::string("invalid hook target/detour for ") + detail::SafeName(name));
    return false;
  }
#if defined(FREIGHT_V3MF_PLUGIN) || defined(FREIGHT_ENABLE_V3MF_BRIDGE_CORE)
  const V3MF_API* api = GetV3mfApi();
  if (!api) {
    detail::SetErr(error, std::string("V3MF_API unavailable for ") + detail::SafeName(name));
    return false;
  }
  if (kind == Kind::Safe && outOriginal == nullptr) {
    if (!V3MF_HAS(api, hook_safe)) {
      detail::SetErr(error, std::string("V3MF_API missing hook_safe for ") + detail::SafeName(name));
      return false;
    }
    const int rc = api->hook_safe(target, reinterpret_cast<v3mf_hook_fn>(detour), nullptr, nullptr);
    if (rc != V3MF_OK) {
      detail::SetErr(error, std::string("hook_safe failed for ") + detail::SafeName(name) +
                                " (rc=" + std::to_string(rc) + ")");
      return false;
    }
    if (error) error->clear();
    return true;
  }
  if (!V3MF_HAS(api, hook_raw)) {
    detail::SetErr(error, std::string("V3MF_API missing hook_raw for ") + detail::SafeName(name));
    return false;
  }
  const int rc = api->hook_raw(target, detour, outOriginal);
  if (rc != V3MF_OK) {
    detail::SetErr(error, std::string("hook_raw failed for ") + detail::SafeName(name) +
                              " (rc=" + std::to_string(rc) + ")");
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
    detail::SetErr(error, "unhook failed (rc=" + std::to_string(rc) + ")");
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
  detail::SetErr(error, "re-enable not supported by V3MF API v1");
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

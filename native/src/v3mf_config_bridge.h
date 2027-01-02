#pragma once

#include "../third_party/v3mf/v3mf_config.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace v3 {

// 10 player-facing settings bridged to v3mf.config.v1.
// V2 settlement / transaction-price switches remain strictly frozen and MUST NEVER
// be exposed here.
struct ConfigBridgeValues {
  bool nativeEnabled = true;
  float economyBeta = 1.0f;
  bool economySettle = true;
  float economyK1 = 20.0f;
  float economyTransportPerFreight = 0.05f;
  float economyImpactMin = 0.15f;
  float economyMaxLaStep = 0.10f;
  int routeMode = 2;  // 0 = chord, 1 = province approximation, 2 = authored splines
  bool nativeVariables = true;  // V3MF_CONFIG_RESTART
  bool autoTest = true;         // V3MF_CONFIG_RESTART

  template <typename SettingsT>
  static ConfigBridgeValues FromSettings(const SettingsT& s) {
    ConfigBridgeValues out;
    out.nativeEnabled = s.nativeEnabled;
    out.economyBeta = s.economyBeta;
    out.economySettle = s.economySettle;
    out.economyK1 = s.economyK1;
    out.economyTransportPerFreight = s.economyTransportPerFreight;
    out.economyImpactMin = s.economyImpactMin;
    out.economyMaxLaStep = s.economyMaxLaStep;
    out.routeMode = s.routeMode;
    out.nativeVariables = s.nativeVariables;
    out.autoTest = s.autoTest;
    return out;
  }

  template <typename SettingsT>
  void ApplyToSettings(SettingsT& s, bool includeRestartKeys = true) const {
    s.nativeEnabled = nativeEnabled;
    s.economyBeta = economyBeta;
    s.economySettle = economySettle;
    s.economyK1 = economyK1;
    s.economyTransportPerFreight = economyTransportPerFreight;
    s.economyImpactMin = economyImpactMin;
    s.economyMaxLaStep = economyMaxLaStep;
    s.routeMode = routeMode;
    if (includeRestartKeys) {
      s.nativeVariables = nativeVariables;
      s.autoTest = autoTest;
    }
  }
};

namespace config_bridge {

inline constexpr size_t kOptionCount = 10u;
inline constexpr size_t kLiveOptionCount = 8u;
inline constexpr size_t kRouteModeChoiceCount = 3u;

inline constexpr const wchar_t* kSeededMarkerFileName = L".v3mf_config_seeded";
inline constexpr const wchar_t* kFreightIniFileName = L"freight.ini";

// Option keys registered in v3mf.config.v1 (and matched in freight.ini).
inline constexpr const char* kKeyNativeEnabled = "native_enabled";
inline constexpr const char* kKeyEconomyBeta = "economy_beta";
inline constexpr const char* kKeyEconomySettle = "economy_settle";
inline constexpr const char* kKeyEconomyK1 = "economy_k1";
inline constexpr const char* kKeyEconomyCTrans = "economy_c_trans";
inline constexpr const char* kKeyEconomyImpactMin = "economy_impact_min";
inline constexpr const char* kKeyEconomyMaxLaStep = "economy_max_la_step";
inline constexpr const char* kKeyRouteMode = "route_mode";
inline constexpr const char* kKeyNativeVariables = "native_variables";
inline constexpr const char* kKeyAutoTest = "auto_test";

// Localization keys (must stay 100% identical to tools/native_gui.py).
inline constexpr const char* kLocNativeEnabled = "V3_FREIGHT_CFG_NATIVE_ENABLED";
inline constexpr const char* kLocEconomyBeta = "V3_FREIGHT_CFG_ECONOMY_BETA";
inline constexpr const char* kLocEconomySettle = "V3_FREIGHT_CFG_ECONOMY_SETTLE";
inline constexpr const char* kLocEconomyK1 = "V3_FREIGHT_CFG_ECONOMY_K1";
inline constexpr const char* kLocEconomyCTrans = "V3_FREIGHT_CFG_ECONOMY_CTRANS";
inline constexpr const char* kLocEconomyImpactMin = "V3_FREIGHT_CFG_ECONOMY_IMPACT_MIN";
inline constexpr const char* kLocEconomyMaxLaStep = "V3_FREIGHT_CFG_ECONOMY_MAX_LA_STEP";
inline constexpr const char* kLocRouteMode = "V3_FREIGHT_CFG_ROUTE_MODE";
inline constexpr const char* kLocRouteModeChord = "V3_FREIGHT_CFG_ROUTE_MODE_CHORD";
inline constexpr const char* kLocRouteModeProvince = "V3_FREIGHT_CFG_ROUTE_MODE_PROVINCE";
inline constexpr const char* kLocRouteModeAuthored = "V3_FREIGHT_CFG_ROUTE_MODE_AUTHORED";
inline constexpr const char* kLocNativeVariables = "V3_FREIGHT_CFG_NATIVE_VARS";
inline constexpr const char* kLocAutoTest = "V3_FREIGHT_CFG_AUTO_TEST";

} // namespace config_bridge

// Bridges freight.ini and V3MF's optional v3mf.config.v1 service with a two-state
// lossless seeding protocol:
//   1. Phase 1 must already have completed read-only MigrateLegacyResources so any
//      legacy freight.ini is present at <pluginDir>/freight.ini.
//   2. OnMainReady calls DefineOptions(api, pluginDir, settings):
//      - Registers all 10 options using canonical defaults as `initial` (so the menu's
//        "Reset to defaults" remains accurate).
//      - If <pluginDir>/.v3mf_config_seeded is absent AND freight.ini exists, NEVER calls
//        config->get() to overwrite `settings` (preserving legacy economy_beta=0 /
//        economy_settle=0).
//      - If already seeded (or fresh install without freight.ini), reads config->get()
//        into `settings`.
//   3. OnPluginsLoaded (V3MF_EVENT_PLUGINS_LOADED):
//      - If seeding is pending, activates re-entrancy guard `m_seedingInProgress = true`,
//        pushes all 10 current `settings` values via config->set(), and writes
//        <pluginDir>/.v3mf_config_seeded atomically ONLY when all 10 calls succeed.
//      - If already seeded, syncs all 10 values from config->get() into `settings`.
//   4. OnConfigChanged (V3MF_EVENT_CONFIG_CHANGED):
//      - Immediately returns if `m_seedingInProgress` is true.
//      - Reads the 8 live (non-RESTART) options into `settings` and invokes the
//        change callback (so the caller can reconfigure and write back freight.ini
//        while preserving the remaining 18 keys).
//      - Treats V3MF_EBUSY / V3MF_CONFIG_ECONFLICT as non-destructive warnings.
//   5. OnServiceRemoved("v3mf.config.v1") or missing service:
//      - Cleanly falls back to pure freight.ini mode with zero dangling pointers.
class V3mfConfigBridge {
 public:
  using LiveChangeCallback = std::function<void(const ConfigBridgeValues& updatedValues)>;

  V3mfConfigBridge() = default;
  ~V3mfConfigBridge() = default;

  V3mfConfigBridge(const V3mfConfigBridge&) = delete;
  V3mfConfigBridge& operator=(const V3mfConfigBridge&) = delete;

  // Called during V3MF_EVENT_MAIN_READY (or non-early v3mf_plugin_load).
  // Returns true when v3mf.config.v1 is active and all 10 options are defined.
  // Returns false when falling back to pure freight.ini (leaves `settings` untouched).
  bool DefineOptions(const V3MF_API* api, const std::wstring& pluginDir,
                     ConfigBridgeValues& settings);

  // Called during V3MF_EVENT_PLUGINS_LOADED on the main thread.
  // Seeds legacy freight.ini values if pending, or syncs active values from host if seeded.
  bool OnPluginsLoaded(ConfigBridgeValues& settings);

  // Called during V3MF_EVENT_CONFIG_CHANGED on the main thread.
  // Returns true if at least one of the 8 live options changed and was applied.
  bool OnConfigChanged(ConfigBridgeValues& settings);

  // Pushes locally edited settings (e.g. from the ImGui debug overlay) to v3mf.config.v1
  // on the main thread. Returns V3MF_OK on success, or the V3MF status code on conflict/busy/error.
  int PushValuesToHost(const ConfigBridgeValues& settings);

  // Handles V3MF_EVENT_SERVICE_REMOVED. Returns true if v3mf.config.v1 was detached.
  bool OnServiceRemoved(const char* serviceName);

  // Optional convenience helpers to bind directly to V3MF's event bus.
  bool SubscribeEvents(const V3MF_API* api, ConfigBridgeValues* boundSettings,
                       LiveChangeCallback onLiveChanged = nullptr);
  void UnsubscribeEvents(const V3MF_API* api);

  void SetLiveChangeCallback(LiveChangeCallback cb) { m_onLiveChanged = std::move(cb); }

  bool IsServiceActive() const noexcept { return m_config != nullptr && m_defined; }
  bool IsPendingSeed() const noexcept { return m_pendingSeed; }
  bool IsSeeded() const noexcept { return m_seeded; }
  bool IsSeedingInProgress() const noexcept { return m_seedingInProgress; }

  std::wstring SeededMarkerPath() const;
  std::wstring FreightIniPath() const;

  static int32_t EncodeOptionValue(size_t index, const ConfigBridgeValues& values) noexcept;
  static void DecodeOptionValue(size_t index, int32_t rawValue,
                                ConfigBridgeValues& values) noexcept;

  // Reads the 10 bridged keys from `iniPath` into `values` (leaving defaults or prior
  // fields untouched for missing keys). Uses fail-closed parsing for economy switches.
  static bool ReadFreightIniValues(const std::wstring& iniPath, ConfigBridgeValues& values,
                                   bool* outFileExists = nullptr);

  // Atomically updates bridged keys in `iniPath` while preserving all other keys
  // (such as the remaining 18 freight.ini settings), comments, and ordering.
  // When `includeRestartKeys` is false, only the 8 live options are updated.
  static bool SyncFreightIniPreservingOtherKeys(const std::wstring& iniPath,
                                                const ConfigBridgeValues& values,
                                                bool includeRestartKeys = false,
                                                std::string* error = nullptr);

 private:
  void LogWarn(const char* fmt, ...) const;
  void LogInfo(const char* fmt, ...) const;
  bool ReadAllFromHost(ConfigBridgeValues& settings);

  static void OnPluginsLoadedEvent(const char* eventName, void* data, void* user);
  static void OnConfigChangedEvent(const char* eventName, void* data, void* user);
  static void OnServiceRemovedEvent(const char* eventName, void* data, void* user);

  const V3MF_API* m_api = nullptr;
  const V3MF_Config* m_config = nullptr;
  std::wstring m_pluginDir;

  bool m_defined = false;
  bool m_pendingSeed = false;
  bool m_seeded = false;
  bool m_freshInstallNeedsMarker = false;
  bool m_seedingInProgress = false;
  bool m_hasLastLiveValues = false;
  std::array<int32_t, config_bridge::kLiveOptionCount> m_lastLiveValues{};

  bool m_eventsSubscribed = false;
  ConfigBridgeValues* m_boundSettings = nullptr;
  LiveChangeCallback m_onLiveChanged;
};

} // namespace v3

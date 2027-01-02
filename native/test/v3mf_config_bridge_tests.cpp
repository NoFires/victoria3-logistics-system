#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "../third_party/v3mf/v3mf_testkit.h"
#include "embedded_assets.h"
#include "v3mf_config_bridge.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace v3;
namespace fs = std::filesystem;

#define CHECK(expr)                                                                 \
  do {                                                                              \
    if (!(expr)) {                                                                  \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr);                  \
      std::exit(1);                                                                 \
    }                                                                               \
  } while (0)

namespace {

// Strict in-memory mock of PR #33 v3mf.config.v1 (mirrors src/framework/src/config.c).
struct MockConfigState {
  struct Entry {
    uint32_t kind = 0;
    uint32_t flags = 0;
    std::string label;
    int32_t initial = 0;
    int32_t low = 0;
    int32_t high = 1;
    int32_t step = 1;
    uint32_t decimals = 0;
    std::vector<std::string> choices;
    int32_t active = 0;
    int32_t saved = 0;
  };

  bool accepting = true;
  bool emitOnSet = false;
  int getCalls = 0;
  int setCalls = 0;
  int defineCalls = 0;
  int forcedGetError = V3MF_OK;
  std::string failSetKey;
  int failSetRc = V3MF_OK;
  std::map<std::string, int32_t> preloadedIni;
  std::map<std::string, Entry> options;
  std::vector<std::string> defineOrder;

  void Reset() {
    accepting = true;
    emitOnSet = false;
    getCalls = 0;
    setCalls = 0;
    defineCalls = 0;
    forcedGetError = V3MF_OK;
    failSetKey.clear();
    failSetRc = V3MF_OK;
    preloadedIni.clear();
    options.clear();
    defineOrder.clear();
  }

  static bool ValidValue(const Entry& e, int32_t v) {
    return v >= e.low && v <= e.high && (int64_t(v) - e.low) % e.step == 0;
  }

  static bool ValidToken(const char* s, size_t maxLen, bool allowDots) {
    if (!s || !s[0]) return false;
    for (size_t i = 0; s[i]; ++i) {
      const char c = s[i];
      const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '_' || c == '-' || (allowDots && c == '.');
      if (i >= maxLen || !ok) return false;
    }
    return true;
  }
};

MockConfigState g_cfg;

int MockDefine(const V3MF_Option* opt) {
  ++g_cfg.defineCalls;
  if (!g_cfg.accepting) return V3MF_EBUSY;
  if (!opt || opt->struct_size < sizeof(V3MF_Option) || (opt->flags & ~V3MF_CONFIG_RESTART)) {
    return V3MF_EARG;
  }
  if (!MockConfigState::ValidToken(opt->key, 48, false) ||
      !MockConfigState::ValidToken(opt->label, 95, true)) {
    return V3MF_EARG;
  }
  if (g_cfg.options.count(opt->key)) return V3MF_EEXIST;

  MockConfigState::Entry e;
  e.kind = opt->kind;
  e.flags = opt->flags;
  e.label = opt->label;
  e.initial = opt->initial;
  e.step = 1;
  if (opt->kind == V3MF_CONFIG_BOOL) {
    e.low = 0;
    e.high = 1;
  } else if (opt->kind == V3MF_CONFIG_NUMBER) {
    if (opt->decimals > 3 || opt->minimum >= opt->maximum || opt->step <= 0) return V3MF_EARG;
    e.low = opt->minimum;
    e.high = opt->maximum;
    e.step = opt->step;
    e.decimals = opt->decimals;
    if (!MockConfigState::ValidValue(e, e.high)) return V3MF_EARG;
  } else if (opt->kind == V3MF_CONFIG_CHOICE) {
    if (!opt->choices || opt->count < 2 || opt->count > V3MF_CONFIG_MAX_CHOICES) return V3MF_EARG;
    e.low = 0;
    e.high = int32_t(opt->count) - 1;
    for (uint32_t i = 0; i < opt->count; ++i) {
      if (!MockConfigState::ValidToken(opt->choices[i], 95, true)) return V3MF_EARG;
      e.choices.emplace_back(opt->choices[i]);
    }
  } else {
    return V3MF_EARG;
  }
  if (!MockConfigState::ValidValue(e, e.initial)) return V3MF_EARG;

  int32_t v = e.initial;
  if (auto it = g_cfg.preloadedIni.find(opt->key); it != g_cfg.preloadedIni.end()) {
    if (MockConfigState::ValidValue(e, it->second)) v = it->second;
  }
  e.active = v;
  e.saved = v;
  g_cfg.options.emplace(opt->key, std::move(e));
  g_cfg.defineOrder.emplace_back(opt->key);
  return V3MF_OK;
}

int MockGet(const char* key, int32_t* active) {
  ++g_cfg.getCalls;
  if (!key || !active) return V3MF_EARG;
  if (g_cfg.forcedGetError != V3MF_OK) return g_cfg.forcedGetError;
  auto it = g_cfg.options.find(key);
  if (it == g_cfg.options.end()) return V3MF_ENOTFOUND;
  *active = it->second.active;
  return V3MF_OK;
}

int MockGetSaved(const char* key, int32_t* saved) {
  if (!key || !saved) return V3MF_EARG;
  if (g_cfg.forcedGetError != V3MF_OK) return g_cfg.forcedGetError;
  auto it = g_cfg.options.find(key);
  if (it == g_cfg.options.end()) return V3MF_ENOTFOUND;
  *saved = it->second.saved;
  return V3MF_OK;
}

int MockSet(const char* key, int32_t value) {
  ++g_cfg.setCalls;
  if (g_cfg.accepting) return V3MF_EBUSY;
  if (!key) return V3MF_EARG;
  if (!g_cfg.failSetKey.empty() && g_cfg.failSetKey == key) return g_cfg.failSetRc;
  auto it = g_cfg.options.find(key);
  if (it == g_cfg.options.end()) return V3MF_ENOTFOUND;
  if (!MockConfigState::ValidValue(it->second, value)) return V3MF_EARG;
  const bool liveChanged =
      ((it->second.flags & V3MF_CONFIG_RESTART) == 0u) && (it->second.active != value);
  it->second.saved = value;
  if ((it->second.flags & V3MF_CONFIG_RESTART) == 0u) {
    it->second.active = value;
  }
  if (liveChanged && g_cfg.emitOnSet) {
    // Simulate synchronous re-entrant V3MF_EVENT_CONFIG_CHANGED during seeding.
    v3mf_testkit_emit(V3MF_EVENT_CONFIG_CHANGED, nullptr);
  }
  return V3MF_OK;
}

int MockReset(const char* key) {
  if (!key) return V3MF_EARG;
  auto it = g_cfg.options.find(key);
  if (it == g_cfg.options.end()) return V3MF_ENOTFOUND;
  return MockSet(key, it->second.initial);
}

int MockRequestPage(const char*, const char*) { return V3MF_OK; }
int MockPageActive(void) { return 0; }

const V3MF_Config g_mockConfigService = {
    uint32_t(sizeof(V3MF_Config)),
    V3MF_CONFIG_VERSION,
    &MockDefine,
    &MockGet,
    &MockGetSaved,
    &MockSet,
    &MockReset,
    &MockRequestPage,
    &MockPageActive,
};

std::string ReadAll(const fs::path& p) {
  std::ifstream ifs(p, std::ios::binary);
  CHECK(ifs.good());
  std::ostringstream oss;
  oss << ifs.rdbuf();
  return oss.str();
}

void WriteAll(const fs::path& p, const std::string& content) {
  fs::create_directories(p.parent_path());
  std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
  CHECK(ofs.good());
  ofs.write(content.data(), std::streamsize(content.size()));
  CHECK(ofs.good());
}

fs::path MakeTestDir(const wchar_t* suffix) {
  wchar_t tmp[MAX_PATH]{};
  CHECK(GetTempPathW(MAX_PATH, tmp) > 0);
  fs::path dir = fs::path(tmp) / (L"v3_cfg_bridge_test_" + std::to_wstring(GetCurrentProcessId()) + L"_" + suffix);
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  CHECK(!ec);
  return dir;
}

// 1. Legacy player with economy_beta=0 & economy_settle=0: first launch must NEVER overwrite
//    in-memory values with defaults during DefineOptions, must suppress re-entrant config_changed
//    during OnPluginsLoaded seeding, and must atomically persist .v3mf_config_seeded only after all 10 succeed.
void TestLegacyFirstSeedPreservesZeroAndGuardsReentrancy() {
  const fs::path pluginDir = MakeTestDir(L"legacy_seed");
  const fs::path iniPath = pluginDir / L"freight.ini";
  WriteAll(iniPath,
           "building_flow_version=1\n"
           "arrow_type=ironroadBlue\n"
           "native_enabled=1\n"
           "economy_beta=0\n"
           "economy_settle=0\n"
           "economy_k1=15\n"
           "economy_c_trans=0.12\n"
           "economy_impact_min=0.25\n"
           "economy_max_la_step=0.08\n"
           "route_mode=1\n"
           "native_variables=0\n"
           "auto_test=0\n");

  ConfigBridgeValues settings;
  bool iniExists = false;
  CHECK(V3mfConfigBridge::ReadFreightIniValues(iniPath.wstring(), settings, &iniExists) && iniExists);
  CHECK(settings.economyBeta == 0.0f && !settings.economySettle);
  CHECK(settings.routeMode == 1 && !settings.nativeVariables && !settings.autoTest);

  const V3MF_API* api = v3mf_testkit_open_mock(/*quiet=*/1);
  CHECK(api != nullptr);
  g_cfg.Reset();
  g_cfg.emitOnSet = true;  // Force synchronous config_changed inside every live config->set().
  CHECK(v3mf_testkit_provide(V3MF_CONFIG_SERVICE, &g_mockConfigService) == V3MF_OK);

  V3mfConfigBridge bridge;
  int liveCallbackCount = 0;
  CHECK(bridge.SubscribeEvents(api, &settings, [&](const ConfigBridgeValues&) {
    ++liveCallbackCount;
  }));

  // Phase 2a: V3MF_EVENT_MAIN_READY (config accepting definitions, set() still forbidden).
  CHECK(bridge.DefineOptions(api, pluginDir.wstring(), settings));
  CHECK(bridge.IsServiceActive());
  CHECK(bridge.IsPendingSeed());
  CHECK(!bridge.IsSeeded());

  // Verify exact 10 options registered with canonical defaults & zero v2 transaction-price switches.
  CHECK(g_cfg.defineCalls == 10);
  CHECK(g_cfg.options.size() == 10);
  CHECK(g_cfg.options.at("economy_beta").initial == 100);
  CHECK(g_cfg.options.at("economy_settle").initial == 1);
  CHECK(g_cfg.options.at("route_mode").choices.size() == 3);
  CHECK((g_cfg.options.at("native_variables").flags & V3MF_CONFIG_RESTART) != 0u);
  CHECK((g_cfg.options.at("auto_test").flags & V3MF_CONFIG_RESTART) != 0u);
  for (const auto& [k, e] : g_cfg.options) {
    CHECK(k.find("v2") == std::string::npos);
    CHECK(e.label.rfind("V3_FREIGHT_CFG_", 0) == 0);
  }

  // CRITICAL (#29.2): DefineOptions must NOT have called config->get() or overwritten economy_beta=0 / settle=0!
  CHECK(g_cfg.getCalls == 0);
  CHECK(settings.economyBeta == 0.0f);
  CHECK(!settings.economySettle);
  CHECK(settings.routeMode == 1);
  CHECK(!settings.nativeVariables);
  CHECK(!settings.autoTest);
  CHECK(!fs::exists(pluginDir / L".v3mf_config_seeded"));

  // Host finishes loading plugins (accepting=0) and emits V3MF_EVENT_PLUGINS_LOADED.
  g_cfg.accepting = false;
  CHECK(v3mf_testkit_emit(V3MF_EVENT_PLUGINS_LOADED, nullptr) == V3MF_OK);

  // Re-entrancy guard must have suppressed every config_changed emitted during seeding.
  CHECK(!bridge.IsSeedingInProgress());
  CHECK(!bridge.IsPendingSeed());
  CHECK(bridge.IsSeeded());
  CHECK(g_cfg.setCalls == 10);
  CHECK(liveCallbackCount == 0);
  CHECK(fs::is_regular_file(pluginDir / L".v3mf_config_seeded"));

  // Host config now holds legacy player's exact 10 values (including economy_beta=0, economy_settle=0).
  CHECK(g_cfg.options.at("economy_beta").saved == 0 && g_cfg.options.at("economy_beta").active == 0);
  CHECK(g_cfg.options.at("economy_settle").saved == 0 && g_cfg.options.at("economy_settle").active == 0);
  CHECK(g_cfg.options.at("economy_k1").saved == 150);
  CHECK(g_cfg.options.at("economy_c_trans").saved == 12);
  CHECK(g_cfg.options.at("economy_impact_min").saved == 25);
  CHECK(g_cfg.options.at("economy_max_la_step").saved == 8);
  CHECK(g_cfg.options.at("route_mode").saved == 1);
  CHECK(g_cfg.options.at("native_variables").saved == 0);
  CHECK(g_cfg.options.at("auto_test").saved == 0);

  // A delayed echo V3MF_EVENT_CONFIG_CHANGED with unchanged live values must not trigger redundant writeback.
  CHECK(v3mf_testkit_emit(V3MF_EVENT_CONFIG_CHANGED, nullptr) == V3MF_OK);
  CHECK(liveCallbackCount == 0);

  bridge.UnsubscribeEvents(api);
  v3mf_testkit_close();
  std::error_code ec;
  fs::remove_all(pluginDir, ec);
}

// 2. Partial set() failure (both EIO and ECONFLICT/EBUSY) MUST NOT persist .v3mf_config_seeded,
//    must keep in-memory legacy settings intact, must block subsequent config_changed while
//    seeding remains pending (never pulling unseeded defaults economy_beta=100/settle=1), and
//    must retry cleanly on next launch.
void TestPartialSeedFailureSkipsMarkerAndRetries() {
  const fs::path pluginDir = MakeTestDir(L"partial_fail");
  const fs::path iniPath = pluginDir / L"freight.ini";
  const std::string legacyIni = "economy_beta=0\neconomy_settle=0\nroute_mode=0\n";
  WriteAll(iniPath, legacyIni);

  struct FailCase {
    const char* key;
    int rc;
  };
  // Include failure on the very first key ("native_enabled") with ECONFLICT/EBUSY so host
  // still holds unseeded defaults economy_beta=100 / economy_settle=1 when config_changed fires.
  const FailCase cases[] = {
      {"economy_k1", V3MF_CONFIG_EIO},
      {"economy_k1", V3MF_CONFIG_ECONFLICT},
      {"economy_k1", V3MF_EBUSY},
      {"native_enabled", V3MF_CONFIG_ECONFLICT},
      {"native_enabled", V3MF_EBUSY},
  };

  for (const auto& fc : cases) {
    ConfigBridgeValues settings;
    CHECK(V3mfConfigBridge::ReadFreightIniValues(iniPath.wstring(), settings));
    CHECK(settings.economyBeta == 0.0f && !settings.economySettle && settings.routeMode == 0);

    const V3MF_API* api = v3mf_testkit_open_mock(/*quiet=*/1);
    g_cfg.Reset();
    g_cfg.failSetKey = fc.key;
    g_cfg.failSetRc = fc.rc;
    CHECK(v3mf_testkit_provide(V3MF_CONFIG_SERVICE, &g_mockConfigService) == V3MF_OK);

    V3mfConfigBridge bridge;
    int callbackCount = 0;
    CHECK(bridge.SubscribeEvents(api, &settings, [&](const ConfigBridgeValues& updated) {
      ++callbackCount;
      V3mfConfigBridge::SyncFreightIniPreservingOtherKeys(iniPath.wstring(), updated);
    }));
    CHECK(bridge.DefineOptions(api, pluginDir.wstring(), settings));
    CHECK(bridge.IsPendingSeed());

    g_cfg.accepting = false;
    CHECK(!bridge.OnPluginsLoaded(settings));
    CHECK(bridge.IsPendingSeed());
    CHECK(!bridge.IsSeeded());
    CHECK(!fs::exists(pluginDir / L".v3mf_config_seeded"));

    // Subsequent V3MF_EVENT_CONFIG_CHANGED while m_pendingSeed==true MUST be blocked so
    // unseeded host defaults (economy_beta=100 / economy_settle=1) never overwrite memory or INI.
    const int getsBefore = g_cfg.getCalls;
    CHECK(v3mf_testkit_emit(V3MF_EVENT_CONFIG_CHANGED, nullptr) == V3MF_OK);
    CHECK(!bridge.OnConfigChanged(settings));
    CHECK(g_cfg.getCalls == getsBefore);
    CHECK(callbackCount == 0);
    CHECK(settings.economyBeta == 0.0f && !settings.economySettle && settings.routeMode == 0);
    CHECK(ReadAll(iniPath) == legacyIni);
    CHECK(!fs::exists(pluginDir / L".v3mf_config_seeded"));

    bridge.UnsubscribeEvents(api);
    v3mf_testkit_close();
  }

  // Next startup succeeds when host stops failing and atomically creates .v3mf_config_seeded.
  {
    ConfigBridgeValues settings;
    CHECK(V3mfConfigBridge::ReadFreightIniValues(iniPath.wstring(), settings));
    const V3MF_API* api = v3mf_testkit_open_mock(/*quiet=*/1);
    g_cfg.Reset();
    CHECK(v3mf_testkit_provide(V3MF_CONFIG_SERVICE, &g_mockConfigService) == V3MF_OK);

    V3mfConfigBridge bridge;
    CHECK(bridge.DefineOptions(api, pluginDir.wstring(), settings));
    g_cfg.accepting = false;
    CHECK(bridge.OnPluginsLoaded(settings));
    CHECK(bridge.IsSeeded() && !bridge.IsPendingSeed());
    CHECK(fs::is_regular_file(pluginDir / L".v3mf_config_seeded"));
    CHECK(g_cfg.options.at("economy_beta").saved == 0);
    CHECK(g_cfg.options.at("economy_settle").saved == 0);
    v3mf_testkit_close();
  }

  std::error_code ec;
  fs::remove_all(pluginDir, ec);
}

// 3. Second launch (marker already exists) reads all 10 values from config->get() into memory.
void TestSecondLaunchReadsFromHostConfig() {
  const fs::path pluginDir = MakeTestDir(L"second_launch");
  WriteAll(pluginDir / L"freight.ini", "economy_beta=1\neconomy_settle=1\nroute_mode=2\nnative_variables=1\nauto_test=1\n");
  WriteAll(pluginDir / L".v3mf_config_seeded", "seeded\n");

  ConfigBridgeValues settings;
  CHECK(V3mfConfigBridge::ReadFreightIniValues((pluginDir / L"freight.ini").wstring(), settings));
  CHECK(settings.economyBeta == 1.0f && settings.economySettle && settings.routeMode == 2);

  const V3MF_API* api = v3mf_testkit_open_mock(/*quiet=*/1);
  g_cfg.Reset();
  g_cfg.preloadedIni = {
      {"native_enabled", 0},
      {"economy_beta", 35},
      {"economy_settle", 0},
      {"economy_k1", 320},
      {"economy_c_trans", 14},
      {"economy_impact_min", 40},
      {"economy_max_la_step", 22},
      {"route_mode", 0},
      {"native_variables", 0},
      {"auto_test", 0},
  };
  CHECK(v3mf_testkit_provide(V3MF_CONFIG_SERVICE, &g_mockConfigService) == V3MF_OK);

  V3mfConfigBridge bridge;
  CHECK(bridge.DefineOptions(api, pluginDir.wstring(), settings));
  CHECK(bridge.IsSeeded() && !bridge.IsPendingSeed());
  CHECK(g_cfg.getCalls == 10);

  g_cfg.accepting = false;
  CHECK(bridge.OnPluginsLoaded(settings));
  CHECK(g_cfg.setCalls == 0);
  CHECK(!settings.nativeEnabled);
  CHECK(std::fabs(settings.economyBeta - 0.35f) < 1e-5f);
  CHECK(!settings.economySettle);
  CHECK(std::fabs(settings.economyK1 - 32.0f) < 1e-5f);
  CHECK(std::fabs(settings.economyTransportPerFreight - 0.14f) < 1e-5f);
  CHECK(std::fabs(settings.economyImpactMin - 0.40f) < 1e-5f);
  CHECK(std::fabs(settings.economyMaxLaStep - 0.22f) < 1e-5f);
  CHECK(settings.routeMode == 0);
  CHECK(!settings.nativeVariables);
  CHECK(!settings.autoTest);

  v3mf_testkit_close();
  std::error_code ec;
  fs::remove_all(pluginDir, ec);
}

// 4. Live config_changed updates the 8 live options, leaves the 2 RESTART options untouched in
//    memory, writes back freight.ini while preserving all 18 other keys intact, and treats
//    V3MF_EBUSY / V3MF_CONFIG_ECONFLICT as non-destructive warnings.
void TestLiveConfigChangedPreservesAll18OtherKeysAndHandlesConflicts() {
  const fs::path pluginDir = MakeTestDir(L"live_change");
  const fs::path iniPath = pluginDir / L"freight.ini";

  // Full 28-key freight.ini (10 bridged keys + 18 non-bridged keys + version header + comment).
  const std::string initialIni =
      "# player comment preserved\n"
      "building_flow_version=1\n"
      "arrow_type=ironroadBlue\n"
      "height_scale=0.25\n"
      "height_offset=1.5\n"
      "coord_scale=1.25\n"
      "native_enabled=1\n"
      "route_mode=2\n"
      "auto_test=1\n"
      "preview_consumption=250\n"
      "test_snapshot=1\n"
      "probe_variables=1\n"
      "probe_write=0\n"
      "native_variables=1\n"
      "test_hide_variable=1\n"
      "probe_economy=1\n"
      "probe_access=1\n"
      "test_world_change=0\n"
      "probe_market=1\n"
      "probe_register=1\n"
      "probe_registry=1\n"
      "probe_panel_market=1\n"
      "market_override=42\n"
      "piggyback=1\n"
      "economy_beta=1\n"
      "economy_settle=1\n"
      "economy_k1=20\n"
      "economy_c_trans=0.05\n"
      "economy_impact_min=0.15\n"
      "economy_max_la_step=0.1\n";
  WriteAll(iniPath, initialIni);
  WriteAll(pluginDir / L".v3mf_config_seeded", "seeded\n");

  ConfigBridgeValues settings;
  CHECK(V3mfConfigBridge::ReadFreightIniValues(iniPath.wstring(), settings));

  const V3MF_API* api = v3mf_testkit_open_mock(/*quiet=*/1);
  g_cfg.Reset();
  CHECK(v3mf_testkit_provide(V3MF_CONFIG_SERVICE, &g_mockConfigService) == V3MF_OK);

  V3mfConfigBridge bridge;
  int callbackCount = 0;
  CHECK(bridge.SubscribeEvents(api, &settings, [&](const ConfigBridgeValues& updated) {
    ++callbackCount;
    std::string err;
    CHECK(V3mfConfigBridge::SyncFreightIniPreservingOtherKeys(
        iniPath.wstring(), updated, /*includeRestartKeys=*/false, &err));
  }));

  CHECK(bridge.DefineOptions(api, pluginDir.wstring(), settings));
  g_cfg.accepting = false;
  CHECK(v3mf_testkit_emit(V3MF_EVENT_PLUGINS_LOADED, nullptr) == V3MF_OK);

  // User changes live options in the V3MF menu (plus modifies a RESTART option's saved value).
  g_cfg.options.at("native_enabled").active = 0;
  g_cfg.options.at("economy_beta").active = 45;
  g_cfg.options.at("economy_settle").active = 0;
  g_cfg.options.at("economy_k1").active = 350;
  g_cfg.options.at("economy_c_trans").active = 18;
  g_cfg.options.at("economy_impact_min").active = 30;
  g_cfg.options.at("economy_max_la_step").active = 15;
  g_cfg.options.at("route_mode").active = 1;
  // RESTART options only change `saved` in real host, never active runtime behavior.
  g_cfg.options.at("native_variables").saved = 0;
  g_cfg.options.at("auto_test").saved = 0;

  CHECK(v3mf_testkit_emit(V3MF_EVENT_CONFIG_CHANGED, nullptr) == V3MF_OK);
  CHECK(callbackCount == 1);
  CHECK(!settings.nativeEnabled);
  CHECK(std::fabs(settings.economyBeta - 0.45f) < 1e-5f);
  CHECK(!settings.economySettle);
  CHECK(std::fabs(settings.economyK1 - 35.0f) < 1e-5f);
  CHECK(std::fabs(settings.economyTransportPerFreight - 0.18f) < 1e-5f);
  CHECK(std::fabs(settings.economyImpactMin - 0.30f) < 1e-5f);
  CHECK(std::fabs(settings.economyMaxLaStep - 0.15f) < 1e-5f);
  CHECK(settings.routeMode == 1);
  // 2 RESTART options stay at their startup runtime values.
  CHECK(settings.nativeVariables);
  CHECK(settings.autoTest);

  // Verify freight.ini updated the 8 live keys AND preserved all 18 other keys + comment verbatim.
  const std::string updatedText = ReadAll(iniPath);
  const std::vector<std::string> preservedLines = {
      "# player comment preserved",
      "building_flow_version=1",
      "arrow_type=ironroadBlue",
      "height_scale=0.25",
      "height_offset=1.5",
      "coord_scale=1.25",
      "preview_consumption=250",
      "test_snapshot=1",
      "probe_variables=1",
      "probe_write=0",
      "native_variables=1",
      "auto_test=1",
      "test_hide_variable=1",
      "probe_economy=1",
      "probe_access=1",
      "test_world_change=0",
      "probe_market=1",
      "probe_register=1",
      "probe_registry=1",
      "probe_panel_market=1",
      "market_override=42",
      "piggyback=1",
  };
  for (const auto& expectedLine : preservedLines) {
    CHECK(updatedText.find(expectedLine + "\n") != std::string::npos);
  }
  ConfigBridgeValues reloaded;
  CHECK(V3mfConfigBridge::ReadFreightIniValues(iniPath.wstring(), reloaded));
  CHECK(!reloaded.nativeEnabled && std::fabs(reloaded.economyBeta - 0.45f) < 1e-5f);
  CHECK(!reloaded.economySettle && std::fabs(reloaded.economyK1 - 35.0f) < 1e-5f);
  CHECK(std::fabs(reloaded.economyTransportPerFreight - 0.18f) < 1e-5f);
  CHECK(std::fabs(reloaded.economyImpactMin - 0.30f) < 1e-5f);
  CHECK(std::fabs(reloaded.economyMaxLaStep - 0.15f) < 1e-5f);
  CHECK(reloaded.routeMode == 1);

  // V3MF_EBUSY / V3MF_CONFIG_ECONFLICT during OnConfigChanged must NOT overwrite memory or fire callback.
  for (int conflictRc : {V3MF_EBUSY, V3MF_CONFIG_ECONFLICT}) {
    g_cfg.forcedGetError = conflictRc;
    CHECK(!bridge.OnConfigChanged(settings));
    CHECK(callbackCount == 1);
    CHECK(std::fabs(settings.economyBeta - 0.45f) < 1e-5f);
  }
  g_cfg.forcedGetError = V3MF_OK;

  // PushValuesToHost hitting V3MF_CONFIG_ECONFLICT / V3MF_EBUSY logs warn and does not overwrite.
  ConfigBridgeValues localEdit = settings;
  localEdit.economyBeta = 0.80f;
  g_cfg.failSetKey = "economy_beta";
  g_cfg.failSetRc = V3MF_CONFIG_ECONFLICT;
  CHECK(bridge.PushValuesToHost(localEdit) == V3MF_CONFIG_ECONFLICT);
  CHECK(g_cfg.options.at("economy_beta").active == 45);
  g_cfg.failSetRc = V3MF_EBUSY;
  CHECK(bridge.PushValuesToHost(localEdit) == V3MF_EBUSY);
  CHECK(g_cfg.options.at("economy_beta").active == 45);
  g_cfg.failSetKey.clear();

  bridge.UnsubscribeEvents(api);
  v3mf_testkit_close();
  std::error_code ec;
  fs::remove_all(pluginDir, ec);
}

// 5. Missing v3mf.config.v1 service AND runtime V3MF_EVENT_SERVICE_REMOVED both gracefully
//    degrade 100% to pure freight.ini without touching settings or dereferencing removed tables.
void TestMissingAndWithdrawnServiceFallback() {
  const fs::path pluginDir = MakeTestDir(L"fallback");
  const fs::path iniPath = pluginDir / L"freight.ini";
  WriteAll(iniPath, "economy_beta=0\neconomy_settle=0\nroute_mode=1\n");

  // Case A: service absent from startup.
  {
    ConfigBridgeValues settings;
    CHECK(V3mfConfigBridge::ReadFreightIniValues(iniPath.wstring(), settings));
    const V3MF_API* api = v3mf_testkit_open_mock(/*quiet=*/1);
    V3mfConfigBridge bridge;
    CHECK(!bridge.DefineOptions(api, pluginDir.wstring(), settings));
    CHECK(!bridge.IsServiceActive());
    CHECK(!bridge.OnPluginsLoaded(settings));
    CHECK(!bridge.OnConfigChanged(settings));
    CHECK(bridge.PushValuesToHost(settings) == V3MF_ENOTFOUND);
    CHECK(settings.economyBeta == 0.0f && !settings.economySettle && settings.routeMode == 1);
    CHECK(!fs::exists(pluginDir / L".v3mf_config_seeded"));
    v3mf_testkit_close();
  }

  // Case B: service present initially, then withdrawn via V3MF_EVENT_SERVICE_REMOVED.
  {
    ConfigBridgeValues settings;
    CHECK(V3mfConfigBridge::ReadFreightIniValues(iniPath.wstring(), settings));
    const V3MF_API* api = v3mf_testkit_open_mock(/*quiet=*/1);
    g_cfg.Reset();
    CHECK(v3mf_testkit_provide(V3MF_CONFIG_SERVICE, &g_mockConfigService) == V3MF_OK);

    V3mfConfigBridge bridge;
    int callbackCount = 0;
    CHECK(bridge.SubscribeEvents(api, &settings, [&](const ConfigBridgeValues&) {
      ++callbackCount;
    }));
    CHECK(bridge.DefineOptions(api, pluginDir.wstring(), settings));
    CHECK(bridge.IsServiceActive());
    g_cfg.accepting = false;
    CHECK(v3mf_testkit_emit(V3MF_EVENT_PLUGINS_LOADED, nullptr) == V3MF_OK);
    CHECK(bridge.IsSeeded());

    // Host withdraws v3mf.config.v1 -> emits V3MF_EVENT_SERVICE_REMOVED automatically.
    CHECK(v3mf_testkit_withdraw(V3MF_CONFIG_SERVICE) == V3MF_OK);
    CHECK(!bridge.IsServiceActive());

    // Subsequent events or pushes are safe no-ops and never call the withdrawn service table.
    const int prevGets = g_cfg.getCalls;
    const int prevSets = g_cfg.setCalls;
    CHECK(v3mf_testkit_emit(V3MF_EVENT_CONFIG_CHANGED, nullptr) == V3MF_OK);
    CHECK(bridge.PushValuesToHost(settings) == V3MF_ENOTFOUND);
    CHECK(g_cfg.getCalls == prevGets && g_cfg.setCalls == prevSets);
    CHECK(callbackCount == 0);
    CHECK(settings.economyBeta == 0.0f && !settings.economySettle && settings.routeMode == 1);

    bridge.UnsubscribeEvents(api);
    v3mf_testkit_close();
  }

  std::error_code ec;
  fs::remove_all(pluginDir, ec);
}

// 6. Step quantization safeguards: economy_beta=0 -> 0, small positive beta stays non-zero (5),
//    and non-step legacy values snap cleanly to valid V3MF config.c multiples.
void TestQuantizationAndDefaultsRoundTrip() {
  ConfigBridgeValues v;
  CHECK(V3mfConfigBridge::EncodeOptionValue(1, v) == 100);
  CHECK(V3mfConfigBridge::EncodeOptionValue(3, v) == 200);
  CHECK(V3mfConfigBridge::EncodeOptionValue(4, v) == 5);
  CHECK(V3mfConfigBridge::EncodeOptionValue(5, v) == 15);
  CHECK(V3mfConfigBridge::EncodeOptionValue(6, v) == 10);

  v.economyBeta = 0.0f;
  CHECK(V3mfConfigBridge::EncodeOptionValue(1, v) == 0);
  v.economyBeta = 0.01f;  // Must not silently disable a positive beta.
  CHECK(V3mfConfigBridge::EncodeOptionValue(1, v) == 5);
  v.economyBeta = 0.33f;  // Snaps to nearest step of 5 (35).
  CHECK(V3mfConfigBridge::EncodeOptionValue(1, v) == 35);
  v.economyK1 = 25.4f;    // Snaps to nearest step of 10 (250).
  CHECK(V3mfConfigBridge::EncodeOptionValue(3, v) == 250);
  v.economyTransportPerFreight = 9.9f;  // Clamps to 200 (2.00).
  CHECK(V3mfConfigBridge::EncodeOptionValue(4, v) == 200);
}

// 7. C-ABI event callbacks swallow C++ exceptions instead of unwinding across host boundary.
void TestEventCallbacksCatchExceptions() {
  const fs::path pluginDir = MakeTestDir(L"callback_catch");
  WriteAll(pluginDir / L".v3mf_config_seeded", "seeded\n");

  ConfigBridgeValues settings;
  const V3MF_API* api = v3mf_testkit_open_mock(/*quiet=*/1);
  g_cfg.Reset();
  CHECK(v3mf_testkit_provide(V3MF_CONFIG_SERVICE, &g_mockConfigService) == V3MF_OK);

  V3mfConfigBridge bridge;
  int threwCount = 0;
  CHECK(bridge.SubscribeEvents(api, &settings, [&](const ConfigBridgeValues&) {
    ++threwCount;
    throw std::runtime_error("simulated callback exception");
  }));
  CHECK(bridge.DefineOptions(api, pluginDir.wstring(), settings));
  g_cfg.accepting = false;
  CHECK(v3mf_testkit_emit(V3MF_EVENT_PLUGINS_LOADED, nullptr) == V3MF_OK);

  g_cfg.options.at("economy_beta").active = 50;
  // Must NOT propagate out of the C-ABI event handler.
  CHECK(v3mf_testkit_emit(V3MF_EVENT_CONFIG_CHANGED, nullptr) == V3MF_OK);
  CHECK(threwCount == 1);
  CHECK(std::fabs(settings.economyBeta - 0.50f) < 1e-5f);

  bridge.UnsubscribeEvents(api);
  v3mf_testkit_close();
  std::error_code ec;
  fs::remove_all(pluginDir, ec);
}

struct TkVfsMock {
  static int MountMem(const char*, const void*, size_t, uint32_t) { return V3MF_OK; }
  static int MountDir(const char*, const char*, uint32_t) { return V3MF_OK; }
  static int MountArc(const char* id, const char*, uint32_t) {
    if (!id) return V3MF_EARG;
    ++s_mounts;
    return V3MF_OK;
  }
  static int Unmount(void) { return V3MF_OK; }
  static int Query(const char* id, V3MF_VfsMountInfo* out) {
    if (!id || !out || out->struct_size < sizeof(*out)) return V3MF_EARG;
    out->struct_size = uint32_t(sizeof(*out));
    out->mounted = 1u;
    out->kind = V3MF_VFS_KIND_ARCHIVE;
    return V3MF_OK;
  }
  static uint64_t Invalidate(void) { return ++s_epoch; }
  static inline int s_mounts = 0;
  static inline uint64_t s_epoch = 0;
};

// 8. End-to-end Wave 2 v3mf.vfs.v1 service provide/withdraw via official v3mf_testkit.h event bus.
void TestVfsPathAWithTestkitWithdrawEvent() {
  TkVfsMock::s_mounts = 0;
  TkVfsMock::s_epoch = 0;
  const V3MF_Vfs vfsSvc = {
      uint32_t(sizeof(V3MF_Vfs)),
      V3MF_VFS_VERSION,
      &TkVfsMock::MountMem,
      &TkVfsMock::MountDir,
      &TkVfsMock::MountArc,
      &TkVfsMock::Unmount,
      &TkVfsMock::Query,
      &TkVfsMock::Invalidate,
  };

  const V3MF_API* api = v3mf_testkit_open_mock(/*quiet=*/1);
  CHECK(api != nullptr);
  CHECK(v3mf_testkit_provide(V3MF_VFS_SERVICE, &vfsSvc) == V3MF_OK);

  EmbeddedVfsMountController vfsCtrl;
  int fallbackHooks = 0;
  int fallbackNegs = 0;
  auto onRemoved = [](const char*, void* data, void* user) {
    auto* c = static_cast<EmbeddedVfsMountController*>(user);
    const auto* ev = static_cast<const V3MF_ServiceRemoved*>(data);
    if (c && ev && ev->struct_size >= sizeof(*ev)) {
      c->OnServiceRemoved(ev->name);
    }
  };
  CHECK(api->on_event(V3MF_EVENT_SERVICE_REMOVED, onRemoved, &vfsCtrl) == V3MF_OK);
  CHECK(vfsCtrl.Activate(
      api,
      "C:/game/binaries/V3Performance/plugins/v3_freight/assets-111.zip",
      "C:/game/binaries/V3Performance/plugins/v3_freight/native-gui-222.zip",
      {[&](std::string*) { ++fallbackHooks; return true; },
       [&]() { ++fallbackNegs; }}));
  CHECK(vfsCtrl.Backend() == EmbeddedVfsBackend::V3mfVfsService);
  CHECK(vfsCtrl.LocalHooksInstalled());
  CHECK(TkVfsMock::s_mounts == 2 && TkVfsMock::s_epoch == 1u && fallbackHooks == 1);

  // Official testkit withdraw clears service table and emits V3MF_EVENT_SERVICE_REMOVED.
  CHECK(v3mf_testkit_withdraw(V3MF_VFS_SERVICE) == V3MF_OK);
  CHECK(vfsCtrl.Backend() == EmbeddedVfsBackend::LocalMountHook);
  CHECK(fallbackHooks == 1 && fallbackNegs == 1);
  vfsCtrl.InvalidateNegCache();
  CHECK(TkVfsMock::s_epoch == 1u && fallbackNegs == 2);

  api->off_event(V3MF_EVENT_SERVICE_REMOVED, onRemoved, &vfsCtrl);
  v3mf_testkit_close();
}

} // namespace

int main() {
  TestQuantizationAndDefaultsRoundTrip();
  TestLegacyFirstSeedPreservesZeroAndGuardsReentrancy();
  TestPartialSeedFailureSkipsMarkerAndRetries();
  TestSecondLaunchReadsFromHostConfig();
  TestLiveConfigChangedPreservesAll18OtherKeysAndHandlesConflicts();
  TestMissingAndWithdrawnServiceFallback();
  TestEventCallbacksCatchExceptions();
  TestVfsPathAWithTestkitWithdrawEvent();
  std::puts("PASS: v3mf_config_bridge + Wave 2 v3mf.vfs.v1 testkit lifecycle");
  return 0;
}

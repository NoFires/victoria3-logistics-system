#include "v3mf_config_bridge.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <locale>
#include <sstream>
#include <string_view>
#include <vector>

namespace v3 {
namespace {

using namespace v3::config_bridge;

struct OptionSpec {
  const char* key;
  const char* label;
  uint32_t kind;
  uint32_t flags;
  int32_t initial;
  int32_t minimum;
  int32_t maximum;
  int32_t step;
  uint32_t decimals;
  uint32_t choiceCount;
  const char* const* choices;
};

constexpr const char* kRouteModeChoices[kRouteModeChoiceCount] = {
    kLocRouteModeChord,
    kLocRouteModeProvince,
    kLocRouteModeAuthored,
};

// First 8 entries are live (flags=0); last 2 entries require restart (V3MF_CONFIG_RESTART).
// Must strictly match V3MF config.c validation: (maximum - minimum) % step == 0 and
// (initial - minimum) % step == 0.
constexpr std::array<OptionSpec, kOptionCount> kOptions = {{
    {kKeyNativeEnabled,    kLocNativeEnabled,    V3MF_CONFIG_BOOL,   0u,                  1,   0, 1,   1,  0u, 0u, nullptr},
    {kKeyEconomyBeta,      kLocEconomyBeta,      V3MF_CONFIG_NUMBER, 0u,                  100, 0, 100, 5,  2u, 0u, nullptr},
    {kKeyEconomySettle,    kLocEconomySettle,    V3MF_CONFIG_BOOL,   0u,                  1,   0, 1,   1,  0u, 0u, nullptr},
    {kKeyEconomyK1,        kLocEconomyK1,        V3MF_CONFIG_NUMBER, 0u,                  200, 0, 500, 10, 1u, 0u, nullptr},
    {kKeyEconomyCTrans,    kLocEconomyCTrans,    V3MF_CONFIG_NUMBER, 0u,                  5,   1, 200, 1,  2u, 0u, nullptr},
    {kKeyEconomyImpactMin, kLocEconomyImpactMin, V3MF_CONFIG_NUMBER, 0u,                  15,  0, 100, 5,  2u, 0u, nullptr},
    {kKeyEconomyMaxLaStep, kLocEconomyMaxLaStep, V3MF_CONFIG_NUMBER, 0u,                  10,  1, 100, 1,  2u, 0u, nullptr},
    {kKeyRouteMode,        kLocRouteMode,        V3MF_CONFIG_CHOICE, 0u,                  2,   0, 2,   1,  0u, kRouteModeChoiceCount, kRouteModeChoices},
    {kKeyNativeVariables,  kLocNativeVariables,  V3MF_CONFIG_BOOL,   V3MF_CONFIG_RESTART, 1,   0, 1,   1,  0u, 0u, nullptr},
    {kKeyAutoTest,         kLocAutoTest,         V3MF_CONFIG_BOOL,   V3MF_CONFIG_RESTART, 1,   0, 1,   1,  0u, 0u, nullptr},
}};

constexpr bool ValidateOptionSpecs() {
  for (size_t i = 0; i < kOptions.size(); ++i) {
    const auto& o = kOptions[i];
    if (i < kLiveOptionCount && (o.flags & V3MF_CONFIG_RESTART) != 0u) return false;
    if (i >= kLiveOptionCount && (o.flags & V3MF_CONFIG_RESTART) == 0u) return false;
    if (o.kind == V3MF_CONFIG_NUMBER) {
      if (o.decimals > 3u || o.minimum >= o.maximum || o.step <= 0) return false;
      if ((o.maximum - o.minimum) % o.step != 0) return false;
      if (o.initial < o.minimum || o.initial > o.maximum) return false;
      if ((o.initial - o.minimum) % o.step != 0) return false;
    } else if (o.kind == V3MF_CONFIG_CHOICE) {
      if (o.choiceCount < 2u || o.choiceCount > V3MF_CONFIG_MAX_CHOICES || !o.choices) return false;
      if (o.initial < 0 || o.initial >= int32_t(o.choiceCount)) return false;
    } else if (o.kind == V3MF_CONFIG_BOOL) {
      if (o.initial != 0 && o.initial != 1) return false;
    } else {
      return false;
    }
  }
  return true;
}

static_assert(ValidateOptionSpecs(), "kOptions must satisfy V3MF v3mf.config.v1 invariants");

class SeedingGuard {
 public:
  explicit SeedingGuard(bool& flag) noexcept : m_flag(flag) { m_flag = true; }
  ~SeedingGuard() noexcept { m_flag = false; }
  SeedingGuard(const SeedingGuard&) = delete;
  SeedingGuard& operator=(const SeedingGuard&) = delete;

 private:
  bool& m_flag;
};

std::wstring TrimTrailingSep(std::wstring path) {
  while (path.size() > 1 && (path.back() == L'\\' || path.back() == L'/')) {
    if (path.size() == 3 && path[1] == L':') break;
    path.pop_back();
  }
  return path;
}

bool IsRegularFile(const std::wstring& path) {
  if (path.empty()) return false;
  std::error_code ec;
  return std::filesystem::is_regular_file(std::filesystem::path(path), ec) && !ec;
}

bool AsciiIEquals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    auto lower = [](unsigned char c) -> char {
      return (c >= 'A' && c <= 'Z') ? char(c + ('a' - 'A')) : char(c);
    };
    if (lower(static_cast<unsigned char>(a[i])) != lower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

std::string_view TrimAsciiView(std::string_view s) {
  auto isSpace = [](unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
  };
  while (!s.empty() && isSpace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
  while (!s.empty() && isSpace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
  return s;
}

bool AtomicWriteText(const std::wstring& target, std::string_view content, std::string* error) {
  if (target.empty()) {
    if (error) *error = "empty target path";
    return false;
  }
  const std::filesystem::path targetPath(target);
  const auto parent = targetPath.parent_path();
  if (!parent.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
    if (ec) {
      if (error) *error = "failed to create parent directory: " + ec.message();
      return false;
    }
  }
  static std::atomic<uint64_t> s_seq{0};
  const std::wstring tmp = target + L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                           std::to_wstring(s_seq.fetch_add(1u, std::memory_order_relaxed) + 1u);
  HANDLE file = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    if (error) *error = "CreateFileW failed (" + std::to_string(GetLastError()) + ")";
    return false;
  }
  DWORD written = 0;
  bool ok = content.empty() ||
            (WriteFile(file, content.data(), static_cast<DWORD>(content.size()), &written, nullptr) &&
             written == static_cast<DWORD>(content.size()));
  if (ok) ok = FlushFileBuffers(file) != 0;
  CloseHandle(file);
  if (ok) {
    ok = MoveFileExW(tmp.c_str(), target.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
  }
  if (!ok) {
    const DWORD lastErr = GetLastError();
    DeleteFileW(tmp.c_str());
    if (error) *error = "atomic write failed (Win32 " + std::to_string(lastErr) + ")";
    return false;
  }
  if (error) error->clear();
  return true;
}

int32_t SnapToStep(double scaledValue, int32_t minimum, int32_t maximum, int32_t step) noexcept {
  if (!std::isfinite(scaledValue)) return minimum;
  const double clamped = std::clamp(scaledValue, double(minimum), double(maximum));
  const double steps = std::round((clamped - double(minimum)) / double(step));
  const int64_t snapped = int64_t(minimum) + int64_t(steps) * int64_t(step);
  return static_cast<int32_t>(std::clamp<int64_t>(snapped, minimum, maximum));
}

bool IsTransientConflict(int rc) noexcept {
  return rc == V3MF_EBUSY || rc == V3MF_CONFIG_ECONFLICT;
}

std::string FormatFloatClassic(float v) {
  std::ostringstream oss;
  oss.imbue(std::locale::classic());
  oss << v;
  return oss.str();
}

std::string FormatOptionForIni(size_t index, const ConfigBridgeValues& values) {
  switch (index) {
    case 0: return values.nativeEnabled ? "1" : "0";
    case 1: return FormatFloatClassic(values.economyBeta);
    case 2: return values.economySettle ? "1" : "0";
    case 3: return FormatFloatClassic(values.economyK1);
    case 4: return FormatFloatClassic(values.economyTransportPerFreight);
    case 5: return FormatFloatClassic(values.economyImpactMin);
    case 6: return FormatFloatClassic(values.economyMaxLaStep);
    case 7: return std::to_string(std::clamp(values.routeMode, 0, 2));
    case 8: return values.nativeVariables ? "1" : "0";
    case 9: return values.autoTest ? "1" : "0";
    default: return "0";
  }
}

bool ParseFloatStrict(std::string_view text, float lo, float hi, float& out) {
  float v = 0.0f;
  const auto end = text.data() + text.size();
  const auto res = std::from_chars(text.data(), end, v);
  if (res.ec == std::errc{} && res.ptr == end && std::isfinite(v) && v >= lo && v <= hi) {
    out = v;
    return true;
  }
  return false;
}

bool ParseBoolStrict(std::string_view text, bool& out) {
  if (text == "1" || AsciiIEquals(text, "true") || AsciiIEquals(text, "yes") ||
      AsciiIEquals(text, "on")) {
    out = true;
    return true;
  }
  if (text == "0" || AsciiIEquals(text, "false") || AsciiIEquals(text, "no") ||
      AsciiIEquals(text, "off")) {
    out = false;
    return true;
  }
  return false;
}

bool ParseIntStrict(std::string_view text, int& out) {
  int v = 0;
  const auto end = text.data() + text.size();
  const auto res = std::from_chars(text.data(), end, v);
  if (res.ec == std::errc{} && res.ptr == end) {
    out = v;
    return true;
  }
  return false;
}

} // namespace

void V3mfConfigBridge::LogWarn(const char* fmt, ...) const {
  if (!m_api || !V3MF_HAS(m_api, log) || !fmt) return;
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  m_api->log(V3MF_LOG_WARN, "v3_freight.config", "%s", buf);
}

void V3mfConfigBridge::LogInfo(const char* fmt, ...) const {
  if (!m_api || !V3MF_HAS(m_api, log) || !fmt) return;
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  m_api->log(V3MF_LOG_INFO, "v3_freight.config", "%s", buf);
}

std::wstring V3mfConfigBridge::SeededMarkerPath() const {
  return m_pluginDir.empty() ? std::wstring{} : (m_pluginDir + L"\\" + kSeededMarkerFileName);
}

std::wstring V3mfConfigBridge::FreightIniPath() const {
  return m_pluginDir.empty() ? std::wstring{} : (m_pluginDir + L"\\" + kFreightIniFileName);
}

int32_t V3mfConfigBridge::EncodeOptionValue(size_t index,
                                            const ConfigBridgeValues& values) noexcept {
  switch (index) {
    case 0: return values.nativeEnabled ? 1 : 0;
    case 1: {
      if (!std::isfinite(values.economyBeta) || values.economyBeta <= 0.0f) return 0;
      int32_t snapped = SnapToStep(double(values.economyBeta) * 100.0, 0, 100, 5);
      // Preserve non-zero beta as enabled (minimum 0.05) instead of silently turning it off.
      if (snapped == 0) snapped = 5;
      return snapped;
    }
    case 2: return values.economySettle ? 1 : 0;
    case 3: return SnapToStep(double(values.economyK1) * 10.0, 0, 500, 10);
    case 4: return SnapToStep(double(values.economyTransportPerFreight) * 100.0, 1, 200, 1);
    case 5: return SnapToStep(double(values.economyImpactMin) * 100.0, 0, 100, 5);
    case 6: return SnapToStep(double(values.economyMaxLaStep) * 100.0, 1, 100, 1);
    case 7: return (values.routeMode >= 0 && values.routeMode <= 2) ? values.routeMode : 2;
    case 8: return values.nativeVariables ? 1 : 0;
    case 9: return values.autoTest ? 1 : 0;
    default: return 0;
  }
}

void V3mfConfigBridge::DecodeOptionValue(size_t index, int32_t rawValue,
                                         ConfigBridgeValues& values) noexcept {
  switch (index) {
    case 0: values.nativeEnabled = (rawValue != 0); break;
    case 1: values.economyBeta = float(std::clamp(rawValue, 0, 100)) / 100.0f; break;
    case 2: values.economySettle = (rawValue != 0); break;
    case 3: values.economyK1 = float(std::clamp(rawValue, 0, 500)) / 10.0f; break;
    case 4: values.economyTransportPerFreight = float(std::clamp(rawValue, 1, 200)) / 100.0f; break;
    case 5: values.economyImpactMin = float(std::clamp(rawValue, 0, 100)) / 100.0f; break;
    case 6: values.economyMaxLaStep = float(std::clamp(rawValue, 1, 100)) / 100.0f; break;
    case 7: values.routeMode = (rawValue >= 0 && rawValue <= 2) ? rawValue : 2; break;
    case 8: values.nativeVariables = (rawValue != 0); break;
    case 9: values.autoTest = (rawValue != 0); break;
    default: break;
  }
}

bool V3mfConfigBridge::ReadAllFromHost(ConfigBridgeValues& settings) {
  if (!m_config || !m_defined) return false;
  std::array<int32_t, kOptionCount> values{};
  for (size_t i = 0; i < kOptionCount; ++i) {
    const int rc = m_config->get(kOptions[i].key, &values[i]);
    if (rc != V3MF_OK) {
      if (IsTransientConflict(rc)) {
        LogWarn("v3mf.config.v1 get(%s) busy/conflict rc=%d; keeping in-memory settings",
                kOptions[i].key, rc);
      } else {
        LogWarn("v3mf.config.v1 get(%s) failed rc=%d; keeping in-memory settings",
                kOptions[i].key, rc);
      }
      return false;
    }
  }
  for (size_t i = 0; i < kOptionCount; ++i) {
    DecodeOptionValue(i, values[i], settings);
  }
  for (size_t i = 0; i < kLiveOptionCount; ++i) {
    m_lastLiveValues[i] = values[i];
  }
  m_hasLastLiveValues = true;
  return true;
}

bool V3mfConfigBridge::DefineOptions(const V3MF_API* api, const std::wstring& pluginDir,
                                     ConfigBridgeValues& settings) {
  m_api = api;
  m_config = nullptr;
  m_pluginDir = TrimTrailingSep(pluginDir);
  m_defined = false;
  m_pendingSeed = false;
  m_seeded = false;
  m_freshInstallNeedsMarker = false;
  m_hasLastLiveValues = false;

  if (!api) return false;
  const V3MF_Config* cfg = v3mf_config_get(api);
  if (!cfg) {
    LogInfo("v3mf.config.v1 unavailable; staying on pure freight.ini");
    return false;
  }

  for (const auto& spec : kOptions) {
    V3MF_Option opt{};
    opt.struct_size = static_cast<uint32_t>(sizeof(V3MF_Option));
    opt.kind = spec.kind;
    opt.flags = spec.flags;
    opt.key = spec.key;
    opt.label = spec.label;
    opt.initial = spec.initial;
    if (spec.kind == V3MF_CONFIG_NUMBER) {
      opt.minimum = spec.minimum;
      opt.maximum = spec.maximum;
      opt.step = spec.step;
      opt.decimals = spec.decimals;
    } else if (spec.kind == V3MF_CONFIG_CHOICE) {
      opt.count = spec.choiceCount;
      opt.choices = spec.choices;
    }
    const int rc = cfg->define(&opt);
    if (rc != V3MF_OK && rc != V3MF_EEXIST) {
      LogWarn("v3mf.config.v1 define(%s) failed rc=%d; falling back to pure freight.ini",
              spec.key, rc);
      return false;
    }
  }

  m_config = cfg;
  m_defined = true;

  const bool markerExists = IsRegularFile(SeededMarkerPath());
  const bool iniExists = IsRegularFile(FreightIniPath());
  if (!markerExists && iniExists) {
    // CRITICAL (#29.2): Legacy freight.ini exists and has not been seeded yet.
    // NEVER call config->get() here, or framework.ini defaults would overwrite
    // economy_beta=0 / economy_settle=0 before OnPluginsLoaded seeds them!
    m_pendingSeed = true;
    m_seeded = false;
    LogInfo("v3mf.config.v1 options defined; deferring legacy freight.ini seeding to plugins_loaded");
    return true;
  }

  if (markerExists) {
    m_seeded = true;
    m_pendingSeed = false;
    ReadAllFromHost(settings);
    return true;
  }

  // Fresh install without freight.ini: accept host values (canonical defaults or pre-edited
  // framework.ini) and write marker once plugins_loaded completes.
  m_freshInstallNeedsMarker = true;
  m_pendingSeed = false;
  m_seeded = false;
  ReadAllFromHost(settings);
  return true;
}

bool V3mfConfigBridge::OnPluginsLoaded(ConfigBridgeValues& settings) {
  if (!m_config || !m_defined) return false;

  if (m_pendingSeed) {
    SeedingGuard guard(m_seedingInProgress);
    std::array<int32_t, kOptionCount> encoded{};
    for (size_t i = 0; i < kOptionCount; ++i) {
      encoded[i] = EncodeOptionValue(i, settings);
    }

    bool allSucceeded = true;
    for (size_t i = 0; i < kOptionCount; ++i) {
      const int rc = m_config->set(kOptions[i].key, encoded[i]);
      if (rc != V3MF_OK) {
        allSucceeded = false;
        if (IsTransientConflict(rc)) {
          LogWarn("v3mf.config.v1 seed set(%s=%d) busy/conflict rc=%d; keeping freight.ini and retrying next launch",
                  kOptions[i].key, int(encoded[i]), rc);
          break;
        }
        LogWarn("v3mf.config.v1 seed set(%s=%d) failed rc=%d; marker will NOT be written",
                kOptions[i].key, int(encoded[i]), rc);
      }
    }

    if (!allSucceeded) {
      // Leave .v3mf_config_seeded absent so the next startup retries cleanly.
      return false;
    }

    std::string writeErr;
    if (!AtomicWriteText(SeededMarkerPath(), "seeded\n", &writeErr)) {
      LogWarn("v3mf.config.v1 failed to persist .v3mf_config_seeded: %s", writeErr.c_str());
      return false;
    }

    m_pendingSeed = false;
    m_seeded = true;
    for (size_t i = 0; i < kLiveOptionCount; ++i) {
      m_lastLiveValues[i] = encoded[i];
    }
    m_hasLastLiveValues = true;
    LogInfo("v3mf.config.v1 seeded all 10 options from freight.ini");
    return true;
  }

  if (m_seeded) {
    return ReadAllFromHost(settings);
  }

  if (m_freshInstallNeedsMarker) {
    if (!ReadAllFromHost(settings)) return false;
    std::string writeErr;
    if (AtomicWriteText(SeededMarkerPath(), "seeded\n", &writeErr)) {
      m_freshInstallNeedsMarker = false;
      m_seeded = true;
    } else {
      LogWarn("v3mf.config.v1 failed to persist initial .v3mf_config_seeded: %s",
              writeErr.c_str());
    }
    return true;
  }

  return false;
}

bool V3mfConfigBridge::OnConfigChanged(ConfigBridgeValues& settings) {
  if (m_seedingInProgress) return false;
  if (m_pendingSeed) {
    LogWarn("v3mf.config.v1 ignoring config_changed while legacy freight.ini seeding is still pending");
    return false;
  }
  if (!m_config || !m_defined) return false;

  std::array<int32_t, kLiveOptionCount> live{};
  for (size_t i = 0; i < kLiveOptionCount; ++i) {
    const int rc = m_config->get(kOptions[i].key, &live[i]);
    if (rc != V3MF_OK) {
      if (IsTransientConflict(rc)) {
        LogWarn("v3mf.config.v1 config_changed get(%s) busy/conflict rc=%d; ignoring update",
                kOptions[i].key, rc);
      } else {
        LogWarn("v3mf.config.v1 config_changed get(%s) failed rc=%d; ignoring update",
                kOptions[i].key, rc);
      }
      return false;
    }
  }

  if (m_hasLastLiveValues && live == m_lastLiveValues) {
    return false;
  }

  for (size_t i = 0; i < kLiveOptionCount; ++i) {
    DecodeOptionValue(i, live[i], settings);
  }
  m_lastLiveValues = live;
  m_hasLastLiveValues = true;

  if (m_onLiveChanged) {
    m_onLiveChanged(settings);
  }
  return true;
}

int V3mfConfigBridge::PushValuesToHost(const ConfigBridgeValues& settings) {
  if (!m_config || !m_defined) return V3MF_ENOTFOUND;
  if (m_seedingInProgress) return V3MF_EBUSY;

  SeedingGuard guard(m_seedingInProgress);
  std::array<int32_t, kOptionCount> encoded{};
  for (size_t i = 0; i < kOptionCount; ++i) {
    encoded[i] = EncodeOptionValue(i, settings);
  }

  for (size_t i = 0; i < kOptionCount; ++i) {
    int32_t saved = 0;
    const int getRc = m_config->get_saved(kOptions[i].key, &saved);
    if (getRc == V3MF_OK && saved == encoded[i]) continue;
    const int rc = m_config->set(kOptions[i].key, encoded[i]);
    if (rc != V3MF_OK) {
      if (IsTransientConflict(rc)) {
        LogWarn("v3mf.config.v1 push set(%s=%d) busy/conflict rc=%d; preserving external edit",
                kOptions[i].key, int(encoded[i]), rc);
      } else {
        LogWarn("v3mf.config.v1 push set(%s=%d) failed rc=%d",
                kOptions[i].key, int(encoded[i]), rc);
      }
      return rc;
    }
  }

  for (size_t i = 0; i < kLiveOptionCount; ++i) {
    m_lastLiveValues[i] = encoded[i];
  }
  m_hasLastLiveValues = true;
  return V3MF_OK;
}

bool V3mfConfigBridge::OnServiceRemoved(const char* serviceName) {
  if (!serviceName || !AsciiIEquals(serviceName, V3MF_CONFIG_SERVICE)) return false;
  m_config = nullptr;
  m_defined = false;
  m_pendingSeed = false;
  m_freshInstallNeedsMarker = false;
  m_hasLastLiveValues = false;
  LogWarn("v3mf.config.v1 removed; falling back to pure freight.ini");
  return true;
}

void V3mfConfigBridge::OnPluginsLoadedEvent(const char*, void*, void* user) {
  try {
    auto* self = static_cast<V3mfConfigBridge*>(user);
    if (!self || !self->m_boundSettings) return;
    self->OnPluginsLoaded(*self->m_boundSettings);
  } catch (...) {
  }
}

void V3mfConfigBridge::OnConfigChangedEvent(const char*, void*, void* user) {
  try {
    auto* self = static_cast<V3mfConfigBridge*>(user);
    if (!self || !self->m_boundSettings) return;
    self->OnConfigChanged(*self->m_boundSettings);
  } catch (...) {
  }
}

void V3mfConfigBridge::OnServiceRemovedEvent(const char*, void* data, void* user) {
  try {
    auto* self = static_cast<V3mfConfigBridge*>(user);
    if (!self || !data) return;
    const auto* ev = static_cast<const V3MF_ServiceRemoved*>(data);
    if (ev->struct_size < sizeof(V3MF_ServiceRemoved)) return;
    self->OnServiceRemoved(ev->name);
  } catch (...) {
  }
}

bool V3mfConfigBridge::SubscribeEvents(const V3MF_API* api, ConfigBridgeValues* boundSettings,
                                       LiveChangeCallback onLiveChanged) {
  if (!api || !boundSettings || !V3MF_HAS(api, on_event)) return false;
  if (m_eventsSubscribed) UnsubscribeEvents(api);

  m_boundSettings = boundSettings;
  m_onLiveChanged = std::move(onLiveChanged);

  if (api->on_event(V3MF_EVENT_PLUGINS_LOADED, &OnPluginsLoadedEvent, this) != V3MF_OK) {
    m_boundSettings = nullptr;
    return false;
  }
  if (api->on_event(V3MF_EVENT_CONFIG_CHANGED, &OnConfigChangedEvent, this) != V3MF_OK) {
    if (V3MF_HAS(api, off_event)) {
      api->off_event(V3MF_EVENT_PLUGINS_LOADED, &OnPluginsLoadedEvent, this);
    }
    m_boundSettings = nullptr;
    return false;
  }
  if (api->on_event(V3MF_EVENT_SERVICE_REMOVED, &OnServiceRemovedEvent, this) != V3MF_OK) {
    if (V3MF_HAS(api, off_event)) {
      api->off_event(V3MF_EVENT_CONFIG_CHANGED, &OnConfigChangedEvent, this);
      api->off_event(V3MF_EVENT_PLUGINS_LOADED, &OnPluginsLoadedEvent, this);
    }
    m_boundSettings = nullptr;
    return false;
  }
  m_eventsSubscribed = true;
  return true;
}

void V3mfConfigBridge::UnsubscribeEvents(const V3MF_API* api) {
  if (m_eventsSubscribed && api && V3MF_HAS(api, off_event)) {
    api->off_event(V3MF_EVENT_SERVICE_REMOVED, &OnServiceRemovedEvent, this);
    api->off_event(V3MF_EVENT_CONFIG_CHANGED, &OnConfigChangedEvent, this);
    api->off_event(V3MF_EVENT_PLUGINS_LOADED, &OnPluginsLoadedEvent, this);
  }
  m_eventsSubscribed = false;
  m_boundSettings = nullptr;
  m_onLiveChanged = nullptr;
}

bool V3mfConfigBridge::ReadFreightIniValues(const std::wstring& iniPath,
                                            ConfigBridgeValues& values,
                                            bool* outFileExists) {
  if (outFileExists) *outFileExists = false;
  if (!IsRegularFile(iniPath)) return false;
  if (outFileExists) *outFileExists = true;

  std::ifstream ifs(std::filesystem::path(iniPath), std::ios::binary);
  if (!ifs) return false;
  std::ostringstream oss;
  oss << ifs.rdbuf();
  std::string text = oss.str();
  if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);

  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string_view k = TrimAsciiView(std::string_view(line).substr(0, eq));
    const std::string_view v = TrimAsciiView(std::string_view(line).substr(eq + 1));
    if (k.empty() || k.front() == '#' || k.front() == ';') continue;

    bool b = false;
    float f = 0.0f;
    int iv = 0;
    if (k == kKeyNativeEnabled) {
      if (ParseBoolStrict(v, b)) values.nativeEnabled = b;
    } else if (k == kKeyEconomyBeta) {
      // Fail closed on invalid economy_beta, matching EconomySettings::Read.
      values.economyBeta = ParseFloatStrict(v, 0.0f, 1.0f, f) ? f : 0.0f;
    } else if (k == kKeyEconomySettle) {
      // Fail closed on invalid economy_settle, matching EconomySettings::Read.
      values.economySettle = ParseBoolStrict(v, b) ? b : false;
    } else if (k == kKeyEconomyK1) {
      if (ParseFloatStrict(v, 0.0f, std::numeric_limits<float>::max(), f)) values.economyK1 = f;
    } else if (k == kKeyEconomyCTrans) {
      if (ParseFloatStrict(v, 0.01f, 100.0f, f)) values.economyTransportPerFreight = f;
    } else if (k == kKeyEconomyImpactMin) {
      if (ParseFloatStrict(v, 0.0f, 1.0f, f)) values.economyImpactMin = f;
    } else if (k == kKeyEconomyMaxLaStep) {
      if (ParseFloatStrict(v, 0.01f, 1.0f, f)) values.economyMaxLaStep = f;
    } else if (k == kKeyRouteMode) {
      if (ParseIntStrict(v, iv)) values.routeMode = (iv >= 0 && iv <= 2) ? iv : 2;
    } else if (k == kKeyNativeVariables) {
      if (ParseBoolStrict(v, b)) values.nativeVariables = b;
    } else if (k == kKeyAutoTest) {
      if (ParseBoolStrict(v, b)) values.autoTest = b;
    }
  }
  return true;
}

bool V3mfConfigBridge::SyncFreightIniPreservingOtherKeys(const std::wstring& iniPath,
                                                         const ConfigBridgeValues& values,
                                                         bool includeRestartKeys,
                                                         std::string* error) {
  const size_t updateCount = includeRestartKeys ? kOptionCount : kLiveOptionCount;
  std::vector<std::string> lines;
  std::array<bool, kOptionCount> updated{};

  if (IsRegularFile(iniPath)) {
    std::ifstream ifs(std::filesystem::path(iniPath), std::ios::binary);
    if (!ifs) {
      if (error) *error = "failed to open existing freight.ini";
      return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    std::string text = oss.str();
    if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);

    size_t pos = 0;
    while (pos < text.size()) {
      const size_t nl = text.find('\n', pos);
      std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
      if (!line.empty() && line.back() == '\r') line.pop_back();

      const size_t eq = line.find('=');
      if (eq != std::string::npos) {
        const std::string_view k = TrimAsciiView(std::string_view(line).substr(0, eq));
        if (!k.empty() && k.front() != '#' && k.front() != ';') {
          for (size_t i = 0; i < updateCount; ++i) {
            if (k == kOptions[i].key) {
              line = std::string(kOptions[i].key) + "=" + FormatOptionForIni(i, values);
              updated[i] = true;
              break;
            }
          }
        }
      }
      lines.push_back(std::move(line));
      if (nl == std::string::npos) break;
      pos = nl + 1;
    }
  }

  for (size_t i = 0; i < updateCount; ++i) {
    if (!updated[i]) {
      lines.push_back(std::string(kOptions[i].key) + "=" + FormatOptionForIni(i, values));
    }
  }

  std::string out;
  for (const auto& line : lines) {
    out += line;
    out += '\n';
  }
  return AtomicWriteText(iniPath, out, error);
}

} // namespace v3

#pragma once
// Self-contained content-addressed multi-branch sidecar persistence for warehouse state.
// Zero bcrypt/crypt32/util.cpp dependency; never writes to .v3 save files.

#include "warehouse_model.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#endif

namespace v3 {

inline constexpr uint32_t kWarehousePersistSchemaVersion = 1u;
inline constexpr size_t kWarehouseMaxBranchesPerWeek = 4u;
inline constexpr uint64_t kWarehouseRollingWeeksToKeep = 32u;
inline constexpr uint64_t kWarehouseQuarterlyAnchorPeriod = 13u;
inline constexpr size_t kWarehouseMaxQuarterlyAnchors = 16u;

namespace warehouse_persist_detail {

// Pure C++20 FIPS 180-4 SHA-256 (zero external crypto DLL dependency).
inline std::string Sha256Hex(std::string_view input) {
  static constexpr uint32_t k[64] = {
      0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
      0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
      0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
      0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
      0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
      0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
      0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
      0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
  auto rotr = [](uint32_t x, uint32_t n) noexcept { return (x >> n) | (x << (32u - n)); };
  uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

  std::vector<uint8_t> buf(input.begin(), input.end());
  const uint64_t bitLen = static_cast<uint64_t>(buf.size()) * 8ULL;
  buf.push_back(0x80u);
  while ((buf.size() % 64u) != 56u) buf.push_back(0x00u);
  for (int i = 7; i >= 0; --i) {
    buf.push_back(static_cast<uint8_t>((bitLen >> (i * 8)) & 0xFFu));
  }

  for (size_t off = 0; off < buf.size(); off += 64u) {
    uint32_t w[64]{};
    for (int i = 0; i < 16; ++i) {
      const size_t p = off + static_cast<size_t>(i) * 4u;
      w[i] = (static_cast<uint32_t>(buf[p]) << 24) |
             (static_cast<uint32_t>(buf[p + 1]) << 16) |
             (static_cast<uint32_t>(buf[p + 2]) << 8) |
             static_cast<uint32_t>(buf[p + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 = rotr(w[i - 15], 7u) ^ rotr(w[i - 15], 18u) ^ (w[i - 15] >> 3);
      const uint32_t s1 = rotr(w[i - 2], 17u) ^ rotr(w[i - 2], 19u) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
      const uint32_t S1 = rotr(e, 6u) ^ rotr(e, 11u) ^ rotr(e, 25u);
      const uint32_t ch = (e & f) ^ ((~e) & g);
      const uint32_t t1 = hh + S1 + ch + k[i] + w[i];
      const uint32_t S0 = rotr(a, 2u) ^ rotr(a, 13u) ^ rotr(a, 22u);
      const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t t2 = S0 + maj;
      hh = g; g = f; f = e; e = d + t1;
      d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }

  static constexpr char kHex[] = "0123456789abcdef";
  std::string out(64, '0');
  for (int i = 0; i < 8; ++i) {
    for (int j = 0; j < 8; ++j) {
      out[static_cast<size_t>(i) * 8u + static_cast<size_t>(j)] =
          kHex[(h[i] >> ((7 - j) * 4)) & 0xFu];
    }
  }
  return out;
}

inline bool IsHex64(std::string_view s) noexcept {
  if (s.size() != 64u) return false;
  for (char c : s) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    if (!ok) return false;
  }
  return true;
}

inline bool IsSafeWorldKey(std::string_view key) noexcept {
  if (key.empty() || key.size() > 64u) return false;
  for (char c : key) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                    (c >= 'A' && c <= 'F') || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

inline bool IsSafeGoodKeyToken(std::string_view key) noexcept {
  if (key.empty() || key.size() > 128u) return false;
  for (char c : key) {
    if (static_cast<unsigned char>(c) <= 0x20u || static_cast<unsigned char>(c) >= 0x7Fu) return false;
  }
  return true;
}

inline bool EndsWithV3Save(const std::filesystem::path& p) {
  const auto ext = p.extension().string();
  if (ext.size() != 3u) return false;
  return ext[0] == '.' && (ext[1] == 'v' || ext[1] == 'V') && ext[2] == '3';
}

// 64-bit hex prefix filename: wh_w<20d>_<digest16>.chk (eliminates 32-bit collisions).
inline std::string CheckpointFileName(uint64_t weekIndex, std::string_view stateDigest64) {
  std::ostringstream oss;
  oss << "wh_w" << std::setfill('0') << std::setw(20) << weekIndex << "_"
      << stateDigest64.substr(0, 16) << ".chk";
  return oss.str();
}

inline bool ParseCheckpointFileName(const std::string& name, uint64_t& outWeek, std::string& outDigest16) {
  // Expected: "wh_w" (4) + 20 digits + "_" (1) + 16 hex + ".chk" (4) = 45 chars.
  if (name.size() != 45u) return false;
  if (name.compare(0, 4, "wh_w") != 0 || name[24] != '_' || name.compare(41, 4, ".chk") != 0) {
    return false;
  }
  uint64_t w = 0;
  for (size_t i = 4; i < 24; ++i) {
    const char c = name[i];
    if (c < '0' || c > '9') return false;
    const uint64_t d = static_cast<uint64_t>(c - '0');
    if (w > (std::numeric_limits<uint64_t>::max() - d) / 10ULL) return false;
    w = w * 10ULL + d;
  }
  for (size_t i = 25; i < 41; ++i) {
    const char c = name[i];
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    if (!ok) return false;
  }
  outWeek = w;
  outDigest16 = name.substr(25, 16);
  return true;
}

inline bool AtomicWriteFile(const std::filesystem::path& target,
                            std::string_view content,
                            std::string* error = nullptr) {
  if (EndsWithV3Save(target)) {
    if (error) *error = "refusing to write .v3 save file";
    return false;
  }
  std::error_code ec;
  if (target.has_parent_path()) {
    std::filesystem::create_directories(target.parent_path(), ec);
    if (ec) {
      if (error) *error = "failed to create warehouse directory: " + ec.message();
      return false;
    }
  }

  static std::atomic<uint64_t> counter{0};
#ifdef _WIN32
  const uint64_t pid = static_cast<uint64_t>(GetCurrentProcessId());
#else
  const uint64_t pid = 0;
#endif
  auto tmp = target;
  tmp += ".tmp." + std::to_string(pid) + "." +
         std::to_string(counter.fetch_add(1, std::memory_order_relaxed) + 1ULL);

#ifdef _MSC_VER
  FILE* fp = nullptr;
  if (_wfopen_s(&fp, tmp.c_str(), L"wb") != 0) fp = nullptr;
#elif defined(_WIN32)
  FILE* fp = _wfopen(tmp.c_str(), L"wb");
#else
  FILE* fp = std::fopen(tmp.c_str(), "wb");
#endif
  if (!fp) {
    if (error) *error = "failed to open temp checkpoint file";
    return false;
  }

  const size_t written = content.empty() ? 0u : std::fwrite(content.data(), 1, content.size(), fp);
  const bool flushed = (std::fflush(fp) == 0);
#ifdef _WIN32
  const bool synced = (_commit(_fileno(fp)) == 0);
#else
  const bool synced = true;
#endif
  const bool closed = (std::fclose(fp) == 0);

  if (written != content.size() || !flushed || !synced || !closed) {
    std::filesystem::remove(tmp, ec);
    if (error) *error = "failed to flush temp checkpoint file";
    return false;
  }

#ifdef _WIN32
  if (!MoveFileExW(tmp.c_str(), target.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    const DWORD lastErr = GetLastError();
    std::filesystem::remove(tmp, ec);
    if (error) *error = "MoveFileExW failed with error " + std::to_string(lastErr);
    return false;
  }
#else
  std::filesystem::rename(tmp, target, ec);
  if (ec) {
    if (error) *error = "rename failed: " + ec.message();
    std::filesystem::remove(tmp, ec);
    return false;
  }
#endif
  return true;
}

inline std::optional<std::string> ReadAllText(const std::filesystem::path& path) {
  std::ifstream ifs(path, std::ios::binary);
  if (!ifs) return std::nullopt;
  std::ostringstream oss;
  oss << ifs.rdbuf();
  if (!ifs.good() && !ifs.eof()) return std::nullopt;
  return oss.str();
}

inline std::vector<std::string> SplitWhitespace(std::string_view line) {
  std::vector<std::string> toks;
  size_t i = 0;
  while (i < line.size()) {
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
    const size_t start = i;
    while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') ++i;
    if (i > start) toks.emplace_back(line.substr(start, i - start));
  }
  return toks;
}

inline bool ParseU64Strict(const std::string& s, uint64_t& out) noexcept {
  if (s.empty() || s[0] == '-') return false;
  char* end = nullptr;
  const unsigned long long v = std::strtoull(s.c_str(), &end, 10);
  if (!end || end != s.c_str() + s.size()) return false;
  out = static_cast<uint64_t>(v);
  return true;
}

inline bool ParseU32Strict(const std::string& s, uint32_t& out) noexcept {
  uint64_t v = 0;
  if (!ParseU64Strict(s, v) || v > std::numeric_limits<uint32_t>::max()) return false;
  out = static_cast<uint32_t>(v);
  return true;
}

inline bool ParseI64Strict(const std::string& s, int64_t& out) noexcept {
  if (s.empty()) return false;
  char* end = nullptr;
  const long long v = std::strtoll(s.c_str(), &end, 10);
  if (!end || end != s.c_str() + s.size()) return false;
  out = static_cast<int64_t>(v);
  return true;
}

// Verify trailing envelope: payload + "SHA256 <hex64> <byteLen>\n".
inline bool VerifyAndStripEnvelope(std::string_view fileContent, std::string_view& outPayload) {
  if (fileContent.empty()) return false;
  size_t endPos = fileContent.size();
  while (endPos > 0 && (fileContent[endPos - 1] == '\n' || fileContent[endPos - 1] == '\r')) {
    --endPos;
  }
  const size_t lastNl = fileContent.rfind('\n', endPos > 0 ? endPos - 1 : 0);
  if (lastNl == std::string_view::npos) return false;
  const std::string_view footerLine = fileContent.substr(lastNl + 1, endPos - (lastNl + 1));
  const auto toks = SplitWhitespace(footerLine);
  if (toks.size() != 3u || toks[0] != "SHA256" || !IsHex64(toks[1])) return false;
  uint64_t declaredLen = 0;
  if (!ParseU64Strict(toks[2], declaredLen)) return false;

  const std::string_view payload = fileContent.substr(0, lastNl + 1);
  if (payload.size() != declaredLen) return false;
  if (Sha256Hex(payload) != toks[1]) return false;
  outPayload = payload;
  return true;
}

inline std::string AppendEnvelope(std::string payload) {
  const size_t origLen = payload.size();
  const std::string hash = Sha256Hex(payload);
  payload += "SHA256 ";
  payload += hash;
  payload += " ";
  payload += std::to_string(origLen);
  payload += "\n";
  return payload;
}

} // namespace warehouse_persist_detail

// World fingerprint used to derive <world_key>.
// startWeekIndex defaults to -1 (disabled); when >= 0, weekIndex == startWeekIndex forces
// FreshStart cold-start so same-start-date campaigns never collide on opening week.
struct WarehouseWorldFingerprint {
  std::string gameVersion;
  uint32_t stateCount = 0;
  uint32_t goodCount = 0;
  std::string initialOwnerDigest;
  std::string campaignTag;
  int64_t startWeekIndex = -1;
};

inline std::string ComputeWarehouseWorldKey(const WarehouseWorldFingerprint& fp) {
  std::ostringstream oss;
  oss << "V3WHWORLD|1|" << fp.gameVersion << "|" << fp.stateCount << "|" << fp.goodCount
      << "|" << fp.initialOwnerDigest << "|" << fp.campaignTag << "|" << fp.startWeekIndex << "\n";
  return warehouse_persist_detail::Sha256Hex(oss.str()).substr(0, 32);
}

// Strict WHITELIST for high-entropy, uncontaminated objective stateDigest.
//
// POLLUTION BLACKLIST (MUST NEVER BE INCLUDED):
//   - CState+0x60  (MAPI / local access cache)
//   - CState+0x80  (total buy orders including injected orders)
//   - CState+0xD0  (total sell orders including injected orders)
//   - smd+0x258    (auxiliary buy order injection map)
//   - CState+0x9E8 (local price cache array)
//   - Any process memory pointers / ASLR addresses / wall-clock timestamps
struct WarehouseObjectiveStateRow {
  uint32_t stateId = 0;
  uint32_t ownerCountryId = 0;
  uint32_t marketId = 0;
  int64_t totalBuildingLevel = 0;
  int64_t grossInfraQuantized = 0;
  int64_t stateBaseBuyQuantized = 0;  // Clean uninjected CState+0x170
  int64_t stateBaseSellQuantized = 0; // Clean uninjected CState+0x1D0
  int64_t popBucket = 0;
};

inline std::string ComputeObjectiveStateDigest(uint64_t weekIndex,
                                               std::vector<WarehouseObjectiveStateRow> rows) {
  std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
    return a.stateId < b.stateId;
  });
  std::ostringstream oss;
  oss << "V3WHOBJ|1|" << weekIndex << "|" << rows.size() << "\n";
  for (const auto& r : rows) {
    oss << r.stateId << "|" << r.ownerCountryId << "|" << r.marketId << "|"
        << r.totalBuildingLevel << "|" << r.grossInfraQuantized << "|"
        << r.stateBaseBuyQuantized << "|" << r.stateBaseSellQuantized << "|"
        << r.popBucket << "\n";
  }
  return warehouse_persist_detail::Sha256Hex(oss.str());
}

enum class WarehouseLoadStatus : uint8_t {
  ExactCurrentWeek = 0, // Mid-week S/L hit: restore verbatim without re-advancing or double-decay.
  ExactPrevWeek = 1,    // Normal sequential tick or cross-week reload: safe to advance to currentWeek.
  ColdStart = 2         // Fail-closed zero-inventory start.
};

enum class WarehouseColdStartReason : uint8_t {
  None = 0,
  FreshStart = 1,
  NoMatchingBranch = 2,
  GapExceedsOneWeek = 3,
  ChecksumCorrupted = 4,
  LegacyUnmigrated = 5
};

struct WarehouseLoadResult {
  WarehouseLoadStatus status = WarehouseLoadStatus::ColdStart;
  WarehouseColdStartReason coldStartReason = WarehouseColdStartReason::NoMatchingBranch;
  bool advanced = false;
  WarehouseStateSnapshot snapshot{};
  std::string matchedDigest;
  std::string fileName;
};

struct WarehouseIndexEntry {
  uint64_t weekIndex = 0;
  std::string stateDigest;
  std::string parentDigest; // Empty or 64-hex
  uint64_t touchSeq = 0;
  std::string fileName;
};

class WarehouseStateStore {
 public:
  explicit WarehouseStateStore(std::filesystem::path baseDir, bool appendFreightSubdir = true)
      : m_baseDir(std::move(baseDir)), m_appendFreightSubdir(appendFreightSubdir) {}

  std::filesystem::path StateRootDir() const {
    return m_appendFreightSubdir ? (m_baseDir / "freight" / "state") : (m_baseDir / "state");
  }

  std::filesystem::path WorldDir(const std::string& worldKey) const {
    return StateRootDir() / worldKey;
  }

  std::filesystem::path WarehouseDir(const std::string& worldKey) const {
    return WorldDir(worldKey) / "wh";
  }

  std::filesystem::path IndexPath(const std::string& worldKey) const {
    return WarehouseDir(worldKey) / "wh_index.dat";
  }

  std::filesystem::path CheckpointPath(const std::string& worldKey,
                                       uint64_t weekIndex,
                                       std::string_view stateDigest64) const {
    return WarehouseDir(worldKey) / warehouse_persist_detail::CheckpointFileName(weekIndex, stateDigest64);
  }

  bool SaveCheckpoint(const std::string& worldKey,
                      const WarehouseStateSnapshot& snapshot,
                      const std::string& stateDigest,
                      const std::string& parentDigest = "",
                      std::string* error = nullptr) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!warehouse_persist_detail::IsSafeWorldKey(worldKey)) {
      if (error) *error = "invalid warehouse worldKey";
      return false;
    }
    if (!warehouse_persist_detail::IsHex64(stateDigest)) {
      if (error) *error = "invalid 64-hex stateDigest";
      return false;
    }
    if (!parentDigest.empty() && !warehouse_persist_detail::IsHex64(parentDigest)) {
      if (error) *error = "invalid 64-hex parentDigest";
      return false;
    }

    uint64_t logicalSeq = 0;
    std::vector<WarehouseIndexEntry> entries = ReadIndexUnlocked(worldKey, logicalSeq);
    const uint64_t touchSeq = ++logicalSeq;
    const std::string fileName = warehouse_persist_detail::CheckpointFileName(snapshot.weekIndex, stateDigest);
    const std::filesystem::path targetPath = WarehouseDir(worldKey) / fileName;

    std::string serialized;
    if (!SerializeCheckpoint(worldKey, snapshot, stateDigest, parentDigest, touchSeq, serialized, error)) {
      return false;
    }
    if (!warehouse_persist_detail::AtomicWriteFile(targetPath, serialized, error)) {
      return false;
    }

    // Update or insert index entry (same week + same stateDigest refreshes in place).
    bool updated = false;
    for (auto& e : entries) {
      if (e.weekIndex == snapshot.weekIndex && e.stateDigest == stateDigest) {
        e.parentDigest = parentDigest;
        e.touchSeq = touchSeq;
        e.fileName = fileName;
        updated = true;
        break;
      }
    }
    if (!updated) {
      entries.push_back(WarehouseIndexEntry{snapshot.weekIndex, stateDigest, parentDigest, touchSeq, fileName});
    }

    // Enforce kMaxBranchesPerWeek = 4 with active main-chain protection.
    PruneSameWeekBranchesUnlocked(worldKey, snapshot.weekIndex, stateDigest, entries);

    // Enforce 32-week rolling window + up to 16 quarterly (every 13 weeks) sparse anchors.
    PruneHistoryUnlocked(worldKey, entries);

    if (!WriteIndexUnlocked(worldKey, logicalSeq, entries, error)) {
      return false;
    }
    return true;
  }

  // Three-state idempotent loader:
  //   1) ExactCurrentWeek (week == currentWeek && digest matches): restore verbatim, advanced = false.
  //   2) ExactPrevWeek (week == currentWeek - 1 && expectedParentDigest matches): ready to advance.
  //   3) ColdStart (fail-closed zero-inventory with explicit ColdStartReason).
  WarehouseLoadResult LoadForWeek(const std::string& worldKey,
                                  uint64_t currentWeek,
                                  const std::string& currentStateDigest,
                                  const std::string& expectedParentDigest = "",
                                  int64_t startWeekIndex = -1) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    WarehouseLoadResult res;
    res.status = WarehouseLoadStatus::ColdStart;
    res.advanced = false;

    if (!warehouse_persist_detail::IsSafeWorldKey(worldKey)) {
      res.coldStartReason = WarehouseColdStartReason::NoMatchingBranch;
      return res;
    }

    // Generic campaign start-week cold-start guard (never hardcodes 1836).
    if (startWeekIndex >= 0 && currentWeek == static_cast<uint64_t>(startWeekIndex)) {
      res.coldStartReason = WarehouseColdStartReason::FreshStart;
      return res;
    }

    const std::filesystem::path whDir = WarehouseDir(worldKey);
    std::error_code ec;
    if (!std::filesystem::is_directory(whDir, ec)) {
      // Detect unmigrated legacy shadow checkpoints under state/<worldKey>/week_*.chk.
      if (HasLegacyShadowCheckpointsUnlocked(worldKey)) {
        res.coldStartReason = WarehouseColdStartReason::LegacyUnmigrated;
      } else {
        res.coldStartReason = WarehouseColdStartReason::NoMatchingBranch;
      }
      return res;
    }

    // Case 1: Mid-week S/L hit on exact (currentWeek, currentStateDigest).
    if (warehouse_persist_detail::IsHex64(currentStateDigest)) {
      const std::string curName = warehouse_persist_detail::CheckpointFileName(currentWeek, currentStateDigest);
      const std::filesystem::path curPath = whDir / curName;
      if (std::filesystem::is_regular_file(curPath, ec)) {
        WarehouseStateSnapshot snap;
        if (LoadVerifiedCheckpointUnlocked(curPath, worldKey, currentWeek, currentStateDigest, snap)) {
          res.status = WarehouseLoadStatus::ExactCurrentWeek;
          res.coldStartReason = WarehouseColdStartReason::None;
          res.advanced = false;
          res.snapshot = std::move(snap);
          res.matchedDigest = currentStateDigest;
          res.fileName = curName;
          return res;
        }
        res.coldStartReason = WarehouseColdStartReason::ChecksumCorrupted;
        return res;
      }
    }

    // Case 2: Exact previous week (currentWeek - 1, expectedParentDigest).
    if (currentWeek > 0 && warehouse_persist_detail::IsHex64(expectedParentDigest)) {
      const uint64_t prevWeek = currentWeek - 1ULL;
      const std::string prevName = warehouse_persist_detail::CheckpointFileName(prevWeek, expectedParentDigest);
      const std::filesystem::path prevPath = whDir / prevName;
      if (std::filesystem::is_regular_file(prevPath, ec)) {
        WarehouseStateSnapshot snap;
        if (LoadVerifiedCheckpointUnlocked(prevPath, worldKey, prevWeek, expectedParentDigest, snap)) {
          res.status = WarehouseLoadStatus::ExactPrevWeek;
          res.coldStartReason = WarehouseColdStartReason::None;
          res.advanced = false;
          res.snapshot = std::move(snap);
          res.matchedDigest = expectedParentDigest;
          res.fileName = prevName;
          return res;
        }
        res.coldStartReason = WarehouseColdStartReason::ChecksumCorrupted;
        return res;
      }
    }

    // Case 3: Fail-closed cold start -- distinguish GapExceedsOneWeek vs NoMatchingBranch.
    bool sawAnyCheckpoint = false;
    bool hasWithinOneWeek = false;
    for (const auto& entry : std::filesystem::directory_iterator(whDir, ec)) {
      if (!entry.is_regular_file(ec)) continue;
      uint64_t w = 0;
      std::string d16;
      if (!warehouse_persist_detail::ParseCheckpointFileName(entry.path().filename().string(), w, d16)) {
        continue;
      }
      sawAnyCheckpoint = true;
      const uint64_t diff = (w >= currentWeek) ? (w - currentWeek) : (currentWeek - w);
      if (diff <= 1ULL) hasWithinOneWeek = true;
    }

    res.coldStartReason = (sawAnyCheckpoint && !hasWithinOneWeek)
        ? WarehouseColdStartReason::GapExceedsOneWeek
        : WarehouseColdStartReason::NoMatchingBranch;
    return res;
  }

  std::vector<WarehouseIndexEntry> ListIndexEntries(const std::string& worldKey) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    uint64_t seq = 0;
    return ReadIndexUnlocked(worldKey, seq);
  }

 private:
  static bool SerializeCheckpoint(const std::string& worldKey,
                                  const WarehouseStateSnapshot& snapshot,
                                  const std::string& stateDigest,
                                  const std::string& parentDigest,
                                  uint64_t touchSeq,
                                  std::string& outContent,
                                  std::string* error) {
    // Collect distinct good keys in canonical lexicographical order -> GOOD <localIdx> <goodKey>.
    std::vector<std::string> goodTable;
    for (const auto& [k, _] : snapshot.slots) {
      if (!warehouse_persist_detail::IsSafeGoodKeyToken(k.second)) {
        if (error) *error = "invalid goodKey token in warehouse snapshot";
        return false;
      }
      goodTable.push_back(k.second);
    }
    std::sort(goodTable.begin(), goodTable.end());
    goodTable.erase(std::unique(goodTable.begin(), goodTable.end()), goodTable.end());

    std::map<std::string, uint32_t> goodToIdx;
    for (size_t i = 0; i < goodTable.size(); ++i) {
      goodToIdx[goodTable[i]] = static_cast<uint32_t>(i);
    }

    std::ostringstream oss;
    oss << "V3WHCHK " << kWarehousePersistSchemaVersion << " " << worldKey << " "
        << snapshot.weekIndex << " " << stateDigest << " "
        << (parentDigest.empty() ? "NONE" : parentDigest) << " "
        << touchSeq << " " << snapshot.nextTouchSeq << "\n";

    for (const auto& [sid, ctrl] : snapshot.states) {
      oss << "STATE " << sid << " " << (ctrl.overflowEvacuation ? 1 : 0) << " "
          << ctrl.overflowCooldownRemaining << " " << ctrl.lastCapacityMilli << "\n";
    }
    for (size_t i = 0; i < goodTable.size(); ++i) {
      oss << "GOOD " << i << " " << goodTable[i] << "\n";
    }
    for (const auto& [k, slot] : snapshot.slots) {
      const uint32_t gIdx = goodToIdx.at(k.second);
      oss << "SLOT " << k.first << " " << gIdx << " "
          << slot.stockMilli << " " << slot.emaDemandMilli << " "
          << slot.cooldownWeeks << " " << static_cast<uint32_t>(slot.lastDirection) << " "
          << slot.weeksSinceLastRelease << " " << slot.recentReleasedMilli << " "
          << slot.pendingInboundMilli << " " << slot.lastTouchedSeq << " "
          << (slot.emaInitialized ? 1 : 0) << "\n";
    }
    oss << "END\n";

    outContent = warehouse_persist_detail::AppendEnvelope(oss.str());
    return true;
  }

  static bool LoadVerifiedCheckpointUnlocked(const std::filesystem::path& path,
                                             const std::string& expectedWorldKey,
                                             uint64_t expectedWeek,
                                             const std::string& expectedDigest64,
                                             WarehouseStateSnapshot& outSnap) {
    const auto textOpt = warehouse_persist_detail::ReadAllText(path);
    if (!textOpt.has_value()) return false;

    std::string_view payload;
    if (!warehouse_persist_detail::VerifyAndStripEnvelope(*textOpt, payload)) return false;

    WarehouseStateSnapshot snap;
    std::map<uint32_t, std::string> idxToGood;
    bool sawHeader = false;
    bool sawEnd = false;

    size_t pos = 0;
    while (pos < payload.size()) {
      const size_t nl = payload.find('\n', pos);
      const std::string_view line =
          (nl == std::string_view::npos) ? payload.substr(pos) : payload.substr(pos, nl - pos);
      const auto toks = warehouse_persist_detail::SplitWhitespace(line);
      if (!toks.empty()) {
        if (!sawHeader) {
          if (toks.size() != 8u || toks[0] != "V3WHCHK") return false;
          uint32_t schema = 0;
          uint64_t w = 0;
          uint64_t touch = 0;
          uint64_t nextTouch = 0;
          if (!warehouse_persist_detail::ParseU32Strict(toks[1], schema) ||
              schema != kWarehousePersistSchemaVersion) return false;
          if (toks[2] != expectedWorldKey) return false;
          if (!warehouse_persist_detail::ParseU64Strict(toks[3], w) || w != expectedWeek) return false;
          if (toks[4] != expectedDigest64) return false;
          if (toks[5] != "NONE" && !warehouse_persist_detail::IsHex64(toks[5])) return false;
          if (!warehouse_persist_detail::ParseU64Strict(toks[6], touch) ||
              !warehouse_persist_detail::ParseU64Strict(toks[7], nextTouch)) return false;
          snap.schemaVersion = schema;
          snap.weekIndex = w;
          snap.nextTouchSeq = nextTouch;
          snap.initialized = true;
          sawHeader = true;
        } else if (toks[0] == "STATE") {
          if (toks.size() != 5u) return false;
          uint32_t sid = 0;
          uint32_t evac = 0;
          uint32_t cd = 0;
          int64_t cap = 0;
          if (!warehouse_persist_detail::ParseU32Strict(toks[1], sid) ||
              !warehouse_persist_detail::ParseU32Strict(toks[2], evac) ||
              (evac != 0u && evac != 1u) ||
              !warehouse_persist_detail::ParseU32Strict(toks[3], cd) ||
              !warehouse_persist_detail::ParseI64Strict(toks[4], cap) ||
              cap < 0) return false;
          snap.states[sid] = WarehouseStateControl{evac == 1u, cd, cap};
        } else if (toks[0] == "GOOD") {
          if (toks.size() != 3u) return false;
          uint32_t idx = 0;
          if (!warehouse_persist_detail::ParseU32Strict(toks[1], idx) ||
              !warehouse_persist_detail::IsSafeGoodKeyToken(toks[2])) return false;
          idxToGood[idx] = toks[2];
        } else if (toks[0] == "SLOT") {
          if (toks.size() != 12u) return false;
          uint32_t sid = 0;
          uint32_t gIdx = 0;
          uint32_t cd = 0;
          uint32_t dir = 0;
          uint32_t weeksNoRel = 0;
          uint32_t emaInit = 0;
          WarehouseSlotState slot;
          if (!warehouse_persist_detail::ParseU32Strict(toks[1], sid) ||
              !warehouse_persist_detail::ParseU32Strict(toks[2], gIdx) ||
              !warehouse_persist_detail::ParseI64Strict(toks[3], slot.stockMilli) ||
              !warehouse_persist_detail::ParseI64Strict(toks[4], slot.emaDemandMilli) ||
              !warehouse_persist_detail::ParseU32Strict(toks[5], cd) ||
              !warehouse_persist_detail::ParseU32Strict(toks[6], dir) || dir > 2u ||
              !warehouse_persist_detail::ParseU32Strict(toks[7], weeksNoRel) ||
              !warehouse_persist_detail::ParseI64Strict(toks[8], slot.recentReleasedMilli) ||
              !warehouse_persist_detail::ParseI64Strict(toks[9], slot.pendingInboundMilli) ||
              !warehouse_persist_detail::ParseU64Strict(toks[10], slot.lastTouchedSeq) ||
              !warehouse_persist_detail::ParseU32Strict(toks[11], emaInit) ||
              (emaInit != 0u && emaInit != 1u)) {
            return false;
          }
          auto git = idxToGood.find(gIdx);
          if (git == idxToGood.end()) return false;
          if (slot.stockMilli < 0 || slot.emaDemandMilli < 0 ||
              slot.recentReleasedMilli < 0 || slot.pendingInboundMilli < 0) return false;
          slot.cooldownWeeks = cd;
          slot.lastDirection = static_cast<WarehouseDirection>(dir);
          slot.weeksSinceLastRelease = weeksNoRel;
          slot.emaInitialized = (emaInit == 1u);
          snap.slots[{sid, git->second}] = slot;
        } else if (toks[0] == "END") {
          sawEnd = true;
          break;
        } else {
          return false;
        }
      }
      if (nl == std::string_view::npos) break;
      pos = nl + 1;
    }

    if (!sawHeader || !sawEnd) return false;
    outSnap = std::move(snap);
    return true;
  }

  std::vector<WarehouseIndexEntry> ReadIndexUnlocked(const std::string& worldKey, uint64_t& outLogicalSeq) const {
    outLogicalSeq = 0;
    std::vector<WarehouseIndexEntry> entries;
    const auto textOpt = warehouse_persist_detail::ReadAllText(IndexPath(worldKey));
    if (!textOpt.has_value()) return entries;

    std::string_view payload;
    if (!warehouse_persist_detail::VerifyAndStripEnvelope(*textOpt, payload)) return entries;

    bool sawHeader = false;
    size_t pos = 0;
    while (pos < payload.size()) {
      const size_t nl = payload.find('\n', pos);
      const std::string_view line =
          (nl == std::string_view::npos) ? payload.substr(pos) : payload.substr(pos, nl - pos);
      const auto toks = warehouse_persist_detail::SplitWhitespace(line);
      if (!toks.empty()) {
        if (!sawHeader) {
          uint32_t schema = 0;
          if (toks.size() != 4u || toks[0] != "V3WHIDX" ||
              !warehouse_persist_detail::ParseU32Strict(toks[1], schema) ||
              schema != kWarehousePersistSchemaVersion ||
              toks[2] != worldKey ||
              !warehouse_persist_detail::ParseU64Strict(toks[3], outLogicalSeq)) {
            entries.clear();
            outLogicalSeq = 0;
            return entries;
          }
          sawHeader = true;
        } else if (toks[0] == "ENTRY") {
          if (toks.size() != 6u) continue;
          WarehouseIndexEntry e;
          if (!warehouse_persist_detail::ParseU64Strict(toks[1], e.weekIndex) ||
              !warehouse_persist_detail::IsHex64(toks[2]) ||
              (toks[3] != "NONE" && !warehouse_persist_detail::IsHex64(toks[3])) ||
              !warehouse_persist_detail::ParseU64Strict(toks[4], e.touchSeq)) {
            continue;
          }
          e.stateDigest = toks[2];
          e.parentDigest = (toks[3] == "NONE") ? "" : toks[3];
          e.fileName = toks[5];
          entries.push_back(std::move(e));
        } else if (toks[0] == "END") {
          break;
        }
      }
      if (nl == std::string_view::npos) break;
      pos = nl + 1;
    }
    return entries;
  }

  bool WriteIndexUnlocked(const std::string& worldKey,
                          uint64_t logicalSeq,
                          const std::vector<WarehouseIndexEntry>& entries,
                          std::string* error) const {
    std::vector<WarehouseIndexEntry> sorted = entries;
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
      if (a.weekIndex != b.weekIndex) return a.weekIndex < b.weekIndex;
      return a.stateDigest < b.stateDigest;
    });
    std::ostringstream oss;
    oss << "V3WHIDX " << kWarehousePersistSchemaVersion << " " << worldKey << " " << logicalSeq << "\n";
    for (const auto& e : sorted) {
      oss << "ENTRY " << e.weekIndex << " " << e.stateDigest << " "
          << (e.parentDigest.empty() ? "NONE" : e.parentDigest) << " "
          << e.touchSeq << " " << e.fileName << "\n";
    }
    oss << "END\n";
    return warehouse_persist_detail::AtomicWriteFile(
        IndexPath(worldKey), warehouse_persist_detail::AppendEnvelope(oss.str()), error);
  }

  void PruneSameWeekBranchesUnlocked(const std::string& worldKey,
                                     uint64_t weekIndex,
                                     const std::string& protectedDigest,
                                     std::vector<WarehouseIndexEntry>& entries) const {
    // Collect active main-chain digests referenced as parentDigest by any later week.
    std::set<std::string> referencedParents;
    for (const auto& e : entries) {
      if (e.weekIndex > weekIndex && !e.parentDigest.empty()) {
        referencedParents.insert(e.parentDigest);
      }
    }

    auto countForWeek = [&]() {
      size_t c = 0;
      for (const auto& e : entries) {
        if (e.weekIndex == weekIndex) ++c;
      }
      return c;
    };

    std::error_code ec;
    while (countForWeek() > kWarehouseMaxBranchesPerWeek) {
      size_t victim = entries.size();
      bool victimUnreferenced = false;
      for (size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        if (e.weekIndex != weekIndex || e.stateDigest == protectedDigest) continue;
        const bool isUnref = (referencedParents.count(e.stateDigest) == 0);
        if (victim == entries.size()) {
          victim = i;
          victimUnreferenced = isUnref;
        } else if (isUnref != victimUnreferenced) {
          if (isUnref) {
            victim = i;
            victimUnreferenced = true;
          }
        } else if (e.touchSeq < entries[victim].touchSeq) {
          victim = i;
        }
      }
      if (victim == entries.size()) break;
      std::filesystem::remove(WarehouseDir(worldKey) / entries[victim].fileName, ec);
      entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(victim));
    }
  }

  void PruneHistoryUnlocked(const std::string& worldKey,
                            std::vector<WarehouseIndexEntry>& entries) const {
    if (entries.empty()) return;
    uint64_t maxWeek = 0;
    for (const auto& e : entries) maxWeek = std::max(maxWeek, e.weekIndex);

    const uint64_t rollingFloor =
        (maxWeek + 1ULL >= kWarehouseRollingWeeksToKeep) ? (maxWeek + 1ULL - kWarehouseRollingWeeksToKeep) : 0ULL;

    // Identify distinct quarterly anchor weeks strictly older than rollingFloor.
    std::vector<uint64_t> quarterlyWeeks;
    for (const auto& e : entries) {
      if (e.weekIndex < rollingFloor && (e.weekIndex % kWarehouseQuarterlyAnchorPeriod) == 0ULL) {
        quarterlyWeeks.push_back(e.weekIndex);
      }
    }
    std::sort(quarterlyWeeks.begin(), quarterlyWeeks.end(), std::greater<uint64_t>());
    quarterlyWeeks.erase(std::unique(quarterlyWeeks.begin(), quarterlyWeeks.end()), quarterlyWeeks.end());
    if (quarterlyWeeks.size() > kWarehouseMaxQuarterlyAnchors) {
      quarterlyWeeks.resize(kWarehouseMaxQuarterlyAnchors);
    }
    const std::set<uint64_t> keepQuarterly(quarterlyWeeks.begin(), quarterlyWeeks.end());

    std::error_code ec;
    std::vector<WarehouseIndexEntry> kept;
    kept.reserve(entries.size());
    for (auto& e : entries) {
      if (e.weekIndex >= rollingFloor || keepQuarterly.count(e.weekIndex) > 0) {
        kept.push_back(std::move(e));
      } else {
        std::filesystem::remove(WarehouseDir(worldKey) / e.fileName, ec);
      }
    }
    entries = std::move(kept);
  }

  bool HasLegacyShadowCheckpointsUnlocked(const std::string& worldKey) const {
    const std::filesystem::path worldDir = WorldDir(worldKey);
    std::error_code ec;
    if (!std::filesystem::is_directory(worldDir, ec)) return false;
    for (const auto& entry : std::filesystem::directory_iterator(worldDir, ec)) {
      if (!entry.is_regular_file(ec)) continue;
      const std::string name = entry.path().filename().string();
      if (name.rfind("week_", 0) == 0 && name.size() >= 9u &&
          name.compare(name.size() - 4u, 4u, ".chk") == 0) {
        return true;
      }
    }
    return false;
  }

  std::filesystem::path m_baseDir;
  bool m_appendFreightSubdir = true;
  mutable std::mutex m_mutex;
};

} // namespace v3

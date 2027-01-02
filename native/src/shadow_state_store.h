#pragma once
#include "domestic_shadow_economy.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <optional>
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

namespace shadow_store_detail {

// Pure C++20 FIPS 180-4 SHA-256 (zero external or Win32 crypto link deps).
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
  auto rotr = [](uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); };
  uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

  std::vector<uint8_t> buf(input.begin(), input.end());
  const uint64_t bitLen = uint64_t(buf.size()) * 8ULL;
  buf.push_back(0x80u);
  while ((buf.size() % 64) != 56) buf.push_back(0x00u);
  for (int i = 7; i >= 0; --i) buf.push_back(uint8_t((bitLen >> (i * 8)) & 0xFFu));

  for (size_t off = 0; off < buf.size(); off += 64) {
    uint32_t w[64]{};
    for (int i = 0; i < 16; ++i) {
      const size_t p = off + size_t(i) * 4;
      w[i] = (uint32_t(buf[p]) << 24) | (uint32_t(buf[p + 1]) << 16) |
             (uint32_t(buf[p + 2]) << 8) | uint32_t(buf[p + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
      const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const uint32_t ch = (e & f) ^ ((~e) & g);
      const uint32_t t1 = hh + S1 + ch + k[i] + w[i];
      const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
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
      out[size_t(i) * 8 + size_t(j)] = kHex[(h[i] >> ((7 - j) * 4)) & 0xFu];
    }
  }
  return out;
}

inline bool IsSafeWorldKey(std::string_view key) {
  if (key.empty() || key.size() > 64) return false;
  for (char c : key) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                    (c >= 'A' && c <= 'F') || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

inline bool EndsWithV3Save(const std::filesystem::path& p) {
  const auto ext = p.extension();
  return ext == ".v3" || ext == ".V3";
}

inline std::string DoubleToHex(double d) {
  const uint64_t bits = std::bit_cast<uint64_t>(d);
  std::ostringstream oss;
  oss << std::hex << std::setfill('0') << std::setw(16) << bits;
  return oss.str();
}

inline bool HexToDouble(const std::string& hex, double& out) {
  if (hex.size() != 16) return false;
  uint64_t bits = 0;
  for (char c : hex) {
    uint64_t nib = 0;
    if (c >= '0' && c <= '9') nib = uint64_t(c - '0');
    else if (c >= 'a' && c <= 'f') nib = uint64_t(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') nib = uint64_t(c - 'A' + 10);
    else return false;
    bits = (bits << 4) | nib;
  }
  out = std::bit_cast<double>(bits);
  return std::isfinite(out);
}

inline std::string CheckpointFileName(uint64_t weekIndex) {
  std::ostringstream oss;
  oss << "week_" << std::setfill('0') << std::setw(20) << weekIndex << ".chk";
  return oss.str();
}

inline bool ParseCheckpointWeek(const std::filesystem::path& filename, uint64_t& outWeek) {
  const auto& name = filename.native();
  if (name.size() != 29 || !std::equal(name.begin(), name.begin() + 5, "week_") ||
      !std::equal(name.begin() + 25, name.end(), ".chk")) {
    return false;
  }
  uint64_t w = 0;
  for (size_t i = 5; i < 25; ++i) {
    const auto c = name[i];
    if (c < '0' || c > '9') return false;
    const uint64_t d = uint64_t(c - '0');
    if (w > (UINT64_MAX - d) / 10) return false;
    w = w * 10 + d;
  }
  outWeek = w;
  return true;
}

inline bool AtomicWriteFile(const std::filesystem::path& target,
                            std::string_view content, std::string* error) {
  if (EndsWithV3Save(target)) {
    if (error) *error = "refusing to write .v3 save file";
    return false;
  }
  std::error_code ec;
  std::filesystem::create_directories(target.parent_path(), ec);
  if (ec) {
    if (error) *error = "failed to create state directory: " + ec.message();
    return false;
  }
  static std::atomic<uint64_t> counter{0};
#ifdef _WIN32
  const uint64_t pid = uint64_t(GetCurrentProcessId());
#else
  const uint64_t pid = 0;
#endif
  auto tmp = target;
  tmp += ".tmp." + std::to_string(pid) + "." +
         std::to_string(counter.fetch_add(1, std::memory_order_relaxed) + 1);

#ifdef _WIN32
  FILE* fp = _wfopen(tmp.c_str(), L"wb");
#else
  FILE* fp = std::fopen(tmp.c_str(), "wb");
#endif
  if (!fp) {
    if (error) *error = "failed to open temp file for write";
    return false;
  }
  const size_t written = content.empty() ? 0 : std::fwrite(content.data(), 1, content.size(), fp);
  const bool flushed = std::fflush(fp) == 0;
#ifdef _WIN32
  const bool synced = _commit(_fileno(fp)) == 0;
#else
  const bool synced = true;
#endif
  const bool closed = std::fclose(fp) == 0;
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

inline std::vector<std::string> SplitLines(std::string_view text) {
  std::vector<std::string> lines;
  size_t pos = 0;
  while (pos <= text.size()) {
    const size_t nl = text.find('\n', pos);
    std::string_view part = (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
    if (!part.empty() && part.back() == '\r') part.remove_suffix(1);
    if (!part.empty()) lines.emplace_back(part);
    if (nl == std::string_view::npos) break;
    pos = nl + 1;
  }
  return lines;
}

inline std::vector<std::string> SplitSpaces(std::string_view line) {
  std::vector<std::string> parts;
  size_t i = 0;
  while (i < line.size()) {
    while (i < line.size() && line[i] == ' ') ++i;
    if (i >= line.size()) break;
    size_t j = i;
    while (j < line.size() && line[j] != ' ') ++j;
    parts.emplace_back(line.substr(i, j - i));
    i = j;
  }
  return parts;
}

inline bool ParseI64(const std::string& s, int64_t& out) {
  if (s.empty()) return false;
  char* end = nullptr;
  errno = 0;
  const long long v = std::strtoll(s.c_str(), &end, 10);
  if (errno != 0 || !end || end != s.c_str() + s.size()) return false;
  out = static_cast<int64_t>(v);
  return true;
}

inline bool ParseU64(const std::string& s, uint64_t& out) {
  if (s.empty() || s[0] == '-') return false;
  char* end = nullptr;
  errno = 0;
  const unsigned long long v = std::strtoull(s.c_str(), &end, 10);
  if (errno != 0 || !end || end != s.c_str() + s.size()) return false;
  out = static_cast<uint64_t>(v);
  return true;
}

inline bool ParseU32(const std::string& s, uint32_t& out) {
  uint64_t v = 0;
  if (!ParseU64(s, v) || v > UINT32_MAX) return false;
  out = static_cast<uint32_t>(v);
  return true;
}

inline void SerializeLegs(std::ostringstream& out, const std::vector<ShadowLegReceipt>& legs) {
  for (const auto& leg : legs) {
    out << "LEG " << leg.edgeId << ' ' << leg.fromState << ' ' << leg.toState << ' '
        << uint32_t(leg.mode) << ' ' << DoubleToHex(leg.distance) << ' '
        << DoubleToHex(leg.capacityUsed) << ' ' << leg.feeFixed << ' '
        << leg.handlingFeeFixed << ' ' << leg.operatorBuildingHandle << ' '
        << (leg.operatorKnown ? 1 : 0) << ' ' << (leg.simulatedOnly ? 1 : 0) << '\n';
  }
}

inline std::string SerializePayload(const std::string& worldKey, const ShadowEconomyState& s) {
  std::ostringstream out;
  out << "MAGIC V3SHADOWCHK\n";
  out << "SCHEMA " << s.schemaVersion << '\n';
  out << "WORLD " << worldKey << '\n';
  out << "META " << s.weekIndex << ' ' << (s.initialized ? 1 : 0) << ' '
      << s.nextLotId << ' ' << s.lastPlanDigest << '\n';
  for (const auto& [st, la] : s.previousLa) {
    out << "LA " << st << ' ' << DoubleToHex(la) << '\n';
  }
  for (const auto& [key, goods] : s.previousShares) {
    for (const auto& [good, share] : goods) {
      out << "SHARE " << key.first << ' ' << good << ' ' << share << ' ' << key.second.size();
      for (uint32_t sid : key.second) out << ' ' << sid;
      out << '\n';
    }
  }
  for (const auto& [k, inv] : s.inventory) {
    out << "INV " << k.state << ' ' << k.good << ' ' << inv.stockMilli << ' '
        << inv.lastWeekUsedMilli << ' ' << inv.lastWeekReceivedMilli << ' '
        << inv.lastWeekShippedMilli << ' ' << inv.lastWeekStorageLossMilli << '\n';
  }
  for (const auto& [k, rem] : s.pairRemainders) {
    out << "REM " << k.state << ' ' << k.good << ' ' << rem.importFixed1e5 << ' '
        << rem.exportFixed1e5 << '\n';
  }
  for (const auto& lot : s.inTransit) {
    out << "TRANSIT " << lot.lotId << ' ' << lot.market << ' ' << lot.good << ' '
        << lot.source << ' ' << lot.destination << ' ' << lot.departWeek << ' '
        << lot.arrivalWeek << ' ' << lot.quantityMilli << ' ' << lot.unitPriceFixed << ' '
        << lot.buyerFeeFixed << ' ' << lot.sellerFeeFixed << ' ' << lot.buyerPaidFixed << ' '
        << lot.sellerReceivedFixed << ' ' << (lot.estimated ? 1 : 0) << ' '
        << (lot.mixedWithInternational ? 1 : 0) << ' ' << (lot.simulatedOnly ? 1 : 0) << ' '
        << lot.legs.size() << '\n';
    SerializeLegs(out, lot.legs);
  }
  for (const auto& c : s.lockedContracts) {
    out << "CONTRACT " << c.lotId << ' ' << c.market << ' ' << c.good << ' '
        << c.source << ' ' << c.destination << ' ' << c.lockedWeek << ' '
        << c.quantityMilli << ' ' << c.unitPriceFixed << ' ' << c.buyerShareFixed << ' '
        << c.buyerReservedFixed << ' ' << c.sellerReservedFixed << '\n';
  }
  for (const auto& [k, cost] : s.lastLandedCostFixed) {
    out << "COST " << k.state << ' ' << k.good << ' ' << cost << '\n';
  }
  return out.str();
}

inline std::optional<ShadowEconomyState> DeserializeEnvelope(
    std::string_view text, const std::string& expectedWorldKey, std::string* error,
    std::string* payloadHash = nullptr) {
  auto fail = [&](const char* msg) -> std::optional<ShadowEconomyState> {
    if (error) *error = msg;
    return std::nullopt;
  };
  constexpr std::string_view kMarker = "\nSHA256 ";
  const size_t markerPos = text.rfind(kMarker);
  if (markerPos == std::string_view::npos) return fail("missing SHA256 trailer");
  const std::string_view payload = text.substr(0, markerPos + 1);
  std::string_view trailer = text.substr(markerPos + kMarker.size());
  while (!trailer.empty() && (trailer.back() == '\n' || trailer.back() == '\r')) {
    trailer.remove_suffix(1);
  }
  const size_t sp = trailer.find(' ');
  if (sp == std::string_view::npos) return fail("malformed SHA256 trailer");
  const std::string_view expectedHash = trailer.substr(0, sp);
  uint64_t expectedLen = 0;
  if (!ParseU64(std::string(trailer.substr(sp + 1)), expectedLen) ||
      expectedLen != payload.size()) {
    return fail("payload byte length mismatch");
  }
  if (Sha256Hex(payload) != expectedHash) return fail("checksum mismatch");

  const auto lines = SplitLines(payload);
  if (lines.size() < 4) return fail("truncated checkpoint header");
  if (lines[0] != "MAGIC V3SHADOWCHK") return fail("invalid checkpoint magic");
  const auto schemaToks = SplitSpaces(lines[1]);
  uint32_t schema = 0;
  if (schemaToks.size() != 2 || schemaToks[0] != "SCHEMA" ||
      !ParseU32(schemaToks[1], schema) || schema != kShadowStateSchemaVersion) {
    return fail("unsupported schema version");
  }
  const auto worldToks = SplitSpaces(lines[2]);
  if (worldToks.size() != 2 || worldToks[0] != "WORLD" || worldToks[1] != expectedWorldKey) {
    return fail("world_key mismatch");
  }
  const auto metaToks = SplitSpaces(lines[3]);
  uint64_t initFlag = 0;
  ShadowEconomyState state;
  state.schemaVersion = schema;
  if (metaToks.size() != 5 || metaToks[0] != "META" ||
      !ParseU64(metaToks[1], state.weekIndex) ||
      !ParseU64(metaToks[2], initFlag) || initFlag > 1 ||
      !ParseU64(metaToks[3], state.nextLotId) ||
      !ParseU64(metaToks[4], state.lastPlanDigest)) {
    return fail("invalid META record");
  }
  state.initialized = (initFlag == 1);

  for (size_t i = 4; i < lines.size(); ++i) {
    const auto t = SplitSpaces(lines[i]);
    if (t.empty()) continue;
    const auto& tag = t[0];
    if (tag == "LA") {
      uint32_t st = 0;
      double val = 0.0;
      if (t.size() != 3 || !ParseU32(t[1], st) || !HexToDouble(t[2], val) ||
          val < 0.0 || val > 1.0) return fail("invalid LA record");
      state.previousLa[st] = val;
    } else if (tag == "SHARE") {
      uint32_t market = 0, good = 0;
      int64_t share = 0;
      uint64_t count = 0;
      if (t.size() < 5 || !ParseU32(t[1], market) || !ParseU32(t[2], good) ||
          !ParseI64(t[3], share) || share < 0 || share > kShadowShareScale ||
          !ParseU64(t[4], count) || t.size() != 5 + size_t(count)) {
        return fail("invalid SHARE record");
      }
      std::vector<uint32_t> members;
      members.reserve(size_t(count));
      for (size_t j = 0; j < size_t(count); ++j) {
        uint32_t sid = 0;
        if (!ParseU32(t[5 + j], sid)) return fail("invalid SHARE member");
        members.push_back(sid);
      }
      state.previousShares[{market, std::move(members)}][good] = share;
    } else if (tag == "INV") {
      uint32_t st = 0, good = 0;
      ShadowInventoryState inv;
      if (t.size() != 8 || !ParseU32(t[1], st) || !ParseU32(t[2], good) ||
          !ParseI64(t[3], inv.stockMilli) || inv.stockMilli < 0 ||
          !ParseI64(t[4], inv.lastWeekUsedMilli) ||
          !ParseI64(t[5], inv.lastWeekReceivedMilli) ||
          !ParseI64(t[6], inv.lastWeekShippedMilli) ||
          !ParseI64(t[7], inv.lastWeekStorageLossMilli)) {
        return fail("invalid INV record");
      }
      state.inventory[{st, good}] = inv;
    } else if (tag == "REM") {
      uint32_t st = 0, good = 0;
      ShadowPairRemainder rem;
      if (t.size() != 5 || !ParseU32(t[1], st) || !ParseU32(t[2], good) ||
          !ParseI64(t[3], rem.importFixed1e5) || rem.importFixed1e5 < 0 || rem.importFixed1e5 >= 100 ||
          !ParseI64(t[4], rem.exportFixed1e5) || rem.exportFixed1e5 < 0 || rem.exportFixed1e5 >= 100) {
        return fail("invalid REM record");
      }
      state.pairRemainders[{st, good}] = rem;
    } else if (tag == "TRANSIT") {
      ShadowInTransitLot lot;
      uint64_t est = 0, mix = 0, sim = 0, legCount = 0;
      if (t.size() != 18 || !ParseU64(t[1], lot.lotId) || !ParseU32(t[2], lot.market) ||
          !ParseU32(t[3], lot.good) || !ParseU32(t[4], lot.source) ||
          !ParseU32(t[5], lot.destination) || !ParseU64(t[6], lot.departWeek) ||
          !ParseU64(t[7], lot.arrivalWeek) || lot.arrivalWeek < lot.departWeek ||
          !ParseI64(t[8], lot.quantityMilli) || lot.quantityMilli <= 0 ||
          !ParseI64(t[9], lot.unitPriceFixed) || lot.unitPriceFixed <= 0 ||
          !ParseI64(t[10], lot.buyerFeeFixed) || lot.buyerFeeFixed < 0 ||
          !ParseI64(t[11], lot.sellerFeeFixed) || lot.sellerFeeFixed < 0 ||
          !ParseI64(t[12], lot.buyerPaidFixed) || lot.buyerPaidFixed < 0 ||
          !ParseI64(t[13], lot.sellerReceivedFixed) || lot.sellerReceivedFixed < 0 ||
          !ParseU64(t[14], est) ||
          !ParseU64(t[15], mix) || !ParseU64(t[16], sim) || !ParseU64(t[17], legCount) ||
          est > 1 || mix > 1 || sim > 1 || legCount > 1024 || i + size_t(legCount) >= lines.size()) {
        return fail("invalid TRANSIT record");
      }
      lot.estimated = (est == 1);
      lot.mixedWithInternational = (mix == 1);
      lot.simulatedOnly = (sim == 1);
      for (uint64_t l = 0; l < legCount; ++l) {
        const auto lt = SplitSpaces(lines[++i]);
        ShadowLegReceipt rec;
        uint32_t modeVal = 0;
        uint64_t opKnown = 0, simOnly = 0;
        if (lt.size() != 12 || lt[0] != "LEG" || !ParseU64(lt[1], rec.edgeId) ||
            !ParseU32(lt[2], rec.fromState) || !ParseU32(lt[3], rec.toState) ||
            !ParseU32(lt[4], modeVal) || modeVal >= kShadowTransportModeCount ||
            !HexToDouble(lt[5], rec.distance) || rec.distance < 0.0 ||
            !HexToDouble(lt[6], rec.capacityUsed) || rec.capacityUsed < 0.0 ||
            !ParseI64(lt[7], rec.feeFixed) || rec.feeFixed < 0 ||
            !ParseI64(lt[8], rec.handlingFeeFixed) || rec.handlingFeeFixed < 0 ||
            !ParseU32(lt[9], rec.operatorBuildingHandle) || !ParseU64(lt[10], opKnown) ||
            !ParseU64(lt[11], simOnly) || opKnown > 1 || simOnly > 1) {
          return fail("invalid LEG record");
        }
        rec.mode = static_cast<ShadowTransportMode>(modeVal);
        rec.operatorKnown = (opKnown == 1);
        rec.simulatedOnly = (simOnly == 1);
        lot.legs.push_back(rec);
      }
      state.inTransit.push_back(std::move(lot));
    } else if (tag == "CONTRACT") {
      ShadowCommittedContract c;
      if (t.size() != 12 || !ParseU64(t[1], c.lotId) || !ParseU32(t[2], c.market) ||
          !ParseU32(t[3], c.good) || !ParseU32(t[4], c.source) ||
          !ParseU32(t[5], c.destination) || !ParseU64(t[6], c.lockedWeek) ||
          !ParseI64(t[7], c.quantityMilli) || c.quantityMilli <= 0 ||
          !ParseI64(t[8], c.unitPriceFixed) || c.unitPriceFixed <= 0 ||
          !ParseI64(t[9], c.buyerShareFixed) || c.buyerShareFixed < 0 ||
          c.buyerShareFixed > kShadowShareScale ||
          !ParseI64(t[10], c.buyerReservedFixed) || c.buyerReservedFixed < 0 ||
          !ParseI64(t[11], c.sellerReservedFixed) || c.sellerReservedFixed < 0) {
        return fail("invalid CONTRACT record");
      }
      state.lockedContracts.push_back(c);
    } else if (tag == "COST") {
      uint32_t st = 0, good = 0;
      int64_t cost = 0;
      if (t.size() != 4 || !ParseU32(t[1], st) || !ParseU32(t[2], good) ||
          !ParseI64(t[3], cost)) {
        return fail("invalid COST record");
      }
      state.lastLandedCostFixed[{st, good}] = cost;
    } else {
      return fail("unknown checkpoint record tag");
    }
  }
  if (payloadHash) payloadHash->assign(expectedHash);
  if (error) error->clear();
  return state;
}

} // namespace shadow_store_detail

// Stable world identity inputs used to derive an isolated sidecar directory key.
// Never uses transient process pointers.
struct ShadowWorldFingerprint {
  std::string campaignTag;
  uint32_t startDateHour = 0;
  uint32_t stateCount = 0;
  uint32_t goodsCount = 0;
  std::string modSetDigest;
};

inline std::string ComputeShadowWorldKey(const ShadowWorldFingerprint& fp) {
  std::ostringstream oss;
  oss << "v1|" << fp.campaignTag.size() << ':' << fp.campaignTag << '|'
      << fp.startDateHour << '|' << fp.stateCount << '|' << fp.goodsCount << '|'
      << fp.modSetDigest.size() << ':' << fp.modSetDigest;
  return shadow_store_detail::Sha256Hex(oss.str());
}

// Sidecar deterministic checkpoint store under <baseDir>/freight/state/<world_key>/
// (standalone default, appendFreightSubdir=true) or <baseDir>/state/<world_key>/
// (plugin mode, appendFreightSubdir=false).
// Never reads or writes original .v3 save files.
class ShadowStateStore {
 public:
  explicit ShadowStateStore(std::filesystem::path baseDir, size_t maxCheckpoints = 16,
                            bool appendFreightSubdir = true)
      : m_baseDir(std::move(baseDir)),
        m_maxCheckpoints(std::max<size_t>(1, maxCheckpoints)),
        m_appendFreightSubdir(appendFreightSubdir) {}

  std::filesystem::path StateRootDir() const {
    return m_appendFreightSubdir ? (m_baseDir / "freight" / "state")
                                 : (m_baseDir / "state");
  }

  std::filesystem::path WorldDir(const std::string& worldKey) const {
    return StateRootDir() / worldKey;
  }

  std::filesystem::path CheckpointPath(const std::string& worldKey, uint64_t weekIndex) const {
    return WorldDir(worldKey) / shadow_store_detail::CheckpointFileName(weekIndex);
  }

  std::filesystem::path LatestPointerPath(const std::string& worldKey) const {
    return WorldDir(worldKey) / "latest.ptr";
  }

  bool SaveCheckpoint(const std::string& worldKey, const ShadowEconomyState& state,
                      std::string* error = nullptr) const {
    if (state.schemaVersion != kShadowStateSchemaVersion) {
      if (error) *error = "unsupported schema version";
      return false;
    }
    std::lock_guard<std::mutex> lock(m_writerMutex);
    std::vector<uint64_t> weeks;
    if (!CollectWeeks(worldKey, weeks, error)) return false;
    // A late job cannot confirm a reload branch. Never replace older history
    // or point latest.ptr at a file about to be removed by retention.
    if (!weeks.empty() && state.weekIndex < weeks.back()) {
      if (error) *error = "out-of-order checkpoint; newer weeks exist";
      return false;
    }
    std::error_code ec;
    const auto pointer = std::filesystem::symlink_status(LatestPointerPath(worldKey), ec);
    if (pointer.type() != std::filesystem::file_type::not_found &&
        !std::filesystem::is_regular_file(pointer)) {
      if (error) *error = "cannot replace checkpoint pointer";
      return false;
    }
    const std::string payload = shadow_store_detail::SerializePayload(worldKey, state);
    const std::string hash = shadow_store_detail::Sha256Hex(payload);
    std::string envelope = payload;
    envelope += "SHA256 ";
    envelope += hash;
    envelope += ' ';
    envelope += std::to_string(payload.size());
    envelope += '\n';

    const auto chkPath = CheckpointPath(worldKey, state.weekIndex);
    std::optional<std::string> previous;
    if (!weeks.empty() && weeks.back() == state.weekIndex) {
      previous = shadow_store_detail::ReadAllText(chkPath);
      if (!previous) {
        if (error) *error = "cannot preserve previous checkpoint";
        return false;
      }
    }
    if (!shadow_store_detail::AtomicWriteFile(chkPath, envelope, error)) return false;
    if (!WritePointer(worldKey, state.weekIndex, hash, error)) {
      // A sharing violation can occur between the two atomic replacements.
      const bool restored = previous ? shadow_store_detail::AtomicWriteFile(chkPath, *previous, nullptr)
                                     : std::filesystem::remove(chkPath, ec);
      if (!restored && error) *error += "; checkpoint rollback failed";
      return false;
    }
    if (!previous) weeks.push_back(state.weekIndex);
    for (size_t i = 0; weeks.size() - i > m_maxCheckpoints; ++i) {
      std::filesystem::remove(CheckpointPath(worldKey, weeks[i]), ec);
      if (ec) {
        if (error) *error = "checkpoint retention failed: " + ec.message();
        return false;
      }
    }
    if (error) error->clear();
    return true;
  }

  // Exact match for targetWeek when available; otherwise rolls back to the latest valid
  // checkpoint with week <= targetWeek. Never returns a future week checkpoint.
  std::optional<ShadowEconomyState> LoadForWeek(
      const std::string& worldKey, uint64_t targetWeek,
      bool* exactMatch = nullptr, std::string* error = nullptr) const {
    if (exactMatch) *exactMatch = false;
    if (!shadow_store_detail::IsSafeWorldKey(worldKey)) {
      if (error) *error = "invalid world_key";
      return std::nullopt;
    }
    const auto exactPath = CheckpointPath(worldKey, targetWeek);
    if (auto text = shadow_store_detail::ReadAllText(exactPath)) {
      std::string parseErr;
      if (auto loaded = shadow_store_detail::DeserializeEnvelope(*text, worldKey, &parseErr)) {
        if (loaded->weekIndex == targetWeek) {
          if (exactMatch) *exactMatch = true;
          if (error) error->clear();
          return loaded;
        }
      }
    }
    std::vector<uint64_t> weeks;
    if (!CollectWeeks(worldKey, weeks, error)) return std::nullopt;
    std::string lastErr = "no valid checkpoint at or before target week";
    for (auto it = weeks.rbegin(); it != weeks.rend(); ++it) {
      if (*it >= targetWeek) continue;
      if (auto text = shadow_store_detail::ReadAllText(CheckpointPath(worldKey, *it))) {
        std::string parseErr;
        if (auto loaded = shadow_store_detail::DeserializeEnvelope(*text, worldKey, &parseErr)) {
          if (loaded->weekIndex == *it) {
            if (error) error->clear();
            return loaded;
          }
        } else {
          lastErr = parseErr;
        }
      }
    }
    if (error) *error = lastErr;
    return std::nullopt;
  }

  // Removes checkpoints strictly newer than targetWeek after confirming a reload branch,
  // and updates latest.ptr to point at the newest remaining valid checkpoint (or removes it).
  size_t PruneAfterWeek(const std::string& worldKey, uint64_t targetWeek,
                        std::string* error = nullptr) const {
    std::lock_guard<std::mutex> lock(m_writerMutex);
    std::vector<uint64_t> weeks;
    if (!CollectWeeks(worldKey, weeks, error)) return 0;
    // Publish a valid retained head before any destructive work. A pointer
    // write failure must leave the entire original branch intact.
    if (!PointToRetainedWeek(worldKey, weeks, targetWeek, error)) return 0;
    size_t removed = 0;
    std::error_code ec;
    while (!weeks.empty() && weeks.back() > targetWeek) {
      if (std::filesystem::remove(CheckpointPath(worldKey, weeks.back()), ec)) ++removed;
      if (ec) {
        PointToRetainedWeek(worldKey, weeks, weeks.back(), nullptr);
        if (error) *error = "checkpoint prune failed: " + ec.message();
        return removed;
      }
      weeks.pop_back();
    }
    if (error) error->clear();
    return removed;
  }

  std::vector<uint64_t> ListCheckpointWeeks(const std::string& worldKey) const {
    std::vector<uint64_t> weeks;
    if (!CollectWeeks(worldKey, weeks, nullptr)) weeks.clear();
    return weeks;
  }

 private:
  bool CollectWeeks(const std::string& worldKey, std::vector<uint64_t>& weeks,
                    std::string* error) const {
    if (!shadow_store_detail::IsSafeWorldKey(worldKey)) {
      if (error) *error = "invalid world_key";
      return false;
    }
    std::error_code ec;
    std::filesystem::directory_iterator it(WorldDir(worldKey), ec), end;
    if (ec == std::errc::no_such_file_or_directory) return true;
    for (; !ec && it != end; it.increment(ec)) {
      uint64_t w = 0;
      if (!shadow_store_detail::ParseCheckpointWeek(it->path().filename(), w)) continue;
      if (!std::filesystem::is_regular_file(it->symlink_status(ec))) {
        if (error) *error = "checkpoint is not a regular file";
        return false;
      }
      weeks.push_back(w);
    }
    if (ec) {
      if (error) *error = "checkpoint scan failed: " + ec.message();
      return false;
    }
    std::sort(weeks.begin(), weeks.end());
    return true;
  }

  bool WritePointer(const std::string& worldKey, uint64_t week, const std::string& hash,
                    std::string* error) const {
    std::ostringstream ptr;
    ptr << "V3SHADOWPTR " << kShadowStateSchemaVersion << ' ' << worldKey << ' '
        << week << ' ' << hash << '\n';
    return shadow_store_detail::AtomicWriteFile(LatestPointerPath(worldKey), ptr.str(), error);
  }

  bool PointToRetainedWeek(const std::string& worldKey, const std::vector<uint64_t>& weeks,
                           uint64_t targetWeek, std::string* error) const {
    for (auto it = weeks.rbegin(); it != weeks.rend(); ++it) {
      if (*it > targetWeek) continue;
      const auto text = shadow_store_detail::ReadAllText(CheckpointPath(worldKey, *it));
      if (!text) {
        if (error) *error = "cannot read retained checkpoint";
        return false;
      }
      std::string hash;
      const auto state = shadow_store_detail::DeserializeEnvelope(*text, worldKey, nullptr, &hash);
      if (!state || state->weekIndex != *it) continue;
      return WritePointer(worldKey, *it, hash, error);
    }
    std::error_code ec;
    const auto ptr = LatestPointerPath(worldKey);
    const auto status = std::filesystem::symlink_status(ptr, ec);
    if (status.type() == std::filesystem::file_type::not_found) return true;
    if (std::filesystem::is_regular_file(status) && std::filesystem::remove(ptr, ec)) return true;
    if (error) *error = "cannot remove stale checkpoint pointer";
    return false;
  }

  mutable std::mutex m_writerMutex;
  std::filesystem::path m_baseDir;
  size_t m_maxCheckpoints = 16;
  bool m_appendFreightSubdir = true;
};

} // namespace v3

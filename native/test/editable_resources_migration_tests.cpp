#include "editable_resources.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace v3;
namespace fs = std::filesystem;

static void Check(bool ok, const char* msg) {
  if (!ok) {
    std::printf("FAIL: %s\n", msg);
    std::exit(1);
  }
}

static std::vector<uint8_t> Bytes(const std::string& s) {
  return {s.begin(), s.end()};
}

static std::string ReadText(const fs::path& p) {
  std::vector<uint8_t> out;
  Check(ReadFileBytes(p.wstring(), &out), "read file bytes");
  return {out.begin(), out.end()};
}

static std::map<std::wstring, std::vector<uint8_t>> SnapshotTree(const fs::path& root) {
  std::map<std::wstring, std::vector<uint8_t>> snap;
  for (const auto& entry : fs::recursive_directory_iterator(root)) {
    if (!entry.is_regular_file()) continue;
    std::vector<uint8_t> bytes;
    Check(ReadFileBytes(entry.path().wstring(), &bytes), "snapshot read");
    snap.emplace(fs::relative(entry.path(), root).wstring(), std::move(bytes));
  }
  return snap;
}

int main() {
  wchar_t tmpBuf[MAX_PATH]{};
  Check(GetTempPathW(MAX_PATH, tmpBuf) > 0, "temp path available");
  const fs::path base = fs::path(tmpBuf) / (L"v3_mig_test_" + std::to_wstring(GetCurrentProcessId()));
  std::error_code ec;
  fs::remove_all(base, ec);

  const fs::path legacy = base / L"binaries" / L"freight";
  const fs::path target = base / L"binaries" / L"V3Performance" / L"plugins" / L"v3_freight";
  const fs::path fallbackDir = base / L"fallback";

  // Helper assertions for path normalization.
  Check(TrimTrailingSeparators(L"C:\\foo\\bar\\\\") == L"C:\\foo\\bar", "trim multiple trailing slashes");
  Check(TrimTrailingSeparators(L"C:\\") == L"C:\\", "keep drive root slash");
  Check(SameDirectoryPath(L"C:/Foo/Bar/", L"c:\\foo\\bar"), "case/slash-insensitive directory comparison");

  // Prepare legacy tree:
  // (a) unmodified default file -> must NOT be copied
  WriteResourceFile((legacy / L"assets" / L"untouched.txt").wstring(), Bytes("default-v1"));
  WriteResourceFile((legacy / L"assets" / L".defaults" / L"untouched.txt").wstring(), Bytes("default-v1"));
  // (b1) player-edited asset with baseline -> MUST migrate & survive EditableResources upgrade
  WriteResourceFile((legacy / L"assets" / L"edited.asset").wstring(), Bytes("player-asset-edit"));
  WriteResourceFile((legacy / L"assets" / L".defaults" / L"edited.asset").wstring(), Bytes("shipped-v1"));
  // (b2) player-edited native-gui without legacy baseline -> MUST migrate
  WriteResourceFile((legacy / L"native-gui" / L"gui" / L"custom.gui").wstring(), Bytes("player-gui-custom"));
  // (c) dual-modified conflict -> MUST keep target & report conflict
  WriteResourceFile((legacy / L"assets" / L"conflict.shader").wstring(), Bytes("legacy-shader-edit"));
  WriteResourceFile((legacy / L"assets" / L".defaults" / L"conflict.shader").wstring(), Bytes("shipped-v1"));
  WriteResourceFile((target / L"assets" / L"conflict.shader").wstring(), Bytes("target-shader-edit"));
  WriteResourceFile((target / L"assets" / L".defaults" / L"conflict.shader").wstring(), Bytes("shipped-v1"));
  // (d) ini priority: legacy\freight.ini beats target\ironroad.ini and fallback
  WriteResourceFile((legacy / L"freight.ini").wstring(), Bytes("economy_beta=0\n"));
  WriteResourceFile((target / L"ironroad.ini").wstring(), Bytes("economy_beta=1\n"));
  WriteResourceFile((fallbackDir / L"ironroad.ini").wstring(), Bytes("economy_beta=2\n"));
  // (e) zip caches -> must NOT be copied
  WriteResourceFile((legacy / L"assets-deadbeef.zip").wstring(), Bytes("zip-root"));
  WriteResourceFile((legacy / L"assets" / L"assets-1234.zip").wstring(), Bytes("zip-assets"));
  WriteResourceFile((legacy / L"native-gui" / L"native-gui-5678.zip").wstring(), Bytes("zip-gui"));
  WriteResourceFile((legacy / L"native-gui" / L"gora-gui-9999.zip").wstring(), Bytes("zip-gora"));

  const auto legacyBefore = SnapshotTree(legacy);
  const auto report = MigrateLegacyResources(
      legacy.wstring(), target.wstring(), {(fallbackDir / L"ironroad.ini").wstring()});

  // (a) untouched file excluded
  Check(!fs::exists(target / L"assets" / L"untouched.txt"), "unmodified legacy file must not be migrated");

  // (b) player edits migrated and preserved across EditableResources upgrade
  Check(fs::exists(target / L"assets" / L"edited.asset"), "edited asset migrated");
  Check(ReadText(target / L"assets" / L"edited.asset") == "player-asset-edit", "edited asset bytes exact");
  Check(fs::exists(target / L"native-gui" / L"gui" / L"custom.gui"), "custom gui migrated");
  Check(ReadText(target / L"native-gui" / L"gui" / L"custom.gui") == "player-gui-custom", "custom gui bytes exact");

  const auto upgraded = EditableResources(
      (target / L"assets").wstring(),
      {{"edited.asset", Bytes("shipped-v2")}, {"untouched.txt", Bytes("shipped-v2")}});
  Check(upgraded.size() == 2, "EditableResources returns 2 assets");
  Check(ReadText(target / L"assets" / L"edited.asset") == "player-asset-edit",
        "EditableResources preserves migrated player edit on upgrade");
  Check(ReadText(target / L"assets" / L".defaults" / L"edited.asset") == "shipped-v2",
        "EditableResources updates .defaults baseline to shipped-v2");
  Check(ReadText(target / L"assets" / L"untouched.txt") == "shipped-v2",
        "untouched file receives shipped-v2");

  // (c) conflict preserved target and recorded conflict path
  Check(ReadText(target / L"assets" / L"conflict.shader") == "target-shader-edit",
        "dual-edited conflict keeps target bytes");
  Check(report.conflicts.size() == 1 && report.conflicts[0] == L"assets\\conflict.shader",
        "dual-edited conflict reported accurately");

  // (d) legacy freight.ini took highest priority
  Check(report.iniMigrated && SameDirectoryPath(report.iniSource, (legacy / L"freight.ini").wstring()),
        "legacy freight.ini chosen over ironroad.ini fallbacks");
  Check(ReadText(target / L"freight.ini") == "economy_beta=0\n", "migrated freight.ini content exact");

  // One-time marker must be created in target only (never in legacy).
  Check(fs::exists(target / L".legacy_migrated"), "one-time .legacy_migrated marker created in target");
  Check(!fs::exists(legacy / L".legacy_migrated"), "legacy directory never receives marker");

  // Deleting migrated files or freight.ini after marker exists must NOT resurrect legacy files or conflicts.
  fs::remove(target / L"assets" / L"edited.asset");
  fs::remove(target / L"freight.ini");
  const auto report2 = MigrateLegacyResources(
      legacy.wstring(), target.wstring(), {(fallbackDir / L"ironroad.ini").wstring()});
  Check(!report2.iniMigrated && report2.migratedFiles.empty() && report2.conflicts.empty(),
        "second run with .legacy_migrated marker skips migration and conflicts");
  Check(!fs::exists(target / L"assets" / L"edited.asset") && !fs::exists(target / L"freight.ini"),
        "deleted target files do not resurrect from legacy directory");

  // Fresh target where customized file already has identical bytes must not be rewritten or listed as migrated.
  const fs::path identicalTarget = base / L"identical_target";
  WriteResourceFile((identicalTarget / L"assets" / L"edited.asset").wstring(), Bytes("player-asset-edit"));
  const auto reportIdentical = MigrateLegacyResources(legacy.wstring(), identicalTarget.wstring());
  Check(std::find(reportIdentical.migratedFiles.begin(), reportIdentical.migratedFiles.end(),
                  L"assets\\edited.asset") == reportIdentical.migratedFiles.end(),
        "already-identical target file is not reported as migrated");

  // (e) zip caches excluded and legacy directory byte-for-byte unchanged
  Check(!fs::exists(target / L"assets-deadbeef.zip") &&
        !fs::exists(target / L"assets" / L"assets-1234.zip") &&
        !fs::exists(target / L"native-gui" / L"native-gui-5678.zip") &&
        !fs::exists(target / L"native-gui" / L"gora-gui-9999.zip"),
        "zip caches must never be migrated");
  Check(SnapshotTree(legacy) == legacyBefore, "legacyRoot must remain 100% untouched");

  // Same-directory invocation is a no-op.
  const auto sameReport = MigrateLegacyResources(legacy.wstring(), legacy.wstring() + L"\\");
  Check(!sameReport.iniMigrated && sameReport.migratedFiles.empty() && sameReport.conflicts.empty(),
        "same-directory migration is a no-op");

  fs::remove_all(base, ec);
  std::puts("PASS: editable resources migration (untouched skip, edit preservation, conflicts, ini priority, zip exclusion, read-only legacy)");
  return 0;
}

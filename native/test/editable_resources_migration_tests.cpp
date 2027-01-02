#include "editable_resources.h"
#include "embedded_assets.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <thread>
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

namespace {

// Strict mock of PR #33 v3mf.vfs.v1 mirroring src/framework/src/vfs.c semantics.
struct MockVfsState {
  struct MountRec {
    std::string path;
    uint32_t flags = 0;
    uint32_t mounted = 1;
    uint64_t size = 0;
  };
  std::mutex mu;
  std::map<std::string, MountRec> mounts;
  int mountCalls = 0;
  int unmountCalls = 0;
  int queryCalls = 0;
  int negCacheCalls = 0;
  uint64_t negEpoch = 0;
  std::string failMountId;
  int failMountRc = V3MF_OK;
  std::string reportUnmountedId;
  bool servicePresent = true;
  bool corruptStructSize = false;
  std::function<void()> onFailMountHook;

  void Reset() {
    std::lock_guard<std::mutex> lock(mu);
    mounts.clear();
    mountCalls = 0;
    unmountCalls = 0;
    queryCalls = 0;
    negCacheCalls = 0;
    negEpoch = 0;
    failMountId.clear();
    failMountRc = V3MF_OK;
    reportUnmountedId.clear();
    servicePresent = true;
    corruptStructSize = false;
    onFailMountHook = nullptr;
  }
};

MockVfsState g_mockVfs;

int MockVfsMountMemory(const char*, const void*, size_t, uint32_t) { return V3MF_OK; }
int MockVfsMountDirectory(const char*, const char*, uint32_t) { return V3MF_OK; }

int MockVfsMountArchive(const char* mountId, const char* absUtf8, uint32_t flags) {
  std::function<void()> failHook;
  int failRc = V3MF_OK;
  bool shouldFail = false;
  {
    std::lock_guard<std::mutex> lock(g_mockVfs.mu);
    ++g_mockVfs.mountCalls;
    if (!mountId || !mountId[0] || !absUtf8 || !absUtf8[0]) return V3MF_EARG;
    if (!g_mockVfs.failMountId.empty() && g_mockVfs.failMountId == mountId) {
      shouldFail = true;
      failRc = g_mockVfs.failMountRc;
      failHook = g_mockVfs.onFailMountHook;
    } else {
      if (g_mockVfs.mounts.count(mountId) && !(flags & V3MF_VFS_FLAG_OVERRIDE)) {
        return V3MF_EEXIST;
      }
      const uint32_t isMounted =
          (!g_mockVfs.reportUnmountedId.empty() && g_mockVfs.reportUnmountedId == mountId) ? 0u : 1u;
      g_mockVfs.mounts[mountId] = {absUtf8, flags | V3MF_VFS_FLAG_READONLY, isMounted, 128u};
      return V3MF_OK;
    }
  }
  if (shouldFail) {
    if (failHook) failHook();
    return failRc;
  }
  return V3MF_OK;
}

int MockVfsUnmountOwner(void) {
  std::lock_guard<std::mutex> lock(g_mockVfs.mu);
  ++g_mockVfs.unmountCalls;
  g_mockVfs.mounts.clear();
  return V3MF_OK;
}

int MockVfsQueryMount(const char* id, V3MF_VfsMountInfo* out) {
  std::lock_guard<std::mutex> lock(g_mockVfs.mu);
  ++g_mockVfs.queryCalls;
  if (!id || !out || out->struct_size < sizeof(V3MF_VfsMountInfo)) return V3MF_EARG;
  auto it = g_mockVfs.mounts.find(id);
  if (it == g_mockVfs.mounts.end()) return V3MF_ENOTFOUND;
  out->struct_size = static_cast<uint32_t>(sizeof(V3MF_VfsMountInfo));
  out->flags = it->second.flags;
  out->priority = 1u;
  out->mounted = it->second.mounted;
  out->kind = V3MF_VFS_KIND_ARCHIVE;
  out->reserved = 0u;
  out->byte_size = it->second.size;
  return V3MF_OK;
}

uint64_t MockVfsInvalidateNegCache(void) {
  std::lock_guard<std::mutex> lock(g_mockVfs.mu);
  ++g_mockVfs.negCacheCalls;
  return ++g_mockVfs.negEpoch;
}

V3MF_Vfs g_mockVfsTable = {
    static_cast<uint32_t>(sizeof(V3MF_Vfs)),
    V3MF_VFS_VERSION,
    &MockVfsMountMemory,
    &MockVfsMountDirectory,
    &MockVfsMountArchive,
    &MockVfsUnmountOwner,
    &MockVfsQueryMount,
    &MockVfsInvalidateNegCache,
};

V3MF_Vfs g_truncatedVfsTable = {
    static_cast<uint32_t>(sizeof(V3MF_Vfs) - 8u),
    V3MF_VFS_VERSION,
    &MockVfsMountMemory,
    &MockVfsMountDirectory,
    &MockVfsMountArchive,
    &MockVfsUnmountOwner,
    &MockVfsQueryMount,
    &MockVfsInvalidateNegCache,
};

const void* MockVfsGetService(const char* name) {
  if (!name || std::strcmp(name, V3MF_VFS_SERVICE) != 0) return nullptr;
  if (!g_mockVfs.servicePresent) return nullptr;
  return g_mockVfs.corruptStructSize ? &g_truncatedVfsTable : &g_mockVfsTable;
}

V3MF_API MakeMockVfsApi() {
  V3MF_API api{};
  api.api_version = V3MF_API_VERSION;
  api.struct_size = static_cast<uint32_t>(sizeof(V3MF_API));
  api.get_service = &MockVfsGetService;
  return api;
}

void TestEmbeddedVfsPathAAndFallback() {
  const std::string assetsZip = "C:/game/binaries/V3Performance/plugins/v3_freight/assets-aaa.zip";
  const std::string guiZip = "C:/game/binaries/V3Performance/plugins/v3_freight/native-gui-bbb.zip";
  const std::string goraZip = "C:/game/binaries/V3Performance/plugins/v3_freight/gora-gui-ccc.zip";

  // 1. Path A cooperative registration: mounts assets + gui via v3mf.vfs.v1 AND still installs
  //    local MountData/PreEnumerateAssets hooks so Vic3 PhysFS receives real engine mounts + GORA.
  {
    g_mockVfs.Reset();
    V3MF_API api = MakeMockVfsApi();
    EmbeddedVfsMountController ctrl;
    int localInstallCalls = 0;
    int fallbackNegCalls = 0;
    std::string err;
    Check(ctrl.Activate(
        &api, assetsZip, guiZip,
        {[&](std::string*) { ++localInstallCalls; return true; },
         [&]() { ++fallbackNegCalls; }},
        &err), "Path A Activate succeeds");
    Check(ctrl.Backend() == EmbeddedVfsBackend::V3mfVfsService, "Path A backend active");
    Check(ctrl.AssetsMountedViaVfs() && ctrl.GuiMountedViaVfs(), "assets and gui registered via v3mf.vfs.v1");
    Check(ctrl.LocalHooksInstalled() && localInstallCalls == 1,
          "Path A still installs local MountData/PreEnumerateAssets hooks once");
    Check(g_mockVfs.mountCalls == 2 && g_mockVfs.negCacheCalls == 1 && ctrl.LastNegCacheEpoch() == 1u,
          "Path A registered 2 archives and called v3mf.vfs.v1::invalidate_neg_cache");
    Check(fallbackNegCalls == 0, "Path A uses v3mf.vfs.v1 neg cache rather than duplicate fallback");

    // GORA optional dynamic archive registers through Path A when active.
    Check(ctrl.TryMountArchiveViaVfs(embedded_vfs::kGoraMountId, goraZip), "GORA registers via Path A");
    Check(ctrl.GoraMountedViaVfs() && g_mockVfs.mountCalls == 3 && g_mockVfs.negCacheCalls == 2,
          "GORA registration tracked and invalidated neg cache");

    // Unrelated service removal is ignored.
    Check(!ctrl.OnServiceRemoved("v3mf.config.v1"), "unrelated service removal ignored");
    Check(ctrl.Backend() == EmbeddedVfsBackend::V3mfVfsService, "Path A stays active on unrelated removal");

    // Runtime V3MF_EVENT_SERVICE_REMOVED("V3MF.VFS.V1") clears borrowed pointer & transitions to
    // LocalMountHook WITHOUT reinstalling already-active local hooks.
    const int callsBeforeWithdraw = g_mockVfs.mountCalls + g_mockVfs.queryCalls +
                                    g_mockVfs.unmountCalls + g_mockVfs.negCacheCalls;
    Check(ctrl.OnServiceRemoved("V3MF.VFS.V1", &err), "case-insensitive v3mf.vfs.v1 removal handled");
    Check(ctrl.Backend() == EmbeddedVfsBackend::LocalMountHook, "switched to Path B local hooks after removal");
    Check(!ctrl.AssetsMountedViaVfs() && !ctrl.GuiMountedViaVfs() && !ctrl.GoraMountedViaVfs(),
          "VFS registered flags cleared on withdrawal");
    Check(ctrl.LocalHooksInstalled() && localInstallCalls == 1,
          "already-installed local hooks are NOT reinstalled on withdrawal");
    Check(fallbackNegCalls == 1, "fallback neg cache invalidated on withdrawal");

    // Subsequent calls NEVER dereference the withdrawn V3MF_Vfs table.
    Check(!ctrl.TryMountArchiveViaVfs(embedded_vfs::kGoraMountId, goraZip),
          "TryMountArchiveViaVfs refuses withdrawn service");
    ctrl.InvalidateNegCache();
    Check(fallbackNegCalls == 2, "InvalidateNegCache uses fallback after withdrawal");
    const int callsAfterWithdraw = g_mockVfs.mountCalls + g_mockVfs.queryCalls +
                                   g_mockVfs.unmountCalls + g_mockVfs.negCacheCalls;
    Check(callsAfterWithdraw == callsBeforeWithdraw, "zero calls to withdrawn V3MF_Vfs table");
  }

  // 1b. If v3mf.vfs.v1 registration succeeds but local hook installation fails, Activate rolls back
  //     the v3mf.vfs.v1 registrations via unmount_owner() and returns false.
  {
    g_mockVfs.Reset();
    V3MF_API api = MakeMockVfsApi();
    EmbeddedVfsMountController ctrl;
    std::string err;
    Check(!ctrl.Activate(
        &api, assetsZip, guiZip,
        {[](std::string* e) { if (e) *e = "simulated hook_safe failure"; return false; }, nullptr},
        &err), "Activate fails when local MountData hooks fail");
    Check(err == "simulated hook_safe failure", "local hook failure message preserved");
    Check(ctrl.Backend() == EmbeddedVfsBackend::None && !ctrl.LocalHooksInstalled(),
          "controller remains inactive on local hook failure");
    Check(!ctrl.AssetsMountedViaVfs() && !ctrl.GuiMountedViaVfs(),
          "VFS flags cleared on local hook failure rollback");
    Check(g_mockVfs.unmountCalls == 1 && g_mockVfs.mounts.empty(),
          "v3mf.vfs.v1 registrations rolled back via unmount_owner() when local hooks fail");
  }

  // 2. Missing or truncated v3mf.vfs.v1 falls back seamlessly to Path B.
  for (int mode = 0; mode < 3; ++mode) {
    g_mockVfs.Reset();
    g_mockVfs.servicePresent = (mode == 2);
    g_mockVfs.corruptStructSize = (mode == 2);
    V3MF_API api = MakeMockVfsApi();
    EmbeddedVfsMountController ctrl;
    int localInstallCalls = 0;
    int fallbackNegCalls = 0;
    std::string err;
    Check(ctrl.Activate(
        mode == 0 ? nullptr : &api, assetsZip, guiZip,
        {[&](std::string*) { ++localInstallCalls; return true; },
         [&]() { ++fallbackNegCalls; }},
        &err), "fallback Activate succeeds when service absent or truncated");
    Check(ctrl.Backend() == EmbeddedVfsBackend::LocalMountHook && localInstallCalls == 1,
          "Path B local hooks active when v3mf.vfs.v1 absent/invalid");
    ctrl.InvalidateNegCache();
    Check(fallbackNegCalls == 1 && g_mockVfs.negCacheCalls == 0,
          "InvalidateNegCache dispatches to fallback when v3mf.vfs.v1 absent/invalid");
  }

  // 3. Path A failure (EPERM / EBUSY / EFAIL) falls back cleanly to Path B.
  for (int failRc : {V3MF_EPERM, V3MF_EBUSY, V3MF_EFAIL}) {
    g_mockVfs.Reset();
    g_mockVfs.failMountId = embedded_vfs::kAssetsMountId;
    g_mockVfs.failMountRc = failRc;
    V3MF_API api = MakeMockVfsApi();
    EmbeddedVfsMountController ctrl;
    int localInstallCalls = 0;
    std::string err;
    Check(ctrl.Activate(
        &api, assetsZip, guiZip,
        {[&](std::string*) { ++localInstallCalls; return true; }, nullptr},
        &err), "Path A error degrades cleanly to Path B");
    Check(ctrl.Backend() == EmbeddedVfsBackend::LocalMountHook && localInstallCalls == 1,
          "Path B installed after Path A error");
    Check(!ctrl.AssetsMountedViaVfs() && g_mockVfs.unmountCalls == 0,
          "no partial unmount needed when first archive failed");
  }

  // 4. Partial Path A failure (assets OK, gui fails or reports mounted==0) calls unmount_owner() and degrades.
  for (bool unmountedReport : {false, true}) {
    g_mockVfs.Reset();
    if (unmountedReport) {
      g_mockVfs.reportUnmountedId = embedded_vfs::kGuiMountId;
    } else {
      g_mockVfs.failMountId = embedded_vfs::kGuiMountId;
      g_mockVfs.failMountRc = V3MF_EFAIL;
    }
    V3MF_API api = MakeMockVfsApi();
    EmbeddedVfsMountController ctrl;
    int localInstallCalls = 0;
    std::string err;
    Check(ctrl.Activate(
        &api, assetsZip, guiZip,
        {[&](std::string*) { ++localInstallCalls; return true; }, nullptr},
        &err), "partial Path A failure degrades to Path B");
    Check(ctrl.Backend() == EmbeddedVfsBackend::LocalMountHook && localInstallCalls == 1,
          "Path B active after partial Path A failure");
    Check(g_mockVfs.unmountCalls == 1 && g_mockVfs.mounts.empty(),
          "partial Path A mount rolled back via unmount_owner()");
    Check(!ctrl.AssetsMountedViaVfs() && !ctrl.GuiMountedViaVfs(),
          "no stale VFS mounted flags after rollback");
  }

  // 5. Concurrent InvalidateNegCache / TryMountArchiveViaVfs vs OnServiceRemoved stress check.
  {
    g_mockVfs.Reset();
    V3MF_API api = MakeMockVfsApi();
    EmbeddedVfsMountController ctrl;
    std::atomic<int> localInstallCalls{0};
    std::atomic<int> fallbackNegCalls{0};
    Check(ctrl.Activate(
        &api, assetsZip, guiZip,
        {[&](std::string*) { ++localInstallCalls; return true; },
         [&]() { ++fallbackNegCalls; }}),
        "stress setup Activate");

    std::atomic<bool> start{false};
    std::atomic<bool> done{false};
    std::thread reader([&]() {
      while (!start.load(std::memory_order_acquire)) {}
      for (int i = 0; i < 2000; ++i) {
        ctrl.InvalidateNegCache();
        (void)ctrl.TryMountArchiveViaVfs(embedded_vfs::kGoraMountId, goraZip);
      }
      done.store(true, std::memory_order_release);
    });
    start.store(true, std::memory_order_release);
    for (int spin = 0; spin < 50 && !done.load(std::memory_order_acquire); ++spin) {
      std::this_thread::yield();
    }
    Check(ctrl.OnServiceRemoved(V3MF_VFS_SERVICE), "concurrent OnServiceRemoved succeeds");
    reader.join();
    Check(ctrl.Backend() == EmbeddedVfsBackend::LocalMountHook && localInstallCalls.load() == 1,
          "concurrent removal lands cleanly on Path B once");
  }

  // 6. Phase 1 early-init withdrawal of v3mf.vfs.v1:
  //    (a) Withdrawn immediately after Phase 1 Activate (before MountData runs or Phase 2 starts):
  //        clears borrowed V3MF_Vfs*, keeps single local hook installation, idempotent on repeat
  //        removal, and subsequent MountData/InvalidateNegCache uses fallback with 0 calls to old table.
  //    (b) Withdrawn mid-Activate (simulated via callback when gui registration fails):
  //        Activate sees service generation mismatch, never calls unmount_owner() on withdrawn table,
  //        installs local hooks exactly once, and cleanly transitions to LocalMountHook.
  {
    g_mockVfs.Reset();
    V3MF_API api = MakeMockVfsApi();
    EmbeddedVfsMountController ctrl;
    int localInstallCalls = 0;
    int fallbackNegCalls = 0;
    std::string err;
    Check(ctrl.Activate(
        &api, assetsZip, guiZip,
        {[&](std::string*) { ++localInstallCalls; return true; },
         [&]() { ++fallbackNegCalls; }},
        &err), "Phase 1 Activate succeeds");
    Check(ctrl.Backend() == EmbeddedVfsBackend::V3mfVfsService && localInstallCalls == 1,
          "Phase 1 active with Path A + single local MountData hook");

    const int tableCallsBefore = g_mockVfs.mountCalls + g_mockVfs.queryCalls +
                                 g_mockVfs.unmountCalls + g_mockVfs.negCacheCalls;
    // Phase 1 withdrawal arrives before Phase 2 / MountData.
    Check(ctrl.OnServiceRemoved(V3MF_VFS_SERVICE, &err), "Phase 1 OnServiceRemoved handled");
    Check(ctrl.Backend() == EmbeddedVfsBackend::LocalMountHook && localInstallCalls == 1,
          "Phase 1 withdrawal transitions to LocalMountHook without duplicate hook install");
    Check(!ctrl.AssetsMountedViaVfs() && !ctrl.GuiMountedViaVfs(),
          "Phase 1 withdrawal clears VFS registration flags");
    Check(fallbackNegCalls == 1, "Phase 1 withdrawal triggers fallback neg-cache invalidation");

    // Repeated withdrawal is safe and idempotent.
    Check(ctrl.OnServiceRemoved("V3MF.VFS.V1", &err), "repeat Phase 1 OnServiceRemoved idempotent");
    Check(ctrl.Backend() == EmbeddedVfsBackend::LocalMountHook && localInstallCalls == 1,
          "repeat Phase 1 withdrawal keeps single local hook");

    // Later MountData post-mount invalidation and GORA mount never touch withdrawn V3MF_Vfs table.
    Check(!ctrl.TryMountArchiveViaVfs(embedded_vfs::kGoraMountId, goraZip),
          "post-withdrawal GORA VFS call rejected cleanly");
    ctrl.InvalidateNegCache();
    Check(fallbackNegCalls == 3, "post-withdrawal InvalidateNegCache routes to fallback");
    const int tableCallsAfter = g_mockVfs.mountCalls + g_mockVfs.queryCalls +
                                g_mockVfs.unmountCalls + g_mockVfs.negCacheCalls;
    Check(tableCallsAfter == tableCallsBefore, "zero calls to withdrawn V3MF_Vfs table after Phase 1 removal");
  }

  // 6(b). Withdrawn mid-Activate (during gui registration failure):
  //       Activate observes service generation mismatch, never calls unmount_owner() on the
  //       withdrawn table, installs local hooks exactly once, and lands cleanly on LocalMountHook.
  {
    g_mockVfs.Reset();
    V3MF_API api = MakeMockVfsApi();
    EmbeddedVfsMountController ctrl;
    int localInstallCalls = 0;
    int fallbackNegCalls = 0;
    std::string err;
    g_mockVfs.failMountId = embedded_vfs::kGuiMountId;
    g_mockVfs.failMountRc = V3MF_EFAIL;
    g_mockVfs.onFailMountHook = [&]() {
      // Simulate V3MF_EVENT_SERVICE_REMOVED arriving mid-Activate before rollback runs.
      Check(ctrl.OnServiceRemoved(V3MF_VFS_SERVICE), "mid-Activate OnServiceRemoved handled");
    };

    Check(ctrl.Activate(
        &api, assetsZip, guiZip,
        {[&](std::string*) { ++localInstallCalls; return true; },
         [&]() { ++fallbackNegCalls; }},
        &err), "mid-Activate withdrawal still completes on Path B local hooks");
    Check(ctrl.Backend() == EmbeddedVfsBackend::LocalMountHook && ctrl.LocalHooksInstalled(),
          "mid-Activate withdrawal lands on LocalMountHook");
    Check(localInstallCalls == 1,
          "mid-Activate withdrawal installs local MountData hooks exactly once");
    Check(g_mockVfs.unmountCalls == 0,
          "mid-Activate withdrawal never calls unmount_owner() on withdrawn V3MF_Vfs table");
    Check(!ctrl.AssetsMountedViaVfs() && !ctrl.GuiMountedViaVfs(),
          "mid-Activate withdrawal clears all VFS registration flags");
    Check(fallbackNegCalls == 1,
          "mid-Activate withdrawal triggers fallback neg-cache invalidation once");
  }
}

} // namespace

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

  // Next-phase framework directory migration: binaries\freight -> binaries\V3ModFramework\plugins\v3_freight.
  // Verifies zero source changes needed for V3ModFramework target path, strict read-only legacy preservation,
  // target-wins conflict protection, and lossless economy_beta=0/economy_settle=0 freight.ini migration.
  {
    const fs::path legacyV2 = base / L"v2_case" / L"binaries" / L"freight";
    const fs::path targetV2 = base / L"v2_case" / L"binaries" / L"V3ModFramework" / L"plugins" / L"v3_freight";

    WriteResourceFile((legacyV2 / L"freight.ini").wstring(),
                      Bytes("economy_beta=0\neconomy_settle=0\nroute_mode=1\narrow_type=ironroadBlue\n"));
    WriteResourceFile((legacyV2 / L"assets" / L"untouched.asset").wstring(), Bytes("shipped-v1"));
    WriteResourceFile((legacyV2 / L"assets" / L".defaults" / L"untouched.asset").wstring(), Bytes("shipped-v1"));
    WriteResourceFile((legacyV2 / L"assets" / L"custom.asset").wstring(), Bytes("player-v2-asset"));
    WriteResourceFile((legacyV2 / L"assets" / L".defaults" / L"custom.asset").wstring(), Bytes("shipped-v1"));
    WriteResourceFile((legacyV2 / L"native-gui" / L"localization" / L"custom.yml").wstring(),
                      Bytes("l_english:\n CUSTOM:0 \"hi\"\n"));
    WriteResourceFile((legacyV2 / L"assets" / L"conflict.shader").wstring(), Bytes("legacy-conflict-shader"));
    WriteResourceFile((legacyV2 / L"assets" / L".defaults" / L"conflict.shader").wstring(), Bytes("shipped-v1"));
    WriteResourceFile((legacyV2 / L"assets-cafebabe.zip").wstring(), Bytes("zip-ignore"));

    // Pre-existing target customization on conflict.shader must win.
    WriteResourceFile((targetV2 / L"assets" / L"conflict.shader").wstring(), Bytes("v3mf-target-shader"));
    WriteResourceFile((targetV2 / L"assets" / L".defaults" / L"conflict.shader").wstring(), Bytes("shipped-v1"));

    const auto legacyV2Before = SnapshotTree(legacyV2);
    const auto repV2 = MigrateLegacyResources(legacyV2.wstring(), targetV2.wstring());

    Check(repV2.iniMigrated && SameDirectoryPath(repV2.iniSource, (legacyV2 / L"freight.ini").wstring()),
          "V3ModFramework target migrates legacy freight.ini");
    Check(ReadText(targetV2 / L"freight.ini") ==
          "economy_beta=0\neconomy_settle=0\nroute_mode=1\narrow_type=ironroadBlue\n",
          "V3ModFramework migrated freight.ini preserves economy_beta=0 and economy_settle=0");
    Check(!fs::exists(targetV2 / L"assets" / L"untouched.asset"),
          "V3ModFramework migration skips unmodified default");
    Check(!fs::exists(targetV2 / L"assets-cafebabe.zip"),
          "V3ModFramework migration skips zip caches");
    Check(ReadText(targetV2 / L"assets" / L"custom.asset") == "player-v2-asset",
          "V3ModFramework migration copies customized asset");
    Check(ReadText(targetV2 / L"native-gui" / L"localization" / L"custom.yml") ==
          "l_english:\n CUSTOM:0 \"hi\"\n",
          "V3ModFramework migration copies customized native-gui resource");
    Check(ReadText(targetV2 / L"assets" / L"conflict.shader") == "v3mf-target-shader",
          "V3ModFramework migration conflict preserves target file without overwriting");
    Check(repV2.conflicts.size() == 1 && repV2.conflicts[0] == L"assets\\conflict.shader",
          "V3ModFramework migration reports conflict");
    Check(fs::exists(targetV2 / L".legacy_migrated"),
          "V3ModFramework target receives .legacy_migrated marker");
    Check(!fs::exists(legacyV2 / L".legacy_migrated"),
          "legacy binaries\\freight never receives marker");
    Check(SnapshotTree(legacyV2) == legacyV2Before,
          "legacy binaries\\freight remains 100% read-only untouched for V3ModFramework target");

    // Re-running after deletion must not resurrect legacy files.
    fs::remove(targetV2 / L"freight.ini");
    const auto repV2Again = MigrateLegacyResources(legacyV2.wstring(), targetV2.wstring());
    Check(!repV2Again.iniMigrated && repV2Again.migratedFiles.empty() && repV2Again.conflicts.empty(),
          "V3ModFramework target second run respects .legacy_migrated marker");
    Check(!fs::exists(targetV2 / L"freight.ini"),
          "deleted freight.ini does not resurrect in V3ModFramework target");

    // #220 P2-1: even after legacyRoot is removed, .legacy_migrated must block fallback ironroad.ini resurrection.
    fs::remove_all(legacyV2, ec);
    const auto repAfterLegacyGone = MigrateLegacyResources(
        legacyV2.wstring(), targetV2.wstring(), {(fallbackDir / L"ironroad.ini").wstring()});
    Check(!repAfterLegacyGone.iniMigrated && !fs::exists(targetV2 / L"freight.ini"),
          "removed legacyRoot with .legacy_migrated marker blocks fallback ironroad.ini resurrection");
    // Fresh target with no legacyRoot but a fallback ironroad.ini writes .legacy_migrated once.
    const fs::path fbTarget = base / L"v2_case" / L"fallback_only_target";
    const auto repFb1 = MigrateLegacyResources(
        legacyV2.wstring(), fbTarget.wstring(), {(fallbackDir / L"ironroad.ini").wstring()});
    Check(repFb1.iniMigrated && fs::exists(fbTarget / L".legacy_migrated"),
          "fallback-only initial migration writes .legacy_migrated marker");
    fs::remove(fbTarget / L"freight.ini");
    const auto repFb2 = MigrateLegacyResources(
        legacyV2.wstring(), fbTarget.wstring(), {(fallbackDir / L"ironroad.ini").wstring()});
    Check(!repFb2.iniMigrated && !fs::exists(fbTarget / L"freight.ini"),
          "fallback-only target does not resurrect deleted freight.ini after marker exists");
  }

  TestEmbeddedVfsPathAAndFallback();

  fs::remove_all(base, ec);
  std::puts("PASS: editable resources migration & Wave 2 v3mf.vfs.v1 Path A/fallback/withdrawal");
  return 0;
}

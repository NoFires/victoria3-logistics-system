#include "embedded_assets.h"
#include "game.h"
#include "hook_backend.h"
#ifdef FREIGHT_V3MF_PLUGIN
#include "../third_party/v3mf/v3mf.h"
#include "v3mf_plugin.h"
#endif
#include "native_gui.h"
#include "native_vfs.h"
#include "editable_resources.h"
#include "log.h"
#include "offsets.h"
#include "util.h"
#include <atomic>
#include <cstring>
#include <filesystem>
#include <stdexcept>

namespace v3 {
#ifdef FREIGHT_V3MF_PLUGIN
namespace v3mf_bridge {
// Declared in v3mf_plugin.h in Wave 3 by logi-builder; forward-declared here so
// embedded_assets.cpp compiles against the frozen contract without stubbing.
void InvalidateVfsNegCache();
} // namespace v3mf_bridge
#endif

namespace {
std::wstring runtimeRootOverride, runtimeRootDirectory, dataDirectory, assetArchive, guiArchive;
std::atomic<bool> mountedArchiveLocal{false};
std::atomic<bool> mountedGuiLocal{false};
#ifdef FREIGHT_PROFILE_1153
std::atomic<bool> mountedGoraLocal{false};
HMODULE runtimeModule=nullptr;
#endif
EmbeddedVfsMountController g_vfsController;

using MountFn = int(__fastcall*)(void*, const char*, const char*);
using ResetRootsFn = void(__fastcall*)();
struct NativeStringView { const char* data; uint32_t length; uint32_t flags = 0; };
static_assert(sizeof(NativeStringView) == 16);
using PreEnumerateFn = void(__fastcall*)(const NativeStringView*, const NativeStringView*, const NativeStringView*, int32_t);
using MountDataFn = void(__fastcall*)(void*, void*, void*);

void NotifyFallbackNegCacheInvalidation() noexcept {
#ifdef FREIGHT_V3MF_PLUGIN
  try {
    v3::v3mf_bridge::InvalidateVfsNegCache();
  } catch (...) {
  }
#endif
}

std::wstring ResolveRuntimeRoot(HMODULE self) {
  if (!runtimeRootOverride.empty()) return runtimeRootOverride;
  if (!runtimeRootDirectory.empty()) return runtimeRootDirectory;
  return TrimTrailingSeparators(DirectoryOf(ModulePath(self)));
}

void RunMountDataPost() {
  auto* base = Game::Instance().Base();
  auto mount = [&](const std::wstring& path, std::atomic<bool>& mountedLocal, const char* label) {
    if (path.empty() || mountedLocal.load()) return;
    const auto archive = Narrow(path);
    if (reinterpret_cast<MountFn>(base + kRvaMountAssetPath)(nullptr, archive.c_str(), nullptr)) {
      reinterpret_cast<ResetRootsFn>(base + kRvaRefreshAssetRoots)();
      mountedLocal.store(true);
      g_vfsController.InvalidateNegCache();
      V3_INFO("%s archive mounted during native MountData BEFORE VFS configuration freezes (no playset)", label);
    } else V3_ERR("%s archive mount failed during native MountData", label);
  };
  mount(assetArchive, mountedArchiveLocal, "embedded");
  mount(guiArchive, mountedGuiLocal, "native GUI");
#ifdef FREIGHT_PROFILE_1153
  if (!mountedGuiLocal.load() || mountedGoraLocal.load() || !runtimeModule) return;
  try {
    const auto head = StartupDirectory1153([](uint64_t p, void* out, size_t size) {
      SIZE_T n=0;
      return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(p),out,size,&n) && n==size;
    },reinterpret_cast<uint64_t>(base),__readgsqword(0x58));
    if (!head) return;
    const std::filesystem::path root(Widen(*head));
    if (!root.is_absolute()) return;
    const auto source = root / L"gui" / L"00_gora_market_panel.gui";
    if (!std::filesystem::is_regular_file(source)) return;
    std::wstring archive;
    std::string why;
    if (PrepareGoraGui(runtimeModule,DirectoryOf(DirectoryOf(ModulePath(nullptr))),
                       RuntimeRootDirectory(),source.wstring(),&archive,&why)) {
      // Cooperatively register GORA archive with v3mf.vfs.v1 (when active) for cp_window()
      // allowlisting, then always perform the real engine PhysFS mount below.
      if (g_vfsController.TryMountArchiveViaVfs(embedded_vfs::kGoraMountId, Narrow(archive))) {
        V3_INFO("GORA market compatibility archive registered via v3mf.vfs.v1");
      }
      mount(archive, mountedGoraLocal, "GORA market compatibility");
    } else V3_WARN("GORA market compatibility disabled: %s",why.c_str());
  } catch (const std::exception& ex) {
    V3_WARN("GORA market compatibility skipped: %s",ex.what());
  }
#endif
}

void RunPreEnumeratePre(const NativeStringView* root, const NativeStringView* extension) {
  const bool models = root && root->length == 10 && std::memcmp(root->data, "gfx/models", 10) == 0;
  const bool assets = extension && extension->length == 6 && std::memcmp(extension->data, ".asset", 6) == 0;
  // The archive must be mounted before the game's asynchronous file-list cache
  // is populated, not in the later ThreadedInitTextureLookup callback.
  if (models && assets) {
    if (EmbeddedAssetsMounted()) {
      V3_INFO("embedded archive ready BEFORE gfx/models .asset enumeration");
    } else {
      V3_ERR("embedded startup mount missed; refusing to mutate frozen VFS configuration");
    }
  }
  if (root && root->length == 3 && std::memcmp(root->data, "gui", 3) == 0) {
    V3_INFO("native GUI enumeration; prepared=%d mounted=%d", !guiArchive.empty(), mountedGuiLocal.load());
  }
}

#ifdef FREIGHT_V3MF_PLUGIN
void MountDataSafePost(V3MF_HookCall* call) {
  if (!call) return;
  try {
    RunMountDataPost();
  } catch (...) {
  }
}
void PreEnumerateSafePre(V3MF_HookCall* call) {
  if (!call) return;
  try {
    RunPreEnumeratePre(reinterpret_cast<const NativeStringView*>(call->args[0]),
                       reinterpret_cast<const NativeStringView*>(call->args[1]));
  } catch (...) {
  }
}
#else
PreEnumerateFn originalEnumerate = nullptr;
MountDataFn originalMountData = nullptr;

void __fastcall MountDataThunk(void* roots, void* prefix, void* paths) {
  originalMountData(roots, prefix, paths);
  try {
    RunMountDataPost();
  } catch (...) {
  }
}

void __fastcall PreEnumerateThunk(const NativeStringView* root, const NativeStringView* extension,
    const NativeStringView* excluded, int32_t depth) {
  try {
    RunPreEnumeratePre(root, extension);
  } catch (...) {
  }
  originalEnumerate(root, extension, excluded, depth);
}
#endif

bool InstallLocalMountHooks(std::string* error) {
  if (!Game::Instance().Ready()) {
    if (error) *error = "game profile not ready for local VFS mount hooks";
    return false;
  }
  if (!hooks::Initialize(error)) {
    if (error && error->empty()) *error = "hook backend init for embedded assets failed";
    return false;
  }
  auto target = Game::Instance().Base() + kRvaPreEnumerateAssets;
  auto mountTarget = Game::Instance().Base() + kRvaMountData;
#ifdef FREIGHT_V3MF_PLUGIN
  if (!hooks::InstallSafe("MountData", mountTarget, nullptr, &MountDataSafePost, nullptr, error)) {
    if (error && error->empty()) *error = "embedded startup MountData hook_safe failed";
    return false;
  }
  if (!hooks::InstallSafe("PreEnumerateAssets", target, &PreEnumerateSafePre, nullptr, nullptr, error)) {
    hooks::Disable(mountTarget);
    if (error && error->empty()) *error = "embedded model asset hook_safe failed";
    return false;
  }
#else
  if (!hooks::Install("MountData", mountTarget, reinterpret_cast<void*>(&MountDataThunk),
                      reinterpret_cast<void**>(&originalMountData), hooks::Kind::Safe, error)) {
    if (error && error->empty()) *error = "embedded startup MountData hook failed";
    return false;
  }
  if (!hooks::Install("PreEnumerateAssets", target, reinterpret_cast<void*>(&PreEnumerateThunk),
                      reinterpret_cast<void**>(&originalEnumerate), hooks::Kind::Safe, error)) {
    hooks::Disable(mountTarget);
    if (error && error->empty()) *error = "embedded model asset hook failed";
    return false;
  }
#endif
  V3_INFO("embedded asset pre-enumeration hook installed (Path B local MountData/PreEnumerateAssets)");
  return true;
}

bool WriteResource(HMODULE self, int id, const std::wstring& path, std::string* error) {
  HRSRC resource = FindResourceW(self, MAKEINTRESOURCEW(id), RT_RCDATA);
  HGLOBAL loaded = resource ? LoadResource(self, resource) : nullptr;
  const void* bytes = loaded ? LockResource(loaded) : nullptr;
  DWORD size = resource ? SizeofResource(self, resource) : 0;
  if (!bytes || !size) { if (error) *error = "embedded resource missing: " + std::to_string(id); return false; }
  std::vector<uint8_t> previous;
  if (ReadFileBytes(path, &previous) && previous.size() == size &&
      std::memcmp(previous.data(), bytes, size) == 0) return true;
  std::wstring temporary = path + L".tmp-" + std::to_wstring(GetCurrentProcessId());
  HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  DWORD written = 0;
  bool ok = file != INVALID_HANDLE_VALUE && WriteFile(file, bytes, size, &written, nullptr) && written == size;
  if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
  if (ok) ok = MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
  if (!ok) {
    if (error) *error = "cannot cache embedded resource " + std::to_string(id) + " (Win32 " + std::to_string(GetLastError()) + ")";
    DeleteFileW(temporary.c_str());
  }
  return ok;
}
} // namespace

void SetRuntimeRootOverride(const std::wstring& rootDir) {
  runtimeRootOverride = TrimTrailingSeparators(rootDir);
}
const std::wstring& RuntimeRootDirectory() {
  return runtimeRootDirectory.empty() ? runtimeRootOverride : runtimeRootDirectory;
}

bool PrepareEmbeddedPreVfs(HMODULE self, std::string* error) {
  try {
#ifdef FREIGHT_PROFILE_1153
    runtimeModule = self;
#endif
    const auto root = ResolveRuntimeRoot(self);
    if (root.empty()) { if (error) *error = "freight runtime directory unavailable"; return false; }
    runtimeRootDirectory = root;
    dataDirectory = root + L"\\data";
    std::filesystem::create_directories(root);
    const auto exeDir = TrimTrailingSeparators(DirectoryOf(ModulePath(nullptr)));
    const auto legacyRoot = exeDir.empty() ? std::wstring{} : exeDir + L"\\freight";
    const auto oldRoot = LocalAppDataDir() + L"\\IronroadV3";
    const std::vector<std::wstring> iniFallbacks = {
        oldRoot + L"\\ironroad.ini",
        oldRoot + L"\\data\\ironroad.ini",
        exeDir.empty() ? std::wstring{} : exeDir + L"\\ironroad\\ironroad.ini"};
    // Non-destructive read-only migration from legacy binaries\freight\ before EditableResources
    // and before Phase 2 v3mf.config.v1 seeding.
    if (!legacyRoot.empty() && !SameDirectoryPath(root, legacyRoot)) {
      const auto mig = MigrateLegacyResources(legacyRoot, root, iniFallbacks);
      if (mig.iniMigrated)
        V3_INFO("migrated freight.ini from %ls", mig.iniSource.c_str());
      if (!mig.migratedFiles.empty())
        V3_INFO("migrated %zu customized resource(s) from legacy freight directory", mig.migratedFiles.size());
      for (const auto& conflict : mig.conflicts)
        V3_WARN("resource migration conflict kept target file: %ls", conflict.c_str());
    }
    const std::string editing=
        "Freight editable resources / 可编辑资源\r\n\r\n"
        "native-gui/gui/: GUI files generated from your installed game and our fragment.\r\n"
        "native-gui/localization/: English and Simplified Chinese labels/tooltips.\r\n"
        "assets/gfx/models/military/ironroad_arrows.asset: our arrow definitions.\r\n"
        "assets/gfx/FX/ironroad_building_flow.shader: our arrow shader.\r\n\r\n"
        "关闭游戏后编辑上述文件，重启后生效。无需启用外部 Mod。\r\n"
        "Edit while the game is closed; restart to apply. No external Mod/playset is needed.\r\n"
        "玩家修改会保留。升级仅替换仍与上次默认值相同的文件。\r\n"
        "Your edits are preserved. Upgrades replace only untouched previous defaults.\r\n"
        "每个目录中的 .defaults 保存当前发行默认值，供比较／复制恢复。\r\n"
        "Each .defaults folder holds current shipped defaults for comparison/reset.\r\n"
        "删除一个可编辑文件后，下次启动会重新生成；删除前可自行备份。\r\n"
        "Deleting an editable file regenerates its current default at next startup.\r\n"
        "不要编辑内容命名的 ZIP 缓存；它们由上述明文文件自动生成。\r\n"
        "Do not edit content-addressed ZIP caches; they are generated from the plain files.\r\n"
        "原版完整 GUI 只从本机安装派生，换游戏版本时请对照新 .defaults 合并自己的修改。\r\n"
        "Full base GUI is derived locally. When upgrading game versions, merge edits with new .defaults.\r\n"
        "GUI 格式错误会记录到 freight.log / 游戏 error.log，不覆盖你的文件。\r\n"
        "Invalid GUI is logged; your source file is retained. Keep internal variable/style names when changing appearance.\r\n\r\n"
        "国内运量为观察性物流模型分配；国际部分保留原版贸易数量。\r\n"
        "Domestic quantities are modeled logistics allocations; international quantities retain original trade data.\r\n"
        "地图与当前可用连接从游戏对象读取；data 中的旧派生图仅供历史调试，不作为正式地图绑定表。\r\n";
    EditableResources(root,{{"EDITING_RESOURCES.txt",{editing.begin(),editing.end()}}});
    // Content-address the archive so a running game never has its mounted file
    // replaced by a different build's standalone test process.
    HRSRC zip = FindResourceW(self, MAKEINTRESOURCEW(151), RT_RCDATA);
    auto block = zip ? LoadResource(self, zip) : nullptr;
    auto bytes = block ? static_cast<const uint8_t*>(LockResource(block)) : nullptr;
    if (!bytes) { if (error) *error = "embedded assets ZIP missing"; return false; }
    const auto assetFiles=EditableResources(root+L"\\assets",ReadStoredZip({bytes,bytes+SizeofResource(self,zip)}));
    const auto archive=BuildStoredZip(assetFiles);
    assetArchive=root+L"\\assets-"+Widen(Sha256Bytes(archive.data(),archive.size()))+L".zip";
    std::vector<uint8_t> previous;
    if(!ReadFileBytes(assetArchive,&previous) || previous!=archive)WriteResourceFile(assetArchive,archive);
    if (Game::Instance().Ready()) {
      std::string why;
      const auto gameRoot = DirectoryOf(DirectoryOf(ModulePath(nullptr)));
      if (PrepareNativeGui(self, gameRoot, root, &guiArchive, &why))
        V3_INFO("native GUI archive prepared from verified installed market panel: %ls", guiArchive.c_str());
      else V3_ERR("native GUI disabled: %s", why.c_str());
    }
    // Standalone fallback: copy old ironroad.ini preferences when freight.ini is absent,
    // but respect an existing .legacy_migrated marker so deleting freight.ini in plugin
    // mode resets to defaults instead of resurrecting stale ironroad.ini files.
    const auto rootIni = root + L"\\freight.ini";
    const auto migratedMarker = root + L"\\.legacy_migrated";
    std::error_code iniEc, markEc;
    const bool alreadyMigrated = std::filesystem::exists(migratedMarker, markEc) && !markEc;
    if (!alreadyMigrated && !std::filesystem::exists(rootIni, iniEc)) {
      std::vector<std::wstring> candidates = { root + L"\\ironroad.ini" };
      for (const auto& item : iniFallbacks) candidates.push_back(item);
      for (const auto& source : candidates) {
        std::error_code srcEc;
        if (source.empty() || !std::filesystem::exists(source, srcEc)) continue;
        const auto temporary = rootIni + L".migration.tmp";
        if (!CopyFileW(source.c_str(), temporary.c_str(), FALSE) ||
            !MoveFileExW(temporary.c_str(), rootIni.c_str(), MOVEFILE_WRITE_THROUGH)) {
          DeleteFileW(temporary.c_str());
          if (error) *error = "freight preferences migration failed";
          return false;
        }
        break;
      }
    }
    V3_INFO("embedded Pre-VFS resources prepared; runtime root=%ls", root.c_str());
    return true;
  } catch (const std::exception& ex) {
    if (error) *error = std::string("embedded Pre-VFS preparation: ") + ex.what();
    return false;
  }
}

bool PrepareEmbeddedRouteData(HMODULE self, std::string* error) {
  try {
    const auto root = ResolveRuntimeRoot(self);
    if (root.empty()) { if (error) *error = "freight runtime directory unavailable"; return false; }
    runtimeRootDirectory = root;
    dataDirectory = root + L"\\data";
    std::filesystem::create_directories(dataDirectory);
    const wchar_t* files[] = {L"positions.txt", L"heights.bin", L"provinces.bin", L"terrain_names.txt", L"splines.bin"};
    for (int i = 0; i < 5; ++i)
      if (!WriteResource(self, 201+i, dataDirectory + L"\\" + files[i], error)) return false;
    V3_INFO("self-contained DLL route data prepared; runtime data=%ls", dataDirectory.c_str());
    return true;
  } catch (const std::exception& ex) {
    if (error) *error = std::string("embedded route data preparation: ") + ex.what();
    return false;
  }
}

bool PrepareEmbeddedRuntime(HMODULE self, std::string* error) {
  return PrepareEmbeddedPreVfs(self, error) && PrepareEmbeddedRouteData(self, error);
}

bool InstallEmbeddedAssetHook(std::string* error) {
  if (!Game::Instance().Ready() || assetArchive.empty()) return false;
  EmbeddedVfsLocalHooks localHooks;
  localHooks.installLocalHooks = &InstallLocalMountHooks;
  localHooks.invalidateFallbackNegCache = &NotifyFallbackNegCacheInvalidation;

#ifdef FREIGHT_V3MF_PLUGIN
  const V3MF_API* api = hooks::GetV3mfApi();
#else
  const V3MF_API* api = nullptr;
#endif
  if (!g_vfsController.Activate(api, Narrow(assetArchive), Narrow(guiArchive),
                                std::move(localHooks), error)) {
    return false;
  }
  if (g_vfsController.Backend() == EmbeddedVfsBackend::V3mfVfsService) {
    V3_INFO("embedded archives cooperatively registered via v3mf.vfs.v1 (Path A + local MountData hooks; gui=%d neg_epoch=%llu)",
            int(g_vfsController.GuiMountedViaVfs()),
            (unsigned long long)g_vfsController.LastNegCacheEpoch());
  }
  return true;
}

bool OnEmbeddedVfsServiceRemoved(const char* serviceName, std::string* error) {
  try {
    std::string fallbackErr;
    const bool matched = g_vfsController.OnServiceRemoved(serviceName, &fallbackErr);
    if (matched) {
      if (!fallbackErr.empty()) {
        V3_WARN("v3mf.vfs.v1 removed; local fallback hook error: %s", fallbackErr.c_str());
        if (error) *error = fallbackErr;
      } else {
        V3_WARN("v3mf.vfs.v1 removed; switched to local MountData fallback (installed=%d)",
                int(g_vfsController.LocalHooksInstalled()));
      }
    }
    return matched;
  } catch (...) {
    return false;
  }
}

EmbeddedVfsBackend ActiveEmbeddedVfsBackend() {
  return g_vfsController.Backend();
}

bool EmbeddedVfsRegisteredViaService() {
  return g_vfsController.AssetsMountedViaVfs();
}

const std::wstring& RuntimeDataDirectory() { return dataDirectory; }

bool EmbeddedAssetsMounted() {
  return mountedArchiveLocal.load();
}
}

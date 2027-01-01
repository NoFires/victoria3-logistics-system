#include "embedded_assets.h"
#include "game.h"
#include "hook_backend.h"
#ifdef FREIGHT_V3MF_PLUGIN
#include "../third_party/v3mf/v3mf.h"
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
namespace {
std::wstring runtimeRootOverride, runtimeRootDirectory, dataDirectory, assetArchive, guiArchive;
std::atomic<bool> mountedArchive{false};
std::atomic<bool> mountedGui{false};
#ifdef FREIGHT_PROFILE_1153
std::atomic<bool> mountedGora{false};
HMODULE runtimeModule=nullptr;
#endif
using MountFn = int(__fastcall*)(void*, const char*, const char*);
using ResetRootsFn = void(__fastcall*)();
struct NativeStringView { const char* data; uint32_t length; uint32_t flags = 0; };
static_assert(sizeof(NativeStringView) == 16);
using PreEnumerateFn = void(__fastcall*)(const NativeStringView*, const NativeStringView*, const NativeStringView*, int32_t);
using MountDataFn = void(__fastcall*)(void*, void*, void*);

void RunMountDataPost() {
  auto* base = Game::Instance().Base();
  auto mount = [&](const std::wstring& path, std::atomic<bool>& mounted, const char* label) {
    if (path.empty() || mounted.load()) return;
    const auto archive = Narrow(path);
    if (reinterpret_cast<MountFn>(base + kRvaMountAssetPath)(nullptr, archive.c_str(), nullptr)) {
      reinterpret_cast<ResetRootsFn>(base + kRvaRefreshAssetRoots)();
      mounted.store(true);
      V3_INFO("%s archive mounted during native MountData BEFORE VFS configuration freezes (no playset)", label);
    } else V3_ERR("%s archive mount failed during native MountData", label);
  };
  mount(assetArchive, mountedArchive, "embedded");
  mount(guiArchive, mountedGui, "native GUI");
#ifdef FREIGHT_PROFILE_1153
  if (!mountedGui.load() || mountedGora.load() || !runtimeModule) return;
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
                       RuntimeRootDirectory(),source.wstring(),&archive,&why))
      mount(archive, mountedGora, "GORA market compatibility");
    else V3_WARN("GORA market compatibility disabled: %s",why.c_str());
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
    if (mountedArchive.load()) {
      V3_INFO("embedded archive ready BEFORE gfx/models .asset enumeration");
    } else {
      V3_ERR("embedded startup mount missed; refusing to mutate frozen VFS configuration");
    }
  }
  if (root && root->length == 3 && std::memcmp(root->data, "gui", 3) == 0)
    V3_INFO("native GUI enumeration; prepared=%d mounted=%d", !guiArchive.empty(), mountedGui.load());
}

#ifdef FREIGHT_V3MF_PLUGIN
void MountDataSafePost(V3MF_HookCall* call) {
  if (!call) return;
  RunMountDataPost();
}
void PreEnumerateSafePre(V3MF_HookCall* call) {
  if (!call) return;
  RunPreEnumeratePre(reinterpret_cast<const NativeStringView*>(call->args[0]),
                     reinterpret_cast<const NativeStringView*>(call->args[1]));
}
#else
PreEnumerateFn originalEnumerate = nullptr;
MountDataFn originalMountData = nullptr;

void __fastcall MountDataThunk(void* roots, void* prefix, void* paths) {
  originalMountData(roots, prefix, paths);
  RunMountDataPost();
}
#endif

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

#ifndef FREIGHT_V3MF_PLUGIN
void __fastcall PreEnumerateThunk(const NativeStringView* root, const NativeStringView* extension,
    const NativeStringView* excluded, int32_t depth) {
  RunPreEnumeratePre(root, extension);
  originalEnumerate(root, extension, excluded, depth);
}
#endif
}

void SetRuntimeRootOverride(const std::wstring& rootDir) {
  runtimeRootOverride = TrimTrailingSeparators(rootDir);
}
const std::wstring& RuntimeRootDirectory() {
  return runtimeRootDirectory.empty() ? runtimeRootOverride : runtimeRootDirectory;
}

bool PrepareEmbeddedRuntime(HMODULE self, std::string* error) {
  try {
#ifdef FREIGHT_PROFILE_1153
    runtimeModule = self;
#endif
    const auto root = runtimeRootOverride.empty()
        ? TrimTrailingSeparators(DirectoryOf(ModulePath(self)))
        : runtimeRootOverride;
    if (root.empty()) { if (error) *error = "freight runtime directory unavailable"; return false; }
    runtimeRootDirectory = root;
    dataDirectory = root + L"\\data";
    std::filesystem::create_directories(dataDirectory);
    const auto exeDir = TrimTrailingSeparators(DirectoryOf(ModulePath(nullptr)));
    const auto legacyRoot = exeDir.empty() ? std::wstring{} : exeDir + L"\\freight";
    const auto oldRoot = LocalAppDataDir() + L"\\IronroadV3";
    const std::vector<std::wstring> iniFallbacks = {
        oldRoot + L"\\ironroad.ini",
        oldRoot + L"\\data\\ironroad.ini",
        exeDir.empty() ? std::wstring{} : exeDir + L"\\ironroad\\ironroad.ini"};
    // Non-destructive read-only migration from legacy binaries\freight\ before EditableResources runs.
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
    const wchar_t* files[] = {L"positions.txt", L"heights.bin", L"provinces.bin", L"terrain_names.txt", L"splines.bin"};
    for (int i = 0; i < 5; ++i)
      if (!WriteResource(self, 201+i, dataDirectory + L"\\" + files[i], error)) return false;
    if (Game::Instance().Ready()) {
      std::string why;
      const auto gameRoot = DirectoryOf(DirectoryOf(ModulePath(nullptr)));
      if (PrepareNativeGui(self, gameRoot, root, &guiArchive, &why))
        V3_INFO("native GUI archive prepared from verified installed market panel: %ls", guiArchive.c_str());
      else V3_ERR("native GUI disabled: %s", why.c_str());
    }
    // Standalone fallback: copy old ironroad.ini preferences when freight.ini is absent.
    const auto rootIni = root + L"\\freight.ini";
    if (!std::filesystem::exists(rootIni)) {
      std::vector<std::wstring> candidates = { root + L"\\ironroad.ini" };
      for (const auto& item : iniFallbacks) candidates.push_back(item);
      for (const auto& source : candidates) {
        if (source.empty() || !std::filesystem::exists(source)) continue;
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
    V3_INFO("self-contained DLL resources prepared; runtime data=%ls", dataDirectory.c_str());
    return true;
  } catch (const std::exception& ex) {
    if (error) *error = std::string("embedded runtime preparation: ") + ex.what();
    return false;
  }
}

bool InstallEmbeddedAssetHook(std::string* error) {
  if (!Game::Instance().Ready() || assetArchive.empty()) return false;
  if (!hooks::Initialize(error)) {
    if (error && error->empty()) *error = "hook backend init for embedded assets failed";
    return false;
  }
  auto target = Game::Instance().Base() + kRvaPreEnumerateAssets;
  auto mountTarget = Game::Instance().Base() + kRvaMountData;
#ifdef FREIGHT_V3MF_PLUGIN
  const V3MF_API* api = hooks::GetV3mfApi();
  if (!api || !V3MF_HAS(api, hook_safe)) {
    if (error) *error = "V3MF_API missing hook_safe for embedded assets";
    return false;
  }
  const int mountRc = api->hook_safe(mountTarget, nullptr, &MountDataSafePost, nullptr);
  if (mountRc != V3MF_OK) {
    if (error) *error = "embedded startup MountData hook_safe failed (rc=" + std::to_string(mountRc) + ")";
    return false;
  }
  const int enumRc = api->hook_safe(target, &PreEnumerateSafePre, nullptr, nullptr);
  if (enumRc != V3MF_OK) {
    hooks::Disable(mountTarget);
    if (error) *error = "embedded model asset hook_safe failed (rc=" + std::to_string(enumRc) + ")";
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
  V3_INFO("embedded asset pre-enumeration hook installed");
  return true;
}
const std::wstring& RuntimeDataDirectory() { return dataDirectory; }
bool EmbeddedAssetsMounted() { return mountedArchive.load(); }
}

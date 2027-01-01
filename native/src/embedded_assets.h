#pragma once
#include <windows.h>
#include <string>

namespace v3 {
// The installed DLL is self-contained. These are automatically managed caches,
// never launcher mods, and contain no copies of the game's textures/shaders.
void SetRuntimeRootOverride(const std::wstring& rootDir);
const std::wstring& RuntimeRootDirectory();
bool PrepareEmbeddedRuntime(HMODULE self, std::string* error);
bool InstallEmbeddedAssetHook(std::string* error);
const std::wstring& RuntimeDataDirectory();
bool EmbeddedAssetsMounted();
}

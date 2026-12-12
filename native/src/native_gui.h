#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>
namespace v3 {
inline constexpr char kMarketGuiHash1151[]="7881848fba7541d6da42cf1b50cad31815302a8248a31e0062cc35530871195e";
inline constexpr char kStateGuiHash1151[]="fa5dfdb31d17f9c00e60b64067b851e1dc2105c846f3dc3e13ce933829c90e2e";
inline constexpr char kMarketGuiHash1153[]="8f59dea7b057fb3f7ae33b67a9e5d5a21aec893220bdd3d91f7278bdc2cdd80f";
inline constexpr char kStateGuiHash1153[]="99cd4b6aa515dc9e1f8e58f718c052a2e4b3ce31092111c39dec3ef70cf15cd6";
inline constexpr char kGoraMarketGuiHash149[]="5359b4f4c50c2101b3650fcfc7c9f021619b1d1f095af5c61c27092a4518cf23";
bool PatchNativeStateGui(const std::vector<uint8_t>& original,std::string* patched,std::string* error);
bool PatchNativeMarketGui(const std::vector<uint8_t>& original,const std::string& tabOverride,
                         std::string* patched,std::string* error);
bool PrepareNativeGui(HMODULE self,const std::wstring& gameRoot,const std::wstring& cacheRoot,
                      std::wstring* archivePath,std::string* error);
bool PrepareGoraGui(HMODULE self,const std::wstring& gameRoot,const std::wstring& cacheRoot,
                    const std::wstring& goraFile,std::wstring* archivePath,std::string* error);
} // namespace v3

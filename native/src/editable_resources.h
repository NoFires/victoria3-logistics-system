#pragma once
#include <windows.h>
#include "stored_zip.h"
#include "util.h"
#include <atomic>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace v3 {
inline std::wstring TrimTrailingSeparators(std::wstring path) {
  while (path.size() > 1 && (path.back() == L'\\' || path.back() == L'/')) {
    if (path.size() == 3 && path[1] == L':') break;
    path.pop_back();
  }
  return path;
}
inline bool SameDirectoryPath(const std::wstring& a,const std::wstring& b) {
  auto norm=[](std::wstring p){
    p=TrimTrailingSeparators(std::move(p));
    for(auto& ch:p){
      if(ch==L'/')ch=L'\\';
      if(ch>=L'A' && ch<=L'Z')ch=wchar_t(ch+(L'a'-L'A'));
    }
    return p;
  };
  return norm(a)==norm(b);
}
inline bool EqualsIgnoreCaseW(std::wstring_view a,std::wstring_view b) {
  if(a.size()!=b.size())return false;
  for(size_t i=0;i<a.size();++i){
    wchar_t ca=a[i],cb=b[i];
    if(ca>=L'A' && ca<=L'Z')ca=wchar_t(ca+(L'a'-L'A'));
    if(cb>=L'A' && cb<=L'Z')cb=wchar_t(cb+(L'a'-L'A'));
    if(ca!=cb)return false;
  }
  return true;
}
inline void WriteResourceFile(const std::wstring& path,const std::vector<uint8_t>& bytes) {
  const auto parent=std::filesystem::path(path).parent_path();
  if(!parent.empty())std::filesystem::create_directories(parent);
  static std::atomic<uint64_t> s_tempSeq{0};
  const auto temporary=path+L".tmp-"+std::to_wstring(GetCurrentProcessId())+L"-"+
      std::to_wstring(s_tempSeq.fetch_add(1u,std::memory_order_relaxed)+1u);
  const auto file=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
  DWORD written=0;
  bool ok=file!=INVALID_HANDLE_VALUE &&
      (bytes.empty() || (WriteFile(file,bytes.data(),DWORD(bytes.size()),&written,nullptr) && written==bytes.size()));
  if(file!=INVALID_HANDLE_VALUE)CloseHandle(file);
  if(ok)ok=MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
  if(!ok){DeleteFileW(temporary.c_str());throw std::runtime_error("cannot write freight resource: "+Narrow(path));}
}
struct LegacyMigrationReport {
  std::vector<std::wstring> migratedFiles;
  std::vector<std::wstring> conflicts;
  bool iniMigrated=false;
  std::wstring iniSource;
};
// Non-destructive read-only migration from legacyRoot (e.g. binaries\freight) to targetRoot.
// Never writes, moves, or deletes anything inside legacyRoot. Skips *.zip and unmodified defaults.
inline LegacyMigrationReport MigrateLegacyResources(
    const std::wstring& legacyRoot,
    const std::wstring& targetRoot,
    const std::vector<std::wstring>& iniFallbacks={}) {
  LegacyMigrationReport report;
  const std::filesystem::path legacy(TrimTrailingSeparators(legacyRoot));
  const std::filesystem::path target(TrimTrailingSeparators(targetRoot));
  if(legacy.empty() || target.empty() || SameDirectoryPath(legacy.wstring(),target.wstring()))return report;

  std::error_code ec;
  const bool legacyExists=std::filesystem::is_directory(legacy,ec);
  const auto marker=target/L".legacy_migrated";
  std::error_code markerEc;
  if(std::filesystem::exists(marker,markerEc))return report;
  auto readFile=[](const std::filesystem::path& path,std::vector<uint8_t>& out){
    std::error_code fec;
    if(!std::filesystem::is_regular_file(path,fec))return false;
    if(std::filesystem::file_size(path,fec)>(16u<<20) || fec)return false;
    return ReadFileBytes(path.wstring(),&out);
  };
  auto copyAtomic=[](const std::filesystem::path& src,const std::filesystem::path& dst){
    std::vector<uint8_t> bytes;
    if(!ReadFileBytes(src.wstring(),&bytes))
      throw std::runtime_error("cannot read legacy freight resource: "+Narrow(src.wstring()));
    WriteResourceFile(dst.wstring(),bytes);
  };

  // 1. Config migration: legacyRoot\freight.ini wins, then targetRoot\ironroad.ini, then fallbacks.
  const auto targetIni=target/L"freight.ini";
  std::error_code iniEc;
  if(!std::filesystem::exists(targetIni,iniEc)){
    std::vector<std::wstring> candidates;
    if(legacyExists)candidates.push_back((legacy/L"freight.ini").wstring());
    candidates.push_back((target/L"ironroad.ini").wstring());
    for(const auto& item:iniFallbacks)candidates.push_back(item);
    for(const auto& src:candidates){
      std::error_code sec;
      if(src.empty() || !std::filesystem::is_regular_file(src,sec))continue;
      copyAtomic(src,targetIni);
      report.iniMigrated=true;
      report.iniSource=src;
      break;
    }
  }
  if(!legacyExists){
    if(report.iniMigrated){
      const std::string tag="migrated\n";
      WriteResourceFile(marker.wstring(),{tag.begin(),tag.end()});
    }
    return report;
  }

  // 2. Editable assets/ and native-gui/ migration (never .defaults, never *.zip).
  for(const wchar_t* subdir:{L"assets",L"native-gui"}){
    const auto legacySub=legacy/subdir;
    const auto targetSub=target/subdir;
    std::error_code subEc;
    if(!std::filesystem::is_directory(legacySub,subEc))continue;
    const auto legacyDefaults=legacySub/L".defaults";
    const auto targetDefaults=targetSub/L".defaults";

    std::error_code iterEc;
    std::filesystem::recursive_directory_iterator it(
        legacySub,std::filesystem::directory_options::skip_permission_denied,iterEc);
    const std::filesystem::recursive_directory_iterator end;
    for(;!iterEc && it!=end;it.increment(iterEc)){
      std::error_code entryEc;
      if(it->is_directory(entryEc)){
        if(!entryEc && EqualsIgnoreCaseW(it->path().filename().wstring(),L".defaults"))it.disable_recursion_pending();
        continue;
      }
      if(entryEc || !it->is_regular_file(entryEc) || entryEc)continue;
      if(EqualsIgnoreCaseW(it->path().extension().wstring(),L".zip"))continue;
      const auto rel=std::filesystem::relative(it->path(),legacySub,entryEc);
      if(entryEc || rel.empty())continue;

      std::vector<uint8_t> legBytes,legDefBytes;
      if(!readFile(it->path(),legBytes))continue;
      const auto legDefPath=legacyDefaults/rel;
      const bool hasLegDef=readFile(legDefPath,legDefBytes);
      // Skip files that still match their shipped baseline.
      if(hasLegDef && legBytes==legDefBytes)continue;

      const auto dstPath=targetSub/rel;
      const auto dstDefPath=targetDefaults/rel;
      std::vector<uint8_t> dstBytes,dstDefBytes;
      const bool hasDst=readFile(dstPath,dstBytes);
      const bool hasDstDef=readFile(dstDefPath,dstDefBytes);

      if(!hasDst || (hasDstDef && dstBytes==dstDefBytes)){
        if(hasDst && dstBytes==legBytes)continue;
        WriteResourceFile(dstPath.wstring(),legBytes);
        if(hasLegDef && !hasDstDef)WriteResourceFile(dstDefPath.wstring(),legDefBytes);
        report.migratedFiles.push_back((std::filesystem::path(subdir)/rel).wstring());
      }else if(dstBytes!=legBytes){
        report.conflicts.push_back((std::filesystem::path(subdir)/rel).wstring());
      }
    }
  }
  const std::string tag="migrated\n";
  WriteResourceFile(marker.wstring(),{tag.begin(),tag.end()});
  return report;
}
// .defaults records the last shipped bytes. Upgrade untouched files only;
// player edits win, while new defaults remain available for comparison/reset.
inline std::vector<ArchiveFile> EditableResources(const std::wstring& root,const std::vector<ArchiveFile>& defaults) {
  BuildStoredZip(defaults); // validate all names/sizes before any file is written
  auto read=[](const std::wstring& path,std::vector<uint8_t>& bytes){
    if(!std::filesystem::exists(path))return false;
    if(std::filesystem::file_size(path)>(16u<<20) || !ReadFileBytes(path,&bytes))
      throw std::runtime_error("cannot read freight resource: "+Narrow(path));
    return true;
  };
  std::vector<ArchiveFile> result;
  for(const auto& file:defaults){
    const auto path=root+L"\\"+Widen(file.name),baseline=root+L"\\.defaults\\"+Widen(file.name);
    std::vector<uint8_t> bytes,old;const bool exists=read(path,bytes),haveDefault=read(baseline,old);
    if(!exists || (haveDefault && bytes==old)){
      if(!exists || bytes!=file.bytes)WriteResourceFile(path,file.bytes);
      bytes=file.bytes;
    }
    if(!haveDefault || old!=file.bytes)WriteResourceFile(baseline,file.bytes);
    result.push_back({file.name,std::move(bytes)});
  }
  return result;
}
} // namespace v3

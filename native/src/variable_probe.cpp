#include "variable_probe.h"
#include "offsets.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <unordered_set>

namespace v3 {
namespace {
constexpr uint32_t kEntryStride = 0x48;
constexpr uint32_t kMaxBuckets = 100000;
constexpr size_t kMaxString = 256;

struct RegionCache {
  uintptr_t begin = 0, end = 0;
  bool Covers(uintptr_t start, size_t bytes) const {
    return bytes && start <= UINTPTR_MAX - bytes && start >= begin && start + bytes <= end;
  }
  bool Readable(const void* pointer, size_t bytes) {
    if (!pointer || !bytes) return false;
    uintptr_t cur = reinterpret_cast<uintptr_t>(pointer);
    if (cur > UINTPTR_MAX - bytes) return false;
    const uintptr_t stop = cur + bytes;
    if (Covers(cur, bytes)) return true;
    while (cur < stop) {
      MEMORY_BASIC_INFORMATION info{};
      if (!VirtualQuery(reinterpret_cast<LPCVOID>(cur), &info, sizeof(info))) return false;
      if (info.State != MEM_COMMIT) return false;
      if (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
      const uintptr_t regStart = reinterpret_cast<uintptr_t>(info.BaseAddress);
      const uintptr_t regEnd = regStart + info.RegionSize;
      if (regEnd <= cur) return false;
      begin = regStart;
      end = regEnd;
      cur = regEnd;
    }
    return true;
  }
};

bool Readable(const void* pointer, size_t bytes) {
  RegionCache cache;
  return cache.Readable(pointer, bytes);
}

// MSVC std::string layout: data/SSO at +0, size at +0x10, capacity at +0x18.
constexpr size_t kSsoBytes = 16;
struct MsvcStringStorage {
  char data[kSsoBytes];
  uint64_t size;
  uint64_t capacity;
};
static_assert(sizeof(MsvcStringStorage) == 0x20, "MsvcString layout");
struct StringPair {
  MsvcStringStorage key, value;
};
static_assert(sizeof(StringPair) == 0x40, "pair layout");

void InitSso(MsvcStringStorage* storage, const std::string& text) {
  std::memset(storage, 0, sizeof(*storage));
  std::memcpy(storage->data, text.data(), text.size());
  storage->size = text.size();
  storage->capacity = kSsoBytes - 1;
  storage->data[text.size()] = '\0';
}

uint32_t Rotl32(uint32_t value, int bits) {
  return (value << bits) | (value >> (32 - bits));
}

// The engine map uses MurmurHash3 x86_32 with seed 0 (verified in-game against
// 40 real key/hash pairs, 40/40 match; see WORKLOG R12).
uint32_t Murmur3(const void* data, size_t length, uint32_t seed = 0) {
  const uint32_t c1 = 0xcc9e2d51, c2 = 0x1b873593;
  const auto* bytes = static_cast<const uint8_t*>(data);
  uint32_t hash = seed;
  const size_t blocks = length / 4;
  for (size_t i = 0; i < blocks; ++i) {
    uint32_t k;
    std::memcpy(&k, bytes + i * 4, 4);
    k *= c1;
    k = Rotl32(k, 15);
    k *= c2;
    hash ^= k;
    hash = Rotl32(hash, 13);
    hash = hash * 5 + 0xe6546b64;
  }
  const uint8_t* tail = bytes + blocks * 4;
  uint32_t k = 0;
  switch (length & 3) {
    case 3: k ^= uint32_t(tail[2]) << 16; [[fallthrough]];
    case 2: k ^= uint32_t(tail[1]) << 8; [[fallthrough]];
    case 1:
      k ^= uint32_t(tail[0]);
      k *= c1;
      k = Rotl32(k, 15);
      k *= c2;
      hash ^= k;
      break;
    default: break;
  }
  hash ^= uint32_t(length);
  hash ^= hash >> 16;
  hash *= 0x85ebca6b;
  hash ^= hash >> 13;
  hash *= 0xc2b2ae35;
  hash ^= hash >> 16;
  return hash;
}

bool VerifyEntry(const uint8_t* base, uint32_t rva, std::string* error, uint8_t** out) {
  const Sig* signature = nullptr;
  for (const auto& sig : kSigs)
    if (sig.rva == rva) { signature = &sig; break; }
  if (!signature) { if (error) *error = "missing signature"; return false; }
  uint8_t* address = const_cast<uint8_t*>(base) + rva;
  bool readable = false;
  const uintptr_t start = reinterpret_cast<uintptr_t>(address);
  // Cache committed-readable span only for the process main image (.text lives for
  // process lifetime); bytes are still checked every call via memcmp.
  static const uint8_t* const mainModule = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
  thread_local RegionCache imageRegion;
  if (base && base == mainModule && imageRegion.Covers(start, sizeof(signature->bytes))) {
    readable = true;
  } else {
    RegionCache local;
    readable = local.Readable(address, sizeof(signature->bytes));
    if (readable && base && base == mainModule) imageRegion = local;
  }
  if (!readable || std::memcmp(address, signature->bytes, sizeof(signature->bytes)) != 0) {
    if (error) *error = std::string(signature->name) + " signature mismatch";
    return false;
  }
  if (out) *out = address;
  return true;
}

bool ReadMsvcString(uintptr_t address, std::string* out, RegionCache& regions);

struct RobinHoodLayout {
  bool valid = false;
  bool wrap = false;
  size_t entryCount = 0;
  uint32_t mask = 0;
  uint8_t maxProbe = 0;
};

// Confirm real Paradox Robin-Hood tail slots beyond buckets using Murmur3(seed=0)
// instead of trusting heap page readability alone.
bool HasVerifiedTailSlot(const uint8_t* entries, size_t buckets, uint32_t mask,
                         uint8_t maxProbe, RegionCache& regions) {
  if (!entries || maxProbe == 0 || maxProbe == 255) return false;
  const size_t tailBuckets = buckets + size_t(maxProbe);
  if (tailBuckets > SIZE_MAX / kEntryStride || !regions.Readable(entries, tailBuckets * kEntryStride))
    return false;
  for (size_t slot = buckets; slot < tailBuckets; ++slot) {
    const uint8_t* entry = entries + slot * kEntryStride;
    const uint8_t dist = entry[4];
    if (dist == 0) continue;
    if (dist == 255 || dist > uint32_t(maxProbe) + 1) return false;
    uint32_t hash = 0;
    std::memcpy(&hash, entry, sizeof(hash));
    const size_t home = size_t(hash & mask);
    if (slot != home + size_t(dist - 1)) continue;
    const uintptr_t keyAddr = reinterpret_cast<uintptr_t>(entry) + 0x08;
    if (!regions.Readable(reinterpret_cast<const void*>(keyAddr), 0x20)) continue;
    const uint64_t cap = *reinterpret_cast<const uint64_t*>(keyAddr + 0x18);
    if (cap > kMaxString) continue;
    std::string key;
    if (!ReadMsvcString(keyAddr, &key, regions)) continue;
    if (Murmur3(key.data(), key.size()) == hash) return true;
  }
  return false;
}

// Verify that an occupied map really follows Paradox's Robin-Hood layout and
// Murmur3(seed=0) hashing before trusting a probe miss as absence.
// Any mismatch, sparse sample, or unproven wrap-vs-tail mode falls back safely
// to linear scanning within verified bounds.
RobinHoodLayout InspectRobinHoodLayout(const uint8_t* entries, int32_t count, uint32_t mask,
                                       uint8_t maxProbe, RegionCache& regions) {
  RobinHoodLayout layout;
  if (!entries || count <= 0 || maxProbe == 255 || mask > kMaxBuckets) return layout;
  const size_t buckets = size_t(mask) + 1;
  if ((buckets & size_t(mask)) != 0) return layout;
  if (!regions.Readable(entries, buckets * kEntryStride)) return layout;

  bool sawTail = false, sawWrap = false, verifiedSeed = false;
  unsigned checked = 0;
  auto checkSlot = [&](size_t slot, bool requireSeedOnTail) -> bool {
    const uint8_t* entry = entries + slot * kEntryStride;
    const uint8_t dist = entry[4];
    if (dist == 0) return true;
    if (dist == 255 || dist > uint32_t(maxProbe) + 1) return false;
    uint32_t hash = 0;
    std::memcpy(&hash, entry, sizeof(hash));
    const size_t home = size_t(hash & mask);
    bool slotMatchesTail = false;
    if (slot == home + size_t(dist - 1)) {
      if (slot >= buckets) slotMatchesTail = true;
    } else if (((slot - home) & size_t(mask)) == size_t(dist - 1) && slot < home) {
      sawWrap = true;
    } else {
      return false;
    }
    if (slotMatchesTail && !requireSeedOnTail) sawTail = true;
    if (sawTail && sawWrap) return false;
    if (!verifiedSeed || (slotMatchesTail && requireSeedOnTail)) {
      const uintptr_t keyAddr = reinterpret_cast<uintptr_t>(entry) + 0x08;
      if (regions.Readable(reinterpret_cast<const void*>(keyAddr), 0x20)) {
        const uint64_t cap = *reinterpret_cast<const uint64_t*>(keyAddr + 0x18);
        if (cap <= kMaxString) {
          std::string key;
          if (!ReadMsvcString(keyAddr, &key, regions)) {
            if (slotMatchesTail && requireSeedOnTail) return true;
            return false;
          }
          if (Murmur3(key.data(), key.size()) != hash) {
            if (slotMatchesTail && requireSeedOnTail) return true;
            return false;
          }
          verifiedSeed = true;
          if (slotMatchesTail) sawTail = true;
        }
      }
    }
    if (sawTail && sawWrap) return false;
    ++checked;
    return true;
  };

  // For maxProbe > 0, explicitly inspect the wrap boundary [0, min(buckets, maxProbe)).
  if (maxProbe > 0) {
    const size_t wrapBoundary = std::min<size_t>(buckets, size_t(maxProbe));
    for (size_t slot = 0; slot < wrapBoundary; ++slot) {
      if (!checkSlot(slot, false)) return layout;
    }
  }
  // Sample 8 evenly spaced positions, then a short bounded prefix for sparse maps.
  const size_t stride = std::max<size_t>(1, buckets / 8);
  for (size_t i = 0; i < 8 && checked < 4; ++i) {
    const size_t slot = (i * stride) % buckets;
    if (!checkSlot(slot, false)) return layout;
  }
  const size_t prefix = std::min<size_t>(buckets, 64);
  for (size_t slot = 0; slot < prefix && checked < 4; ++slot) {
    if (slot % stride == 0 && slot < 8 * stride) continue;
    if (!checkSlot(slot, false)) return layout;
  }
  // Never assume tail slots merely because adjacent heap memory is page-readable.
  const size_t tailBuckets = buckets + size_t(maxProbe);
  const bool haveTail = (maxProbe > 0) && tailBuckets <= SIZE_MAX / kEntryStride &&
                        regions.Readable(entries, tailBuckets * kEntryStride);
  if (maxProbe > 0 && !sawWrap && haveTail) {
    for (size_t slot = buckets; slot < tailBuckets; ++slot) {
      const uint8_t* entry = entries + slot * kEntryStride;
      const uint8_t dist = entry[4];
      if (dist == 0) continue;
      if (dist == 255 || dist > uint32_t(maxProbe) + 1) break;
      uint32_t hash = 0;
      std::memcpy(&hash, entry, sizeof(hash));
      const size_t home = size_t(hash & mask);
      if (slot != home + size_t(dist - 1)) continue;
      const uintptr_t keyAddr = reinterpret_cast<uintptr_t>(entry) + 0x08;
      if (!regions.Readable(reinterpret_cast<const void*>(keyAddr), 0x20)) continue;
      const uint64_t cap = *reinterpret_cast<const uint64_t*>(keyAddr + 0x18);
      if (cap > kMaxString) continue;
      std::string key;
      if (!ReadMsvcString(keyAddr, &key, regions)) continue;
      if (Murmur3(key.data(), key.size()) == hash) {
        sawTail = true;
        verifiedSeed = true;
        ++checked;
        break;
      }
    }
  }
  if (checked == 0 || !verifiedSeed) return layout;
  if (maxProbe > 0 && !sawWrap && !sawTail) return layout;
  layout.valid = true;
  layout.wrap = sawWrap;
  layout.entryCount = (maxProbe > 0 && sawTail) ? tailBuckets : buckets;
  layout.mask = mask;
  layout.maxProbe = maxProbe;
  return layout;
}

size_t ProbeRobinHoodSlot(const uint8_t* entries, const RobinHoodLayout& layout,
                          uint32_t hash, const std::string& key, RegionCache& regions,
                          bool rejectLongKey) {
  const size_t home = size_t(hash & layout.mask);
  const uint32_t maxDist = uint32_t(layout.maxProbe) + 1;
  for (uint32_t dist = 1; dist <= maxDist; ++dist) {
    const size_t slot = layout.wrap ? ((home + size_t(dist - 1)) & size_t(layout.mask))
                                    : (home + size_t(dist - 1));
    if (slot >= layout.entryCount) break;
    const uint8_t* entry = entries + slot * kEntryStride;
    const uint8_t psl = entry[4];
    if (psl == 255 || psl < dist) break;
    if (psl != dist) continue;
    uint32_t storedHash = 0;
    std::memcpy(&storedHash, entry, sizeof(storedHash));
    if (storedHash != hash) continue;
    if (rejectLongKey && *reinterpret_cast<const uint64_t*>(entry + 0x18) > kMaxString) continue;
    std::string stored;
    if (!ReadMsvcString(reinterpret_cast<uintptr_t>(entry) + 0x08, &stored, regions)) continue;
    if (stored == key) return slot;
  }
  return SIZE_MAX;
}

MsvcStringStorage* FindEntry(void* map, uint32_t hash, const std::string& key) {
  const auto* bytes = static_cast<const uint8_t*>(map);
  const auto* entry = static_cast<const uint8_t*>(*reinterpret_cast<const void* const*>(bytes + 0x08));
  const auto count = *reinterpret_cast<const int32_t*>(bytes + 0x10);
  const auto mask = *reinterpret_cast<const uint32_t*>(bytes + 0x14);
  const uint8_t maxProbe = bytes[0x18];
  if (count < 0 || count > int32_t(kMaxBuckets) || mask > kMaxBuckets) return nullptr;
  if (count == 0) return nullptr;
  const size_t buckets = size_t(mask) + 1;
  RegionCache regions;
  if (!regions.Readable(entry, buckets * kEntryStride)) return nullptr;
  if (hash == Murmur3(key.data(), key.size())) {
    const RobinHoodLayout layout = InspectRobinHoodLayout(entry, count, mask, maxProbe, regions);
    if (layout.valid) {
      const size_t slot = ProbeRobinHoodSlot(entry, layout, hash, key, regions, false);
      if (slot == SIZE_MAX) return nullptr;
      return reinterpret_cast<MsvcStringStorage*>(const_cast<uint8_t*>(entry + slot * kEntryStride) + 0x28);
    }
  }
  const size_t scanBuckets = HasVerifiedTailSlot(entry, buckets, mask, maxProbe, regions)
                                 ? (buckets + size_t(maxProbe))
                                 : buckets;
  for (size_t i = 0; i < scanBuckets; ++i, entry += kEntryStride) {
    if (entry[4] == 0 || entry[4] == 255) continue;
    if (*reinterpret_cast<const uint32_t*>(entry) != hash) continue;
    std::string stored;
    if (!ReadMsvcString(reinterpret_cast<uintptr_t>(entry) + 0x08, &stored, regions)) continue;
    if (stored != key) continue;
    return reinterpret_cast<MsvcStringStorage*>(const_cast<uint8_t*>(entry) + 0x28);
  }
  return nullptr;
}

// MSVC std::string layout: data/SSO at +0, size at +0x10, capacity at +0x18.
bool ReadMsvcString(uintptr_t address, std::string* out, RegionCache& regions) {
  if (!regions.Readable(reinterpret_cast<const void*>(address), 0x20)) return false;
  const auto size = *reinterpret_cast<const uint64_t*>(address + 0x10);
  const auto capacity = *reinterpret_cast<const uint64_t*>(address + 0x18);
  if (capacity > 0x10000 || size > capacity) return false;
  const char* data = capacity >= 16
                         ? *reinterpret_cast<const char* const*>(address)
                         : reinterpret_cast<const char*>(address);
  if (!regions.Readable(data, size ? size : 1)) return false;
  out->assign(data, static_cast<size_t>(std::min<uint64_t>(size, kMaxString)));
  return true;
}
// The variable system and the research target share this map header/entry
// layout (0x48-byte entries, MsvcStrings for key and value).
bool ReadMapObject(const void* object, GuiVariableProbe* probe,
                   const std::vector<std::string>* keys=nullptr) {
  std::vector<uint32_t> hashes;
  std::vector<const std::string*> uniqueKeys;
  std::unordered_set<std::string_view> keySet;
  if(keys){
    if(keys->size()>4096){probe->error="too many requested GUI variable keys";return false;}
    hashes.reserve(keys->size());
    uniqueKeys.reserve(keys->size());
    keySet.reserve(keys->size()*2+1);
    for(const auto& key:*keys){
      if(key.empty() || key.size()>kMaxString){probe->error="invalid requested GUI variable key";return false;}
      if(!keySet.insert(key).second)continue;
      uniqueKeys.push_back(&key);
      hashes.push_back(Murmur3(key.data(),key.size()));
    }
    std::sort(hashes.begin(),hashes.end());
  }
  probe->object = const_cast<void*>(object);
  RegionCache headerRegions;
  if (!headerRegions.Readable(object, 0x28)) {
    probe->error = "string map header unreadable";
    return false;
  }
  const auto* bytes = static_cast<const uint8_t*>(object);
  const void* entries = *reinterpret_cast<const void* const*>(bytes + 0x08);
  probe->count = *reinterpret_cast<const int32_t*>(bytes + 0x10);
  probe->mask = *reinterpret_cast<const uint32_t*>(bytes + 0x14);
  probe->level = *reinterpret_cast<const uint8_t*>(bytes + 0x18);
  probe->loadFactor = *reinterpret_cast<const float*>(bytes + 0x1C);
  if (probe->count < 0 || probe->count > int32_t(kMaxBuckets) || probe->mask > kMaxBuckets) {
    probe->error = "string map header out of range";
    return false;
  }
  if (probe->count == 0) {
    probe->ok = true;
    return true;
  }
  const size_t buckets = size_t(probe->mask) + 1;
  RegionCache entryRegions;
  if (!entryRegions.Readable(entries, buckets * kEntryStride)) {
    probe->error = "string map entry array unreadable";
    return false;
  }
  const auto* baseEntry = static_cast<const uint8_t*>(entries);
  if (keys) {
    if (uniqueKeys.empty()) {
      probe->ok = true;
      return true;
    }
    const RobinHoodLayout layout = InspectRobinHoodLayout(
        baseEntry, probe->count, probe->mask, uint8_t(probe->level), entryRegions);
    if (layout.valid) {
      std::vector<size_t> matched;
      matched.reserve(uniqueKeys.size());
      for (const std::string* key : uniqueKeys) {
        const uint32_t hash = Murmur3(key->data(), key->size());
        const size_t slot = ProbeRobinHoodSlot(baseEntry, layout, hash, *key, entryRegions, true);
        if (slot != SIZE_MAX) matched.push_back(slot);
      }
      // Preserve ascending bucket order and deduplicate matched slots.
      std::sort(matched.begin(), matched.end());
      matched.erase(std::unique(matched.begin(), matched.end()), matched.end());
      for (size_t slot : matched) {
        const uint8_t* entry = baseEntry + slot * kEntryStride;
        GuiVariableEntry value;
        value.hash = *reinterpret_cast<const uint32_t*>(entry);
        if (!ReadMsvcString(reinterpret_cast<uintptr_t>(entry) + 0x08, &value.key, entryRegions)) continue;
        if (!ReadMsvcString(reinterpret_cast<uintptr_t>(entry) + 0x28, &value.value, entryRegions)) continue;
        probe->entries.push_back(std::move(value));
      }
      probe->ok = true;
      return true;
    }
  }
  const size_t scanBuckets = HasVerifiedTailSlot(baseEntry, buckets, probe->mask,
                                                 uint8_t(probe->level), entryRegions)
                                 ? (buckets + size_t(probe->level))
                                 : buckets;
  const auto* entry = baseEntry;
  for (size_t i = 0; i < scanBuckets; ++i, entry += kEntryStride) {
    if (entry[4] == 0 || entry[4] == 255) continue;
    GuiVariableEntry value;
    value.hash = *reinterpret_cast<const uint32_t*>(entry);
    if(keys && !std::binary_search(hashes.begin(),hashes.end(),value.hash))continue;
    // A diagnostic truncated key must never become an exact-key match.
    if(keys && *reinterpret_cast<const uint64_t*>(entry+0x18)>kMaxString)continue;
    if (!ReadMsvcString(reinterpret_cast<uintptr_t>(entry) + 0x08, &value.key, entryRegions)) continue;
    if(keys && !keySet.count(value.key))continue;
    if (!ReadMsvcString(reinterpret_cast<uintptr_t>(entry) + 0x28, &value.value, entryRegions)) continue;
    probe->entries.push_back(std::move(value));
  }
  probe->ok = true;
  return true;
}
}  // namespace

static GuiVariableProbe ReadGuiVariables(uint8_t* base,const std::vector<std::string>* keys) {
  GuiVariableProbe probe;
  if (!base) {
    probe.error = "no module base";
    return probe;
  }
  uint8_t* getter = base + kRvaVariableSystem;
  const Sig* signature = nullptr;
  for (const auto& sig : kSigs)
    if (sig.rva == kRvaVariableSystem) { signature = &sig; break; }
  if (!signature || !Readable(getter, sizeof(signature->bytes)) ||
      std::memcmp(getter, signature->bytes, sizeof(signature->bytes)) != 0) {
    probe.error = "variable-system getter signature mismatch";
    return probe;
  }
  using Getter = void* (__fastcall*)(void);
  void* object = reinterpret_cast<Getter>(getter)();
  if (!ReadMapObject(object, &probe,keys) && probe.error.empty())
    probe.error = "variable-system object unreadable";
  return probe;
}

GuiVariableProbe ProbeGuiVariables(uint8_t* base) {
  return ReadGuiVariables(base,nullptr);
}

GuiVariableProbe ProbeGuiVariableKeys(uint8_t* base,const std::vector<std::string>& keys) {
  return ReadGuiVariables(base,&keys);
}

GuiVariableProbe ProbeGlobalStringMap(uint8_t* base) {
  GuiVariableProbe probe;
  if (!base) {
    probe.error = "no module base";
    return probe;
  }
  if ((!kRvaGlobalStringMap || !ReadMapObject(base + kRvaGlobalStringMap, &probe)) && probe.error.empty())
    probe.error = "global string map unreadable";
  return probe;
}

bool WriteGuiVariableProbe(uint8_t* base, const std::string& key, const std::string& value,
                           std::string* error) {
  if (!base) { if (error) *error = "no module base"; return false; }
  if (key.empty() || key.size() > 4096 || value.size() > 4096) {
    if (error) *error = "key/value empty or too long";
    return false;
  }
  uint8_t* getter = nullptr;
  uint8_t* insert = nullptr;
  uint8_t* assign = nullptr;
  if (!VerifyEntry(base, kRvaVariableSystem, error, &getter)) return false;
  if (!VerifyEntry(base, kRvaStringMapInsert, error, &insert)) return false;
  if (!VerifyEntry(base, kRvaStringAssign, error, &assign)) return false;
  using Getter = void* (__fastcall*)(void);
  void* map = reinterpret_cast<Getter>(getter)();
  if (!Readable(map, 0x28)) { if (error) *error = "string map unreadable"; return false; }

  using Assign = void* (__fastcall*)(void*, const char*, size_t);
  auto assignFn = reinterpret_cast<Assign>(assign);
  const uint32_t hash = Murmur3(key.data(), key.size());
  // Existing UI values need only assign; do not allocate another key/value
  // pair for every row update. FindEntry returns the same validated +0x28 field.
  if (auto* existing=FindEntry(map,hash,key)) {
    assignFn(existing,value.data(),value.size());
    return true;
  }
  StringPair pair{};
  assignFn(&pair.key, key.data(), key.size());
  assignFn(&pair.value, value.data(), value.size());
  uint8_t out[16]{};
  using Insert = void* (__fastcall*)(void*, void*, uint32_t, void*);
  reinterpret_cast<Insert>(insert)(map, out, hash, &pair);
  void* entry = *reinterpret_cast<void* const*>(out);
  // Do NOT clear the pair here: depending on the map's grow path the insert may
  // move the strings (source zeroed) or share/copy them. Freeing a shared key
  // corrupts the entry (observed in R17: dangling key bytes).
  if (!entry || !Readable(entry, kEntryStride)) {
    if (error) *error = "insert returned no readable entry";
    return false;
  }
  // insert-or-find returns the existing or new entry. The engine has already
  // moved the pair strings into it; do not touch the key. For an existing key the
  // insert does not update the value, so assign the new value through the engine
  // string API (post-load heap strings are stable; see D18/R18).
  auto* valueDst = reinterpret_cast<void*>(static_cast<uint8_t*>(entry) + 0x28);
  assignFn(valueDst, value.data(), value.size());
  return true;
}
bool SetGuiVariable(uint8_t* base, const std::string& key, const std::string& value,
                    std::string* error) {
  return WriteGuiVariableProbe(base, key, value, error);
}
}  // namespace v3

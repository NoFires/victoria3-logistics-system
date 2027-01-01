#ifndef FREIGHT_ENABLE_V3MF_BRIDGE_CORE
#define FREIGHT_ENABLE_V3MF_BRIDGE_CORE
#endif
#include "../third_party/v3mf/v3mf.h"
#include "hook_backend.h"
#include "v3mf_plugin.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#define CHECK(expr)                                                                 \
  do {                                                                              \
    if (!(expr)) {                                                                  \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr);                  \
      std::exit(1);                                                                 \
    }                                                                               \
  } while (0)

namespace {

int g_rawCalls = 0;
int g_safeCalls = 0;
int g_unhookCalls = 0;
void* g_lastTarget = nullptr;
void* g_fakeTrampoline = reinterpret_cast<void*>(0x12345678ULL);

int MockHookRaw(void* target, void*, void** outOriginal) {
  ++g_rawCalls;
  g_lastTarget = target;
  if (outOriginal) *outOriginal = g_fakeTrampoline;
  return V3MF_OK;
}

int MockHookSafe(void* target, v3mf_hook_fn, v3mf_hook_fn, void*) {
  ++g_safeCalls;
  g_lastTarget = target;
  return V3MF_OK;
}

int MockUnhook(void* target) {
  ++g_unhookCalls;
  g_lastTarget = target;
  return V3MF_OK;
}

int g_guiDirtyCount = 0;
uint64_t g_guiEpoch = 1u;
void MockMarkGuiDirty() { ++g_guiDirtyCount; ++g_guiEpoch; }
uint64_t MockGuiDirtyEpoch() { return g_guiEpoch; }

uint64_t g_mockSessionGen = 42u;
int g_mockSingleplayer = 1;
uint64_t MockSessionGen() { return g_mockSessionGen; }
int32_t MockMpRole() { return g_mockSingleplayer ? 0 : 1; }
int32_t MockMpFlagAlt() { return 0; }
int MockIsSingleplayer() { return g_mockSingleplayer; }

struct MockGuiSvc {
  uint32_t struct_size;
  uint32_t abi_version;
  void (*mark_gui_dirty)(void);
  uint64_t (*gui_dirty_epoch)(void);
};

struct MockSessionSvc {
  uint32_t struct_size;
  uint32_t abi_version;
  uint64_t (*session_gen)(void);
  int32_t (*mp_role)(void);
  int32_t (*mp_flag_alt)(void);
  int (*is_singleplayer)(void);
};

MockGuiSvc g_mockGuiSvc{sizeof(MockGuiSvc), 1u, &MockMarkGuiDirty, &MockGuiDirtyEpoch};
MockSessionSvc g_mockSessSvc{sizeof(MockSessionSvc), 1u, &MockSessionGen, &MockMpRole,
                             &MockMpFlagAlt, &MockIsSingleplayer};

const void* MockGetService(const char* name) {
  if (!name) return nullptr;
  if (std::strcmp(name, "v3perf.gui.v1") == 0) return &g_mockGuiSvc;
  if (std::strcmp(name, "v3perf.session.v1") == 0) return &g_mockSessSvc;
  return nullptr;
}

void DummySafeCb(V3MF_HookCall*) {}
void DummyRawDetour() {}

void TestManifestLayoutAndRdataContract() {
  static constexpr V3MF_PluginManifest kManifest = {
      uint32_t(sizeof(V3MF_PluginManifest)),
      uint32_t(V3MF_FLAG_REQUIRE_BUILD),
      1u,
      0u,
      "v3_freight",
      "0.1.1",
      "NoFires",
      "Domestic freight visualization and single-player logistics economy model",
      "release/1.15.3;6b0d428d-612f000",
      nullptr,
      "hook,gfx",
  };
  CHECK(sizeof(V3MF_PluginManifest) >= 72);
  CHECK(kManifest.struct_size >= 72);
  CHECK(kManifest.min_api_version == 1u);
  CHECK(std::strcmp(kManifest.id, "v3_freight") == 0);
  CHECK(std::strcmp(kManifest.author, "NoFires") == 0);
  CHECK(std::strcmp(kManifest.capabilities, "hook,gfx") == 0);

  // Zero-defaulted PODs guarantee g_shadowPool resides in .bss (0 disk bytes).
  const v3::v3mf_bridge::ShadowValEntryV1 defaultEntry{};
  const v3::v3mf_bridge::ShadowValSnapshotV1 defaultSnap{};
  CHECK(defaultEntry.effective_output_cap_fixed == 0 && defaultEntry.buyer_share_fixed == 0);
  CHECK(defaultSnap.abi_version == 0 && defaultSnap.global_flags == 0);
}

void TestHookBackendDispatch() {
  V3MF_API api{};
  api.api_version = 1u;
  api.struct_size = uint32_t(sizeof(V3MF_API));
  api.hook_raw = &MockHookRaw;
  api.hook_safe = &MockHookSafe;
  api.unhook = &MockUnhook;
  api.get_service = &MockGetService;

  v3::hooks::SetV3mfApi(&api);
  CHECK(v3::hooks::IsPluginMode());
  std::string err;
  CHECK(v3::hooks::Initialize(&err));

  void* targetA = reinterpret_cast<void*>(0x1000ULL);
  void* targetB = reinterpret_cast<void*>(0x2000ULL);
  void* orig = nullptr;
  CHECK(v3::hooks::Install("raw_a", targetA, reinterpret_cast<void*>(&DummyRawDetour),
                           &orig, v3::hooks::Kind::Raw, &err));
  CHECK(g_rawCalls == 1 && orig == g_fakeTrampoline && g_lastTarget == targetA);

  // Raw detour tagged Kind::Safe with non-null outOriginal must route via hook_raw (ABI safe).
  void* orig2 = nullptr;
  CHECK(v3::hooks::Install("safe_tramp", targetB, reinterpret_cast<void*>(&DummyRawDetour),
                           &orig2, v3::hooks::Kind::Safe, &err));
  CHECK(g_rawCalls == 2 && orig2 == g_fakeTrampoline && g_lastTarget == targetB);

  // True v3mf_hook_fn callback with outOriginal == nullptr routes via hook_safe.
  CHECK(v3::hooks::Install("safe_cb", targetB, reinterpret_cast<void*>(&DummySafeCb),
                           nullptr, v3::hooks::Kind::Safe, &err));
  CHECK(g_safeCalls == 1 && g_lastTarget == targetB);

  CHECK(v3::hooks::Disable(targetA, &err));
  CHECK(g_unhookCalls == 1 && g_lastTarget == targetA);

  // V3MF API v1 has no separate re-enable call; retry via Install -> hook_raw must succeed.
  CHECK(!v3::hooks::Enable(targetA, &err));
  void* origRetry = nullptr;
  CHECK(v3::hooks::Install("raw_a_retry", targetA, reinterpret_cast<void*>(&DummyRawDetour),
                           &origRetry, v3::hooks::Kind::Raw, &err));
  CHECK(g_rawCalls == 3 && origRetry == g_fakeTrampoline && g_lastTarget == targetA);

  v3::hooks::SetV3mfApi(nullptr);
}

void TestDirNormalizationAndHostServices() {
  CHECK(v3::v3mf_bridge::NormalizePluginDirUtf8("C:\\game\\plugins\\v3_freight\\") ==
        L"C:\\game\\plugins\\v3_freight");
  CHECK(v3::v3mf_bridge::NormalizePluginDirUtf8("C:/game/plugins/v3_freight///") ==
        L"C:/game/plugins/v3_freight");
  CHECK(v3::v3mf_bridge::NormalizePluginDirUtf8("").empty());

  V3MF_API api{};
  api.api_version = 1u;
  api.struct_size = uint32_t(sizeof(V3MF_API));
  api.get_service = &MockGetService;
  v3::v3mf_bridge::ProbeHostServicesForTest(&api);

  v3::v3mf_bridge::NotifyGuiDirty();
  CHECK(g_guiDirtyCount == 1);

  bool isMp = true;
  g_mockSingleplayer = 1;
  CHECK(v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp) && !isMp);
  g_mockSingleplayer = 0;
  CHECK(v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp) && isMp);

  // Clear host services when API lacks get_service.
  V3MF_API emptyApi{};
  emptyApi.api_version = 1u;
  emptyApi.struct_size = uint32_t(sizeof(V3MF_API));
  v3::v3mf_bridge::ProbeHostServicesForTest(&emptyApi);
  CHECK(!v3::v3mf_bridge::QueryHostIsMultiplayer(&isMp));
}

void TestShadowValuationFixedSlotPool() {
  using namespace v3::v3mf_bridge;
  V3MF_API api{};
  api.api_version = 1u;
  api.struct_size = uint32_t(sizeof(V3MF_API));
  api.get_service = &MockGetService;
  ProbeHostServicesForTest(&api);
  g_mockSessionGen = 42u;

  const ShadowValServiceV1* svc = GetShadowValServiceV1();
  CHECK(svc && svc->struct_size == sizeof(ShadowValServiceV1) &&
        svc->abi_version == kShadowValAbiVersion &&
        svc->acquire_latest && svc->release);

  ClearShadowValuation();
  CHECK(svc->acquire_latest(42u) == nullptr);

  // Publish unsorted entries; pool sorts them ascending by (state_id, good_id).
  const ShadowValEntryV1 batch1[2] = {
      {5u, 2u, 1u, kShadowValFlagEstimated, 2500000, 2600000, 100000, 1000, 0, 0, 0, 0, 100000, 60000},
      {1u, 3u, 1u, 0u, 2750000, 3014000, 440000, 100000, 50000, 0, 40000, 40000, 100000, 60000},
  };
  PublishShadowValuation(10u, batch1, 2u, kShadowValFlagEstimated);

  // Mismatched session generation returns null.
  CHECK(svc->acquire_latest(99u) == nullptr);

  // Pin 3 distinct published snapshots simultaneously; 4th publish sees all 3 non-latest?
  // Pool size = 4: hold 4 handles across publishes and ensure no crash / pinned readers stay intact.
  const ShadowValSnapshotV1* s1 = svc->acquire_latest(42u);
  CHECK(s1 && s1->week_index == 10u && (s1->global_flags & kShadowValFlagReadOnly));
  ShadowValEntryV1 hit{};
  CHECK(LookupShadowValEntry(s1, 1u, 3u, &hit) && hit.landed_unit_price_fixed == 3014000);
  CHECK(LookupShadowValEntry(s1, 5u, 2u, &hit) && hit.origin_price_fixed == 2500000);
  CHECK(!LookupShadowValEntry(s1, 2u, 1u, &hit));

  PublishShadowValuation(11u, batch1, 1u, 0u);
  const ShadowValSnapshotV1* s2 = svc->acquire_latest(42u);
  CHECK(s2 && s2->week_index == 11u && s2 != s1);

  PublishShadowValuation(12u, batch1, 1u, 0u);
  const ShadowValSnapshotV1* s3 = svc->acquire_latest(42u);
  CHECK(s3 && s3->week_index == 12u);

  PublishShadowValuation(13u, batch1, 1u, 0u);
  const ShadowValSnapshotV1* s4 = svc->acquire_latest(42u);
  CHECK(s4 && s4->week_index == 13u);

  // All 4 slots are now pinned (3 non-latest + 1 latest): publishing week 14 safely skips without overwriting s1..s4!
  PublishShadowValuation(14u, batch1, 1u, 0u);
  const ShadowValSnapshotV1* sStill = svc->acquire_latest(42u);
  CHECK(sStill && sStill->week_index == 13u);
  CHECK(s1->week_index == 10u && s2->week_index == 11u && s3->week_index == 12u);

  svc->release(sStill);
  svc->release(s1);
  // Slot from s1 is now free; week 14 publishes successfully.
  PublishShadowValuation(14u, batch1, 1u, 0u);
  const ShadowValSnapshotV1* s14 = svc->acquire_latest(42u);
  CHECK(s14 && s14->week_index == 14u);

  svc->release(s14);
  svc->release(s4);
  svc->release(s3);
  svc->release(s2);

  // Concurrent reader/writer smoke test.
  std::atomic<bool> started{false};
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> reads{0};
  PublishShadowValuation(19u, batch1, 2u, 0u);
  std::thread reader([&]() {
    started.store(true, std::memory_order_release);
    while (!stop.load(std::memory_order_relaxed)) {
      if (const auto* s = svc->acquire_latest(42u)) {
        ShadowValEntryV1 e{};
        (void)LookupShadowValEntry(s, 1u, 3u, &e);
        reads.fetch_add(1u, std::memory_order_relaxed);
        svc->release(s);
      }
    }
  });
  while (!started.load(std::memory_order_acquire)) {}
  for (uint64_t w = 20u; w < 2000u; ++w) {
    PublishShadowValuation(w, batch1, 2u, 0u);
  }
  while (reads.load(std::memory_order_relaxed) == 0u) {
    std::this_thread::yield();
  }
  stop.store(true, std::memory_order_relaxed);
  reader.join();
  CHECK(reads.load() >= 1u);

  ClearShadowValuation();
  CHECK(svc->acquire_latest(42u) == nullptr);
}

} // namespace

int main() {
  TestManifestLayoutAndRdataContract();
  TestHookBackendDispatch();
  TestDirNormalizationAndHostServices();
  TestShadowValuationFixedSlotPool();
  std::puts("PASS: v3mf plugin manifest, hook_backend dispatch, service probe, fixed-slot shadow pool");
  return 0;
}

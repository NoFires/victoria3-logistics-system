#include "map_overlay_adapter.h"
#include "../third_party/v3mf/v3mf_map_overlay.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace v3;
using namespace v3::map_overlay;

namespace {

void Require(bool condition, const char* message) {
  if (!condition) {
    std::printf("FAIL: %s\n", message);
    std::exit(1);
  }
}

Ribbon MakeTestRibbon(float x, const char* style = "ironroadBuildingOutput") {
  return MakeRibbon(style, {{x, 0.0f, 0.0f}, {x, 0.0f, 0.0f}, {x + 1.0f, 0.0f, 1.0f},
                            {x + 1.0f, 0.0f, 1.0f}});
}

// Simulated engine memory + native CArrow object registry matching arrow_lease.h layout.
struct SimulatedNativeEngine {
  static constexpr uint64_t kBase = 0x10000000ull;
  static constexpr uint64_t kAllocator = kBase + kRvaAllocator;
  static constexpr uint64_t kAssetMap = kBase + kRvaArrowAssetMap;

  std::map<uint64_t, uint8_t> mem;
  uint64_t graphicsId = 0x70000ull;
  double nowSeconds = 0.0;
  double stepCostSeconds = 0.0;

  struct FakeArrow {
    uint64_t vtable = kBase + kRvaSupplyArrowVtable;
    uint64_t typeAddr = 0;
    uint64_t pathAddr = 0;
    uint64_t vertex = 0;
    uint64_t constant = 0;
    bool visible = false;
    std::string style;
  };

  struct StyleInfo {
    uint64_t typeAddr = 0;
    uint64_t regEntriesAddr = 0;
    std::vector<uint64_t> arrows;
  };

  std::unordered_map<std::string, StyleInfo> styles;
  std::vector<std::unique_ptr<FakeArrow>> ownedArrows;
  std::vector<std::unique_ptr<Vec3[]>> ownedPointBuffers;
  std::unordered_map<uint64_t, FakeArrow*> arrowByAddr;

  uint64_t nextTypeAddr = 0x20000000ull;
  uint64_t nextRegAddr = 0x30000000ull;
  uint64_t nextVbAddr = 0x40000000ull;
  uint64_t nextCbAddr = 0x50000000ull;
  uint64_t nextStringAddr = 0x60000000ull;

  uint64_t createCalls = 0;
  uint64_t setPathCalls = 0;
  uint64_t submitCalls = 0;
  uint64_t forgetTypeCalls = 0;

  template <class T>
  void Put(uint64_t addr, T value) {
    const auto* p = reinterpret_cast<const uint8_t*>(&value);
    for (size_t i = 0; i < sizeof(T); ++i) mem[addr + i] = p[i];
  }

  void Zero(uint64_t addr, size_t size) {
    for (size_t i = 0; i < size; ++i) mem[addr + i] = 0;
  }

  bool ReadMem(uint64_t addr, void* out, size_t size) const {
    // Support live host reads of ArrowPath structs stored in MapOverlayNativeSlot (&slot.path).
    auto itFirst = mem.find(addr);
    if (itFirst == mem.end()) {
      for (const auto& [arrowAddr, fa] : arrowByAddr) {
        (void)arrowAddr;
        if (fa->pathAddr && addr >= fa->pathAddr &&
            addr + size <= fa->pathAddr + sizeof(ArrowPath)) {
          std::memcpy(out, reinterpret_cast<const uint8_t*>(fa->pathAddr) + (addr - fa->pathAddr),
                      size);
          return true;
        }
      }
      return false;
    }
    auto* dst = static_cast<uint8_t*>(out);
    for (size_t i = 0; i < size; ++i) {
      auto it = mem.find(addr + i);
      if (it == mem.end()) return false;
      dst[i] = it->second;
    }
    return true;
  }

  void SyncAssetMap() {
    Put<uint64_t>(kBase + kRvaArrowGraphics, graphicsId);
    Put<uint8_t>(kAssetMap + 0x50, 1);
    const uint64_t tableAddr = 0x18000000ull;
    const uint32_t mask = 15u;  // 16 slots, power-of-two - 1
    Put<uint64_t>(kAssetMap + 0x30, tableAddr);
    Put<uint32_t>(kAssetMap + 0x3c, mask);
    Put<uint8_t>(kAssetMap + 0x40, 0);
    Zero(tableAddr, size_t(mask + 2) * 0x30);

    uint32_t idx = 0;
    for (const auto& [name, info] : styles) {
      const uint64_t entry = tableAddr + uint64_t(idx++) * 0x30;
      Put<uint8_t>(entry + 0x04, 1);
      Put<uint64_t>(entry + 0x18, name.size());
      if (name.size() < 16) {
        Put<uint64_t>(entry + 0x20, 15);
        for (size_t i = 0; i <= name.size(); ++i) {
          Put<uint8_t>(entry + 0x08 + i, i == name.size() ? 0 : static_cast<uint8_t>(name[i]));
        }
      } else {
        const uint64_t sAddr = nextStringAddr;
        nextStringAddr += 256;
        Put<uint64_t>(entry + 0x08, sAddr);
        Put<uint64_t>(entry + 0x20, name.size() + 8);
        for (size_t i = 0; i <= name.size(); ++i) {
          Put<uint8_t>(sAddr + i, i == name.size() ? 0 : static_cast<uint8_t>(name[i]));
        }
      }
      Put<uint64_t>(entry + 0x28, info.typeAddr);
    }
  }

  void SyncStyleRegistry(StyleInfo& info, size_t startIndex = 0) {
    Put<uint64_t>(info.typeAddr + 0x00, kBase + kRvaArrowTypeVtable);
    Put<uint64_t>(info.typeAddr + 0x38, info.regEntriesAddr);
    Put<uint32_t>(info.typeAddr + 0x40, 8192u);
    Put<uint32_t>(info.typeAddr + 0x44, static_cast<uint32_t>(info.arrows.size()));
    Put<uint64_t>(info.typeAddr + 0x48, kAllocator);
    for (size_t i = startIndex; i < info.arrows.size(); ++i) {
      Zero(info.regEntriesAddr + i * 0x48, 0x48);
      Put<uint64_t>(info.regEntriesAddr + i * 0x48, info.arrows[i]);
    }
  }

  void SyncArrowMem(const FakeArrow& fa, uint64_t arrowAddr) {
    Put<uint64_t>(arrowAddr + 0x00, fa.vtable);
    Put<uint64_t>(arrowAddr + 0x50, fa.typeAddr);
    Put<uint64_t>(arrowAddr + 0x60, fa.constant);
    Put<uint64_t>(arrowAddr + 0x68, fa.vertex);
    Put<uint64_t>(arrowAddr + 0x70, fa.pathAddr);
  }

  void Init() {
    Put<uint64_t>(kBase + kRvaArrowGraphics, graphicsId);
    SyncAssetMap();
  }

  LocalMapOverlayBackendOps MakeOps() {
    LocalMapOverlayBackendOps ops;
    ops.moduleBase = kBase;
    ops.gameAllocator = reinterpret_cast<void*>(kAllocator);
    ops.memoryReader = [this](uint64_t addr, void* out, size_t size) {
      return ReadMem(addr, out, size);
    };
    ops.clockSeconds = [this]() { return nowSeconds; };
    ops.resolveArrowType = [this](const char* style, std::string*) -> void* {
      std::string key(style ? style : "");
      auto it = styles.find(key);
      if (it == styles.end()) {
        StyleInfo info;
        info.typeAddr = nextTypeAddr;
        nextTypeAddr += 0x100;
        info.regEntriesAddr = nextRegAddr;
        nextRegAddr += 8192ull * 0x48;
        auto [ins, _] = styles.emplace(key, std::move(info));
        it = ins;
        SyncStyleRegistry(it->second);
        SyncAssetMap();
      }
      return reinterpret_cast<void*>(it->second.typeAddr);
    };
    ops.forgetArrowTypes = [this]() { ++forgetTypeCalls; };
    ops.createSupplyArrow = [this](void* arrowType) -> void* {
      ++createCalls;
      const uint64_t typeAddr = reinterpret_cast<uint64_t>(arrowType);
      StyleInfo* ownerStyle = nullptr;
      std::string styleName;
      for (auto& [k, v] : styles) {
        if (v.typeAddr == typeAddr) {
          ownerStyle = &v;
          styleName = k;
          break;
        }
      }
      if (!ownerStyle) return nullptr;
      auto fa = std::make_unique<FakeArrow>();
      fa->typeAddr = typeAddr;
      fa->style = styleName;
      fa->vertex = nextVbAddr;
      nextVbAddr += 0x10;
      fa->constant = nextCbAddr;
      nextCbAddr += 0x10;
      const uint64_t addr = 0x70000000ull + ownedArrows.size() * 0x100ull;
      FakeArrow* raw = fa.get();
      ownedArrows.push_back(std::move(fa));
      arrowByAddr[addr] = raw;
      ownerStyle->arrows.push_back(addr);
      SyncStyleRegistry(*ownerStyle, ownerStyle->arrows.size() - 1);
      SyncArrowMem(*raw, addr);
      return reinterpret_cast<void*>(addr);
    };
    ops.allocateGameMemory = [this](size_t bytes, size_t) -> void* {
      const size_t count = (bytes + sizeof(Vec3) - 1) / sizeof(Vec3);
      auto buf = std::make_unique<Vec3[]>(count);
      void* ptr = buf.get();
      ownedPointBuffers.push_back(std::move(buf));
      return ptr;
    };
    ops.setPath = [this](void* arrow, ArrowPath* path) -> bool {
      ++setPathCalls;
      nowSeconds += stepCostSeconds;
      const uint64_t addr = reinterpret_cast<uint64_t>(arrow);
      auto it = arrowByAddr.find(addr);
      if (it == arrowByAddr.end() || !path) return false;
      it->second->pathAddr = reinterpret_cast<uint64_t>(path);
      SyncArrowMem(*it->second, addr);
      return true;
    };
    ops.ensureConstants = [](void*) {};
    ops.readArrowBuffers = [this](void* arrow, void** outVb, void** outCb) {
      const uint64_t addr = reinterpret_cast<uint64_t>(arrow);
      auto it = arrowByAddr.find(addr);
      if (it != arrowByAddr.end()) {
        *outVb = reinterpret_cast<void*>(it->second->vertex);
        *outCb = reinterpret_cast<void*>(it->second->constant);
      }
    };
    ops.setArrowVisibleFlag = [this](void* arrow, bool active) {
      const uint64_t addr = reinterpret_cast<uint64_t>(arrow);
      auto it = arrowByAddr.find(addr);
      if (it != arrowByAddr.end()) it->second->visible = active;
    };
    ops.submitArrow = [this](void*, void*) { ++submitCalls; };
    return ops;
  }
};

class MockSharedMapOverlayBackend final : public IMapOverlayAdapter {
 public:
  MapOverlayBackendKind BackendKind() const noexcept override {
    return MapOverlayBackendKind::V3mfSharedOverlay;
  }
  const char* BackendName() const noexcept override { return "v3mf.map_overlay.v1"; }
  bool IsActive() const noexcept override { return m_active.load(std::memory_order_acquire); }
  bool Activate(std::string*) override {
    m_active.store(true, std::memory_order_release);
    return true;
  }
  void Deactivate() noexcept override { m_active.store(false, std::memory_order_release); }
  bool SubmitViewBatch(const MapOverlayViewSubmission& s) noexcept override {
    m_world.store(s.worldEpoch, std::memory_order_release);
    m_session.store(s.sessionGen, std::memory_order_release);
    m_batches.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  void ClearView() noexcept override { m_clears.fetch_add(1, std::memory_order_relaxed); }
  size_t OnRenderPass(const MapOverlayRenderPassInput&) noexcept override {
    return m_active.load(std::memory_order_acquire) ? 1u : 0u;
  }
  void OnDeviceLost() noexcept override {}
  void OnDestroyNativeWorld(uint64_t, uint64_t nextWorldEpoch) noexcept override {
    m_world.store(nextWorldEpoch, std::memory_order_release);
  }
  void OnSessionReset(uint64_t nextSessionGen, uint64_t nextWorldEpoch) noexcept override {
    m_session.store(nextSessionGen, std::memory_order_release);
    m_world.store(nextWorldEpoch, std::memory_order_release);
  }
  bool IsWorldRetired() const noexcept override { return false; }
  uint64_t ActiveWorldEpoch() const noexcept override {
    return m_world.load(std::memory_order_acquire);
  }
  uint64_t ActiveSessionGen() const noexcept override {
    return m_session.load(std::memory_order_acquire);
  }
  size_t RemainingQuota() const noexcept override { return kMaxArrowPoolSlots; }
  size_t RetiredSlotCount() const noexcept override { return 0; }
  void OnServiceRemoved(const char*) noexcept override {
    m_revoked.fetch_add(1, std::memory_order_relaxed);
  }
  MapOverlayStats Stats() const noexcept override {
    MapOverlayStats s{};
    s.serviceRevokedCount = m_revoked.load(std::memory_order_relaxed);
    return s;
  }

 private:
  std::atomic<bool> m_active{false};
  std::atomic<uint64_t> m_world{1};
  std::atomic<uint64_t> m_session{0};
  std::atomic<uint64_t> m_batches{0};
  std::atomic<uint64_t> m_clears{0};
  std::atomic<uint64_t> m_revoked{0};
};

void TestHotPathHooksAndOnDemandDiagnostics() {
  Require(!ShouldInstallDiagnosticArrowHooks(false, false),
          "SetPath and BucketAppend stay disabled by default");
  Require(ShouldInstallDiagnosticArrowHooks(true, false),
          "piggyback enables diagnostic arrow hooks on demand");
  Require(ShouldInstallDiagnosticArrowHooks(false, true),
          "IRONROAD_CAPTURE_ARROWS enables diagnostic arrow hooks on demand");

  std::vector<std::string> installed;
  std::vector<void*> unhooked;
  std::string failOnName;

  RawHookInstallerOps ops;
  ops.installRaw = [&](const char* name, void* target, void*, void** outSlot,
                       std::string* error) -> bool {
    if (failOnName == name) {
      if (error) *error = "injected hook failure";
      return false;
    }
    installed.push_back(name);
    if (outSlot) *outSlot = target;
    return true;
  };
  ops.unhook = [&](void* target, std::string*) -> bool {
    unhooked.push_back(target);
    return true;
  };

  ArrowHotPathHookTargets targets{};
  targets.renderPassTarget = reinterpret_cast<void*>(0x101);
  targets.renderPassDetour = reinterpret_cast<void*>(0x102);
  targets.setPathTarget = reinterpret_cast<void*>(0x201);
  targets.setPathDetour = reinterpret_cast<void*>(0x202);
  targets.bucketAppendTarget = reinterpret_cast<void*>(0x301);
  targets.bucketAppendDetour = reinterpret_cast<void*>(0x302);

  // Default gameplay: only RenderPass installs into persistent static hook_raw slot.
  ArrowHotPathHookSet hookSet;
  std::string err;
  Require(hookSet.Install(ops, targets, {false, false}, &err),
          "default hot-path install succeeds with RenderPass only");
  Require(hookSet.IsRenderPassInstalled() && !hookSet.AreDiagnosticHooksInstalled(),
          "diagnostic hooks are not installed by default");
  Require(installed.size() == 1 && installed[0] == "arrow_render_pass",
          "only arrow_render_pass installed in default mode");
  Require(RenderPassHookSlot().LoadAcquire() == targets.renderPassTarget,
          "RenderPass persistent hook_raw slot populated");
  hookSet.Uninstall(ops);

  // Diagnostic mode: all 3 install into persistent static slots.
  installed.clear();
  unhooked.clear();
  Require(hookSet.Install(ops, targets, {true, false}, &err),
          "diagnostic hot-path install succeeds");
  Require(hookSet.IsRenderPassInstalled() && hookSet.AreDiagnosticHooksInstalled(),
          "all 3 hot-path hooks installed when piggyback=true");
  Require(SetPathHookSlot().LoadAcquire() == targets.setPathTarget &&
              BucketAppendHookSlot().LoadAcquire() == targets.bucketAppendTarget,
          "SetPath and BucketAppend persistent slots populated");

  // Failure rollback: if arrow_bucket_append fails, SetPath and RenderPass roll back in reverse.
  installed.clear();
  unhooked.clear();
  failOnName = "arrow_bucket_append";
  Require(!hookSet.Install(ops, targets, {false, true}, &err),
          "partial hook install failure reports error");
  Require(!hookSet.IsRenderPassInstalled() && !hookSet.AreDiagnosticHooksInstalled(),
          "failed install leaves no dangling hooks");
  Require(unhooked.size() >= 2 && unhooked[unhooked.size() - 2] == targets.setPathTarget &&
              unhooked[unhooked.size() - 1] == targets.renderPassTarget,
          "rollback unhooks in reverse order");

  // Hot-path try/catch(...) + re-entrancy guard.
  bool inPass = false;
  uint64_t caught = 0;
  int origCalls = 0;
  const bool ok = InvokeRenderPassHotPath(
      inPass, [&]() { throw std::runtime_error("boom"); }, [&]() { ++origCalls; }, &caught);
  Require(!ok && caught == 1 && origCalls == 1 && !inPass,
          "hot-path try/catch swallows exception, still calls original, and clears re-entrancy");

  // Re-entrant call bypasses body and still calls original.
  inPass = true;
  int bodyCalls = 0;
  const bool reentrant = InvokeRenderPassHotPath(
      inPass, [&]() { ++bodyCalls; }, [&]() { ++origCalls; }, &caught);
  Require(!reentrant && bodyCalls == 0 && origCalls == 2 && inPass,
          "re-entrant render pass skips body and forwards to original");
  inPass = false;
}

void TestFrameBudgetAndPassDeduplication() {
  SimulatedNativeEngine engine;
  engine.Init();

  LocalMapOverlayConfig cfg;
  cfg.ops = engine.MakeOps();
  LocalMapOverlayAdapter adapter(cfg);
  Require(adapter.Activate(), "local map overlay adapter activates");

  RibbonBatch batch;
  for (int i = 0; i < 40; ++i) batch.push_back(MakeTestRibbon(float(i)));
  batch.push_back(MakeTestRibbon(0.0f));  // duplicate
  batch.push_back({});                    // null ribbon

  MapOverlayViewSubmission sub{};
  sub.ribbons = batch;
  sub.viewKey = 1;
  sub.worldEpoch = 1;
  sub.sessionGen = 0;
  Require(adapter.SubmitViewBatch(sub), "view batch accepted");

  void* dev1 = reinterpret_cast<void*>(0xD001);
  MapOverlayRenderPassInput pass{};
  pass.frame = 10;
  pass.expectedDomain = 0;
  pass.expectedStage = 1;
  pass.passContext = {{0, 1}, {1, 1}, {0, 1}};
  pass.currentWorldEpoch = 1;
  pass.currentSessionGen = 0;
  pass.deviceReady = true;
  pass.activeDevice = dev1;

  // Wrong stage is ignored before touching budget or dedup.
  MapOverlayRenderPassInput wrongStage = pass;
  wrongStage.passContext.stage.index = 3;
  Require(adapter.OnRenderPass(wrongStage) == 0 && adapter.Stats().skippedInvalidScope == 1,
          "non-arrow stage skipped cleanly");

  // Frame 10, view 0: cold build capped at 16.
  const size_t sub1 = adapter.OnRenderPass(pass);
  Require(sub1 == 16 && adapter.Stats().pendingUploads == 24 && engine.createCalls == 16,
          "frame 10 cold builds capped at 16");

  // Frame 10, duplicate view 0: skipped by (frame, view_index) guard, budget NOT reset.
  Require(adapter.OnRenderPass(pass) == 0 && adapter.Stats().skippedDuplicatePasses == 1 &&
              engine.createCalls == 16,
          "duplicate (frame, view_index) pass skipped and cannot reset budget");

  // Frame 10, wrapped-map view 1: submits existing 16 without exceeding 16/frame budget.
  MapOverlayRenderPassInput wrappedView = pass;
  wrappedView.passContext.view.index = 1;
  Require(adapter.OnRenderPass(wrappedView) == 16 && engine.createCalls == 16,
          "wrapped-map view submits once while keeping same-frame cold budget");

  // Frames 11 and 12 complete the remaining 24 cold builds progressively.
  pass.frame = 11;
  Require(adapter.OnRenderPass(pass) == 32 && adapter.Stats().pendingUploads == 8,
          "frame 11 advances progressive budget by 16");
  pass.frame = 12;
  Require(adapter.OnRenderPass(pass) == 40 && adapter.Stats().pendingUploads == 0 &&
              engine.createCalls == 40,
          "frame 12 finishes all 40 unique ribbons");

  // Time budget (<= 2.0 ms) test.
  engine.stepCostSeconds = 0.0012;  // 1.2ms per step -> 2 steps hit 2.4ms >= 2.0ms
  RibbonBatch slowBatch;
  for (int i = 100; i < 110; ++i) slowBatch.push_back(MakeTestRibbon(float(i)));
  sub.ribbons = slowBatch;
  sub.viewKey = 2;
  Require(adapter.SubmitViewBatch(sub), "slow batch accepted");
  pass.frame = 13;
  const size_t slowSub = adapter.OnRenderPass(pass);
  Require(slowSub == 2 && adapter.Stats().pendingUploads == 8,
          "2.0 ms soft frame budget halts cold builds once exceeded");
}

void TestCrossSaveLeaseValidationAndZeroRebuildReuse() {
  SimulatedNativeEngine engine;
  engine.Init();

  LocalMapOverlayConfig cfg;
  cfg.ops = engine.MakeOps();
  LocalMapOverlayAdapter adapter(cfg);
  Require(adapter.Activate(), "adapter activates for cross-save test");

  RibbonBatch batch = {
      MakeTestRibbon(1.0f, "ironroadBuildingOutput"),
      MakeTestRibbon(2.0f, "ironroadBuildingInput"),
      MakeTestRibbon(3.0f, "ironroadGreen"),
      MakeTestRibbon(4.0f, "ironroadRed"),
  };

  void* dev1 = reinterpret_cast<void*>(0xE001);
  MapOverlayViewSubmission sub{batch, 1, 1, 0, true, true, false, false};
  Require(adapter.SubmitViewBatch(sub), "world 1 batch accepted");

  MapOverlayRenderPassInput pass{};
  pass.frame = 1;
  pass.expectedDomain = 0;
  pass.expectedStage = 1;
  pass.passContext = {{0, 1}, {1, 1}, {0, 1}};
  pass.currentWorldEpoch = 1;
  pass.currentSessionGen = 0;
  pass.deviceReady = true;
  pass.activeDevice = dev1;

  Require(adapter.OnRenderPass(pass) == 4 && engine.createCalls == 4 && engine.setPathCalls == 4,
          "world 1 uploads 4 arrows across 4 styles");

  // Save reload: DestroyNativeWorld + V3MF_EVENT_SESSION_RESET retire world 1 -> world 2 / session 1.
  adapter.OnDestroyNativeWorld(0xCAFE0001ull, 2);
  adapter.OnSessionReset(1, 2);
  Require(adapter.IsWorldRetired(), "world retired after cross-save reset");

  // Stale world 1 submission is rejected.
  Require(!adapter.SubmitViewBatch(sub), "stale world 1 submission rejected");

  // World 2 submits the same 4 ribbons on unchanged graphics/device.
  MapOverlayViewSubmission sub2{batch, 2, 2, 1, true, true, false, false};
  Require(adapter.SubmitViewBatch(sub2), "world 2 batch accepted");

  pass.frame = 2;
  pass.currentWorldEpoch = 2;
  pass.currentSessionGen = 1;
  const size_t reused = adapter.OnRenderPass(pass);
  Require(reused == 4 && !adapter.IsWorldRetired(), "world 2 recovers and renders all 4 ribbons");
  Require(engine.createCalls == 4 && engine.setPathCalls == 4,
          "validated cross-save pool reuses all 4 arrows with ZERO rebuilds");
  Require(adapter.Stats().worldRecoveries == 1 && adapter.Stats().hits >= 4,
          "world recovery and cache hit counters incremented");

  // Now simulate tampered arrow registration in asset registry -> ValidateNativeArrowLeases MUST refuse.
  adapter.OnDestroyNativeWorld(0xCAFE0002ull, 3);
  adapter.OnSessionReset(2, 3);
  auto& redStyle = engine.styles.at("ironroadRed");
  const uint64_t savedArrow = redStyle.arrows[0];
  redStyle.arrows[0] = savedArrow + 8u;
  engine.SyncStyleRegistry(redStyle);

  MapOverlayViewSubmission sub3{batch, 3, 3, 2, true, true, false, false};
  Require(adapter.SubmitViewBatch(sub3), "world 3 batch accepted");
  pass.frame = 3;
  pass.currentWorldEpoch = 3;
  pass.currentSessionGen = 2;
  Require(adapter.OnRenderPass(pass) == 0 && adapter.IsWorldRetired() &&
              adapter.Stats().worldRecoveryFailures == 1 && !adapter.LastRecoveryError().empty(),
          "unregistered arrow mutation blocks unsafe cross-save pool reuse");

  // Restore registration and simulate graphics identity change -> MUST also block reuse.
  redStyle.arrows[0] = savedArrow;
  engine.SyncStyleRegistry(redStyle);
  engine.graphicsId = 0x99999ull;
  engine.Put<uint64_t>(SimulatedNativeEngine::kBase + kRvaArrowGraphics, engine.graphicsId);
  pass.frame = 4;
  Require(adapter.OnRenderPass(pass) == 0 && adapter.IsWorldRetired() &&
              adapter.Stats().worldRecoveryFailures == 2,
          "graphics identity mismatch blocks unsafe cross-save pool reuse");
}

void TestDeviceLossPermanentRetirementAndQuotaExhaustion() {
  SimulatedNativeEngine engine;
  engine.Init();

  LocalMapOverlayConfig cfg;
  cfg.ops = engine.MakeOps();
  LocalMapOverlayAdapter adapter(cfg);
  Require(adapter.Activate(), "adapter activates for quota exhaustion test");

  void* dev1 = reinterpret_cast<void*>(0xF001);
  void* dev2 = reinterpret_cast<void*>(0xF002);

  RibbonBatch batch4;
  for (int i = 0; i < 4; ++i) batch4.push_back(MakeTestRibbon(float(i)));
  Require(adapter.SubmitViewBatch({batch4, 1, 1, 0, true, true, false, false}),
          "initial batch submitted");

  MapOverlayRenderPassInput pass{};
  pass.frame = 1;
  pass.expectedDomain = 0;
  pass.expectedStage = 1;
  pass.passContext = {{0, 1}, {1, 1}, {0, 1}};
  pass.currentWorldEpoch = 1;
  pass.currentSessionGen = 0;
  pass.deviceReady = true;
  pass.activeDevice = dev1;

  Require(adapter.OnRenderPass(pass) == 4, "4 slots created on dev1");
  std::unordered_set<const ArrowPath*> retiredPathAddresses;
  for (size_t i = 0; i < 4; ++i) {
    const auto* slot = adapter.InspectActiveSlot(i);
    Require(slot != nullptr && slot->arrow != nullptr, "active slot populated");
    retiredPathAddresses.insert(&slot->path);
  }

  // Trigger device loss.
  adapter.OnDeviceLost();
  pass.frame = 2;
  pass.deviceReady = false;
  pass.activeDevice = nullptr;
  Require(adapter.OnRenderPass(pass) == 0, "no submission while device is lost");

  // New healthy device dev2 arrives with new graphics identity.
  engine.graphicsId = 0x70001ull;
  engine.Put<uint64_t>(SimulatedNativeEngine::kBase + kRvaArrowGraphics, engine.graphicsId);
  bool consumedReset = false;
  pass.frame = 3;
  pass.deviceReady = true;
  pass.activeDevice = dev2;
  pass.outConsumedPoolReset = &consumedReset;
  Require(adapter.OnRenderPass(pass) == 4 && consumedReset,
          "dev2 retires old pool, consumes reset flag, and rebuilds 4 new ribbons");
  Require(adapter.RetiredSlotCount() == 4 && adapter.RemainingQuota() == kMaxArrowPoolSlots - 4,
          "4 retired slots permanently deduct from 8192 lifetime cap");

  // Verify new slots never overwrite retired &slot.path addresses and retired memory stays valid.
  for (size_t i = 0; i < 4; ++i) {
    const auto* slot = adapter.InspectActiveSlot(i);
    Require(slot != nullptr && retiredPathAddresses.count(&slot->path) == 0,
            "new slots allocate fresh addresses and never overwrite retired &slot.path");
  }
  for (const ArrowPath* oldPath : retiredPathAddresses) {
    Require(oldPath->points.capacity == 4096u && oldPath->points.count == 4u &&
                oldPath->points.data != nullptr,
            "retired &slot.path storage remains permanently alive and intact");
  }

  // Exhaust the entire 8,192 lifetime cap across a fresh adapter and verify graceful degradation.
  SimulatedNativeEngine exhaustEngine;
  exhaustEngine.Init();
  LocalMapOverlayConfig exCfg;
  exCfg.ops = exhaustEngine.MakeOps();
  LocalMapOverlayAdapter exhaustAdapter(exCfg);
  Require(exhaustAdapter.Activate(), "exhaust adapter activates");

  RibbonBatch fullBatch;
  fullBatch.reserve(kMaxArrowPoolSlots);
  for (size_t i = 0; i < kMaxArrowPoolSlots; ++i) {
    fullBatch.push_back(MakeTestRibbon(float(i)));
  }
  Require(exhaustAdapter.SubmitViewBatch({fullBatch, 1, 1, 0, true, true, false, false}),
          "8192-ribbon batch submitted");

  MapOverlayRenderPassInput exPass{};
  exPass.expectedDomain = 0;
  exPass.expectedStage = 1;
  exPass.passContext = {{0, 1}, {1, 1}, {0, 1}};
  exPass.currentWorldEpoch = 1;
  exPass.currentSessionGen = 0;
  exPass.deviceReady = true;
  exPass.activeDevice = dev1;

  uint64_t frameNo = 1;
  while (exhaustAdapter.Stats().pendingUploads > 0 || exhaustAdapter.Stats().activeSlotCount == 0) {
    exPass.frame = frameNo++;
    (void)exhaustAdapter.OnRenderPass(exPass);
  }
  Require(exhaustAdapter.Stats().activeSlotCount == kMaxArrowPoolSlots &&
              exhaustEngine.createCalls == kMaxArrowPoolSlots,
          "filled all 8192 slots");

  // Device loss retires all 8,192 slots -> remaining quota becomes 0.
  exhaustAdapter.OnDeviceLost();
  exhaustEngine.graphicsId = 0x70002ull;
  exhaustEngine.Put<uint64_t>(SimulatedNativeEngine::kBase + kRvaArrowGraphics,
                              exhaustEngine.graphicsId);
  exPass.activeDevice = dev2;
  exPass.frame = frameNo++;
  const size_t afterExhaust = exhaustAdapter.OnRenderPass(exPass);
  Require(afterExhaust == 0 && exhaustAdapter.RetiredSlotCount() == kMaxArrowPoolSlots &&
              exhaustAdapter.RemainingQuota() == 0,
          "retiring 8192 slots reduces remaining lifetime quota to 0");
  Require(exhaustAdapter.Stats().dropped == 16 &&
              exhaustEngine.createCalls == kMaxArrowPoolSlots,
          "quota exhaustion degrades gracefully with 16/frame drops and zero new allocations");
}

void TestDualTrackResetIdempotency() {
  SimulatedNativeEngine engine;
  engine.Init();

  LocalMapOverlayConfig cfg;
  cfg.ops = engine.MakeOps();
  LocalMapOverlayAdapter adapter(cfg);
  Require(adapter.Activate(), "adapter activates for dual-track idempotency test");

  // Order A: DestroyNativeWorld arrives first, then SessionReset for same world, then duplicates.
  adapter.OnDestroyNativeWorld(0x1111ull, 2);
  Require(adapter.IsWorldRetired() && adapter.ActiveWorldEpoch() == 2,
          "DestroyNativeWorld immediately retires world to epoch 2");
  adapter.OnDestroyNativeWorld(0x1111ull, 2);  // duplicate same ptr + epoch
  Require(adapter.ActiveWorldEpoch() == 2 && adapter.Stats().duplicateResetIgnored == 1,
          "duplicate DestroyNativeWorld is strictly idempotent");

  adapter.OnSessionReset(1, 2);
  Require(adapter.ActiveWorldEpoch() == 2 && adapter.ActiveSessionGen() == 1,
          "paired SessionReset aligns session_gen without double-bumping worldEpoch");
  adapter.OnSessionReset(1, 2);  // duplicate session reset
  Require(adapter.ActiveWorldEpoch() == 2 && adapter.ActiveSessionGen() == 1 &&
              adapter.Stats().duplicateResetIgnored == 2,
          "duplicate SessionReset is strictly idempotent");

  // Recover into world 2 / session 1, then send late duplicate notifications -> must NOT re-retire!
  MapOverlayRenderPassInput pass{};
  pass.frame = 1;
  pass.expectedDomain = 0;
  pass.expectedStage = 1;
  pass.passContext = {{0, 1}, {1, 1}, {0, 1}};
  pass.currentWorldEpoch = 2;
  pass.currentSessionGen = 1;
  pass.deviceReady = true;
  pass.activeDevice = reinterpret_cast<void*>(0xAA01);
  (void)adapter.OnRenderPass(pass);
  Require(!adapter.IsWorldRetired(), "world 2 / session 1 recovered");

  adapter.OnDestroyNativeWorld(0x1111ull, 2);
  adapter.OnSessionReset(1, 2);
  Require(!adapter.IsWorldRetired() && adapter.ActiveWorldEpoch() == 2 &&
              adapter.ActiveSessionGen() == 1 && adapter.Stats().duplicateResetIgnored == 4,
          "late duplicate resets never regress or re-retire an already recovered world");

  // Order B: SessionReset arrives BEFORE DestroyNativeWorld for epoch 3 / session 2.
  adapter.OnSessionReset(2, 3);
  Require(adapter.IsWorldRetired() && adapter.ActiveWorldEpoch() == 3 &&
              adapter.ActiveSessionGen() == 2,
          "SessionReset first retires world to epoch 3 / session 2");
  adapter.OnDestroyNativeWorld(0x2222ull, 3);
  Require(adapter.IsWorldRetired() && adapter.ActiveWorldEpoch() == 3 &&
              adapter.ActiveSessionGen() == 2 && adapter.Stats().duplicateResetIgnored == 5,
          "subsequent DestroyNativeWorld for same epoch is idempotent without epoch drift");
}

void TestServiceAbsenceAndRevocationFallback() {
  SimulatedNativeEngine engine;
  engine.Init();

  // Case 1: Invalid V3MF_MapOverlay table (bad struct_size / abi_version / null callback)
  // returns nullptr from CreateV3mfMapOverlayAdapter and CreateMapOverlayAdapter falls back locally.
  {
    V3MF_MapOverlay invalidSvc{};
    invalidSvc.struct_size = sizeof(V3MF_MapOverlay) - 8u;
    invalidSvc.abi_version = V3MF_MAP_OVERLAY_VERSION;

    MapOverlayFactoryOptions opt;
    opt.preferV3mfMapOverlayService = true;
    opt.hasGfxCapability = true;
    opt.v3mfMapOverlayService = &invalidSvc;
    opt.localConfig.ops = engine.MakeOps();
    Require(CreateV3mfMapOverlayAdapter(opt) == nullptr,
            "invalid V3MF_MapOverlay table returns nullptr from CreateV3mfMapOverlayAdapter");
    auto adapter = CreateMapOverlayAdapter(opt);
    Require(adapter->Activate(), "CreateMapOverlayAdapter activates via local fallback");
    Require(adapter->BackendKind() == MapOverlayBackendKind::LocalRibbonPool,
            "invalid V3MF_MapOverlay falls back to LocalMapOverlayAdapter");
  }

  // Case 2: Shared overlay active -> runtime V3MF_EVENT_SERVICE_REMOVED("v3mf.map_overlay.v1") ->
  // clears borrowed pointer, switches cleanly to LocalMapOverlayAdapter and preserves active view.
  {
    std::string fallbackReason;
    MapOverlayFactoryOptions opt;
    opt.preferV3mfMapOverlayService = true;
    opt.hasGfxCapability = true;
    opt.v3mfMapOverlayService = reinterpret_cast<const void*>(0x5678);
    opt.localConfig.ops = engine.MakeOps();
    opt.localConfig.ops.onBackendFallback = [&](const char* reason) {
      fallbackReason = reason ? reason : "";
    };
    opt.customSharedBackendFactory = [](const MapOverlayFactoryOptions&) {
      return std::make_unique<MockSharedMapOverlayBackend>();
    };

    ResilientMapOverlayAdapter facade(opt);
    Require(facade.Activate(), "facade activates shared map overlay backend");
    Require(facade.BackendKind() == MapOverlayBackendKind::V3mfSharedOverlay &&
                !facade.IsUsingFallback(),
            "shared overlay active initially");

    RibbonBatch batch = {MakeTestRibbon(10.0f), MakeTestRibbon(20.0f)};
    Require(facade.SubmitViewBatch({batch, 1, 1, 0, true, true, false, false}),
            "view submitted to shared overlay");

    // Unrelated service removal ignored.
    facade.OnServiceRemoved("v3mf.config.v1");
    Require(facade.BackendKind() == MapOverlayBackendKind::V3mfSharedOverlay &&
                facade.BorrowedV3mfService() == opt.v3mfMapOverlayService,
            "unrelated service removal does not disrupt shared map overlay");

    // Revoke v3mf.map_overlay.v1 with mixed case -> atomic clear + fallback preserving view batch.
    facade.OnServiceRemoved("V3MF.Map_Overlay.V1");
    Require(facade.BorrowedV3mfService() == nullptr,
            "revocation atomically clears borrowed v3mf.map_overlay.v1 pointer");
    Require(facade.BackendKind() == MapOverlayBackendKind::LocalRibbonPool &&
                facade.IsUsingFallback() && !fallbackReason.empty(),
            "revocation switches to LocalMapOverlayAdapter");

    MapOverlayRenderPassInput pass{};
    pass.frame = 1;
    pass.expectedDomain = 0;
    pass.expectedStage = 1;
    pass.passContext = {{0, 1}, {1, 1}, {0, 1}};
    pass.currentWorldEpoch = 1;
    pass.currentSessionGen = 0;
    pass.deviceReady = true;
    pass.activeDevice = reinterpret_cast<void*>(0xBB01);
    Require(facade.OnRenderPass(pass) == 2 && facade.Stats().serviceRevokedCount >= 1 &&
                facade.Stats().fallbackCount == 1,
            "local fallback immediately renders preserved view batch after service revocation");
  }
}

void TestNonRenderThreadIsolationAndConcurrentStress() {
  // Part A: Strict render-thread ownership proof -- ClearView / OnDestroyNativeWorld /
  // OnSessionReset / OnDeviceLost / SubmitViewBatch / Deactivate invoked from non-render
  // threads must perform ZERO engine CArrow callbacks (setArrowVisibleFlag / submitArrow / etc.).
  {
    SimulatedNativeEngine engine;
    engine.Init();
    std::atomic<uint64_t> nonRenderEngineCalls{0};
    std::thread::id renderThreadId = std::this_thread::get_id();

    LocalMapOverlayConfig cfg;
    cfg.ops = engine.MakeOps();
    auto origSetVisible = cfg.ops.setArrowVisibleFlag;
    auto origSubmit = cfg.ops.submitArrow;
    auto origCreate = cfg.ops.createSupplyArrow;
    cfg.ops.setArrowVisibleFlag = [&, origSetVisible](void* arrow, bool active) {
      if (std::this_thread::get_id() != renderThreadId) {
        nonRenderEngineCalls.fetch_add(1, std::memory_order_relaxed);
      }
      origSetVisible(arrow, active);
    };
    cfg.ops.submitArrow = [&, origSubmit](void* arrow, void* ctx) {
      if (std::this_thread::get_id() != renderThreadId) {
        nonRenderEngineCalls.fetch_add(1, std::memory_order_relaxed);
      }
      origSubmit(arrow, ctx);
    };
    cfg.ops.createSupplyArrow = [&, origCreate](void* type) {
      if (std::this_thread::get_id() != renderThreadId) {
        nonRenderEngineCalls.fetch_add(1, std::memory_order_relaxed);
      }
      return origCreate(type);
    };

    LocalMapOverlayAdapter adapter(cfg);
    Require(adapter.Activate(), "isolation adapter activates");

    RibbonBatch batch = {MakeTestRibbon(1.0f), MakeTestRibbon(2.0f)};
    Require(adapter.SubmitViewBatch({batch, 1, 1, 0, true, true, false, false}),
            "initial batch accepted");

    MapOverlayRenderPassInput pass{};
    pass.frame = 1;
    pass.expectedDomain = 0;
    pass.expectedStage = 1;
    pass.passContext = {{0, 1}, {1, 1}, {0, 1}};
    pass.currentWorldEpoch = 1;
    pass.currentSessionGen = 0;
    pass.deviceReady = true;
    pass.activeDevice = reinterpret_cast<void*>(0xCC01);
    Require(adapter.OnRenderPass(pass) == 2, "render thread builds and submits 2 arrows");

    // Invoke all non-render lifecycle methods on a separate worker thread.
    std::thread nonRenderThread([&]() {
      adapter.ClearView();
      adapter.OnDestroyNativeWorld(0xDEAD1001ull, 2);
      adapter.OnSessionReset(1, 2);
      adapter.OnDeviceLost();
      (void)adapter.Stats();
    });
    nonRenderThread.join();

    Require(nonRenderEngineCalls.load() == 0,
            "non-render threads must NEVER touch render pool or call engine CArrow callbacks");
  }

  // Part B: Multi-threaded concurrency stress across live service revocation + mailbox updates.
  {
    SimulatedNativeEngine engine;
    engine.Init();
    std::atomic<std::thread::id> renderTid{};
    std::atomic<uint64_t> wrongThreadCallbacks{0};

    MapOverlayFactoryOptions opt;
    opt.preferV3mfMapOverlayService = true;
    opt.hasGfxCapability = true;
    opt.v3mfMapOverlayService = reinterpret_cast<const void*>(0xABCD);
    opt.localConfig.ops = engine.MakeOps();
    auto origSetVisible = opt.localConfig.ops.setArrowVisibleFlag;
    auto origSubmit = opt.localConfig.ops.submitArrow;
    opt.localConfig.ops.setArrowVisibleFlag = [&, origSetVisible](void* a, bool v) {
      if (std::this_thread::get_id() != renderTid.load(std::memory_order_acquire)) {
        wrongThreadCallbacks.fetch_add(1, std::memory_order_relaxed);
      }
      origSetVisible(a, v);
    };
    opt.localConfig.ops.submitArrow = [&, origSubmit](void* a, void* ctx) {
      if (std::this_thread::get_id() != renderTid.load(std::memory_order_acquire)) {
        wrongThreadCallbacks.fetch_add(1, std::memory_order_relaxed);
      }
      origSubmit(a, ctx);
    };
    opt.customSharedBackendFactory = [](const MapOverlayFactoryOptions&) {
      return std::make_unique<MockSharedMapOverlayBackend>();
    };

    ResilientMapOverlayAdapter facade(opt);
    Require(facade.Activate(), "concurrent map overlay facade activates");

    RibbonBatch batchA = {MakeTestRibbon(1.0f), MakeTestRibbon(2.0f)};
    RibbonBatch batchB = {MakeTestRibbon(3.0f), MakeTestRibbon(4.0f)};
    std::atomic<bool> stop{false};
    std::atomic<bool> readyToRevoke{false};
    std::atomic<bool> revoked{false};
    std::atomic<uint64_t> worldEpoch{1};
    std::atomic<uint64_t> sessionGen{0};

    std::thread renderThread([&]() {
      renderTid.store(std::this_thread::get_id(), std::memory_order_release);
      MapOverlayRenderPassInput pass{};
      pass.expectedDomain = 0;
      pass.expectedStage = 1;
      pass.passContext = {{0, 1}, {1, 1}, {0, 1}};
      pass.deviceReady = true;
      pass.activeDevice = reinterpret_cast<void*>(0xDD01);
      uint64_t postRevokeFrames = 0;
      for (uint64_t f = 1; f <= 200000; ++f) {
        if (f == 150) readyToRevoke.store(true, std::memory_order_release);
        pass.frame = f;
        pass.currentWorldEpoch = worldEpoch.load(std::memory_order_acquire);
        pass.currentSessionGen = sessionGen.load(std::memory_order_acquire);
        (void)facade.OnRenderPass(pass);
        (void)facade.Stats();
        if (revoked.load(std::memory_order_acquire) && ++postRevokeFrames >= 500) {
          break;
        }
      }
      stop.store(true, std::memory_order_release);
    });

    std::thread controlThread([&]() {
      uint64_t viewKey = 1;
      while (!stop.load(std::memory_order_acquire)) {
        const uint64_t w = worldEpoch.load(std::memory_order_acquire);
        const uint64_t s = sessionGen.load(std::memory_order_acquire);
        (void)facade.SubmitViewBatch({(viewKey & 1u) ? batchA : batchB, viewKey, w, s, true, true,
                                      false, false});
        ++viewKey;
        if ((viewKey % 40) == 0) {
          facade.ClearView();
        }
        if ((viewKey % 200) == 0) {
          const uint64_t nextW = w + 1;
          const uint64_t nextS = s + 1;
          worldEpoch.store(nextW, std::memory_order_release);
          sessionGen.store(nextS, std::memory_order_release);
          facade.OnDestroyNativeWorld(0xCAFE0000ull + nextW, nextW);
          facade.OnSessionReset(nextS, nextW);
        }
        (void)facade.LastFallbackReason();
      }
    });

    while (!readyToRevoke.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    facade.OnServiceRemoved("V3MF.MAP_OVERLAY.V1");
    facade.OnServiceRemoved("v3mf.map_overlay.v1");
    revoked.store(true, std::memory_order_release);

    renderThread.join();
    controlThread.join();

    Require(facade.BorrowedV3mfService() == nullptr, "concurrent revocation clears service ptr");
    Require(facade.BackendKind() == MapOverlayBackendKind::LocalRibbonPool &&
                facade.IsUsingFallback() && facade.Stats().fallbackCount == 1,
            "concurrent revocation swaps once to LocalMapOverlayAdapter");
    Require(wrongThreadCallbacks.load() == 0,
            "100% of native CArrow callbacks run exclusively on render thread under stress");
  }
}

// Simulated official C-ABI v3mf.map_overlay.v1 service host for Wave-2 Path-A verification.
struct FakeV3mfMapOverlayHost {
  static FakeV3mfMapOverlayHost* s_current;

  std::mutex mu;
  uint32_t capacity = V3MF_MAP_ARROW_POOL_CAPACITY;
  uint32_t activeSlots = 0;
  uint32_t retiredSlots = 0;
  uint32_t pending = 0;
  uint64_t hits = 0;
  uint64_t failures = 0;
  uint64_t dropped = 0;
  uint64_t sessionGen = 1;
  uint64_t overlayGen = 1;
  uint64_t nextHandle = 1;

  std::unordered_map<std::string, V3MF_ArrowHandle> hashToHandle;
  int failQueryStatsRc = V3MF_OK;
  int forceSubmitRc = V3MF_OK;
  uint32_t lastViewId = 0;
  uint32_t lastMaxColdBuilds = 0;
  uint32_t lastFrameBudgetUs = 0;
  uint64_t lastSessionGen = 0;
  std::string lastStyleName;
  float lastMoveLength = 0.0f;

  std::atomic<int> submitBatchCalls{0};
  std::atomic<int> submitBusyRejects{0};
  std::atomic<int> clearOwnerCalls{0};
  std::atomic<int> deviceLostCalls{0};
  std::atomic<int> sessionResetCalls{0};
  std::atomic<int> callsAfterRevoke{0};
  std::atomic<bool> revoked{false};

  V3MF_MapOverlay table{};

  FakeV3mfMapOverlayHost() {
    table.struct_size = sizeof(V3MF_MapOverlay);
    table.abi_version = V3MF_MAP_OVERLAY_VERSION;
    table.acquire_arrow = &AcquireArrow;
    table.update_arrow = &UpdateArrow;
    table.release_arrow = &ReleaseArrow;
    table.submit_view_batch = &SubmitViewBatchFn;
    table.clear_owner = &ClearOwner;
    table.notify_device_lost = &NotifyDeviceLost;
    table.notify_session_reset = &NotifySessionReset;
    table.query_stats = &QueryStats;
  }

  void Bind() { s_current = this; }
  void Unbind() {
    if (s_current == this) s_current = nullptr;
  }

  static int CheckRevoked(FakeV3mfMapOverlayHost* h) {
    if (h->revoked.load(std::memory_order_acquire)) {
      h->callsAfterRevoke.fetch_add(1, std::memory_order_relaxed);
      return 1;
    }
    return 0;
  }

  static std::string DescKey(const V3MF_ArrowDesc& d) {
    std::string k(d.style_name ? d.style_name : "");
    k.push_back('#');
    k += std::to_string(d.point_count);
    if (d.points && d.point_count > 0) {
      k.push_back(':');
      k += std::to_string(int(d.points[0].x * 100.0f));
      k.push_back(',');
      k += std::to_string(int(d.points[d.point_count - 1].x * 100.0f));
    }
    return k;
  }

  static int AcquireArrow(const V3MF_ArrowDesc*, V3MF_ArrowHandle* out) {
    auto* h = s_current;
    if (!h || !out) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    std::lock_guard<std::mutex> lock(h->mu);
    if (h->retiredSlots + h->activeSlots >= h->capacity) return V3MF_EQUOTA;
    *out = (uint64_t(1) << 32) | (h->nextHandle++);
    ++h->activeSlots;
    return V3MF_OK;
  }

  static int UpdateArrow(V3MF_ArrowHandle, const V3MF_ArrowDesc*) {
    auto* h = s_current;
    if (!h) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    return V3MF_OK;
  }

  static int ReleaseArrow(V3MF_ArrowHandle) {
    auto* h = s_current;
    if (!h) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    return V3MF_OK;
  }

  static int SubmitViewBatchFn(const V3MF_ArrowViewBatch* batch, V3MF_ArrowHandle* outHandles) {
    auto* h = s_current;
    if (!h || !batch || batch->struct_size < sizeof(V3MF_ArrowViewBatch) || batch->reserved != 0u) {
      return V3MF_EARG;
    }
    if (CheckRevoked(h)) return V3MF_EFAIL;
    h->submitBatchCalls.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(h->mu);
    // Mirror PR #39 map_overlay.c:484: non-zero session_gen must match host sessionGen.
    if (batch->session_gen != 0u && batch->session_gen != h->sessionGen) {
      h->dropped += batch->count;
      if (outHandles && batch->count > 0u) {
        std::memset(outHandles, 0, sizeof(V3MF_ArrowHandle) * batch->count);
      }
      h->submitBusyRejects.fetch_add(1, std::memory_order_relaxed);
      return V3MF_EBUSY;
    }
    if (h->forceSubmitRc != V3MF_OK) {
      if (h->forceSubmitRc == V3MF_EQUOTA) {
        // Mirror PR #33 map_overlay.c: already-cached hits still populate handles[] even on V3MF_EQUOTA.
        for (uint32_t i = 0; i < batch->count; ++i) {
          const auto& d = batch->descs[i];
          const std::string key = DescKey(d);
          auto it = h->hashToHandle.find(key);
          if (it != h->hashToHandle.end()) {
            ++h->hits;
            if (outHandles) outHandles[i] = it->second;
          } else {
            ++h->dropped;
            if (outHandles) outHandles[i] = 0;
          }
        }
        h->pending = 0;
      }
      return h->forceSubmitRc;
    }
    h->lastViewId = batch->view_id;
    h->lastMaxColdBuilds = batch->max_cold_builds;
    h->lastFrameBudgetUs = batch->frame_budget_us;
    h->lastSessionGen = batch->session_gen;

    const uint32_t budget =
        batch->max_cold_builds > 0u ? batch->max_cold_builds : V3MF_MAP_DEFAULT_COLD_BUILDS_PER_FRAME;
    uint32_t coldBuilt = 0;
    uint32_t deferred = 0;
    for (uint32_t i = 0; i < batch->count; ++i) {
      const auto& d = batch->descs[i];
      if (d.struct_size < sizeof(V3MF_ArrowDesc) || !d.style_name || !d.style_name[0] ||
          d.width <= 0.0f || d.point_count < 2 || !d.points ||
          (d.session_gen != 0u && d.session_gen != h->sessionGen)) {
        ++h->dropped;
        if (outHandles) outHandles[i] = 0;
        continue;
      }
      h->lastStyleName = d.style_name;
      h->lastMoveLength = d.move_length;
      const std::string key = DescKey(d);
      auto it = h->hashToHandle.find(key);
      if (it != h->hashToHandle.end()) {
        ++h->hits;
        if (outHandles) outHandles[i] = it->second;
      } else if (coldBuilt < budget) {
        if (h->retiredSlots + h->activeSlots >= h->capacity) {
          ++h->dropped;
          if (outHandles) outHandles[i] = 0;
        } else {
          const V3MF_ArrowHandle handle = (h->overlayGen << 32) | (h->nextHandle++);
          h->hashToHandle[key] = handle;
          ++h->activeSlots;
          ++coldBuilt;
          if (outHandles) outHandles[i] = handle;
        }
      } else {
        ++deferred;
        if (outHandles) outHandles[i] = 0;
      }
    }
    h->pending = deferred;
    return V3MF_OK;
  }

  static int ClearOwner() {
    auto* h = s_current;
    if (!h) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    h->clearOwnerCalls.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(h->mu);
    h->pending = 0;
    return V3MF_OK;
  }

  static int NotifyDeviceLost() {
    auto* h = s_current;
    if (!h) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    h->deviceLostCalls.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(h->mu);
    // Mirror PR #39 map_overlay.c:748-750: device lost increments overlayGen ONLY,
    // never mutating sessionGen.
    h->retiredSlots = std::min(h->capacity, h->retiredSlots + h->activeSlots);
    h->activeSlots = 0;
    h->pending = 0;
    ++h->overlayGen;
    h->hashToHandle.clear();
    return V3MF_OK;
  }

  static int NotifySessionReset(uint64_t newGen) {
    auto* h = s_current;
    if (!h) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    h->sessionResetCalls.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(h->mu);
    // Mirror map_overlay.c:658-667: reject stale non-zero newGen < sessionGen,
    // otherwise advance sessionGen and increment overlayGen.
    if (newGen != 0u && newGen < h->sessionGen) {
      return V3MF_EBUSY;
    }
    if (newGen == 0u) {
      ++h->sessionGen;
    } else {
      h->sessionGen = newGen;
    }
    ++h->overlayGen;
    h->pending = 0;
    return V3MF_OK;
  }

  static int QueryStats(V3MF_MapOverlayStats* out) {
    auto* h = s_current;
    if (!h || !out || out->struct_size < sizeof(V3MF_MapOverlayStats)) return V3MF_EARG;
    if (CheckRevoked(h)) return V3MF_EFAIL;
    std::lock_guard<std::mutex> lock(h->mu);
    if (h->failQueryStatsRc != V3MF_OK) return h->failQueryStatsRc;
    out->capacity = h->capacity;
    out->active_slots = h->activeSlots;
    out->retired_slots = h->retiredSlots;
    out->pending = h->pending;
    out->reserved = 0;
    out->hits = h->hits;
    out->failures = h->failures;
    out->dropped = h->dropped;
    // Mirror map_overlay.c:705: stats.generation reports overlayGen, NOT sessionGen.
    out->generation = h->overlayGen;
    return V3MF_OK;
  }
};

FakeV3mfMapOverlayHost* FakeV3mfMapOverlayHost::s_current = nullptr;

void TestWave2PathAV3mfMapOverlayLifecycleAndFallback() {
  // Part 0: Default MapOverlayFactoryOptions keeps preferV3mfMapOverlayService == false so
  // live games use LocalMapOverlayAdapter's real engine CArrow renderer instead of a
  // backendless host service stub.
  {
    FakeV3mfMapOverlayHost host;
    host.Bind();

    SimulatedNativeEngine engine;
    engine.Init();
    MapOverlayFactoryOptions defaultOpt;
    Require(!defaultOpt.preferV3mfMapOverlayService && !defaultOpt.hostGfxCouplesMapOverlayLost,
            "MapOverlayFactoryOptions defaults preferV3mfMapOverlayService=false and hostGfxCouplesMapOverlayLost=false");
    defaultOpt.hasGfxCapability = true;
    defaultOpt.v3mfMapOverlayService = &host.table;
    defaultOpt.localConfig.ops = engine.MakeOps();

    Require(CreateV3mfMapOverlayAdapter(defaultOpt) == nullptr,
            "default options do not activate backendless v3mf.map_overlay.v1");
    auto adapter = CreateMapOverlayAdapter(defaultOpt);
    Require(adapter->Activate() &&
                adapter->BackendKind() == MapOverlayBackendKind::LocalRibbonPool,
            "default options select LocalMapOverlayAdapter for real engine CArrow rendering");
    adapter->Deactivate();
    host.Unbind();
  }

  // Part 1: query_stats V3MF_EPERM during Activate falls back cleanly to LocalMapOverlayAdapter.
  {
    FakeV3mfMapOverlayHost host;
    host.failQueryStatsRc = V3MF_EPERM;
    host.Bind();

    SimulatedNativeEngine engine;
    engine.Init();
    std::string fallbackReason;
    MapOverlayFactoryOptions opt;
    opt.preferV3mfMapOverlayService = true;
    opt.hasGfxCapability = true;
    opt.v3mfMapOverlayService = &host.table;
    opt.localConfig.ops = engine.MakeOps();
    opt.localConfig.ops.onBackendFallback = [&](const char* r) { fallbackReason = r ? r : ""; };

    ResilientMapOverlayAdapter facade(opt);
    Require(facade.Activate(), "V3MF_EPERM on v3mf.map_overlay.v1 probe falls back locally");
    Require(facade.BackendKind() == MapOverlayBackendKind::LocalRibbonPool &&
                facade.IsUsingFallback() && !fallbackReason.empty(),
            "local fallback active after v3mf.map_overlay.v1 probe failure");
    facade.Deactivate();
    host.Unbind();
  }

  // Part 2: Real V3MF_MapOverlay Path-A lifecycle (progressive 16/frame budget, steady-state
  // zero redundant submits, dual-track session reset, device-loss permanent retired_slots, V3MF_EQUOTA).
  {
    FakeV3mfMapOverlayHost host;
    host.Bind();

    SimulatedNativeEngine engine;
    engine.Init();
    MapOverlayFactoryOptions opt;
    opt.preferV3mfMapOverlayService = true;
    opt.hasGfxCapability = true;
    opt.v3mfMapOverlayService = &host.table;
    opt.v3mfViewId = 7u;
    opt.localConfig.ops = engine.MakeOps();

    ResilientMapOverlayAdapter facade(opt);
    Require(facade.Activate(), "Path-A V3mfMapOverlayAdapter activates");
    Require(facade.BackendKind() == MapOverlayBackendKind::V3mfSharedOverlay &&
                facade.IsActive() && !facade.IsUsingFallback(),
            "Path-A V3mfMapOverlayAdapter active");
    Require(host.submitBatchCalls.load() == 0, "activation performs zero pool allocations");

    RibbonBatch batch40;
    for (int i = 0; i < 40; ++i) batch40.push_back(MakeTestRibbon(float(i)));
    batch40.push_back(MakeTestRibbon(0.0f));  // duplicate
    batch40.push_back({});                    // null
    Require(facade.SubmitViewBatch({batch40, 1, 1, 0, true, true, false, false}),
            "Path-A accepts 40-ribbon batch");

    MapOverlayRenderPassInput pass{};
    pass.frame = 1;
    pass.expectedDomain = 0;
    pass.expectedStage = 1;
    pass.passContext = {{0, 1}, {1, 1}, {0, 1}};
    pass.currentWorldEpoch = 1;
    pass.currentSessionGen = 0;
    pass.deviceReady = true;
    pass.activeDevice = reinterpret_cast<void*>(0xEE01);

    // Frame 1: 16 materialized, 24 pending.
    Require(facade.OnRenderPass(pass) == 16 && facade.Stats().pendingUploads == 24 &&
                host.submitBatchCalls.load() == 1,
            "Path-A frame 1 materializes 16 arrows with 24 pending");
    Require(host.lastViewId == 7u && host.lastMaxColdBuilds == 16u &&
                host.lastFrameBudgetUs == 2000u && host.lastStyleName == "ironroadBuildingOutput" &&
                host.lastMoveLength > 1.0e8f,
            "Path-A fills V3MF_ArrowViewBatch and V3MF_ArrowDesc fields accurately");

    // Duplicate (frame 1, view 0) skipped; wrapped-map (frame 1, view 1) does NOT re-call submit_view_batch.
    Require(facade.OnRenderPass(pass) == 0 && facade.Stats().skippedDuplicatePasses == 1,
            "Path-A deduplicates duplicate (frame, view_index) pass");
    MapOverlayRenderPassInput wrapped = pass;
    wrapped.passContext.view.index = 1;
    Require(facade.OnRenderPass(wrapped) == 16 && host.submitBatchCalls.load() == 1,
            "Path-A wrapped view reuses same-frame materialized count without blowing frame budget");

    // Frame 2 & 3 complete all 40 arrows progressively.
    pass.frame = 2;
    Require(facade.OnRenderPass(pass) == 32 && facade.Stats().pendingUploads == 8,
            "Path-A frame 2 advances progressive budget to 32");
    pass.frame = 3;
    Require(facade.OnRenderPass(pass) == 40 && facade.Stats().pendingUploads == 0,
            "Path-A frame 3 completes all 40 arrows");

    // Steady-state frame 4 makes ZERO redundant submit_view_batch calls.
    const int callsAtComplete = host.submitBatchCalls.load();
    pass.frame = 4;
    Require(facade.OnRenderPass(pass) == 40 && host.submitBatchCalls.load() == callsAtComplete,
            "Path-A steady-state frame avoids redundant submit_view_batch copies");

    // Dual-track reset (DestroyNativeWorld + SessionReset idempotent) -> notifies host session_reset.
    facade.OnDestroyNativeWorld(0xFACE0001ull, 2);
    facade.OnSessionReset(1, 2);
    facade.OnSessionReset(1, 2);
    Require(facade.IsWorldRetired() && facade.Stats().duplicateResetIgnored == 1,
            "Path-A dual-track reset retires world and ignores duplicate reset");
    Require(facade.SubmitViewBatch({batch40, 2, 2, 1, true, true, false, false}),
            "Path-A accepts world 2 batch");
    pass.frame = 5;
    pass.currentWorldEpoch = 2;
    pass.currentSessionGen = 1;
    Require(facade.OnRenderPass(pass) == 40 && !facade.IsWorldRetired() &&
                host.sessionResetCalls.load() == 1 && host.hits >= 40,
            "Path-A cross-save calls notify_session_reset and reuses cached arrows via content hash");

    // World-only reset (worldEpoch 2->3, sessionGen unchanged at 1) must call clear_owner()
    // WITHOUT calling notify_session_reset() to avoid polluting global host session_gen.
    const int resetCallsBeforeWorldOnly = host.sessionResetCalls.load();
    facade.OnDestroyNativeWorld(0xFACE0002ull, 3);
    Require(facade.IsWorldRetired(), "world-only reset retires world 2 -> 3");
    Require(facade.SubmitViewBatch({batch40, 3, 3, 1, true, true, false, false}),
            "Path-A accepts world 3 batch with unchanged sessionGen");
    pass.frame = 6;
    pass.currentWorldEpoch = 3;
    pass.currentSessionGen = 1;
    Require(facade.OnRenderPass(pass) == 40 && !facade.IsWorldRetired() &&
                host.sessionResetCalls.load() == resetCallsBeforeWorldOnly,
            "world-only change synchronizes via clear_owner without calling notify_session_reset");

    // Host already advanced global sessionGen=5 while overlayGen=8 (divergent due to
    // earlier device losses) -> notify_session_reset(2) returns V3MF_EBUSY; Path-A must
    // pass session_gen=0 ("current session") rather than copying overlayGen=8 (which would
    // trigger V3MF_EBUSY deadlock against host sessionGen=5).
    {
      std::lock_guard<std::mutex> lock(host.mu);
      host.sessionGen = 5;
      host.overlayGen = 8;
    }
    facade.OnDestroyNativeWorld(0xFACE0003ull, 4);
    facade.OnSessionReset(2, 4);
    Require(facade.SubmitViewBatch({batch40, 4, 4, 2, true, true, false, false}),
            "Path-A accepts world 4 / session 2 batch");
    pass.frame = 7;
    pass.currentWorldEpoch = 4;
    pass.currentSessionGen = 2;
    Require(facade.OnRenderPass(pass) == 40 && !facade.IsWorldRetired() &&
                host.lastSessionGen == 0 && host.submitBusyRejects.load() == 0,
            "V3MF_EBUSY on notify_session_reset uses session_gen=0 instead of overlayGen=8");

    // Once a subsequent session reset advances past host.sessionGen (6 > 5), notify_session_reset(6)
    // returns V3MF_OK and clears the current-session fallback so batch.session_gen == 6 is sent.
    facade.OnDestroyNativeWorld(0xFACE0004ull, 5);
    facade.OnSessionReset(6, 5);
    Require(facade.SubmitViewBatch({batch40, 5, 5, 6, true, true, false, false}),
            "Path-A accepts world 5 / session 6 batch");
    pass.frame = 8;
    pass.currentWorldEpoch = 5;
    pass.currentSessionGen = 6;
    Require(facade.OnRenderPass(pass) == 40 && !facade.IsWorldRetired() &&
                host.sessionGen == 6 && host.lastSessionGen == 6 &&
                host.submitBusyRejects.load() == 0,
            "subsequent V3MF_OK notify_session_reset restores explicit session_gen submission");

    // Partial cache hits + V3MF_EQUOTA: preserve materialized hit count instead of zeroing it.
    RibbonBatch mixedBatch;
    for (int i = 0; i < 10; ++i) mixedBatch.push_back(MakeTestRibbon(float(i)));  // 10 cached hits
    for (int i = 200; i < 205; ++i) mixedBatch.push_back(MakeTestRibbon(float(i)));  // 5 new -> EQUOTA
    host.forceSubmitRc = V3MF_EQUOTA;
    Require(facade.SubmitViewBatch({mixedBatch, 6, 5, 6, true, true, false, false}),
            "Path-A accepts mixed hit/miss batch under V3MF_EQUOTA");
    pass.frame = 9;
    const int callsBeforePartialQuota = host.submitBatchCalls.load();
    Require(facade.OnRenderPass(pass) == 10 && facade.Stats().visibleArrowCount == 10 &&
                host.submitBatchCalls.load() == callsBeforePartialQuota + 1,
            "V3MF_EQUOTA preserves 10 already-cached materialized handles");
    pass.frame = 10;
    Require(facade.OnRenderPass(pass) == 10 &&
                host.submitBatchCalls.load() == callsBeforePartialQuota + 1,
            "unchanged view after partial V3MF_EQUOTA does not spin-retry submit_view_batch");
    host.forceSubmitRc = V3MF_OK;

    // Device loss retires all 40 active slots permanently in host stats.
    facade.OnDeviceLost();
    pass.frame = 11;
    pass.deviceReady = false;
    pass.activeDevice = nullptr;
    Require(facade.OnRenderPass(pass) == 0 && host.deviceLostCalls.load() == 1 &&
                facade.RetiredSlotCount() == 40 &&
                facade.RemainingQuota() == kMaxArrowPoolSlots - 40,
            "Path-A device loss calls notify_device_lost and reflects permanent retired_slots quota");

    // Full V3MF_EQUOTA (0 hits after device loss cleared cache) degrades gracefully without spinning.
    host.forceSubmitRc = V3MF_EQUOTA;
    bool consumed = false;
    pass.frame = 12;
    pass.deviceReady = true;
    pass.activeDevice = reinterpret_cast<void*>(0xEE02);
    pass.outConsumedPoolReset = &consumed;
    const int callsBeforeQuota = host.submitBatchCalls.load();
    Require(facade.OnRenderPass(pass) == 0 && consumed &&
                host.submitBatchCalls.load() == callsBeforeQuota + 1,
            "Path-A V3MF_EQUOTA with 0 hits degrades gracefully after consuming device reset");
    pass.frame = 13;
    Require(facade.OnRenderPass(pass) == 0 &&
                host.submitBatchCalls.load() == callsBeforeQuota + 1,
            "Path-A does not spin-retry unchanged view after full V3MF_EQUOTA");

    facade.Deactivate();
    Require(host.clearOwnerCalls.load() >= 2, "Path-A Deactivate calls clear_owner()");
    host.Unbind();
  }

  // Part 3: Runtime service revocation on real Path-A V3mfMapOverlayAdapter makes ZERO dangling
  // calls into the revoked service table and falls back seamlessly to LocalMapOverlayAdapter.
  {
    FakeV3mfMapOverlayHost host;
    host.Bind();

    SimulatedNativeEngine engine;
    engine.Init();
    MapOverlayFactoryOptions opt;
    opt.preferV3mfMapOverlayService = true;
    opt.hasGfxCapability = true;
    opt.v3mfMapOverlayService = &host.table;
    opt.localConfig.ops = engine.MakeOps();

    ResilientMapOverlayAdapter facade(opt);
    Require(facade.Activate(), "Path-A activates for revocation test");
    RibbonBatch batch2 = {MakeTestRibbon(1.0f), MakeTestRibbon(2.0f)};
    Require(facade.SubmitViewBatch({batch2, 1, 1, 0, true, true, false, false}),
            "view submitted on Path-A before revocation");

    host.revoked.store(true, std::memory_order_release);
    facade.OnServiceRemoved("V3MF.MAP_OVERLAY.V1");

    Require(host.callsAfterRevoke.load() == 0,
            "Path-A revocation performs ZERO dangling calls into revoked V3MF_MapOverlay table");
    Require(facade.BorrowedV3mfService() == nullptr &&
                facade.BackendKind() == MapOverlayBackendKind::LocalRibbonPool &&
                facade.IsUsingFallback(),
            "Path-A revocation seamlessly falls back to LocalMapOverlayAdapter");

    MapOverlayRenderPassInput pass{};
    pass.frame = 1;
    pass.expectedDomain = 0;
    pass.expectedStage = 1;
    pass.passContext = {{0, 1}, {1, 1}, {0, 1}};
    pass.currentWorldEpoch = 1;
    pass.currentSessionGen = 0;
    pass.deviceReady = true;
    pass.activeDevice = reinterpret_cast<void*>(0xEF01);
    Require(facade.OnRenderPass(pass) == 2,
            "LocalMapOverlayAdapter renders preserved view batch immediately after Path-A revocation");
    facade.Deactivate();
    host.Unbind();
  }

  // Part 4: PR #39 hostGfxCouplesMapOverlayLost == true skips duplicate svc->notify_device_lost()
  // when gfx.c::device_lost_hook has already called v3mf_map_overlay_on_device_lost(), preventing
  // double overlayGen increments while keeping sessionGen intact so post-loss submits never hit V3MF_EBUSY.
  {
    FakeV3mfMapOverlayHost host;
    host.Bind();

    SimulatedNativeEngine engine;
    engine.Init();
    MapOverlayFactoryOptions opt;
    opt.preferV3mfMapOverlayService = true;
    opt.hasGfxCapability = true;
    opt.v3mfMapOverlayService = &host.table;
    opt.hostGfxCouplesMapOverlayLost = true;
    opt.localConfig.initialSessionGen = 1;
    opt.localConfig.ops = engine.MakeOps();

    ResilientMapOverlayAdapter facade(opt);
    Require(facade.Activate(), "coupled Path-A V3mfMapOverlayAdapter activates");

    RibbonBatch batch12;
    for (int i = 0; i < 12; ++i) batch12.push_back(MakeTestRibbon(float(i)));
    Require(facade.SubmitViewBatch({batch12, 1, 1, 1, true, true, false, false}),
            "coupled Path-A accepts 12-ribbon batch with explicit sessionGen=1");

    MapOverlayRenderPassInput pass{};
    pass.frame = 1;
    pass.expectedDomain = 0;
    pass.expectedStage = 1;
    pass.passContext = {{0, 1}, {1, 1}, {0, 1}};
    pass.currentWorldEpoch = 1;
    pass.currentSessionGen = 1;
    pass.deviceReady = true;
    pass.activeDevice = reinterpret_cast<void*>(0xF101);
    Require(facade.OnRenderPass(pass) == 12 && host.submitBusyRejects.load() == 0,
            "coupled Path-A materializes 12 arrows");

    // Simulate PR #39 gfx.c::device_lost_hook calling v3mf_map_overlay_on_device_lost() ONCE
    // before notifying subscribers (increments overlayGen ONLY; sessionGen remains 1).
    const uint64_t overlayGenBeforeLost = host.overlayGen;
    const uint64_t sessionGenBeforeLost = host.sessionGen;
    Require(FakeV3mfMapOverlayHost::NotifyDeviceLost() == V3MF_OK,
            "simulated host gfx device_lost_hook invokes map_overlay_on_device_lost");
    Require(host.deviceLostCalls.load() == 1 && host.overlayGen == overlayGenBeforeLost + 1 &&
                host.sessionGen == sessionGenBeforeLost,
            "host gfx device_lost_hook incremented overlayGen once without altering sessionGen");

    // Now Freight receives device-lost and runs render passes (lost -> healthy).
    facade.OnDeviceLost();
    pass.frame = 2;
    pass.deviceReady = false;
    pass.activeDevice = nullptr;
    Require(facade.OnRenderPass(pass) == 0, "coupled Path-A blocks submission while device lost");
    Require(host.deviceLostCalls.load() == 1 && host.overlayGen == overlayGenBeforeLost + 1 &&
                host.sessionGen == sessionGenBeforeLost,
            "hostGfxCouplesMapOverlayLost skips duplicate svc->notify_device_lost()");
    Require(facade.RetiredSlotCount() == 12 &&
                facade.RemainingQuota() == kMaxArrowPoolSlots - 12 &&
                facade.Stats().deviceResets == 1 && facade.Stats().visibleArrowCount == 0,
            "coupled Path-A still syncs retired_slots, quota, and local reset state");

    bool consumed = false;
    pass.frame = 3;
    pass.deviceReady = true;
    pass.activeDevice = reinterpret_cast<void*>(0xF102);
    pass.outConsumedPoolReset = &consumed;
    Require(facade.OnRenderPass(pass) == 12 && consumed &&
                host.deviceLostCalls.load() == 1 && host.overlayGen == overlayGenBeforeLost + 1 &&
                host.sessionGen == sessionGenBeforeLost &&
                host.lastSessionGen == sessionGenBeforeLost &&
                host.submitBusyRejects.load() == 0,
            "coupled Path-A rebuilds 12 arrows with intact sessionGen=1 and zero V3MF_EBUSY");

    facade.Deactivate();
    host.Unbind();
  }
}

}  // namespace

int main() {
  TestHotPathHooksAndOnDemandDiagnostics();
  TestFrameBudgetAndPassDeduplication();
  TestCrossSaveLeaseValidationAndZeroRebuildReuse();
  TestDeviceLossPermanentRetirementAndQuotaExhaustion();
  TestDualTrackResetIdempotency();
  TestServiceAbsenceAndRevocationFallback();
  TestNonRenderThreadIsolationAndConcurrentStress();
  TestWave2PathAV3mfMapOverlayLifecycleAndFallback();
  std::puts("PASS: map_overlay_adapter hot-path hooks, frame budget/dedup, cross-save validation reuse, permanent retirement/8192 exhaustion, dual-track idempotency, Wave-2 Path-A v3mf.map_overlay.v1 lifecycle/revocation fallback, and render-thread isolation stress");
  return 0;
}

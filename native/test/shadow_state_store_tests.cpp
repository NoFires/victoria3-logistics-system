#include "shadow_state_store.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

using namespace v3;

#define CHECK(expr)                                                                 \
  do {                                                                              \
    if (!(expr)) {                                                                  \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr);                  \
      std::exit(1);                                                                 \
    }                                                                               \
  } while (0)

namespace {

ShadowEconomyState MakeSampleState(uint64_t week, int64_t stockMilli, uint64_t digest) {
  ShadowEconomyState s;
  s.schemaVersion = kShadowStateSchemaVersion;
  s.weekIndex = week;
  s.initialized = true;
  s.nextLotId = 100 + week;
  s.lastPlanDigest = digest;
  s.previousLa[1] = 0.875;
  s.previousLa[2] = 0.625 + double(week) * 0.001;
  s.previousShares[{10, {1, 2}}][0] = 60000;
  s.inventory[{1, 0}] = {stockMilli, 50000, 30000, 10000, 500};
  s.pairRemainders[{1, 0}] = {40, 75};
  s.lastLandedCostFixed[{2, 0}] = 3014000;

  ShadowInTransitLot lot;
  lot.lotId = 42 + week;
  lot.market = 10;
  lot.good = 0;
  lot.source = 1;
  lot.destination = 2;
  lot.departWeek = week;
  lot.arrivalWeek = week + 2;
  lot.quantityMilli = 20000;
  lot.unitPriceFixed = 2750000;
  lot.buyerFeeFixed = 2400000;
  lot.sellerFeeFixed = 1600000;
  lot.buyerPaidFixed = 57400000;
  lot.sellerReceivedFixed = 53400000;
  lot.estimated = true;
  lot.mixedWithInternational = true;
  lot.simulatedOnly = false;
  lot.legs.push_back({10, 1, 2, ShadowTransportMode::Rail, 12.5, 32.0,
                      3800000, 200000, 101, true, false});
  s.inTransit.push_back(lot);

  s.lockedContracts.push_back({lot.lotId, 10, 0, 1, 2, week,
                               20000, 2750000, 60000, 57400000, 53400000});
  return s;
}

void TestSha256KnownVector() {
  // Standard FIPS 180-4 SHA-256 test vector for "abc".
  CHECK(shadow_store_detail::Sha256Hex("abc") ==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(shadow_store_detail::Sha256Hex("") ==
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

void TestOrderedSaves(const std::filesystem::path& root) {
  ShadowStateStore store(root, 2);
  const std::string key = "aaa", other = "bbb";
  std::string err;
  const auto ptr = store.LatestPointerPath(key);
  auto checkPointer = [&](const ShadowEconomyState& state) {
    const auto hash = shadow_store_detail::Sha256Hex(shadow_store_detail::SerializePayload(key, state));
    CHECK(shadow_store_detail::ReadAllText(ptr) ==
          "V3SHADOWPTR " + std::to_string(kShadowStateSchemaVersion) + " " + key + " " +
          std::to_string(state.weekIndex) + " " + hash + "\n");
  };
  const auto first = MakeSampleState(101, 500, 1);
  const auto second = MakeSampleState(102, 600, 2);
  const auto earlier = MakeSampleState(100, 400, 3);
  CHECK(store.SaveCheckpoint(key, first, &err));
  CHECK(store.SaveCheckpoint(key, second, &err));
  CHECK(store.SaveCheckpoint(other, second, &err));

  // A delayed write is not confirmation that the player chose a new branch.
  CHECK(!store.SaveCheckpoint(key, earlier, &err) && !err.empty());
  CHECK(!store.SaveCheckpoint(key, MakeSampleState(101, 999, 9), &err));
  CHECK(store.LoadForWeek(key, 101) == first);
  CHECK(store.LoadForWeek(key, 102) == second);
  CHECK(!store.LoadForWeek(key, 100));
  checkPointer(second);

  // A renamed checkpoint must not outrank its newer, correctly named neighbor.
  std::filesystem::copy_file(store.CheckpointPath(key, 101), store.CheckpointPath(key, 103));
  CHECK(store.LoadForWeek(key, 103) == second);
  CHECK(store.LoadForWeek(key, 104) == second);
  std::ofstream(ptr) << "stale";
  CHECK(store.PruneAfterWeek(key, 103) == 0);
  checkPointer(second);

  // An unwritable pointer must not cause branch history to be deleted.
  CHECK(std::filesystem::remove(ptr));
  CHECK(std::filesystem::create_directory(ptr));
  CHECK(store.PruneAfterWeek(key, 101, &err) == 0 && !err.empty());
  CHECK(!store.SaveCheckpoint(key, MakeSampleState(104, 900, 4), &err));
  CHECK(!std::filesystem::exists(store.CheckpointPath(key, 104)));
  CHECK(store.LoadForWeek(key, 102) == second);
  CHECK(std::filesystem::remove(ptr));

  // Only a confirmed rewind may discard later weeks, and only under that key.
  CHECK(store.PruneAfterWeek(key, 101, &err) == 2 && err.empty());
  checkPointer(first);
  CHECK(store.PruneAfterWeek(key, 99) == 1);
  CHECK(!std::filesystem::exists(ptr));
  CHECK(store.PruneAfterWeek(key, 99, &err) == 0 && err.empty());
  CHECK(store.SaveCheckpoint(key, earlier, &err) && err.empty());
  checkPointer(earlier);
  CHECK(store.LoadForWeek(key, 102) == earlier);
  CHECK(store.LoadForWeek(other, 102) == second);

  // An unexpected entry at a checkpoint path is never a file to prune.
  CHECK(std::filesystem::create_directory(store.CheckpointPath(key, 101)));
  CHECK(!store.SaveCheckpoint(key, second, &err) && !err.empty());
  CHECK(store.PruneAfterWeek(key, 99, &err) == 0 && !err.empty());
  CHECK(std::filesystem::is_directory(store.CheckpointPath(key, 101)));
  checkPointer(earlier);
  CHECK(std::filesystem::remove(store.CheckpointPath(key, 101)));

  // Whichever job wins the lock, a late older job cannot regress the head.
  bool saved = false;
  std::thread older([&] { store.SaveCheckpoint(key, first); });
  std::thread newer([&] { saved = store.SaveCheckpoint(key, second); });
  older.join();
  newer.join();
  CHECK(saved && store.LoadForWeek(key, 102) == second);
  checkPointer(second);

#ifdef _WIN32
  // A sharing violation during deletion restores the still-valid head.
  HANDLE held = CreateFileW(store.CheckpointPath(key, 102).c_str(), GENERIC_READ, FILE_SHARE_READ,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  CHECK(held != INVALID_HANDLE_VALUE);
  CHECK(store.PruneAfterWeek(key, 99, &err) == 0 && !err.empty());
  CloseHandle(held);
  checkPointer(second);

  // If pointer replacement fails after the checkpoint was written, keep
  // the original bytes even on a same-week retry.
  held = CreateFileW(ptr.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                     FILE_ATTRIBUTE_NORMAL, nullptr);
  CHECK(held != INVALID_HANDLE_VALUE);
  CHECK(!store.SaveCheckpoint(key, MakeSampleState(103, 700, 3), &err));
  CHECK(!std::filesystem::exists(store.CheckpointPath(key, 103)));
  CHECK(!store.SaveCheckpoint(key, MakeSampleState(102, 800, 4), &err));
  CHECK(store.LoadForWeek(key, 102) == second);
  CloseHandle(held);
  checkPointer(second);
#endif
}

void TestRoundTripRollbackAndIsolation() {
  const auto root = std::filesystem::temp_directory_path() / "v3_shadow_state_store_test";
  std::error_code ec;
  std::filesystem::remove_all(root, ec);
  TestOrderedSaves(root / "ordered");

  const ShadowWorldFingerprint fpA{"campaign_alpha", 1836 * 365 * 24, 781, 54, "mods_a"};
  const ShadowWorldFingerprint fpB{"campaign_beta", 1836 * 365 * 24, 781, 54, "mods_a"};
  const std::string keyA = ComputeShadowWorldKey(fpA);
  const std::string keyB = ComputeShadowWorldKey(fpB);
  CHECK(keyA != keyB);
  CHECK(keyA.size() == 64 && keyB.size() == 64);

  ShadowStateStore store(root, /*maxCheckpoints=*/3);
  std::string err;

  // Save weeks 1, 2, 3, 4 -> week 1 should be pruned by maxCheckpoints=3.
  for (uint64_t w = 1; w <= 4; ++w) {
    CHECK(store.SaveCheckpoint(keyA, MakeSampleState(w, int64_t(w * 10000), 9000 + w), &err));
  }
  const auto weeksA = store.ListCheckpointWeeks(keyA);
  CHECK(weeksA.size() == 3 && weeksA[0] == 2 && weeksA[1] == 3 && weeksA[2] == 4);

  // Exact load for week 4 matches bit-for-bit (including doubles, remainders, transit, contracts).
  bool exact = false;
  const auto loaded4 = store.LoadForWeek(keyA, 4, &exact, &err);
  CHECK(loaded4 && exact);
  CHECK(*loaded4 == MakeSampleState(4, 40000, 9004));

  // Reload to earlier week 3 rolls back accurately and ignores week 4.
  const auto loaded3 = store.LoadForWeek(keyA, 3, &exact, &err);
  CHECK(loaded3 && exact);
  CHECK(*loaded3 == MakeSampleState(3, 30000, 9003));

  // Querying week 10 falls back to latest <= 10 (week 4) with exact=false.
  const auto loaded10 = store.LoadForWeek(keyA, 10, &exact, &err);
  CHECK(loaded10 && !exact && loaded10->weekIndex == 4);

  // Querying week 1 (pruned) returns nullopt — NEVER loads future week 2!
  const auto loaded1 = store.LoadForWeek(keyA, 1, &exact, &err);
  CHECK(!loaded1 && !exact);

  // Cross-save isolation: keyB sees nothing from keyA.
  CHECK(!store.LoadForWeek(keyB, 4, &exact, &err));
  CHECK(store.SaveCheckpoint(keyB, MakeSampleState(4, 777000, 5555), &err));
  const auto loadedB = store.LoadForWeek(keyB, 4, &exact, &err);
  CHECK(loadedB && exact && loadedB->inventory.at({1, 0}).stockMilli == 777000);
  CHECK(store.LoadForWeek(keyA, 4, &exact, &err)->inventory.at({1, 0}).stockMilli == 40000);

  // Copying world A's checkpoint file into world B's folder is rejected by signed world_key.
  std::filesystem::copy_file(store.CheckpointPath(keyA, 3), store.CheckpointPath(keyB, 3),
                             std::filesystem::copy_options::overwrite_existing, ec);
  CHECK(!ec);
  CHECK(!store.LoadForWeek(keyB, 3, &exact, &err));

  // Corrupting week 4 of world A safely falls back to valid week 3 without crashing.
  {
    std::ofstream corrupt(store.CheckpointPath(keyA, 4), std::ios::binary | std::ios::app);
    corrupt << "X";
  }
  const auto recovered = store.LoadForWeek(keyA, 4, &exact, &err);
  CHECK(recovered && !exact && recovered->weekIndex == 3);

  // PruneAfterWeek cleanly removes branch future checkpoints AND updates latest.ptr.
  CHECK(store.PruneAfterWeek(keyA, 2) == 2);
  const auto afterPrune = store.ListCheckpointWeeks(keyA);
  CHECK(afterPrune.size() == 1 && afterPrune[0] == 2);
  const auto ptrAfterPrune = shadow_store_detail::ReadAllText(store.LatestPointerPath(keyA));
  CHECK(ptrAfterPrune && ptrAfterPrune->find(" 2 ") != std::string::npos);

  // Domain validation rejects corrupted-but-resigned TRANSIT/LEG/CONTRACT records.
  auto makeSigned = [&](const ShadowEconomyState& st) {
    const std::string payload = shadow_store_detail::SerializePayload(keyA, st);
    return payload + "SHA256 " + shadow_store_detail::Sha256Hex(payload) + " " +
           std::to_string(payload.size()) + "\n";
  };
  {
    auto badQty = MakeSampleState(5, 0, 0);
    badQty.inTransit[0].quantityMilli = 0;
    CHECK(!shadow_store_detail::DeserializeEnvelope(makeSigned(badQty), keyA, &err));
    auto badArr = MakeSampleState(5, 0, 0);
    badArr.inTransit[0].arrivalWeek = badArr.inTransit[0].departWeek - 1;
    CHECK(!shadow_store_detail::DeserializeEnvelope(makeSigned(badArr), keyA, &err));
    auto badFee = MakeSampleState(5, 0, 0);
    badFee.inTransit[0].legs[0].feeFixed = -1;
    CHECK(!shadow_store_detail::DeserializeEnvelope(makeSigned(badFee), keyA, &err));
    auto badShare = MakeSampleState(5, 0, 0);
    badShare.lockedContracts[0].buyerShareFixed = 100001;
    CHECK(!shadow_store_detail::DeserializeEnvelope(makeSigned(badShare), keyA, &err));
  }

  // Concurrent AtomicWriteFile smoke check (atomic counter + zero leftover temp files).
  {
    bool ok1 = false, ok2 = false;
    std::thread t1([&]() {
      ok1 = shadow_store_detail::AtomicWriteFile(root / "c1.txt", "alpha", nullptr);
    });
    std::thread t2([&]() {
      ok2 = shadow_store_detail::AtomicWriteFile(root / "c2.txt", "beta", nullptr);
    });
    t1.join();
    t2.join();
    CHECK(ok1 && ok2);
    CHECK(shadow_store_detail::ReadAllText(root / "c1.txt") == "alpha");
    CHECK(shadow_store_detail::ReadAllText(root / "c2.txt") == "beta");
  }

  // Pruning all weeks removes latest.ptr completely.
  CHECK(store.PruneAfterWeek(keyA, 1) == 1);
  CHECK(!std::filesystem::exists(store.LatestPointerPath(keyA), ec));
  CHECK(store.SaveCheckpoint(keyA, MakeSampleState(2, 10000, 1111), &err));

  // Reject unsafe world_key and .v3 extension.
  CHECK(!store.SaveCheckpoint("../escape", MakeSampleState(1, 0, 0), &err));
  CHECK(!shadow_store_detail::AtomicWriteFile(root / "fake.v3", "nope", &err));

  // Reject unsupported schema version.
  auto badSchema = MakeSampleState(5, 0, 0);
  badSchema.schemaVersion = 99;
  CHECK(!store.SaveCheckpoint(keyA, badSchema, &err));

  // Overwriting an existing week replaces atomically with no leftover .tmp files.
  CHECK(store.SaveCheckpoint(keyA, MakeSampleState(2, 999000, 1234), &err));
  CHECK(store.LoadForWeek(keyA, 2, &exact, &err)->inventory.at({1, 0}).stockMilli == 999000);
  for (const auto& entry : std::filesystem::directory_iterator(store.WorldDir(keyA), ec)) {
    CHECK(entry.path().filename().string().find(".tmp.") == std::string::npos);
  }

  std::filesystem::remove_all(root, ec);
}

void TestDualModeStoragePaths() {
  const auto root = std::filesystem::temp_directory_path() / "v3_shadow_state_store_paths_test";
  std::error_code ec;
  std::filesystem::remove_all(root, ec);

  const std::string key = "0123456789abcdef";
  const auto sample = MakeSampleState(7, 42000, 777);
  std::string err;

  // Standalone default (appendFreightSubdir=true): <baseDir>/freight/state/<worldKey>/
  {
    const auto standaloneBase = root / "binaries";
    ShadowStateStore standaloneStore(standaloneBase, 4);
    CHECK(standaloneStore.StateRootDir() == standaloneBase / "freight" / "state");
    CHECK(standaloneStore.WorldDir(key) == standaloneBase / "freight" / "state" / key);
    CHECK(standaloneStore.SaveCheckpoint(key, sample, &err) && err.empty());
    CHECK(std::filesystem::is_regular_file(standaloneBase / "freight" / "state" / key / "latest.ptr"));
    CHECK(!std::filesystem::exists(standaloneBase / "state"));
    bool exact = false;
    const auto loaded = standaloneStore.LoadForWeek(key, 7, &exact, &err);
    CHECK(loaded && exact && *loaded == sample);
  }

  // Plugin mode (appendFreightSubdir=false): <pluginDir>/state/<worldKey>/ (no redundant freight/ nesting)
  for (const char* frameworkDir : {"V3Performance", "V3ModFramework"}) {
    const auto pluginDir = root / "binaries" / frameworkDir / "plugins" / "v3_freight";
    ShadowStateStore pluginStore(pluginDir, 4, /*appendFreightSubdir=*/false);
    CHECK(pluginStore.StateRootDir() == pluginDir / "state");
    CHECK(pluginStore.WorldDir(key) == pluginDir / "state" / key);
    CHECK(pluginStore.SaveCheckpoint(key, sample, &err) && err.empty());
    CHECK(std::filesystem::is_regular_file(pluginDir / "state" / key / "latest.ptr"));
    CHECK(std::filesystem::is_regular_file(pluginStore.CheckpointPath(key, 7)));
    CHECK(!std::filesystem::exists(pluginDir / "freight"));

    bool exact = false;
    const auto loaded = pluginStore.LoadForWeek(key, 7, &exact, &err);
    CHECK(loaded && exact && *loaded == sample);
    const auto weeks = pluginStore.ListCheckpointWeeks(key);
    CHECK(weeks.size() == 1 && weeks[0] == 7);
    CHECK(pluginStore.PruneAfterWeek(key, 6, &err) == 1 && err.empty());
    CHECK(!std::filesystem::exists(pluginDir / "state" / key / "latest.ptr"));
  }

  std::filesystem::remove_all(root, ec);
}

} // namespace

int main() {
  TestSha256KnownVector();
  TestRoundTripRollbackAndIsolation();
  TestDualModeStoragePaths();
  std::puts("PASS: R308 sidecar shadow state store (atomic save, rollback, isolation, corruption guard, standalone/plugin paths)");
  return 0;
}

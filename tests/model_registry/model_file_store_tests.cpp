// EchoLRC v0.6.6 Phase 3 — ModelFileStore / ObjectStore / journal recovery / GC tests.
#include "echolrc/model/model_file_store.h"
#include "echolrc/model/sha256.h"
#include "echolrc/model/sqlite_model_repository.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <process.h>
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace echolrc;
namespace fs = std::filesystem;

namespace {
int gChecks = 0;
int gFailures = 0;
std::string gSelfPath;

bool waitForFlag(const std::atomic<bool> &flag, int timeoutMs = 15000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!flag.load()) {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

void checkImpl(bool condition, const char *file, int line, const std::string &expression) {
    ++gChecks;
    if (!condition) {
        ++gFailures;
        std::cerr << "[FAIL] " << file << ":" << line << "  " << expression << "\n";
    }
}
#define CHECK(expr) checkImpl(static_cast<bool>(expr), __FILE__, __LINE__, #expr)

struct SimulatedCrash : std::runtime_error {
    explicit SimulatedCrash(const std::string &where) : std::runtime_error("simulated crash at " + where) {}
};

std::string u8(const fs::path &p) { return p.u8string(); }

std::vector<unsigned char> sampleData(std::size_t size, unsigned seed = 0) {
    std::vector<unsigned char> data(size);
    unsigned x = 0x12345678u ^ seed;
    for (std::size_t i = 0; i < size; ++i) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        data[i] = static_cast<unsigned char>(x & 0xff);
    }
    return data;
}

void writeBytes(const fs::path &path, const std::vector<unsigned char> &data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
}

std::vector<unsigned char> readBytes(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<unsigned char>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

ModelDescriptor makeDescriptor(const std::string &id, const std::string &sha, uint64_t size, ModelType type = ModelType::Asr) {
    ModelDescriptor d;
    d.id = id; d.name = id; d.version = "test"; d.format = ModelFormat::Unknown; d.modelType = type;
    d.sha256 = sha; d.sizeBytes = size; d.source = "user"; d.description = "phase3 test";
    d.capabilities.supportsTranscription = (type == ModelType::Asr);
    return d;
}

struct Fixture {
    fs::path root;
    std::unique_ptr<SqliteModelRepository> repo;
    std::unique_ptr<LocalModelFileStore> store;
    std::unique_ptr<ModelFileService> service;

    explicit Fixture(const std::string &name) : root(fs::current_path() / fs::u8path("test-tmp-filestore-" + name)) {}
    ~Fixture() { close(); std::error_code ec; fs::remove_all(root, ec); }

    bool openFresh() {
        close();
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root / "models", ec);
        auto opened = SqliteModelRepository::open(u8(root / "models" / "registry" / "registry.db"));
        if (!opened.ok) { std::cerr << "repo open failed: " << opened.error.message << "\n"; return false; }
        repo = std::move(opened.value);
        store = std::make_unique<LocalModelFileStore>(u8(root / "models"));
        service = std::make_unique<ModelFileService>(*repo, *store);
        return true;
    }

    void reopen() {
        service.reset(); store.reset(); repo.reset();
        auto opened = SqliteModelRepository::open(u8(root / "models" / "registry" / "registry.db"));
        CHECK(opened.ok);
        if (!opened.ok) return;
        repo = std::move(opened.value);
        store = std::make_unique<LocalModelFileStore>(u8(root / "models"));
        service = std::make_unique<ModelFileService>(*repo, *store);
    }

    void close() { service.reset(); store.reset(); repo.reset(); }
    fs::path objectDir() const { return root / "models"; }
};

std::string shaOf(const std::vector<unsigned char> &data) { return sha256Hex(data.data(), data.size()); }

void testSha256Vectors() {
    CHECK(sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    std::string millionA(1000000, 'a');
    CHECK(sha256Hex(millionA) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    Sha256 h; h.update("a"); h.update("bc");
    CHECK(h.finalHex() == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    std::cout << "[ok] sha256 standard vectors\n";
}

void testContentAddressedImportSharedDeleteAndLease() {
    Fixture f("shared");
    CHECK(f.openFresh());
    if (!f.repo) return;
    const std::vector<unsigned char> data = sampleData(2 * 1024 * 1024 + 123);
    const std::string sha = shaOf(data);
    const fs::path source = f.root / "source-model.bin";
    writeBytes(source, data);

    const ModelDescriptor da = makeDescriptor("user-model-a", sha, data.size());
    auto ia = f.service->importFile(u8(source), da, "inst-a");
    CHECK(ia.ok && ia.value.integrity == ModelIntegrityStatus::Ready && ia.value.enabled && ia.value.origin == ModelOrigin::Imported);
    CHECK(ia.ok && ia.value.actualSha256 == sha && ia.value.actualSizeBytes == data.size());
    CHECK(ia.ok && ia.value.localPath == "objects/sha256/" + sha.substr(0, 2) + "/" + sha);
    CHECK(fs::is_regular_file(f.root / "models" / fs::u8path(ia.value.localPath)));
    CHECK(readBytes(f.root / "models" / fs::u8path(ia.value.localPath)) == data);
    CHECK(readBytes(source) == data);  // source is read-only
    CHECK(f.store->listObjectShas().ok && f.store->listObjectShas().value.size() == 1);
    CHECK(f.service->verifyObject(sha, data.size()).ok);
    CHECK(!f.service->verifyObject(sha, data.size() + 1).ok);

    // second descriptor shares the same SHA object: dedup, one physical object, two instances.
    const ModelDescriptor db = makeDescriptor("user-model-b", sha, data.size());
    auto ib = f.service->importFile(u8(source), db, "inst-b");
    CHECK(ib.ok && ib.value.integrity == ModelIntegrityStatus::Ready);
    CHECK(ib.ok && ib.value.localPath == ia.value.localPath);
    CHECK(f.store->listObjectShas().value.size() == 1);

    // Active lease must block deletion of a referenced instance.
    f.service->setLeaseProbe([](const std::string &instanceId, const std::string &) { return instanceId == "inst-a"; });
    auto blocked = f.service->deleteInstance("inst-a");
    CHECK(!blocked.ok && blocked.error.code == ModelErrorCode::ModelInUse);
    CHECK(f.repo->getInstance("inst-a").ok && f.repo->getInstance("inst-a").value.has_value());
    CHECK(f.store->objectExists(sha, data.size()).ok && f.store->objectExists(sha, data.size()).value);
    f.service->setLeaseProbe({});

    // Deleting shared instance A removes only its DB reference; object and B remain.
    CHECK(f.service->deleteInstance("inst-a").ok);
    CHECK(!f.repo->getInstance("inst-a").value.has_value());
    CHECK(f.repo->getInstance("inst-b").ok && f.repo->getInstance("inst-b").value.has_value());
    CHECK(f.store->objectExists(sha, data.size()).ok && f.store->objectExists(sha, data.size()).value);
    auto gcShared = f.service->collectGarbage();
    CHECK(gcShared.ok);
    CHECK(f.store->objectExists(sha, data.size()).ok && f.store->objectExists(sha, data.size()).value);
    CHECK(f.store->listObjectShas().value.size() == 1);

    // Deleting last reference quarantines object; GC purges it only after no refs.
    CHECK(f.service->deleteInstance("inst-b").ok);
    CHECK(!f.repo->getInstance("inst-b").value.has_value());
    CHECK(!f.store->objectExists(sha, data.size()).value);
    CHECK(f.store->listQuarantineRelative().ok && f.store->listQuarantineRelative().value.size() == 1);
    auto gc = f.service->collectGarbage();
    CHECK(gc.ok && gc.value >= 1);
    CHECK(f.store->listQuarantineRelative().ok && f.store->listQuarantineRelative().value.empty());
    CHECK(f.store->listObjectShas().value.empty());
    std::cout << "[ok] content-addressed import / dedupe / shared delete / lease gate / GC\n";
}

void testHashSizeErrorsAndConcurrentImport() {
    Fixture f("concurrent");
    CHECK(f.openFresh());
    if (!f.repo) return;
    const std::vector<unsigned char> data = sampleData(512 * 1024 + 17, 7);
    const std::string sha = shaOf(data);
    const fs::path source = f.root / "source.bin";
    writeBytes(source, data);

    ModelDescriptor badHash = makeDescriptor("bad-hash", std::string(64, '0'), data.size());
    auto bh = f.service->importFile(u8(source), badHash, "inst-badh");
    CHECK(!bh.ok && bh.error.code == ModelErrorCode::HashMismatch);
    CHECK(f.repo->listInstances().ok && f.repo->listInstances().value.empty());
    CHECK(f.store->listObjectShas().value.empty());
    ModelDescriptor badSize = makeDescriptor("bad-size", sha, data.size() + 1);
    auto bs = f.service->importFile(u8(source), badSize, "inst-bads");
    CHECK(!bs.ok && bs.error.code == ModelErrorCode::SizeMismatch);
    CHECK(f.repo->listInstances().value.empty() && f.store->listObjectShas().value.empty());

    // two concurrent import tasks with same source object / different descriptors must not corrupt/double-stage.
    ModelDescriptor d1 = makeDescriptor("concurrent-a", sha, data.size());
    ModelDescriptor d2 = makeDescriptor("concurrent-b", sha, data.size());
    Result<ModelInstance> r1 = Result<ModelInstance>::failure(ModelErrorCode::DatabaseError, "not run");
    Result<ModelInstance> r2 = Result<ModelInstance>::failure(ModelErrorCode::DatabaseError, "not run");
    std::thread t1([&]() { r1 = f.service->importFile(u8(source), d1, "inst-c1"); });
    std::thread t2([&]() { r2 = f.service->importFile(u8(source), d2, "inst-c2"); });
    t1.join(); t2.join();
    CHECK(r1.ok && r2.ok);
    CHECK(f.store->listObjectShas().ok && f.store->listObjectShas().value.size() == 1);
    CHECK(f.service->verifyObject(sha, data.size()).ok);
    auto insts = f.repo->listInstances();
    CHECK(insts.ok && insts.value.size() == 2);
    if (insts.ok && insts.value.size() == 2) {
        CHECK(insts.value[0].integrity == ModelIntegrityStatus::Ready && insts.value[1].integrity == ModelIntegrityStatus::Ready);
        CHECK(insts.value[0].localPath == insts.value[1].localPath);
    }
    // staging must be empty (both successful imports removed their staging via commit/dedup)
    std::size_t stagingCount = 0; std::error_code ec;
    if (fs::is_directory(f.root / "models" / "staging")) for (const auto &e : fs::directory_iterator(f.root / "models" / "staging")) { (void)e; ++stagingCount; }
    CHECK(stagingCount == 0);

    // External loss/tamper after DB commit: reconcile must demote READY → MISSING/CORRUPTED so it can never
    // be treated as usable by a future Resolver. Shared object means both instances are affected.
    if (insts.ok && insts.value.size() == 2) {
        std::error_code ec;
        CHECK(fs::remove(f.root / "models" / fs::u8path(insts.value[0].localPath), ec));
        auto reconciled = f.service->reconcileInstances();
        CHECK(reconciled.ok && reconciled.value >= 2);
        for (const auto &id : {std::string("inst-c1"), std::string("inst-c2")}) {
            auto after = f.repo->getInstance(id);
            CHECK(after.ok && after.value && after.value->integrity == ModelIntegrityStatus::Missing);
            CHECK(after.ok && after.value && !isModelUsableForInference(after.value->integrity, after.value->enabled));
        }
    }
    std::cout << "[ok] hash/size rejection + concurrent same-sha imports + external-loss reconcile\n";
}

void testOrphanGcLeaseGateAndPathSafety() {
    Fixture f("gc");
    CHECK(f.openFresh());
    if (!f.repo) return;
    const std::vector<unsigned char> data = sampleData(300 * 1024 + 5, 11);
    const std::string sha = shaOf(data);
    const fs::path source = f.root / "orphan-source.bin";
    writeBytes(source, data);
    auto staged = f.store->stageFile("orphan", u8(source));
    CHECK(staged.ok);
    CHECK(staged.ok && f.store->commitStaged(staged.value).ok);
    CHECK(f.store->listObjectShas().value.size() == 1);
    CHECK(f.repo->listInstances().value.empty());

    // A lease by object SHA blocks GC even though no instance references it.
    f.service->setLeaseProbe([&](const std::string &, const std::string &objectSha) { return objectSha == sha; });
    auto g1 = f.service->collectGarbage();
    CHECK(g1.ok && g1.value == 0);
    CHECK(f.store->objectExists(sha, data.size()).ok && f.store->objectExists(sha, data.size()).value);
    f.service->setLeaseProbe({});
    auto g2 = f.service->collectGarbage();
    CHECK(g2.ok && g2.value >= 1);
    CHECK(!f.store->objectExists(sha, data.size()).value);
    CHECK(f.store->listObjectShas().value.empty());
    CHECK(f.store->listQuarantineRelative().ok && f.store->listQuarantineRelative().value.empty());

    CHECK(!f.store->objectRelativePath("not-a-sha").ok);
    CHECK(!f.store->resolveRelative("../escape").ok);
    CHECK(!f.store->resolveRelative("/absolute").ok);
    CHECK(!f.store->stageFile("../bad", u8(source)).ok);
    CHECK(!f.store->stageFile("dir-source", u8(f.root)).ok);
    CHECK(!f.store->purgeQuarantine("../escape").ok);
    std::cout << "[ok] orphan GC lease gate + path safety\n";
}

void testCrashAtImportStagesAndRecovery() {
    // A) crash after IMPORT_STARTED: recovery marks FAILED and removes partial staging, no instance.
    {
        Fixture f("crash-start");
        CHECK(f.openFresh()); if (!f.repo) return;
        auto data = sampleData(300 * 1024 + 3, 1); auto sha = shaOf(data); auto src = f.root / "s.bin"; writeBytes(src, data);
        auto desc = makeDescriptor("crash-start-model", sha, data.size());
        ModelFileStoreFaults faults; faults.checkpoint = [](const std::string &s) { if (s == "import:after-start") throw SimulatedCrash(s); };
        try { auto r = f.service->importFile(u8(src), desc, "inst-crash-start", faults); CHECK(false); } catch (const SimulatedCrash &) {}
        auto ops = f.repo->listOperations(); CHECK(ops.ok && ops.value.size() == 1 && ops.value[0].stage == "IMPORT_STARTED");
        CHECK(f.repo->listInstances().value.empty());
        f.reopen(); if (!f.service) return;
        auto rec = f.service->recoverPendingOperations(); CHECK(rec.ok && rec.value >= 1);
        auto after = f.repo->getOperation(ops.value[0].opId); CHECK(after.ok && after.value && after.value->stage == "FAILED");
        CHECK(f.repo->listInstances().value.empty());
        CHECK(f.store->listObjectShas().value.empty());
    }
    // A2) crash after stageFile wrote/fsynced but before op.stagingPath was recorded: deterministic staging file must be cleaned.
    {
        Fixture f("crash-stage-write");
        CHECK(f.openFresh()); if (!f.repo) return;
        auto data = sampleData(350 * 1024 + 4, 6); auto sha = shaOf(data); auto src = f.root / "s.bin"; writeBytes(src, data);
        auto desc = makeDescriptor("crash-stage-write-model", sha, data.size());
        ModelFileStoreFaults faults; faults.checkpoint = [](const std::string &s) { if (s == "stage:after-write") throw SimulatedCrash(s); };
        try { auto r = f.service->importFile(u8(src), desc, "inst-crash-stage-write", faults); CHECK(false); } catch (const SimulatedCrash &) {}
        auto op = f.repo->listOperations().value.at(0);
        CHECK(op.stage == "IMPORT_STARTED" && op.stagingPath.empty());
        const fs::path stagedDerived = f.root / "models" / "staging" / ("import-" + std::to_string(op.opId) + ".part");
        CHECK(fs::is_regular_file(stagedDerived));
        CHECK(f.store->listObjectShas().value.empty());
        f.reopen(); if (!f.service) return;
        auto rec = f.service->recoverPendingOperations(); CHECK(rec.ok && rec.value >= 1);
        auto after = f.repo->getOperation(op.opId); CHECK(after.ok && after.value && after.value->stage == "FAILED");
        CHECK(!fs::exists(stagedDerived));
        CHECK(f.repo->listInstances().value.empty());
        CHECK(f.store->listObjectShas().value.empty());
    }
    // B) crash after staging (FILE_STAGED): staging valid, no object; recovery commits object and DB instance.
    {
        Fixture f("crash-staged");
        CHECK(f.openFresh()); if (!f.repo) return;
        auto data = sampleData(400 * 1024 + 9, 2); auto sha = shaOf(data); auto src = f.root / "s.bin"; writeBytes(src, data);
        auto desc = makeDescriptor("crash-staged-model", sha, data.size());
        ModelFileStoreFaults faults; faults.checkpoint = [](const std::string &s) { if (s == "import:before-object-commit") throw SimulatedCrash(s); };
        try { auto r = f.service->importFile(u8(src), desc, "inst-crash-staged", faults); CHECK(false); } catch (const SimulatedCrash &) {}
        auto op = f.repo->listOperations().value.at(0);
        CHECK(op.stage == "FILE_STAGED" && !op.stagingPath.empty());
        CHECK(fs::is_regular_file(f.root / "models" / fs::u8path(op.stagingPath)));
        CHECK(f.repo->listInstances().value.empty());
        f.reopen(); if (!f.service) return;
        auto rec = f.service->recoverPendingOperations(); CHECK(rec.ok && rec.value >= 1);
        auto after = f.repo->getOperation(op.opId); CHECK(after.ok && after.value && after.value->stage == "DB_COMMITTED");
        auto inst = f.repo->getInstance("inst-crash-staged"); CHECK(inst.ok && inst.value && inst.value->integrity == ModelIntegrityStatus::Ready);
        CHECK(f.service->verifyObject(sha, data.size()).ok);
        CHECK(!fs::exists(f.root / "models" / fs::u8path(op.stagingPath)));
        std::error_code ec; std::size_t stagingCount = 0;
        if (fs::is_directory(f.root / "models" / "staging")) for (const auto &e : fs::directory_iterator(f.root / "models" / "staging")) { (void)e; ++stagingCount; }
        CHECK(stagingCount == 0);
    }
    // C) crash after object committed but before DB commit: GC must not collect pending object; recovery must commit instance.
    {
        Fixture f("crash-committed");
        CHECK(f.openFresh()); if (!f.repo) return;
        auto data = sampleData(500 * 1024 + 1, 3); auto sha = shaOf(data); auto src = f.root / "s.bin"; writeBytes(src, data);
        auto desc = makeDescriptor("crash-committed-model", sha, data.size());
        ModelFileStoreFaults faults; faults.checkpoint = [](const std::string &s) { if (s == "import:after-file-commit") throw SimulatedCrash(s); };
        try { auto r = f.service->importFile(u8(src), desc, "inst-crash-committed", faults); CHECK(false); } catch (const SimulatedCrash &) {}
        auto op = f.repo->listOperations().value.at(0);
        CHECK(op.stage == "FILE_COMMITTED");
        CHECK(f.store->objectExists(sha, data.size()).ok && f.store->objectExists(sha, data.size()).value);
        CHECK(f.repo->listInstances().value.empty());
        f.reopen(); if (!f.service) return;
        auto gcBefore = f.service->collectGarbage(); CHECK(gcBefore.ok && gcBefore.value == 0);  // pending op protects orphan object
        CHECK(f.store->objectExists(sha, data.size()).ok && f.store->objectExists(sha, data.size()).value);
        auto rec = f.service->recoverPendingOperations(); CHECK(rec.ok && rec.value >= 1);
        auto after = f.repo->getOperation(op.opId); CHECK(after.ok && after.value && after.value->stage == "DB_COMMITTED");
        auto inst = f.repo->getInstance("inst-crash-committed"); CHECK(inst.ok && inst.value && inst.value->integrity == ModelIntegrityStatus::Ready);
        CHECK(f.service->verifyObject(sha, data.size()).ok);
    }
    // D) crash in delete after quarantine: GC must not purge pending quarantine; recovery completes DB delete; then GC purges.
    {
        Fixture f("crash-delete");
        CHECK(f.openFresh()); if (!f.repo) return;
        auto data = sampleData(600 * 1024 + 7, 4); auto sha = shaOf(data); auto src = f.root / "s.bin"; writeBytes(src, data);
        auto desc = makeDescriptor("crash-delete-model", sha, data.size());
        CHECK(f.service->importFile(u8(src), desc, "inst-crash-delete").ok);
        ModelFileStoreFaults faults; faults.checkpoint = [](const std::string &s) { if (s == "delete:after-quarantine") throw SimulatedCrash(s); };
        try { auto r = f.service->deleteInstance("inst-crash-delete", faults); CHECK(false); } catch (const SimulatedCrash &) {}
        auto op = f.repo->listOperations().value.back();
        CHECK(op.opType == "DELETE" && op.stage == "FILE_QUARANTINED");
        CHECK(!f.store->objectExists(sha, data.size()).value);
        CHECK(f.store->listQuarantineRelative().value.size() == 1);
        f.reopen(); if (!f.service) return;
        auto gcBefore = f.service->collectGarbage(); CHECK(gcBefore.ok && gcBefore.value == 0);  // pending quarantine protected
        CHECK(f.store->listQuarantineRelative().value.size() == 1);
        auto rec = f.service->recoverPendingOperations(); CHECK(rec.ok && rec.value >= 1);
        auto after = f.repo->getOperation(op.opId); CHECK(after.ok && after.value && after.value->stage == "DB_DELETED");
        CHECK(!f.repo->getInstance("inst-crash-delete").value.has_value());
        auto gcAfter = f.service->collectGarbage(); CHECK(gcAfter.ok && gcAfter.value >= 1);
        CHECK(f.store->listQuarantineRelative().value.empty());
    }
    // E) crash in delete after journal start before quarantine: recovery marks FAILED, original instance remains usable.
    {
        Fixture f("crash-delete-start");
        CHECK(f.openFresh()); if (!f.repo) return;
        auto data = sampleData(200 * 1024 + 2, 5); auto sha = shaOf(data); auto src = f.root / "s.bin"; writeBytes(src, data);
        auto desc = makeDescriptor("crash-delete-start-model", sha, data.size());
        CHECK(f.service->importFile(u8(src), desc, "inst-del-start").ok);
        ModelFileStoreFaults faults; faults.checkpoint = [](const std::string &s) { if (s == "delete:after-start") throw SimulatedCrash(s); };
        try { auto r = f.service->deleteInstance("inst-del-start", faults); CHECK(false); } catch (const SimulatedCrash &) {}
        auto op = f.repo->listOperations().value.back(); CHECK(op.opType == "DELETE" && op.stage == "DELETE_STARTED");
        CHECK(f.repo->getInstance("inst-del-start").ok && f.repo->getInstance("inst-del-start").value.has_value());
        CHECK(f.store->objectExists(sha, data.size()).ok && f.store->objectExists(sha, data.size()).value);
        f.reopen(); if (!f.service) return;
        auto rec = f.service->recoverPendingOperations(); CHECK(rec.ok && rec.value >= 1);
        auto after = f.repo->getOperation(op.opId); CHECK(after.ok && after.value && after.value->stage == "FAILED");
        CHECK(f.repo->getInstance("inst-del-start").ok && f.repo->getInstance("inst-del-start").value && f.repo->getInstance("inst-del-start").value->integrity == ModelIntegrityStatus::Ready);
        CHECK(f.store->objectExists(sha, data.size()).ok && f.store->objectExists(sha, data.size()).value);
        CHECK(f.service->deleteInstance("inst-del-start").ok);  // retry after recovery succeeds
    }
    // F) crash between object rename-to-quarantine and journal FILE_QUARANTINED update: recovery must detect
    //    quarantine target, finish DB delete (not leave a READY instance pointing at a missing object).
    {
        Fixture f("crash-quarantine-move");
        CHECK(f.openFresh()); if (!f.repo) return;
        auto data = sampleData(260 * 1024 + 8, 7); auto sha = shaOf(data); auto src = f.root / "s.bin"; writeBytes(src, data);
        auto desc = makeDescriptor("crash-quarantine-move-model", sha, data.size());
        CHECK(f.service->importFile(u8(src), desc, "inst-qmove").ok);
        ModelFileStoreFaults faults; faults.checkpoint = [](const std::string &s) { if (s == "quarantine:after-move") throw SimulatedCrash(s); };
        try { auto r = f.service->deleteInstance("inst-qmove", faults); CHECK(false); } catch (const SimulatedCrash &) {}
        auto op = f.repo->listOperations().value.back();
        CHECK(op.opType == "DELETE" && op.stage == "DELETE_STARTED");
        CHECK(f.repo->getInstance("inst-qmove").ok && f.repo->getInstance("inst-qmove").value.has_value());
        CHECK(!f.store->objectExists(sha, data.size()).value);
        CHECK(f.store->listQuarantineRelative().value.size() == 1);
        f.reopen(); if (!f.service) return;
        auto rec = f.service->recoverPendingOperations(); CHECK(rec.ok && rec.value >= 1);
        auto after = f.repo->getOperation(op.opId); CHECK(after.ok && after.value && after.value->stage == "DB_DELETED");
        CHECK(!f.repo->getInstance("inst-qmove").value.has_value());
        CHECK(f.store->listQuarantineRelative().value.size() == 1);  // still there until GC
        CHECK(f.service->collectGarbage().ok);
        CHECK(f.store->listQuarantineRelative().value.empty());
    }
    std::cout << "[ok] crash import/delete journal recovery (start/staged/committed/quarantined)\n";
}

void testLifecycleConcurrencyAndTransactionLock() {
    // 确定性 GC-vs-import：GC 在扫描引用后持锁暂停；import 必须等待，不能插进扫描与隔离之间。
    {
        Fixture f("race-gc-import");
        CHECK(f.openFresh()); if (!f.repo) return;
        const auto data = sampleData(333 * 1024 + 11, 23);
        const std::string sha = shaOf(data);
        const fs::path src = f.root / "race-gc.bin"; writeBytes(src, data);
        const auto desc = makeDescriptor("race-gc-model", sha, data.size());
        // 第二个 Store/Service 指向同一 root：锁按 canonical root 在实例间共享。
        LocalModelFileStore store2(f.store->modelsRoot());
        ModelFileService service2(*f.repo, store2);
        std::atomic<bool> gcEntered{false}, allowGc{false}, importDone{false}, importAttempted{false}, importAcquired{false};
        bool gcOk = false, importOk = false; std::string importError;
        ModelFileStoreFaults gcFaults;
        gcFaults.checkpoint = [&](const std::string &s) {
            if (s == "gc:after-reference-scan") {
                gcEntered.store(true);
                while (!allowGc.load()) std::this_thread::yield();
            }
        };
        std::thread gcThread([&]() { gcOk = service2.collectGarbage(gcFaults).ok; });
        CHECK(waitForFlag(gcEntered));
        ModelFileStoreFaults importFaults;
        importFaults.checkpoint = [&](const std::string &s) {
            if (s == "import:before-lock") importAttempted.store(true);
            if (s == "import:after-lock") importAcquired.store(true);
        };
        std::atomic<bool> contention{false};
        f.service->setLockObserver([&](const std::string &event) { if (event == "lock:contention") contention.store(true); });
        std::thread importThread([&]() {
            auto r = f.service->importFile(u8(src), desc, "inst-race-gc", importFaults);
            importOk = r.ok; if (!r.ok) importError = r.error.message; importDone.store(true);
        });
        // 显式事件同步：等待真实 OS 锁竞争事件 + before-lock，再断言未取得锁。
        CHECK(waitForFlag(importAttempted));
        CHECK(waitForFlag(contention));
        CHECK(!importAcquired.load());
        CHECK(!importDone.load());  // 没有共享锁时 import 会在 GC 暂停期间完成
        allowGc.store(true);
        gcThread.join(); importThread.join();
        CHECK(importAcquired.load());
        CHECK(contention.load());
        CHECK(gcOk); CHECK(importOk);
        f.service->setLockObserver({});
        if (!importOk) std::cerr << "[race-gc] import error: " << importError << "\n";
        auto inst = f.repo->getInstance("inst-race-gc");
        CHECK(inst.ok && inst.value && inst.value->integrity == ModelIntegrityStatus::Ready);
        CHECK(f.store->objectExists(sha, data.size()).ok && f.store->objectExists(sha, data.size()).value);
        CHECK(f.store->listObjectShas().ok && f.store->listObjectShas().value.size() == 1);
    }
    // 确定性 delete-vs-import：delete 在 journal start 后持锁暂停；同 SHA 的 import 不得复用即将被隔离的对象。
    {
        Fixture f("race-delete-import");
        CHECK(f.openFresh()); if (!f.repo) return;
        const auto data = sampleData(344 * 1024 + 13, 29);
        const std::string sha = shaOf(data);
        const fs::path src = f.root / "race-delete.bin"; writeBytes(src, data);
        const auto oldDesc = makeDescriptor("race-old", sha, data.size());
        CHECK(f.service->importFile(u8(src), oldDesc, "inst-race-old").ok);
        std::atomic<bool> deletePaused{false}, allowDelete{false}, importDone{false}, importAttempted{false}, importAcquired{false};
        bool deleteOk = false, importOk = false;
        ModelFileStoreFaults deleteFaults;
        deleteFaults.checkpoint = [&](const std::string &s) {
            if (s == "delete:after-start") {
                deletePaused.store(true);
                while (!allowDelete.load()) std::this_thread::yield();
            }
        };
        std::thread deleteThread([&]() { deleteOk = f.service->deleteInstance("inst-race-old", deleteFaults).ok; });
        CHECK(waitForFlag(deletePaused));
        const auto newDesc = makeDescriptor("race-new", sha, data.size());
        ModelFileStoreFaults importFaults;
        importFaults.checkpoint = [&](const std::string &s) {
            if (s == "import:before-lock") importAttempted.store(true);
            if (s == "import:after-lock") importAcquired.store(true);
        };
        std::atomic<bool> contention{false};
        f.service->setLockObserver([&](const std::string &event) { if (event == "lock:contention") contention.store(true); });
        std::thread importThread([&]() {
            importOk = f.service->importFile(u8(src), newDesc, "inst-race-new", importFaults).ok;
            importDone.store(true);
        });
        CHECK(waitForFlag(importAttempted));
        CHECK(waitForFlag(contention));
        CHECK(!importAcquired.load());
        CHECK(!importDone.load());
        allowDelete.store(true);
        deleteThread.join(); importThread.join();
        CHECK(importAcquired.load());
        CHECK(contention.load());
        CHECK(deleteOk); CHECK(importOk);
        f.service->setLockObserver({});
        CHECK(!f.repo->getInstance("inst-race-old").value.has_value());
        auto inst = f.repo->getInstance("inst-race-new");
        CHECK(inst.ok && inst.value && inst.value->integrity == ModelIntegrityStatus::Ready);
        CHECK(f.store->objectExists(sha, data.size()).ok && f.store->objectExists(sha, data.size()).value);
        CHECK(f.store->listObjectShas().ok && f.store->listObjectShas().value.size() == 1);
        CHECK(f.store->listQuarantineRelative().ok && f.store->listQuarantineRelative().value.size() == 1);
        CHECK(f.service->collectGarbage().ok);
        CHECK(f.store->listQuarantineRelative().value.empty());
    }
    // 两个 GC 与两个 import 并发（同 root 共享锁）必须全部成功且不损坏对象。
    {
        Fixture f("race-gc-gc");
        CHECK(f.openFresh()); if (!f.repo) return;
        LocalModelFileStore store2(f.store->modelsRoot());
        ModelFileService service2(*f.repo, store2);
        auto data1 = sampleData(200 * 1024 + 3, 31); auto data2 = sampleData(240 * 1024 + 5, 37);
        auto src1 = f.root / "a.bin"; auto src2 = f.root / "b.bin"; writeBytes(src1, data1); writeBytes(src2, data2);
        bool g1 = false, g2 = false, i1 = false, i2 = false;
        std::thread tg1([&]() { g1 = f.service->collectGarbage().ok; });
        std::thread tg2([&]() { g2 = service2.collectGarbage().ok; });
        std::thread ti1([&]() { i1 = f.service->importFile(u8(src1), makeDescriptor("race-gc-gc-a", shaOf(data1), data1.size()), "inst-gg-a").ok; });
        std::thread ti2([&]() { i2 = f.service->importFile(u8(src2), makeDescriptor("race-gc-gc-b", shaOf(data2), data2.size()), "inst-gg-b").ok; });
        tg1.join(); tg2.join(); ti1.join(); ti2.join();
        CHECK(g1 && g2 && i1 && i2);
        CHECK(f.repo->getInstance("inst-gg-a").ok && f.repo->getInstance("inst-gg-a").value.has_value());
        CHECK(f.repo->getInstance("inst-gg-b").ok && f.repo->getInstance("inst-gg-b").value.has_value());
        CHECK(f.store->objectExists(shaOf(data1), data1.size()).ok && f.store->objectExists(shaOf(data1), data1.size()).value);
        CHECK(f.store->objectExists(shaOf(data2), data2.size()).ok && f.store->objectExists(shaOf(data2), data2.size()).value);
    }
    std::cout << "[ok] deterministic GC/import + delete/import lifecycle races, shared lock across Store instances, GC/GC + import/import\n";
}

ModelInstance makeReadyInstance(const ModelDescriptor &d, const std::string &instanceId) {
    ModelInstance inst;
    inst.instanceId = instanceId;
    inst.modelId = d.id;
    inst.localPath = "objects/sha256/" + d.sha256.substr(0, 2) + "/" + d.sha256;
    inst.actualSizeBytes = d.sizeBytes;
    inst.actualSha256 = d.sha256;
    inst.integrity = ModelIntegrityStatus::Ready;
    inst.enabled = true;
    inst.origin = ModelOrigin::Imported;
    inst.importedAt = 1000;
    inst.lastVerifiedAt = 1000;
    return inst;
}

void testRepositoryOperationInvariants() {
    Fixture f("repo-invariants");
    CHECK(f.openFresh()); if (!f.repo) return;
    const std::string sha = std::string(64, 'a');
    const ModelDescriptor desc = makeDescriptor("atomic-model", sha, 4096);
    const ModelInstance inst = makeReadyInstance(desc, "atomic-new");
    auto putOp = [&](const std::string &type, const std::string &stage, const std::string &instanceId, const std::string &modelId, const std::string &objectSha) {
        ModelOperation op;
        op.opType = type; op.stage = stage; op.instanceId = instanceId; op.modelId = modelId;
        op.objectSha256 = objectSha; op.payloadJson = "{}";
        return f.repo->insertOperation(op);
    };
    auto o1 = putOp("IMPORT", "FILE_COMMITTED", "atomic-new", "atomic-model", sha);
    CHECK(o1.ok);
    auto rWrongId = f.repo->commitImportOperation(desc, inst, o1.value + 9999);
    CHECK(!rWrongId.ok && rWrongId.error.code == ModelErrorCode::NotFound);
    auto oType = putOp("DELETE", "FILE_COMMITTED", "atomic-new", "atomic-model", sha); CHECK(oType.ok);
    auto rType = f.repo->commitImportOperation(desc, inst, oType.value);
    CHECK(!rType.ok && rType.error.code == ModelErrorCode::InvalidState);
    auto oStage = putOp("IMPORT", "IMPORT_STARTED", "atomic-new", "atomic-model", sha); CHECK(oStage.ok);
    auto rStage = f.repo->commitImportOperation(desc, inst, oStage.value);
    CHECK(!rStage.ok && rStage.error.code == ModelErrorCode::InvalidState);
    auto oInst = putOp("IMPORT", "FILE_COMMITTED", "wrong-instance", "atomic-model", sha); CHECK(oInst.ok);
    auto rInst = f.repo->commitImportOperation(desc, inst, oInst.value);
    CHECK(!rInst.ok && rInst.error.code == ModelErrorCode::InvalidMetadata);
    auto oModel = putOp("IMPORT", "FILE_COMMITTED", "atomic-new", "wrong-model", sha); CHECK(oModel.ok);
    auto rModel = f.repo->commitImportOperation(desc, inst, oModel.value);
    CHECK(!rModel.ok && rModel.error.code == ModelErrorCode::InvalidMetadata);
    auto oSha = putOp("IMPORT", "FILE_COMMITTED", "atomic-new", "atomic-model", std::string(64, 'b')); CHECK(oSha.ok);
    auto rSha = f.repo->commitImportOperation(desc, inst, oSha.value);
    CHECK(!rSha.ok && rSha.error.code == ModelErrorCode::InvalidMetadata);
    auto oGood = putOp("IMPORT", "FILE_COMMITTED", "atomic-new", "atomic-model", sha); CHECK(oGood.ok);
    auto instWrongModel = inst; instWrongModel.modelId = "other-model";
    auto rInstModel = f.repo->commitImportOperation(desc, instWrongModel, oGood.value);
    CHECK(!rInstModel.ok && rInstModel.error.code == ModelErrorCode::InvalidMetadata);
    // 被拒绝的调用不写 descriptor/instance，不改变 op stage。
    CHECK(!f.repo->getDescriptor("atomic-model").ok || !f.repo->getDescriptor("atomic-model").value.has_value());
    CHECK(!f.repo->getInstance("atomic-new").ok || !f.repo->getInstance("atomic-new").value.has_value());
    auto still = f.repo->getOperation(oGood.value); CHECK(still.ok && still.value && still.value->stage == "FILE_COMMITTED");
    CHECK(f.repo->commitImportOperation(desc, inst, oGood.value).ok);
    auto afterImport = f.repo->getOperation(oGood.value); CHECK(afterImport.ok && afterImport.value && afterImport.value->stage == "DB_COMMITTED");
    CHECK(f.repo->getInstance("atomic-new").ok && f.repo->getInstance("atomic-new").value.has_value());

    auto rMissing = f.repo->finishDeleteOperation(oGood.value + 9999, "atomic-new");
    CHECK(!rMissing.ok && rMissing.error.code == ModelErrorCode::NotFound);
    auto dType = putOp("IMPORT", "DELETE_STARTED", "atomic-new", "atomic-model", sha); CHECK(dType.ok);
    auto rDType = f.repo->finishDeleteOperation(dType.value, "atomic-new");
    CHECK(!rDType.ok && rDType.error.code == ModelErrorCode::InvalidState);
    CHECK(f.repo->getInstance("atomic-new").value.has_value());
    auto dStage = putOp("DELETE", "IMPORT_STARTED", "atomic-new", "atomic-model", sha); CHECK(dStage.ok);
    auto rDStage = f.repo->finishDeleteOperation(dStage.value, "atomic-new");
    CHECK(!rDStage.ok && rDStage.error.code == ModelErrorCode::InvalidState);
    CHECK(f.repo->getInstance("atomic-new").value.has_value());
    auto dInst = putOp("DELETE", "DELETE_STARTED", "other-instance", "atomic-model", sha); CHECK(dInst.ok);
    auto rDInst = f.repo->finishDeleteOperation(dInst.value, "atomic-new");
    CHECK(!rDInst.ok && rDInst.error.code == ModelErrorCode::InvalidMetadata);
    CHECK(f.repo->getInstance("atomic-new").value.has_value());
    auto dSha = putOp("DELETE", "DELETE_STARTED", "atomic-new", "atomic-model", std::string(64, 'c')); CHECK(dSha.ok);
    auto rDSha = f.repo->finishDeleteOperation(dSha.value, "atomic-new");
    CHECK(!rDSha.ok && rDSha.error.code == ModelErrorCode::InvalidMetadata);
    CHECK(f.repo->getInstance("atomic-new").value.has_value());
    auto dModel = putOp("DELETE", "DELETE_STARTED", "atomic-new", "wrong-model", sha); CHECK(dModel.ok);
    auto rDModel = f.repo->finishDeleteOperation(dModel.value, "atomic-new");
    CHECK(!rDModel.ok && rDModel.error.code == ModelErrorCode::InvalidMetadata);
    CHECK(f.repo->getInstance("atomic-new").value.has_value());
    auto dQPath = putOp("DELETE", "FILE_QUARANTINED", "atomic-new", "atomic-model", sha);
    CHECK(dQPath.ok);
    {
        auto opResult = f.repo->getOperation(dQPath.value);
        CHECK(opResult.ok && opResult.value.has_value());
        if (opResult.ok && opResult.value) {
            auto op = *opResult.value; op.quarantinePath = "quarantine/../escape.bin"; op.updatedAt = 2000;
            CHECK(f.repo->updateOperation(op).ok);
        }
    }
    auto rDQPath = f.repo->finishDeleteOperation(dQPath.value, "atomic-new");
    CHECK(!rDQPath.ok && rDQPath.error.code == ModelErrorCode::InvalidMetadata);
    CHECK(f.repo->getInstance("atomic-new").value.has_value());
    auto dGood = putOp("DELETE", "DELETE_STARTED", "atomic-new", "atomic-model", sha); CHECK(dGood.ok);
    CHECK(f.repo->finishDeleteOperation(dGood.value, "atomic-new").ok);
    auto afterDelete = f.repo->getOperation(dGood.value); CHECK(afterDelete.ok && afterDelete.value && afterDelete.value->stage == "DB_DELETED");
    CHECK(!f.repo->getInstance("atomic-new").value.has_value());
    std::cout << "[ok] repository atomic operation identity invariants (wrong opId/type/stage/instance/model/objectSha/quarantinePath)\n";
}

bool createDirSymlinkOrSkip(const fs::path &target, const fs::path &link, const char *what) {
    std::error_code ec;
    fs::create_directory_symlink(target, link, ec);
    if (ec) {
#ifdef _WIN32
        // 先尝试 Windows 10+ Developer Mode 允许的非提权符号链接 API（ALLOW_UNPRIVILEGED_CREATE=0x2）。
        if (CreateSymbolicLinkW(link.c_str(), target.c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY | 0x2u) != 0) {
            std::cout << "[symlink] " << what << ": created unprivileged Windows directory symlink for test\n";
            return true;
        }
        // Windows 普通权限通常不能创建 symlink，但 junction（目录 reparse point）无需管理员权限；
        // 使用 junction 让 Windows 本机/CI 也能实际覆盖目录 reparse point 攻击路径。
        const std::string command = "cmd /c mklink /J \"" + link.u8string() + "\" \"" + target.u8string() + "\" >nul 2>nul";
        if (std::system(command.c_str()) == 0 && fs::exists(link)) {
            std::cout << "[junction] " << what << ": created Windows junction for reparse-point test\n";
            return true;
        }
#endif
        std::cout << "[skip] " << what << ": symlink creation not permitted (" << ec.message() << ")\n"; return false;
    }
    return true;
}

bool createFileSymlinkOrSkip(const fs::path &target, const fs::path &link, const char *what) {
    std::error_code ec;
    fs::create_symlink(target, link, ec);
    if (ec) {
#ifdef _WIN32
        if (CreateSymbolicLinkW(link.c_str(), target.c_str(), 0x2u) != 0) {
            std::cout << "[symlink] " << what << ": created unprivileged Windows file symlink for test\n";
            return true;
        }
        const std::string command = "cmd /c mklink \"" + link.u8string() + "\" \"" + target.u8string() + "\" >nul 2>nul";
        if (std::system(command.c_str()) == 0 && fs::exists(link)) {
            std::cout << "[symlink] " << what << ": created Windows file symlink for test\n";
            return true;
        }
#endif
        std::cout << "[skip] " << what << ": file symlink creation not permitted (" << ec.message() << ")\n"; return false;
    }
    return true;
}

void testSymlinkAndDirectorySafety() {
    // 1) 恶意 staging 目录 symlink：import 必须失败，不能向外部目标写任何文件。
    {
        Fixture f("symlink-staging-dir");
        CHECK(f.openFresh()); if (!f.repo) return;
        const auto data = sampleData(64 * 1024 + 1, 41); const auto src = f.root / "s.bin"; writeBytes(src, data);
        const auto outside = f.root / "outside-staging"; std::error_code ec; fs::create_directories(outside, ec);
        if (createDirSymlinkOrSkip(outside, f.root / "models" / "staging", "staging dir symlink")) {
            auto r = f.service->importFile(u8(src), makeDescriptor("sym-staging", shaOf(data), data.size()), "inst-sym-staging");
            CHECK(!r.ok);
            CHECK(fs::is_empty(outside));
            CHECK(!f.repo->getInstance("inst-sym-staging").value.has_value());
            CHECK(f.store->listObjectShas().value.empty());
        }
    }
    // 2) 恶意 staging 目标 symlink：不得跟随/截断外部 victim；import 自己创建文件并成功。
    {
        Fixture f("symlink-staging-target");
        CHECK(f.openFresh()); if (!f.repo) return;
        const auto data = sampleData(64 * 1024 + 2, 43); const auto src = f.root / "s.bin"; writeBytes(src, data);
        const auto victim = f.root / "victim.txt"; const std::string sentinel = "EXTERNAL-VICTIM-MUST-NOT-BE-TOUCHED";
        writeBytes(victim, std::vector<unsigned char>(sentinel.begin(), sentinel.end()));
        std::error_code ec; fs::create_directories(f.root / "models" / "staging", ec);
        const auto targetLink = f.root / "models" / "staging" / "import-1.part";
        if (createFileSymlinkOrSkip(victim, targetLink, "staging target symlink")) {
            auto r = f.service->importFile(u8(src), makeDescriptor("sym-target", shaOf(data), data.size()), "inst-sym-target");
            CHECK(r.ok);
            CHECK(readBytes(victim) == std::vector<unsigned char>(sentinel.begin(), sentinel.end()));
            CHECK(!fs::is_symlink(targetLink));
            CHECK(!fs::exists(targetLink));
        }
    }
    // 3) 恶意 object 目标 symlink：提交必须拒绝，绝不覆盖外部 victim。
    {
        Fixture f("symlink-object-target");
        CHECK(f.openFresh()); if (!f.repo) return;
        const auto data = sampleData(64 * 1024 + 3, 47); const auto src = f.root / "s.bin"; writeBytes(src, data);
        const std::string sha = shaOf(data);
        const auto victim = f.root / "victim-object.txt"; const std::string sentinel = "EXTERNAL-OBJECT-VICTIM";
        writeBytes(victim, std::vector<unsigned char>(sentinel.begin(), sentinel.end()));
        const auto bucket = f.root / "models" / "objects" / "sha256" / sha.substr(0, 2); std::error_code ec; fs::create_directories(bucket, ec);
        const auto linkPath = bucket / sha;
        if (createFileSymlinkOrSkip(victim, linkPath, "object target symlink")) {
            auto r = f.service->importFile(u8(src), makeDescriptor("sym-object", sha, data.size()), "inst-sym-object");
            CHECK(!r.ok);
            CHECK(readBytes(victim) == std::vector<unsigned char>(sentinel.begin(), sentinel.end()));
            CHECK(!f.repo->getInstance("inst-sym-object").value.has_value());
            CHECK(fs::is_symlink(linkPath));
            CHECK(f.store->listObjectShas().ok && f.store->listObjectShas().value.empty());
        }
    }
    // 4) 恶意 quarantine 目录 symlink：最后引用删除必须失败，instance/object 原样保留，外部目录为空。
    {
        Fixture f("symlink-quarantine-dir");
        CHECK(f.openFresh()); if (!f.repo) return;
        const auto data = sampleData(64 * 1024 + 4, 53); const auto src = f.root / "s.bin"; writeBytes(src, data);
        const std::string sha = shaOf(data);
        CHECK(f.service->importFile(u8(src), makeDescriptor("sym-quarantine", sha, data.size()), "inst-sym-q").ok);
        const auto outside = f.root / "outside-quarantine"; std::error_code ec; fs::create_directories(outside, ec);
        fs::remove_all(f.root / "models" / "quarantine", ec);
        if (createDirSymlinkOrSkip(outside, f.root / "models" / "quarantine", "quarantine dir symlink")) {
            auto r = f.service->deleteInstance("inst-sym-q");
            CHECK(!r.ok);
            auto inst = f.repo->getInstance("inst-sym-q"); CHECK(inst.ok && inst.value && inst.value->integrity == ModelIntegrityStatus::Ready);
            CHECK(f.store->objectExists(sha, data.size()).ok && f.store->objectExists(sha, data.size()).value);
            CHECK(fs::is_empty(outside));
        }
    }
    std::cout << "[ok] symlink/directory safety (staging dir, staging target, object target, quarantine dir)\n";
}

// 真实子进程启动（不经过 shell 引号解析）：Windows _spawnv / POSIX fork+execv。
int runChildProcess(const std::string &executable, const std::vector<std::string> &args) {
#ifdef _WIN32
    std::vector<const char *> argv;
    argv.push_back(executable.c_str());
    for (const auto &a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    return _spawnv(_P_WAIT, executable.c_str(), argv.data());
#else
    const pid_t pid = ::fork();
    if (pid == 0) {
        std::vector<char *> argv;
        argv.push_back(const_cast<char *>(executable.c_str()));
        for (const auto &a : args) argv.push_back(const_cast<char *>(a.c_str()));
        argv.push_back(nullptr);
        ::execv(executable.c_str(), argv.data());
        ::_exit(127);
    }
    if (pid < 0) return -1;
    int status = 0;
    if (::waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
#endif
}

void testLockPathSymlinkSafety() {
    // P0: .locks 目录本身为 symlink/junction 时必须拒绝取得锁，不能把 store.lock 创建到外部目录。
    {
        Fixture f("lock-dir-symlink");
        CHECK(f.openFresh()); if (!f.repo) return;
        const auto outside = f.root / "outside-locks"; std::error_code ec; fs::create_directories(outside, ec);
        if (createDirSymlinkOrSkip(outside, f.root / "models" / ".locks", ".locks dir symlink/junction")) {
            LocalModelFileStore store(f.store->modelsRoot());
            auto tx = store.beginExclusiveTransaction();
            CHECK(!tx.ok);
            CHECK(fs::is_empty(outside));
            CHECK(!fs::exists(outside / "store.lock"));
        }
    }
    // P0: store.lock 本身为 symlink 时拒绝；无 symlink 权限时验证非普通文件（目录）同样被拒绝。
    {
        Fixture f("lock-file-symlink");
        CHECK(f.openFresh()); if (!f.repo) return;
        const auto lockDir = f.root / "models" / ".locks"; std::error_code ec; fs::create_directories(lockDir, ec);
        const auto victim = f.root / "victim-lock.txt";
        const std::vector<unsigned char> sentinel = {'V', 'I', 'C', 'T', 'I', 'M', '-', 'L', 'O', 'C', 'K'};
        writeBytes(victim, sentinel);
        const auto linkPath = lockDir / "store.lock";
        if (createFileSymlinkOrSkip(victim, linkPath, "store.lock symlink")) {
            LocalModelFileStore store(f.store->modelsRoot());
            auto tx = store.beginExclusiveTransaction();
            CHECK(!tx.ok);
            CHECK(readBytes(victim) == sentinel);
            CHECK(fs::is_symlink(linkPath));
        } else {
            fs::remove_all(linkPath, ec);
            fs::create_directory(linkPath, ec);
            LocalModelFileStore store(f.store->modelsRoot());
            auto tx = store.beginExclusiveTransaction();
            CHECK(!tx.ok);
            CHECK(fs::is_directory(linkPath));
        }
    }
    // `.locks` 是普通文件而非目录时也必须失败。
    {
        Fixture f("lock-path-not-dir");
        CHECK(f.openFresh()); if (!f.repo) return;
        writeBytes(f.root / "models" / ".locks", {'x'});
        LocalModelFileStore store(f.store->modelsRoot());
        auto tx = store.beginExclusiveTransaction();
        CHECK(!tx.ok);
    }
    std::cout << "[ok] lock path safety (.locks symlink/junction, store.lock symlink/non-regular, .locks not directory)\n";
}

void testCrossProcessStoreLock() {
    Fixture f("cross-process-lock");
    CHECK(f.openFresh()); if (!f.repo) return;
    if (gSelfPath.empty()) { std::cout << "[skip] cross-process lock: executable path unavailable\n"; return; }
    const auto data = sampleData(180 * 1024 + 7, 59);
    const std::string sha = shaOf(data);
    const fs::path src = f.root / "cross.bin"; writeBytes(src, data);
    const auto desc = makeDescriptor("cross-process-model", sha, data.size());
    const fs::path ready = f.root / "lock-ready.txt";
    const fs::path release = f.root / "lock-release.txt";
    int childStatus = -1;
    std::thread childThread([&]() {
        childStatus = runChildProcess(gSelfPath, {"--hold-store-lock", f.store->modelsRoot(), u8(ready), u8(release), "15000"});
    });
    bool readySeen = false;
    for (int i = 0; i < 1000 && !readySeen; ++i) {
        if (fs::exists(ready)) readySeen = true;
        else std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(readySeen);
    if (!readySeen) {
        { std::ofstream r(release, std::ios::binary | std::ios::trunc); r << "release"; }
        childThread.join();
        return;
    }
    std::atomic<bool> importAttempted{false}, importAcquired{false}, importDone{false}, contention{false};
    bool importOk = false;
    ModelFileStoreFaults importFaults;
    importFaults.checkpoint = [&](const std::string &s) {
        if (s == "import:before-lock") importAttempted.store(true);
        if (s == "import:after-lock") importAcquired.store(true);
    };
    f.service->setLockObserver([&](const std::string &event) {
        if (event == "lock:contention") contention.store(true);
    });
    std::thread importThread([&]() {
        importOk = f.service->importFile(u8(src), desc, "inst-cross-process", importFaults).ok;
        importDone.store(true);
    });
    // fix3：必须等到明确的锁竞争事件（另一进程持锁导致的 OS 级 EWOULDBLOCK/SHARING_VIOLATION），
    // 而不是只等 before-lock 后猜测线程未跑到下一行。
    CHECK(waitForFlag(importAttempted));
    CHECK(waitForFlag(contention));
    CHECK(!importAcquired.load());  // 观察到真实竞争后，本进程仍不得取得锁/完成
    CHECK(!importDone.load());
    { std::ofstream r(release, std::ios::binary | std::ios::trunc); r << "release"; }
    childThread.join();
    importThread.join();
    CHECK(childStatus == 0);
    CHECK(contention.load());
    CHECK(importAcquired.load());
    CHECK(importOk);
    f.service->setLockObserver({});
    auto inst = f.repo->getInstance("inst-cross-process");
    CHECK(inst.ok && inst.value && inst.value->integrity == ModelIntegrityStatus::Ready);
    CHECK(f.store->objectExists(sha, data.size()).ok && f.store->objectExists(sha, data.size()).value);
    std::cout << "[ok] cross-process store lock (child process holds .locks/store.lock; import waits; release resumes)\n";
}

void testStagedTamperAndWindowsCommitReplacement() {
    // 通用：staging 文件在提交前被篡改内容 → 句柄读取到的 SHA-256 不符，拒绝发布，目标对象不存在。
    {
        Fixture f("staged-tamper");
        CHECK(f.openFresh()); if (!f.repo) return;
        const auto data = sampleData(96 * 1024 + 5, 67);
        const std::string sha = shaOf(data);
        const fs::path src = f.root / "tamper-src.bin"; writeBytes(src, data);
        auto staged = f.store->stageFile("tamper1", u8(src));
        CHECK(staged.ok);
        if (!staged.ok) return;
        writeBytes(f.root / "models" / fs::u8path(staged.value.relativePath), sampleData(data.size(), 68));
        auto committed = f.store->commitStaged(staged.value);
        CHECK(!committed.ok && committed.error.code == ModelErrorCode::HashMismatch);
        CHECK(f.store->listObjectShas().ok && f.store->listObjectShas().value.empty());
        CHECK(f.repo->listInstances().value.empty());
    }
#ifdef _WIN32
    // Windows fix3：commit:before-publish 期间 staging 路径被外部替换为不同内容；
    // 发布后用目标路径句柄核对文件身份 != 已验证句柄 → 必须撤销发布并返回失败。
    {
        Fixture f("win-commit-replace");
        CHECK(f.openFresh()); if (!f.repo) return;
        const auto data = sampleData(110 * 1024 + 7, 71);
        const std::string sha = shaOf(data);
        const fs::path src = f.root / "win-commit-src.bin"; writeBytes(src, data);
        auto staged = f.store->stageFile("winreplace", u8(src));
        CHECK(staged.ok);
        if (!staged.ok) return;
        const fs::path stagedPath = f.root / "models" / fs::u8path(staged.value.relativePath);
        ModelFileStoreFaults faults;
        faults.checkpoint = [&](const std::string &s) {
            if (s == "commit:before-publish") writeBytes(stagedPath, sampleData(data.size(), 72));
        };
        auto committed = f.store->commitStaged(staged.value, faults);
        CHECK(!committed.ok);
        CHECK(f.store->listObjectShas().ok && f.store->listObjectShas().value.empty());
        CHECK(fs::exists(stagedPath));  // 撤销发布后原 staging 名字仍在（内容已变，后续恢复可清理/失败）
        // 该故障的 Journal 语义：commitStaged 失败后 import 清理 staging + operation=FAILED + 无对象无实例。
        std::error_code ec; fs::remove(stagedPath, ec);
        ModelFileStoreFaults importFaults;
        importFaults.checkpoint = [&](const std::string &s) { if (s == "import:before-object-commit") writeBytes(stagedPath, sampleData(data.size(), 73)); };
        // commit:before-publish 的故障在 import 内触发时，staging 已在 FILE_STAGED 后，由 service 记录失败。
        importFaults.checkpoint = [&](const std::string &s) {
            if (s == "commit:before-publish") writeBytes(f.root / "models" / ("staging/import-" + std::to_string(f.repo->listOperations().value.back().opId) + ".part"), sampleData(data.size(), 73));
        };
        auto inst = f.service->importFile(u8(src), makeDescriptor("win-commit-model", sha, data.size()), "inst-win-commit", importFaults);
        CHECK(!inst.ok);
        CHECK(f.store->listObjectShas().ok && f.store->listObjectShas().value.empty());
        CHECK(f.repo->listInstances().value.empty());
        bool failedOp = false;
        for (const auto &op : f.repo->listOperations().value) if (op.opType == "IMPORT" && op.stage == "FAILED") failedOp = true;
        CHECK(failedOp);
    }
    std::cout << "[ok] Windows commit publishes only verified handle identity; staging replacement at commit rejected\n";
#else
    std::cout << "[info] Windows staging-replacement-at-commit test skipped on POSIX\n";
#endif
}

void testWindowsDirectoryReplacementRace() {
#ifdef _WIN32
    Fixture f("windows-dir-replace-race");
    CHECK(f.openFresh()); if (!f.repo) return;
    const auto data = sampleData(140 * 1024 + 9, 61);
    const fs::path src = f.root / "win-race.bin"; writeBytes(src, data);
    const auto desc = makeDescriptor("win-race-model", shaOf(data), data.size());
    std::atomic<bool> entered{false}, allow{false};
    bool importOk = false;
    ModelFileStoreFaults faults;
    faults.checkpoint = [&](const std::string &s) {
        if (s == "stage:before-write") {
            entered.store(true);
            while (!allow.load()) std::this_thread::yield();
        }
    };
    std::thread importThread([&]() { importOk = f.service->importFile(u8(src), desc, "inst-win-race", faults).ok; });
    CHECK(waitForFlag(entered));
    // Windows guard 持有 staging 目录句柄（不共享 DELETE）：staging 目录不能被重命名替换。
    std::error_code ec;
    fs::rename(f.root / "models" / "staging", f.root / "staging-swapped", ec);
    CHECK(static_cast<bool>(ec));
    CHECK(fs::is_directory(f.root / "models" / "staging"));
    allow.store(true);
    importThread.join();
    CHECK(importOk);
    CHECK(f.store->objectExists(shaOf(data), data.size()).ok && f.store->objectExists(shaOf(data), data.size()).value);
    CHECK(f.repo->getInstance("inst-win-race").ok && f.repo->getInstance("inst-win-race").value.has_value());
    std::cout << "[ok] Windows staging directory replacement blocked by held directory handle\n";
#else
    std::cout << "[info] Windows-specific directory replacement race test skipped on POSIX (openat dirfd used)\n";
#endif
}

}  // namespace

int main(int argc, char **argv) {
    if (argc >= 2 && std::string(argv[1]) == "--hold-store-lock") {
        // 跨进程锁测试子进程：取得同一 models root 的 store.lock，写 ready 文件，等 release 文件出现后退出释放锁。
        if (argc < 6) return 2;
        LocalModelFileStore store(argv[2]);
        auto tx = store.beginExclusiveTransaction();
        if (!tx.ok) { std::cerr << "child cannot acquire store lock: " << tx.error.message << "\n"; return 3; }
        { std::ofstream ready(argv[3], std::ios::binary | std::ios::trunc); ready << "ready"; }
        const int timeoutMs = std::atoi(argv[5]);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline && !fs::exists(fs::u8path(argv[4]))) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return 0;
    }
    gSelfPath = fs::absolute(fs::u8path(argv[0])).u8string();
    testSha256Vectors();
    testContentAddressedImportSharedDeleteAndLease();
    testHashSizeErrorsAndConcurrentImport();
    testOrphanGcLeaseGateAndPathSafety();
    testCrashAtImportStagesAndRecovery();
    testLifecycleConcurrencyAndTransactionLock();
    testRepositoryOperationInvariants();
    testSymlinkAndDirectorySafety();
    testLockPathSymlinkSafety();
    testCrossProcessStoreLock();
    testStagedTamperAndWindowsCommitReplacement();
    testWindowsDirectoryReplacementRace();
    if (gFailures == 0) {
        std::cout << "ModelFileStore Phase 3 tests passed (" << gChecks << " checks)\n";
        return 0;
    }
    std::cerr << "ModelFileStore Phase 3 tests failed: " << gFailures << "/" << gChecks << " checks failed\n";
    return 1;
}

// EchoLRC v0.6.6 Phase 3 — ModelFileStore / ObjectStore / journal recovery / GC tests.
#include "echolrc/model/model_file_store.h"
#include "echolrc/model/sha256.h"
#include "echolrc/model/sqlite_model_repository.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace echolrc;
namespace fs = std::filesystem;

namespace {
int gChecks = 0;
int gFailures = 0;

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

}  // namespace

int main() {
    testSha256Vectors();
    testContentAddressedImportSharedDeleteAndLease();
    testHashSizeErrorsAndConcurrentImport();
    testOrphanGcLeaseGateAndPathSafety();
    testCrashAtImportStagesAndRecovery();
    if (gFailures == 0) {
        std::cout << "ModelFileStore Phase 3 tests passed (" << gChecks << " checks)\n";
        return 0;
    }
    std::cerr << "ModelFileStore Phase 3 tests failed: " << gFailures << "/" << gChecks << " checks failed\n";
    return 1;
}

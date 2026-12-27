// EchoLRC v0.6.6 Phase 3 — ModelFileStore / ObjectStore / Import-Delete-Recovery service.
// 只负责模型文件与注册表 journal 的一致性；不实现 Resolver、Lease 或 UI（Phase 4+）。
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "echolrc/model/model_descriptor.h"
#include "echolrc/model/model_error.h"
#include "echolrc/model/model_instance.h"

namespace echolrc {

class SqliteModelRepository;

// 故障注入（测试）：在指定阶段抛出异常即模拟进程在该阶段崩溃；生产使用空回调。
struct ModelFileStoreFaults {
    std::function<void(const std::string &stage)> checkpoint;
};

struct StagedModelFile {
    std::string relativePath;  // relative to models root, e.g. staging/import-1.part
    std::string sha256;        // 真实流式计算得到的 64-hex 小写
    std::uint64_t sizeBytes = 0;
};

// 事务协调锁 RAII guard：同一 models root 的 import/delete/recover/GC/reconcile 不得互相穿插。
// LocalModelFileStore 实现为“进程内同 root 共享 recursive_mutex + 跨进程 .locks/store.lock”。
// 生命周期锁竞争观察器（测试/诊断用）：当底层明确观察到 OS 锁竞争（POSIX EWOULDBLOCK / Windows
// ERROR_SHARING_VIOLATION）时触发，而不是仅在尝试加锁前触发。生产默认空操作。
using ModelFileStoreLockObserver = std::function<void(const std::string &event)>;

class IModelFileStoreTransaction {
public:
    virtual ~IModelFileStoreTransaction() = default;
};

// 事务观察器（不改变正常锁行为）：event: "lock:contention"（真实 OS 竞争）, "lock:acquired"。
struct ModelFileStoreTransactionObserver {
    ModelFileStoreLockObserver onEvent;
};

// 低层文件存储：staging + 内容寻址 objects/sha256 + quarantine + backups 的原子原语。
class IModelFileStore {
public:
    virtual ~IModelFileStore() = default;
    virtual const std::string &modelsRoot() const = 0;
    // 获取同一存储根目录的独占生命周期事务锁（跨线程/跨进程；RAII 释放）。
    virtual Result<std::unique_ptr<IModelFileStoreTransaction>> beginExclusiveTransaction() = 0;
    // 同上，但把实际 OS 锁竞争事件通知给观察器（仅测试/诊断；不影响锁语义）。
    virtual Result<std::unique_ptr<IModelFileStoreTransaction>> beginExclusiveTransaction(const ModelFileStoreTransactionObserver &observer) {
        (void)observer;
        return beginExclusiveTransaction();
    }

    // 只读流式复制 source → staging/<operationId>.part；边写边算 SHA-256，结束 flush+fsync。
    // source 必须是普通文件（拒绝 symlink/目录）；源文件绝不修改。失败清理 staging。
    virtual Result<StagedModelFile> stageFile(const std::string &operationId, const std::string &sourcePath,
                                              const ModelFileStoreFaults &faults = {}) = 0;

    // 把已验证的 staging 文件原子发布到 objects/sha256/<ab>/<sha>；目标已存在且内容有效 → 去重复用并删除 staging。
    // 绝不覆盖已有对象；fsync 文件、原子 no-replace publish；返回失败时不破坏既有对象。
    virtual Result<void> commitStaged(const StagedModelFile &staged, const ModelFileStoreFaults &faults = {}) = 0;
    virtual Result<void> discardStaged(const StagedModelFile &staged) = 0;

    virtual Result<bool> objectExists(const std::string &sha256, std::uint64_t sizeBytes) const = 0;
    virtual Result<std::string> objectRelativePath(const std::string &sha256) const = 0;
    // 删除最后引用后把 object 原子移动到 quarantine/<operationId>-<sha>.bin；返回相对路径。
    virtual Result<std::string> quarantineObject(const std::string &sha256, const std::string &operationId,
                                                 const ModelFileStoreFaults &faults = {}) = 0;
    virtual Result<void> restoreQuarantined(const std::string &quarantineRelative, const std::string &sha256,
                                            const ModelFileStoreFaults &faults = {}) = 0;
    virtual Result<void> purgeQuarantine(const std::string &quarantineRelative) = 0;
    virtual Result<std::vector<std::string>> listObjectShas() const = 0;
    virtual Result<std::vector<std::string>> listQuarantineRelative() const = 0;
};

// Windows/Linux/Android app-private 通用 C++ 本地文件系统实现（Android JNI 可使用同一实现；
// Java 侧的 SAF/ContentResolver 负责提供源文件流，现有 ModelFileTransaction 继续服务内置模型复制）。
class LocalModelFileStore final : public IModelFileStore {
public:
    explicit LocalModelFileStore(std::string modelsRoot);
    const std::string &modelsRoot() const override { return modelsRoot_; }
    Result<std::unique_ptr<IModelFileStoreTransaction>> beginExclusiveTransaction() override;
    Result<std::unique_ptr<IModelFileStoreTransaction>> beginExclusiveTransaction(const ModelFileStoreTransactionObserver &observer) override;

    Result<StagedModelFile> stageFile(const std::string &operationId, const std::string &sourcePath,
                                      const ModelFileStoreFaults &faults = {}) override;
    Result<void> commitStaged(const StagedModelFile &staged, const ModelFileStoreFaults &faults = {}) override;
    Result<void> discardStaged(const StagedModelFile &staged) override;
    Result<bool> objectExists(const std::string &sha256, std::uint64_t sizeBytes) const override;
    Result<std::string> objectRelativePath(const std::string &sha256) const override;
    Result<std::string> quarantineObject(const std::string &sha256, const std::string &operationId,
                                         const ModelFileStoreFaults &faults = {}) override;
    Result<void> restoreQuarantined(const std::string &quarantineRelative, const std::string &sha256,
                                    const ModelFileStoreFaults &faults = {}) override;
    Result<void> purgeQuarantine(const std::string &quarantineRelative) override;
    Result<std::vector<std::string>> listObjectShas() const override;
    Result<std::vector<std::string>> listQuarantineRelative() const override;

    // 供诊断/测试：绝对路径解析（仅接受 models root 内的相对路径；越界/.. 返回错误）。
    Result<std::string> resolveRelative(const std::string &relativePath) const;

private:
    Result<std::unique_ptr<IModelFileStoreTransaction>> beginExclusiveTransactionImpl
        (const ModelFileStoreLockObserver *observer);
    std::string modelsRoot_;
};

// 后续 ModelLease 接入点：判断某 instance（或其 object）当前是否被推理任务持有。
// Phase 3 只提供门禁并测试，不实现真正的 ModelLease（Phase 4）；默认无活动租约。
using ModelLeaseProbe = std::function<bool(const std::string &instanceId, const std::string &objectSha256)>;

// 高层协调：把文件事务与 model_operations / SqliteModelRepository 对齐。
// 负责 import 的 journal → staged → object → DB 提交；delete 的引用检查 → quarantine → DB 删除；
// 启动 recovery 与引用安全 GC。它不扫描旧模型库、不做格式识别、不接入 UI/Resolver。
class ModelFileService {
public:
    ModelFileService(SqliteModelRepository &repository, IModelFileStore &fileStore,
                     ModelLeaseProbe leaseProbe = {});
    void setLeaseProbe(ModelLeaseProbe leaseProbe) { leaseProbe_ = std::move(leaseProbe); }
    void setLockObserver(ModelFileStoreLockObserver observer) { lockObserver_ = std::move(observer); }

    // 导入单个模型文件：必须有现成 descriptor（官方/用户 descriptor 由 Phase5 Inspector 生成）。
    // 如果 descriptor.sha256/sizeBytes 非空，会与真实流式摘要/大小核对；不符则失败且不产生实例。
    // instanceId 由调用方指定（重复 → AlreadyExists）；成功后返回 READY/enabled 的 imported instance。
    Result<ModelInstance> importFile(const std::string &sourcePath, const ModelDescriptor &descriptor,
                                     const std::string &instanceId, const ModelFileStoreFaults &faults = {});

    // 删除实例：先检查 leaseProbe 与未完成操作；共享 object 只移除本引用（不移动/删除物理文件）；
    // 最后一个 imported 引用先隔离 object 到 quarantine，再原子删除 DB instance + 终态 operation。
    Result<void> deleteInstance(const std::string &instanceId, const ModelFileStoreFaults &faults = {});

    // 启动/恢复：处理 model_operations 中未完成 IMPORT/DELETE；可重复调用（幂等）。
    // 所有会读写 models root 的公开方法（import/delete/recover/GC/reconcile/verify）都会先获取同一
    // ObjectStore 事务锁，因此同 root 生命周期操作整体串行，不会出现 GC 扫描后又 import 复用对象的竞态。
    // 返回处理的动作数（修复/终态化/清理的 operation 数）。
    Result<int> recoverPendingOperations(const ModelFileStoreFaults &faults = {});

    // 引用安全 GC：objects 中无任何 instance 引用、无未完成 operation、无 leaseProbe 活动租约
    // 的对象 → quarantine；quarantine 中不再被 pending op 引用且无活动租约的文件 → purge。
    // 返回本次迁移+清除的对象数。不会删除仍有引用的 object。
    Result<int> collectGarbage(const ModelFileStoreFaults &faults = {});

    // 用流式 SHA-256 + 大小验证给定对象（不存在返回 FileNotFound）。
    Result<void> verifyObject(const std::string &sha256, std::uint64_t expectedSizeBytes) const;
    // 轻量对账：检查已注册 imported instance 的对象是否仍存在/完整；缺失/损坏则把 integrity 从 READY 降为 MISSING/CORRUPTED。
    // 返回受影响实例数。可由启动/Resolver 前调用；Phase4 再接入验证缓存以避免全量 hash。
    Result<int> reconcileInstances();

private:
    SqliteModelRepository &repository_;
    IModelFileStore &fileStore_;
    ModelLeaseProbe leaseProbe_;
    ModelFileStoreLockObserver lockObserver_;
};

}  // namespace echolrc

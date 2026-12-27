# EchoLRC v0.6.6 发布说明

发布日期：开发版本（尚未打 tag） · 许可：GPL-3.0-or-later

> **v0.6.6 为开发中版本，不是正式 Release。** 运行时版本已统一升到 `0.6.6`（Android versionCode 18），但尚未打 tag、未生成正式安装包。Phase 3 核心库已完成并经过 Linux/Windows 自动化测试；Android 真机文件存储、真实 ModelLease、Resolver/UI/旧模型迁移仍未接入，不要把它理解为面向用户的完整模型管理功能。

## 本轮更新（v0.6.6）

- 运行时 / 构建 / Android / Linux / Windows 版本资源统一升到 **0.6.6**（Android versionCode **18**）。`check_version_consistency.py` 强制通过。
- Phase 2：Domain Model & SQLite Repository 冻结；SQLite 3.55.0、安全 backup/restore、完整 Schema Snapshot 校验。
- Phase 3：C++ `ModelFileStore` / `ObjectStore` / 流式 SHA-256 / import-delete journal recovery / 引用安全 GC 与 147-check 故障注入测试。
- Phase 3 fix1（本版本重点）：同 root 生命周期事务锁（进程内 + 跨进程 `.locks/store.lock`），消除 import/delete/recovery/GC 并发竞态；POSIX 用 openat/O_NOFOLLOW/O_EXCL/linkat，Windows 检查 reparse point 并独占创建，拒绝对 staging/objects/quarantine 的符号链接与 TOCTOU 攻击；目录 fsync 区分 EINVAL/ENOTSUP 降级与真实 I/O 错误；Repository `commitImportOperation` / `finishDeleteOperation` 校验 opType/stage/instanceId/modelId/objectSha/quarantinePath 不变量。
- Phase 3 fix2：`.locks`/`store.lock` 防符号链接与 reparse；子进程真实跨进程锁测试；并发测试改事件同步（去掉固定 sleep）；Windows 目录句柄 guard（不共享 DELETE）防目录替换，junction 实际覆盖目录 reparse；Windows no-replace 发布 `MOVEFILE_WRITE_THROUGH`、移除被忽略的目录同步；模型测试 265 checks（Windows 本地）。
- Phase 3 fix3：新增真实 OS 锁竞争观察事件（`lock:contention`/`lock:acquired`）供跨进程与并发测试在明确竞争后断言；Windows staging/object/quarantine 校验改为句柄驱动（同一 HANDLE 验证 reparse/大小/SHA），发布后核对文件身份、重读 SHA 并按句柄撤销失败发布，删除用 `DELETE` 权限句柄 + `FileDispositionInfo`；模型测试 285 checks。
- 仍未做：真正的 ModelLease（目前仅 `ModelLeaseProbe` 门禁回调）、Android JNI/SAF 新文件存储 adapter 与真机 C++ 测试、旧模型库批量迁移、Inspector/格式识别、Resolver、模型管理 UI 接入。详见 `docs/MODEL_REGISTRY_IMPLEMENTATION_PLAN.md` §13/§14。

---

# EchoLRC v0.6.5.3 发布说明

发布日期：2026-12-26 · 许可：GPL-3.0-or-later

## 本轮更新（v0.6.5.3）

按《0.6.5.2提交检查与下一步动作》只完成两个验收修复，不进入 ModelRegistry。

### P1：Windows Tag Job 恢复 Qwen Q8，并验证最终便携包

- 根因：Linux 与 Windows 为独立 GitHub Runner；Linux 的 `prepare_release_models.py --platform all` 恢复的模型不会出现在 Windows job。Windows job 的 `Copy-Item resources\models\* "$stage\models\"` 因 `resources/models/Qwen3-ASR-0.6B-Q8_0.gguf` 不在 git 中而没有 Qwen。
- 修复：Windows job 在 `暂存 + windeployqt` 之前新增（仅 tag 构建）：
  - `python scripts/prepare_release_models.py --platform windows`，`ECHOLRC_MODEL_CACHE=${{ runner.temp }}\echolrc-release-models`；
  - 从 Manifest `releaseSources.windows` 固定的 v0.6.3 Release `EchoLRC-0.6.3-win64-setup.exe`（大小 1,025,295,521，归档 SHA-256 已固定）恢复；Windows runner 使用其自带 7-Zip，脚本 `find_7z()` 也会查找 `C:\Program Files\7-Zip\7z.exe` 等常见路径；
  - `resources/models/Qwen3-ASR-0.6B-Q8_0.gguf`（850,423,456 bytes）与 `silero-vad-v6.2-F32.gguf`（1,241,056 bytes）逐文件验证 Manifest size+SHA-256，成功后 `Copy-Item resources\models\* "$stage\models\"` 才会把它们带入 `dist-win/EchoLRC/models/`。
- 暂存后新增 tag-only 验证步骤：
  - `python scripts/check_builtin_manifest.py --portable-dir dist-win/EchoLRC`：对最终便携目录 `<dir>/models/<fileName>` 校验 **全部 Windows 内置模型**（Qwen Q8、Silero VAD、tiny）的字节数和 SHA-256；检查器新增 `--portable-dir`。
  - `dist-win/EchoLRC/echolrc-cli.exe models` 必须成功且列出 `Qwen3-ASR-0.6B-Q8_0.gguf` 与 `silero-vad-v6.2-F32.gguf`；
  - `echolrc-cli.exe engines` 必须成功且列出 `qwen3-asr`（Windows 构建启用 `ECHOLRC_WITH_QWEN3_ASR=ON` / Vulkan）。
  - GUI 与 CLI 共用 `scanModelLibraries(defaultBundledModelsDir())`，暂存 exe 同目录 `models/` 的扫描通过即内置模型可发现；同一 `ensured stage` 继续做现有离屏 GUI 冒烟并上传整个 `dist-win/EchoLRC/` 工件。
- 普通 main/PR CI 仍不下载大模型（`if: github.ref_type == 'tag'`），保持快速构建；已通过 tag CI 验证修复后，Tag Windows job 会真正恢复并验证 Qwen Q8。

### P2：Android versionCode 严格映射，禁止意外回退

- 新增 `scripts/version_codes.json`：
  - `0.6.3→12`、`0.6.4→13`、`0.6.5→14`、`0.6.5.1→15`、`0.6.5.2→16`、`0.6.5.3→17`。
- `scripts/check_version_consistency.py` 现在：
  - 要求当前 `kVersion` 必须存在于映射中；
  - 要求 `android/app/build.gradle.kts` 的 `versionCode` 精确等于当前版本映射值（不再只是 `>0`）；
  - 校验映射中所有 versionCode 为正、唯一、随语义版本严格递增（回退/复用直接失败）；
  - `--expected-code` 与映射值不一致也失败。
- 本地负向测试：临时把 Gradle versionCode 从 17 改回 16，脚本应以非零退出并报 versionCode mismatch，随后恢复 17。
- README 修正：中文与英文 README 的 v0.6.5.1 历史注记中错误 `0.6.5.2（Android versionCode 15）` 恢复为 `0.6.5.1（Android versionCode 15）`；顺带修正该段与 v0.6.5 段被旧全局替换污染的版本标题。**本轮不再对 README 历史全文做全局版本替换**。
- 版本统一 **0.6.5.3**：kVersion / CMake / app.rc+app.res / NSIS / Android versionName 0.6.5.3 + versionCode 17 / android echolrcVersion / Linux 打包脚本；`check_version_consistency.py` OK。

### 验证

- 本地单元测试 `echolrc-tests.exe`（MinGW Vulkan+Qwen）：全部通过；GUI/CLI 版本 0.6.5.3。
- `ModelFileTransactionTest`：18 项通过；Android Gradle assembleDebug 成功；`check_builtin_manifest.py --apk` 通过。
- `check_version_consistency.py`：映射读取、当前 0.6.5.3→17 通过；回退注入测试失败（见提交前实测）。
- Manifest 校验 6 条 OK；`prepare_release_models.py` 幂等跳过已有模型 OK。
- 提交后真实 tag CI 验证 Windows Job 的模型恢复、–portable-dir 校验与 CLI 发现（结果见提交/流程记录）。

---

# EchoLRC v0.6.5.2 发布说明

发布日期：2026-12-26 · 许可：GPL-3.0-or-later

## 本轮更新（v0.6.5.2）

按《0.6.5.1提交检查与下一步动作》修复三个验收缺口：Tag 发布 CI 缺少大模型资源准备、Android 验证缓存实际仍重复哈希、JVM 故障注入测试未进 CI；并做缓存原子写/完整性保护。

### P0 Tag CI 大模型资源获取（可追溯、可验证）

- `model-manifest/builtin-model.json` 新增顶层 `releaseSources`：
  - android：repo `lymemm/EchoLRC`，tag `v0.6.3`，asset `EchoLRC-0.6.3-arm64-v8a-release.apk`，size 666,636,673，sha256 `a5c45d747d17d69839b6044e2ed64dd43cb14c24a1423046c59a907ac3e909ab`，提取方式 `apk-assets`；
  - windows：tag `v0.6.3`，asset `EchoLRC-0.6.3-win64-setup.exe`，size 1,025,295,521，sha256 `c014c47f5058e89b96a8035f0d1e149964a176ed0af5d78965df6f9f5c6159e1`，提取方式 `nsis via full 7z`。
  - 归档 SHA 与 Release `SHA256SUMS.txt` 一致；本地核对 v0.6.3 APK 内 Qwen Q4/Silero/tiny 的 SHA 与 manifest 完全一致；setup 归档 SHA 已核对（tag CI 将再实解包验证）。
- 新增 `scripts/prepare_release_models.py`：
  - `--platform all|android|windows`、`--cache-dir`；对缺失/校验失败条目才触发恢复（已存在且 size+SHA 正确跳过）；隐藏下载先落 `.download`，校验归档 size+SHA 后 rename 到缓存；缓存已有效则直接复用。
  - Android：Python `zipfile` 从 pinned APK 读取 `assets/<assetPath>`，流式提取到 `.restore` 临时文件，校验 manifest size+SHA 后 `os.replace` 落盘。
  - Windows：调用完整 `7z x -y`（Linux tag CI apt 安装 `p7zip-full`）解包 pinned setup 到临时目录，`rglob` 查找每个 `fileName`，只接受 size+SHA 匹配的文件，复制+校验后 `os.replace`。
  - 任意下载/解包/校验失败 → 非零退出，不覆盖既有有效目标；只处理 manifest 选中的平台条目。
- `.github/workflows/build.yml` tag 流程：
  - Linux job 依赖新增 `p7zip-full`；tag 时先运行 `prepare_release_models.py --platform all`（`ECHOLRC_MODEL_CACHE=${{ runner.temp }}/echolrc-release-models`）→ 再 `check_builtin_manifest.py --require-all`；普通 main/PR 不下载（保持原 SKIP 规则）。
  - Android job 在 JNI 构建后/Gradle 前，tag 时运行 `prepare_release_models.py --platform android` → 模型落入 `android/app/src/main/assets/models/` → 拷贝到 ASCII 构建路径 → `assembleDebug` → 现有 tag-only `check_builtin_manifest.py --apk` 实际校验最终 APK 内 Qwen Q4/Silero/tiny 的 size+SHA-256。
  - 大模型来源、版本、目标路径、SHA 均持久化在 Manifest `releaseSources`，可追溯。

### P1 修复 Android 验证缓存调用链

- 旧顺序 `ensureBuiltinFile → recoverBuiltinFile → recoverBackup → matches(dest)` 在**没有 .bak 的正常启动**仍全量哈希 590MB。
- 现 `recoverBuiltinFile()` 先判断 `backup.isFile()`：无 `.bak` 直接返回，不调用 `recoverBackup()`、不计算哈希；有 `.bak` 时才走恢复（并先用统一验证入口判断 dest 是否有效，例如 swap 后崩溃可保留新文件并清 stale 备份）。
- 目标完整性统一由 `isIntactVerified()` 处理：文件存在/size 匹配 → 读 `.verified` 缓存验证 → 命中即返回（无 SHA 全量计算）；缓存缺失/失效/损坏 → 完整计算 SHA-256 → 校验成功后写缓存。首次安装成功/recover 成功也写缓存。
- 说明：缓存以 size+lastModified+目标 sha 为键；若缓存不存在/变化则仍完整校验，不会用缓存替代失败校验。

### P1 JVM 故障注入测试进 CI

- Android job 新增（所有 push/PR 都执行，位于 Gradle 前）：
  - `mkdir -p build-model-transaction-test`
  - `javac -encoding UTF-8 -d build-model-transaction-test android/app/src/main/java/com/lymemm/echolrc/ModelFileTransaction.java tests/android/ModelFileTransactionTest.java`
  - `java -cp build-model-transaction-test com.lymemm.echolrc.ModelFileTransactionTest`
- 该测试 18 项断言失败会让 Android job 失败，不再是“有测试文件未执行”。

### P2 缓存原子写与完整性保护

- `.verified` 格式：`ELRC-VERIFY-1|sha256|size|mtime|<payload-sha256>\n`；读取时严格要求完整内容等于用当前文件 size/mtime/sha 计算的内容（含 payload 摘要），截断、摘要不符、旧 v0.6.5.1 裸 `sha|size|mtime` 缓存均视为无效并重新全量校验。
- 写入 `.verified.tmp`：写内容 → `flush` → `FileDescriptor.sync()` → `Files.move(..., ATOMIC_MOVE, REPLACE_EXISTING)`；不支持原子移动时降级 `REPLACE_EXISTING`。任一失败清理 tmp，旧缓存保持，不影响模型本身。
- 版本统一 **0.6.5.2**（Android versionCode 16）；`scripts/check_version_consistency.py` 校验一致性。

### 验证

- `echolrc-tests.exe`（MinGW Vulkan+Qwen）：全部单元测试通过（含 v0.6.5.1 边界用例）。
- `ModelFileTransactionTest`：all 18 checks passed（本地 JVM 直跑，CI 也已接入）。
- `scripts/prepare_release_models.py --root <临时根> --platform android --cache-dir dist/android`：从 v0.6.3 APK 实际提取 Qwen Q4 + Silero + tiny 到临时根，逐文件 sha256 ok，`RESULT: OK (restored platforms=android)`。
- Android Gradle debug 构建成功（含新缓存/恢复代码）；`check_builtin_manifest.py --apk` 通过；Manifest 6 条 OK；版本一致性 OK；GUI/CLI 0.6.5.2。
- 未重新打包正式 Windows 安装器/Android release/Linux 包；是否创建 tag/Release 以提交后 CI 结果为准。

---

# EchoLRC v0.6.5.1 发布说明

发布日期：2026-12-26 · 许可：GPL-3.0-or-later

## 本轮更新（v0.6.5.1）

按《0.6.5提交检查与下一步动作》审查意见修复 v0.6.5 的边界缺陷与 Android/CI 发布可靠性问题（不改总体方向、不推倒重来）。

### P0

1. **Android 崩溃恢复状态机**：新增纯 Java `ModelFileTransaction`（无 Android 依赖，可 JVM 测试）：
   - 状态：`dest` / `dest.part` / `dest.bak` / `dest.verified`。
   - 安装：写 `.part` → flush + `FileDescriptor.sync()`（IOException 不再被忽略）→ 校验 `.part` 的 size+SHA-256 → 旧 `dest` rename 为 `.bak` → `.part` rename 为 `dest` → 校验 `dest` → 删 `.bak`。
   - `recoverBackup()`：`dest` 有效则保留新文件并清 stale `.bak`；`dest` 缺失/损坏且 `.bak` 有效则把 `.bak` 重命名回 `dest` 并校验；备份也坏/不存在时交由调用方重装（不假成功）。
   - 失败回滚：备份后任一失败尝试恢复旧 `dest`；若回滚也失败，`error` 明确写 "rollback FAILED; backup retained at ..."，不返回成功；`tmp` 清理。
   - `ModelStore.ensureBuiltinModel` 重写：先 `recoverBackup` 再进行 marker/校验/复制；marker 不再遮蔽 `.bak`/`.part` 崩溃残留或损坏文件；ASR 与 VAD 都走同一恢复/事务/缓存路径；新增 `lastBuiltinModelError` 记录失败原因。
2. **CI 真正触发 tag + 校验 APK**：
   - `.github/workflows/build.yml` push 增加 `tags: ["v*"]`（tag vX.Y.Z 会触发）。
   - Linux job 的 Manifest 校验：普通 PR 执行默认 `check_builtin_manifest.py`；`GITHUB_REF_TYPE == tag` 强制 `--require-all`。
   - Android job 增加 tag-only 步骤 `python3 scripts/check_builtin_manifest.py --apk build-android-project/app/build/outputs/apk/debug/app-debug.apk`，实际校验最终 APK 内 android 模型 assets 的字节数与 SHA-256。普通 CI debug APK 缺大模型是预期的（大模型不入 git），所以此步骤只在 tag 发布候选执行。

### P1

3. **长句切分优先原生 Token 边界**（问题 A）：`splitLongSegments` 在 Token↔文本精确匹配时，用新 `timeAtDisplayChar()`：内部切分点正好落在 Token 边界 → 取前后 Token 时间的边界；落在 Token 内部 → 按该 Token 采样区间比例插值并标 Estimated；无法匹配才用字符比例估算。新增不均匀 Token 测试：tok1 0.1–0.3s / tok2 0.3–4.0s，按文本 3/3 切分得到 split=0.3s（旧逻辑会得到 2.0s）。
4. **无时间戳 Token 不丢**（问题 B）：`tokensByTimeRange()` 增加 `includeUntimed`：无有效时间戳的 Token 明确归入首段/左段（调用方传 true），来源标 `Unknown`，不冒充 Native/Estimated、不跳过；右段/后续段 includeUntimed=false 以免重复。新增测试：映射失败拆分中两个无时间戳 Token 完整保留且来源 Unknown。
5. **归一化降级 Segment 来源**（问题 C）：`normalizeSegments` 记录边界调整（钳制/裁到音频时长/重叠截断前句/起点顺延/零时长补 0.3 或 2 秒）；凡 Segment 边界被改，Segment 的 Native/ForcedAlignment 等来源降级为 `Estimated`（Unknown 保持）；Token 仍同步裁剪且被改 token 标 Estimated。新增重叠/超时长测试（前段被截断→Estimated，后段未改→保持 Native）。
6. **TimelineClock/偏移防御**：
   - `secondsToSamples`：NaN/Inf/非法 sampleRate → 0；超 int64 输入饱和到 min/max，不再 llround 溢出 UB。
   - `shiftSegments`：NaN/Inf 不修改（no-op）；有限偏移同时平移 Segment 与 Token；负偏移/跨零整体钳到 0（Segment start/end 与 token 都不小于 0，零时长不产生负值）；极大有限偏移对 double/token 采样做饱和/不溢出保护。
   - 新测试覆盖：NaN/Inf/负值/非法采样率/空区间/极值饱和/负偏移跨零/极大正负偏移/超范围 Token 归一化。

### P2

7. **Android 启动验证缓存**：`ModelStore` 改 `isIntactVerified()`：`<model>.verified` 保存 `sha256|size|lastModified`；`dest` 存在且 size/mtime 未变时跳过全量 SHA-256（不再每次启动对 590MB 模型哈希）；mtime/size 变更或缓存缺失时重新校验并写回缓存。安装成功/recover 校验通过后写缓存。
8. **Android 文件操作故障注入测试**：`tests/android/ModelFileTransactionTest.java`（纯 JVM，main 可直接跑；javac 只编译 `ModelFileTransaction.java` + 测试），18 项断言通过：正常安装、复制中断、.part 哈希错误、备份后崩溃重启 recover 回滚旧模型、before-swap 注入失败回滚、恢复失败保留 .bak 后重试成功、swap 后崩溃保留新 dest 清旧 bak、损坏 dest 回滚。
9. **版本一致性**：新增 `scripts/check_version_consistency.py`，检查 kVersion / CMake project VERSION / app.rc FILEVERSION+FileVersion+ProductVersion / NSIS APP_VERSION+VIProductVersion / Android versionName/versionCode / android echolrcVersion / build_packages.py VERSION / RELEASE_NOTES 顶部标题；已加入 CI Linux 步骤。修正 README v0.6.1 历史注记被旧全局替换改坏为 v0.6.5/12 的问题（恢复 v0.6.1/10）；`docs/ANDROID_BUILD.md` 删除错误“v0.6.5.1 为 versionCode 8”，改为指向 Gradle 唯一来源；`docs/RELEASE.md` 当前 versionCode 改为 15。版本统一 **0.6.5.1**（Android versionCode 15）。

### 验证

- `echolrc-tests.exe`（MinGW Vulkan+Qwen `_vkbuild_out`）：全部通过。新增 `testTimelineBoundaryReviewFixes` 及扩充 `testTimelineClock` 覆盖上述边界。
- 纯 JVM `ModelFileTransactionTest`：`all 18 checks passed`。
- Android debug Gradle assembleDebug 成功（含新 `ModelFileTransaction.java`/`ModelStore.java`）；APK 内 Manifest 资产校验 `--apk` 通过（Qwen Q4、Silero、tiny）。
- `scripts/check_builtin_manifest.py` OK（6 条）；`scripts/check_version_consistency.py` OK（kVersion 0.6.5.1，Android versionCode 15）。
- 未重新打包正式 Windows 安装器/Android release/Linux 包，未创建 GitHub Release；本轮改动以源码+文档提交+CI 为准。

---

# EchoLRC v0.6.5 发布说明

发布日期：2026-12-26 · 许可：GPL-3.0-or-later

## 本轮更新（v0.6.5）

按《0.6.4提交检查与下一步动作》的 v0.6.5 里程碑：让 Native Token 真正贯穿识别、编辑、归一化与导出，修复时间轴单位混用与编辑丢 Token；同时完成两项立即工程修复（Android 复制事务 / CI release 门禁）。

### 1. 统一时间基准（TimelineClock）

- `include/echolrc/timeline_types.h` 新增：`kAsrTimelineSampleRate = 16000`、`TimelineClock { sampleRate, totalSamples }`、`samplesToSeconds/secondsToSamples` 重载、`asrTimelineClock()`、`isValidTimelineClock()`、`clampSampleRange()`。
- 明确 `Token::startSample/endSample` 的基准：ASR 标准化 16kHz 单声道时钟；不是原始音频设备采样率。后续 Alignment/人声分离接入时必须使用同一时钟或有显式映射（留待阶段 4/5）。
- `Segment` 旧秒级 `start/end` 仍保留为导出/UI 兼容字段，不一次性删除；通过转换工具换算，避免破坏 LRC/SRT/VTT/SYLT 回归。

### 2. TimelineEditor + Token 一致性（timeline.cpp / timeline_editor.cpp）

- 新增 `include/echolrc/timeline_editor.h` + `src/core/timeline_editor.cpp`（`TimelineEditor::shift / merge / split / splitByText / normalize / splitLong`），由 `echolrc.h` 聚合。
- TaskQueue 的 shift/merge/split/normalize 调用、transcriber 的 splitLong/normalize、GUI 的 normalize 调用统一改走 TimelineEditor；旧自由函数保留兼容。
- Token↔显示文本映射（忽略首尾空白）辅助：
  - 合并：两组 token 顺序合并；三态文本同时拼接；Segment source=Manual，tokens 各自来源保留。
  - 按文本/按 token 拆分：精确映射时按 token/码点边界切分；若边界落在 token 内部，按码点比例切分该 token 的采样区间并标 `Estimated`，其余未拆 token 保留 `Native`。`splitSegmentByText` 边界正好在 token 边界时用原生 token 时间作为新 split 时间；落在 token 内部时按采样插值，保持边界与 token 时间一致。
  - 按时间 `splitSegment`：有精确 token 映射时优先选最近 token 边界；否则旧字符比例回退。
  - 时间平移：Segment 与 token 采样位置一起平移（16k 样本），Segment/Token 来源=Manual。
  - 归一化：Segment 边界修正后把 token 裁剪/夹紧到 Segment 的采样范围；被改动 token 标 `Estimated`；完全落在段外的 token 丢弃（对应段本身被截断/移除）。
  - `splitLongSegments` 自动拆分：不再丢 token/三态文本/confidence；精确映射时切分 token（切在 token 内部标 Estimated），否则按时间归属，Part source=Estimated。
  - 文本↔token 不再匹配（例如用户改文本）：原始 token 仍按时间归属保留（不静默丢），但不再声称与编辑文本精确对应（来源降为 Estimated / GUI 编辑降为 Unknown）。
- GUI `segmentsFromTable()`：从当前任务原 Segment 继承 tokens/texts/confidence；文本相同仅时间改动→保留 Token 标 Manual；文本改动→保留 rawText、editedText=新文本、旧 token 来源 Unknown；无对应旧段落时三态初值=文本。
- 新增测试：`testTimelineClock`、`testTokenEditConsistency`（覆盖 shift/merge/按文本/按时间/token 内部/长句自动拆分/编辑文本回退/归一化），并更新 shift 来源为 Manual 的断言、Qwen 构建下 missing.engine 的 build-aware 断言。

### 3. Android 模型复制事务（ModelStore.java）

- `copyAsset` 改为 `.part` 写入 → `flush` + `FileDescriptor.sync` → 校验 `.part` 的 size+SHA256（由 manifest expected）→ 旧文件 rename 为 `.bak` → `.part` rename 为目标 → 成功删 `.bak`；任何一步失败回滚旧文件、清临时文件。不再先删除唯一有效旧模型。
- `ensureBuiltinModel`：先验证现有模型（size + SHA256）；损坏/截断时即使 `.builtin_qwen3_model_installed` marker 存在也重新复制修复；只有 `dest` 不存在且 marker 存在才表示用户主动删除、不自动重装。VAD 同理校验/修复。
- 说明：hash 校验需每次读取模型；这是可靠性优先的权衡，后续可加“验证缓存(marker 记录 mtime/size/sha)”优化启动速度。

### 4. Manifest CI 分级 + APK 内容校验

- `scripts/check_builtin_manifest.py` 新增 `--apk <path>`：打开最终 APK，对 manifest 中 android 模型逐条检查 `assets/<assetPath>` 存在，流式计算字节数与 SHA-256 并对比。已实测对 `_android_build` 的 debug APK 校验：Qwen Q4、Silero VAD、tiny 全部通过（APK 内 `assets/builtin-model.json` 也确认存在）。
- `.github/workflows/build.yml`：普通 PR/开发 CI 仍默认（缺失 tracked=false 本地大模型 SKIP）；`GITHUB_REF_TYPE == tag` 时执行 `--require-all`（正式发布候选必须齐全且 SHA 正确）。CI 不代替最终 APK/安装包检查，`--apk` 可在发布流水线对产物调用。
- 仍未实现：C++ ModelRegistry（阶段 3）、完整多文件 Manifest Schema v2、Android SAF 多文件导入/升级回滚等。

### 5. 验证记录

- **MinGW Vulkan+Qwen `echolrc-tests.exe`：全部单元测试通过**（在 `_vkbuild_out` 运行，含真实 whisper tiny token 测试；先出现过 2 个旧断言，其中 shift 来源已更新为 Manual，Qwen build 默认引擎期望按 `hasQwen3AsrSupport()` 分支）。
- 新测试验证：token 在 merge 后保留、split 在 token 边界按原生时间、split 在 token 内部按比例 Estimated、shift 更新采样、normalize 夹紧 token、splitLong 不丢 token/三态文本、编辑文本 fallback 不丢 token 且标 Estimated。
- 说明：本轮未重新打正式 Windows 安装包/Android release APK/Linux 包，也未创建 v0.6.5 GitHub Release 资产；代码与文档按版本号 0.6.5（app.rc/app.res、Android versionCode 14 等）更新。
- 后续：v0.6.6 ModelRegistry/Manifest v2、v0.6.7 ChunkScheduler/EngineSession/断点续识、v0.6.8 Alignment 实际模型、v0.7.0 六款 ASR、v0.7.1 歌词增强，详见 DEVELOPMENT_ROADMAP.md。

---

# EchoLRC v0.6.4 发布说明

发布日期：2026-12-26 · 许可：GPL-3.0-or-later

## 本轮更新（v0.6.4）

本轮是用户提供的《改造方案，涉及框架》与《补充.md》落地的**第一期**：按路线图阶段 1（P0）/阶段 2 起步重构 Core 的数据结构、时间戳来源、Whisper token、Audio Pipeline 纯逻辑与内置模型 Manifest，同时保留 0.6.3 所有旧接口/导出行为。完整路线见 [DEVELOPMENT_ROADMAP.md](DEVELOPMENT_ROADMAP.md)、[MODEL_MANIFEST.md](MODEL_MANIFEST.md)、[AUDIT_0.6.3.md](AUDIT_0.6.3.md)。

### 1. 统一 Timeline 数据结构（阶段 2 起步）

- 新增 `include/echolrc/timeline_types.h` + `src/core/timeline_types.cpp`：
  - `TimestampSource { Unknown, Native, ForcedAlignment, Estimated, Manual }` + `timestampSourceName()`。
  - `Token { text; startSample; endSample; confidence; timestampSource; }`。
  - `TranscriptText { rawText; normalizedText; editedText; empty(); }`。
  - `VocalEvent`（eventType/采样位置/confidence/source）、`TimelineItem` 草案。
- `Segment` 末尾追加 `timestampSource`、`tokens`、`texts`、`confidence`：旧的 `{start,end,text}` 聚合初始化、LRC/SRT/VTT/TXT/SYLT 导出与 JNI/CLI 二进制接口不删字段；旧测试全部通过。`echolrc.h` 仍为聚合头，并包含新分层接口。
- 转换时的时间来源：
  - whisper.cpp 每段/每个 token → `Native`。
  - Qwen3-ASR 全部句级时间 → `Estimated`（在 `qwen3_asr.cpp` 返回前与 `transcriber.cpp` 分支都标记，直接调用 runQwen3Asr 也不会丢标记）。
  - 长句按字符切分 `splitLongSegments` → 新段落 `Estimated`；用户合并/按时间/按文本拆分 → `Manual`；GUI 校对表回写 → `Manual`。
  - 兼容期 `text` 仍是规范/导出字段；`texts` 三态文本在 transcriber 结果输出时以引擎输出填充初值（后续 UI/规范化将分别写三态，rawText 原始输出保全仍待阶段 2 完整迁移）。
- 尚未实现：阶段 2 全部 UI/导出迁移到 `TimelineItem`、置信度填充、三态文本独立编辑 UI。

### 2. Whisper 原生 Token 时间戳 + 时间偏移

- `runWhisperPcm()` 在段循环里读取已启用的 `token_timestamps`：`whisper_full_n_tokens` / `whisper_full_get_token_data` / `whisper_full_get_token_text`；过滤 `id >= whisper_token_eot(ctx)` 的特殊 token；`t0/t1`（10ms）→ `*160` 得 16kHz 采样位置；置信度取 `td.p`；source=Native。
- 长音频 300 秒分块循环中，每个 token 的起止加上 chunk 的全局起始采样偏移 `first`；`offsetSeconds` 同时加到 token 采样位置（`llround(offset*16000)`）；`--maxSegmentChars` 长句切分目前不重算 token（legacy 回退）。旧段级输出不变。
- **实测**：新增 `testWhisperNativeTokens()` 用 `resources/models/ggml-tiny-q5_1.bin` 对 `tests/fixtures/speech-zh-16k.wav` 实际运行 `runWhisperEngine`，断言每段 `timestampSource==Native`、`!seg.tokens.empty()`、每个 token 采样位置在范围内、native source；MSVC 全部单元测试通过（日志显示 whisper model size 31.57 MB 实际加载推理）。

### 3. Audio Pipeline / ChunkScheduler 模块与 FFmpeg 修复

- 新增 `include/echolrc/audio/audio_pipeline.h` + `src/core/audio/audio_pipeline.cpp`：`buildAudioFilterChain(denoise, normalizeLoudness)`；transcriber 的 `runFfmpegToWav` 改用它，多个滤镜合并成单条 `-af`（denoise→loudnorm），修复原来连续两个 `-af` 导致覆盖的问题。
- 新增 `include/echolrc/audio/chunk_scheduler.h` + `src/core/audio/chunk_scheduler.cpp`：`ChunkPolicy`、`ChunkSpan`、`whisperSpeechPolicy()`、`planChunks()` 纯函数。transcriber 删除了 `kChunkFrames` 常量与手写分块/尾块合并计算，改为调用 `planChunks(total, whisperSpeechPolicy())`；当前策略仍保持旧行为（300 秒/无重叠/尾块<0.1s 并入前块），重叠去重与断点续识留待阶段 4。
- `CMakeLists.txt` ASRCORE_SOURCES 增加 `timeline_types.cpp`、`audio/audio_pipeline.cpp`、`audio/chunk_scheduler.cpp`（Android JNI 也复用 ASRCORE_SOURCES 自动获得新模块）。

### 4. 新分层框架接口（骨架，未替换现有调用路径）

- `include/echolrc/asr/i_asr_engine.h`：`IAsrEngine`（id/isAvailable/recognize/unloadModel）。
- `include/echolrc/alignment/i_aligner.h`：`ISpeechAligner`、`ISingingAligner`、`AlignmentOptions/AlignmentResult`（阶段 5 接入 Qwen3-ForcedAligner 等实际模型）。
- `include/echolrc/text/i_text_processor.h`：`ITextProcessor`、`TextProcessingOptions`、`ChineseVariant`（OpenCC 后续阶段）。
- 这些接口暂未由现有 whisper/Qwen 自由函数实现；属于框架起步，避免宣称已完成阶段 5–7。

### 5. 内置模型 Manifest 单一事实源（P0-3 起步）

- 新增 `model-manifest/builtin-model.json`，6 条记录：
  - Android: Qwen3-ASR-0.6B-Q4_K_M（589,560,480 bytes）、silero-vad-v6.2-F32（1,241,056）、ggml-tiny-q5_1（32,152,673）；
  - Windows: Qwen3-ASR-0.6B-Q8_0（850,423,456）、silero-vad-v6.2-F32、ggml-tiny-q5_1；
  - 每条含 fileName/sourcePath/sizeBytes/minSizeBytes/sha256/tracked（Qwen 大模型不入 git，tracked=false；tiny/silero 等 tracked 按资源实情）。
- 新增 `scripts/check_builtin_manifest.py`：校验 schema/唯一 id/相对路径/文件字节数/SHA-256；缺失 tracked=false 本地大模型时 SKIP，`--require-all` 用于发布前强制全部存在；已在本机全部 6 条 `OK`，并在 CI Linux job 增加 `python3 scripts/check_builtin_manifest.py`。
- Android `ModelStore.java`：运行时从 `builtin-model.json` asset 读取 android/asr 与 android/vad 的 fileName/assetPath/sizeBytes/sha256；`ensureBuiltinModel` 按 Manifest 复制并校验文件大小与 SHA-256（复制后校验；旧 asset 无 manifest 时回退 legacy 常量）。`builtinModelFileName()` 供 UI 使用；`MainActivity` 默认模型选择改用 Manifest 文件名，不再写死 Qwen 名。
- Android `app/build.gradle.kts` sourceSets.main.assets 增加 `../../model-manifest`（APK 内 asset 根为 `builtin-model.json`）。版本升至 0.6.4 / versionCode 13。
- 未完成：C++ `ModelRegistry` 全量 Manifest 解析（ASR/Alignment/Runtime 全类目）、多文件模型包导入/校验/卸载升级、发布前 `--require-all` 与 APK 内容检查；当前内置仍是 0.6.3 的 Qwen+tiny，不改选 Whisper Turbo（待决策）。

### 6. 测试/构建

- 新增测试：`testUnifiedTimelineTypes`、`testAudioFilterChain`、`testChunkScheduler`、`testWhisperNativeTokens`；MSVC `echolrc-tests.exe` 全部通过；`echolrc-cli --version` 应从 0.6.3 → 0.6.4（由版本 bump 保证）。
- 本次是重构第一期，不是全八阶段完成；后续：ModelRegistry/C++ Manifest、引擎生命周期/EngineSession、重叠分块与断点续识、Alignment 实际模型、六款 ASR 新 Adapter、OpenCC/VocalEvent、跨平台 Release 验证。详见路线图。

---

# EchoLRC v0.6.3 发布说明

发布日期：2026-12-26 · 许可：GPL-3.0-or-later

## 本轮更新（v0.6.3）

修复任务状态判断与「全选」按钮 bug；识别、播放器、导出、模型与 v0.6.2 相同。

### 根因

- `TaskQueue::snapshotLocked()` 原先写：`snap.running = workerRunning_ && !paused_`。
- `workerRunning_` 是「worker 线程已启动且仍存活」的标志：第一次 `start()` 后 `workerLoop()` 永久等待下一个任务，任务 Done/Failed 后线程并不会退出，因此 **任务全结束后 `snap.running` 仍为 true**。
- v0.6.2 的首选项禁用逻辑 `prefsPages_->setEnabled(!busy)` 与忙碌判定 `busy = snap.running || snap.active > 0` 因此一直为禁用；同样的错误判断还影响任务勾选回退、停止按钮启用、开始/暂停按钮启用。

### 修复

- `TaskQueue::snapshotLocked()`：`snap.running` 现在只在遍历到 `TaskState::Running` 任务时设为 true（与 `snap.active > 0` 一致），不再看 `workerRunning_`；头文件注释同步说明语义。
- `MainWindow`：忙碌状态统一按真实任务状态 `snap.active > 0` 判断（`refreshTaskList`、`onStop`、`onSelectAllToggled`、`onTaskItemChanged`、`onPreferences`）；开始/暂停/停止按钮与首选项禁用状态随任务结束即时恢复。
- 新增单元测试断言：`testQueuePauseAndResume` 在任务失败完成、worker 空闲后 `queue.snapshot().active == 0 && queue.snapshot().running == false`。
- workerLoop 增加终态兜底：`processTaskById` 返回后若任务仍为 Running（未知异常/未覆盖路径），明确置 Failed 并通知，不再可能永远停在「识别中」；补 `catch (...)` 未知异常处理。

### 修复：「全选」按钮在取消全选后点击不生效

- `selectAllCheck_` 是 tristate 复选框：用户点击时状态顺序为 `Checked(2) → Unchecked(0) → PartiallyChecked(1) → Checked(2)`。原连接把 `stateChanged` 的 `st == Qt::Checked` 当作全选，于是从 Unchecked 点击后得到 `PartiallyChecked` 被判断为“取消全选”，`setAllChecked(false)` 无变化，看起来点击无效。
- 现改为 `onSelectAllToggled(st != Qt::Unchecked)`：只有当点击后状态是 Unchecked 才取消全选；Unchecked→PartiallyChecked 以及 PartiallyChecked→Checked 都按全选处理。程序化刷新聚合状态仍用 `QSignalBlocker` 防止回环。
- 实测日志（2 个任务，1.5s 第一次点击、3.0s 第二次点击）：`total=2 checked=2 allState=2` → `checked=0 allState=0` → `checked=2 allState=2`；第二次点击恢复全选。

### 实测（0.6.3 GUI，Windows Vulkan+Qwen）

放置 Qwen Q8 + Silero 模型目录后，运行 `echolrc-gui.exe`，加入 `tests/fixtures/speech-zh.mp3` 并在 0.9s 触发「开始识别」；每 500ms 记录队列状态（节选）：

```
active=0 running=0 paused=0 prefsEnabled=1 startEnabled=1 pauseEnabled=0 stopEnabled=0   # 启动前
active=1 running=1 paused=0 prefsEnabled=0 startEnabled=1 pauseEnabled=1 stopEnabled=1   # Qwen 识别进行中
active=1 running=1 paused=0 prefsEnabled=0 startEnabled=1 pauseEnabled=1 stopEnabled=1
active=1 running=1 paused=0 prefsEnabled=0 startEnabled=1 pauseEnabled=1 stopEnabled=1
active=0 running=0 paused=0 prefsEnabled=1 startEnabled=0 pauseEnabled=0 stopEnabled=0   # 任务完成 → 首选项恢复可编辑
...（之后保持 prefsEnabled=1）
```

任务完成后生成 `song.lrc`（99 字节），stderr 含 `qwen3_asr` 推理日志；MSVC 单元测试全部通过（含新增 running 断言）；Windows Vulkan+Qwen GUI/CLI 编译通过并统一为 0.6.3。

### 新增：首选项「日志」页 + 详细运行日志与崩溃原因

- 「写入本地日志（默认关闭）」从「设置」菜单移入 **「设置 → 首选项… → 日志」**（README/发布说明同步）。旧菜单项与 `logAction_` 连接移除；`logCheck_` 复选框 + 说明文字 + 「打开日志文件夹」按钮。
- 开启时 `openDefaultLog("gui")` 后默认 `setLevel(Debug)`（环境变量 `ECHOLRC_LOG_LEVEL` 可覆盖）；`onToggleLogging` 保存 `config.json` 的 `logging`，关闭窗口时 `saveCurrentConfig` 同步日志/播放器设置。默认仍关闭、完全离线。
- 日志内容扩展为可还原运行过程：
  - `gui`：启动环境（版本/Qt/系统/kernel/arch/pid/exe/cwd/config/log/modelsDir/engine/model/language/threads/gpu/formats/player 设置/queue 状态）、用户打开首选项/导入模型、添加/拖入文件、开始/暂停/停止/移除勾选、任务勾选与全选、播放/方向键/快进快退、窗口关闭。
  - `queue`：workerLoop 进入/退出、领取任务、引擎/模型/语言/线程/GPU/参数、每档进度、识别返回（ok/cancelled/耗时/duration/chunks/segments/language/error）、导出/文件数/警告、任务完成、失败/取消/暂停退回原因。
  - `transcribe`：transcribeFile 开始参数、预处理 wav/时长、引擎开始/完成耗时与分段数、预处理失败原因。
  - `queue.ui`：每个任务 state/progress/checked/message 变化与队列快照迁移。
  - `qt.*`：Qt debug/info/warning/critical/fatal 消息（含文件行号）。
  - `crash`：Windows `SetUnhandledExceptionFilter` 记录未处理异常码、异常地址、模块基址与 RVA、ACCESS_VIOLATION 读/写类型与目标地址、`CaptureStackBackTrace` 原始栈回溯并 flush；`std::terminate` 也写入日志。崩溃仍交给 WER 继续生成 dump/事件日志。
- 实测：开启 logging 后一次真实 Qwen 识别（4.85s 素材）日志 55 行/8142 字节，包含启动环境、开始识别参数、VAD 进度、引擎结果、导出与完成快照；随后用隐藏钩子触发空指针写入，日志记录 `UNHANDLED EXCEPTION code=0xC0000005 address=0x... moduleBase=0x... rva=0x1DE0`、`ACCESS_VIOLATION kind=WRITE targetAddress=0x0` 与 28 层原始栈。

### 设置菜单：「导入模型」入口

- 「设置」菜单新增：**导入模型…** 与 **导入解压后的模型文件夹…**。
- 移除任务队列工具条上的「导入模型…」按钮，以及「文件」菜单里的同名两项；帮助→模型下载页的路径文案改为「设置 → 导入模型…」。`onImportModel/onImportModelFolder` 保留并记录用户所选文件/目录日志。

---
---

# EchoLRC v0.6.2 发布说明

发布日期：2026-12-25 · 许可：GPL-3.0-or-later

## 本轮更新（v0.6.2）

仅桌面端播放器/首选项改动；识别、导出、模型与 v0.6.1 相同（Qwen3-ASR + Silero VAD 等）。

### 播放器进度条

- `SeekSlider`（`QSlider` 子类）重写鼠标事件：左键点击任意位置即按点击位置定位；按住拖动时持续调用 `player_->setPosition()`，松开完成；拖动期间 `isSliderDown()` 阻止定时 `positionChanged` 覆盖滑块。
- QSS：轨道 6px（原 4px）、滑块 14px（原 12px），命中区域高度 24px；滑块设为 Expanding 并在工具条里 stretch 4:1（原 3:2）优先占用宽度——窗口越宽进度条越长，窄窗口自动缩短，文件名标签让位。
- 时钟标签和 `timeline_` 仍由 `onPlayerPosition` 同步更新。

### 左右方向键与长按倍速

- 应用级 `eventFilter` 捕获 `Key_Left` / `Key_Right`（仅主窗口激活、已加载时长>0、且焦点不是 QLineEdit/QAbstractSpinBox/QTextEdit/QPlainTextEdit；首选项等对话框激活时不抢占）。Qt auto-repeat 事件被忽略，长按节奏由自己的 `QTimer` 控制。
- 短按：`player_->setPosition(position ± seekStepSeconds*1000)`，夹紧到 `[0, duration]`，状态栏显示「快退/快进 N 秒」。
- 长按：按下启动 450ms `seekHoldTimer_`；若首选项启用长按倍速，则进入倍速状态并每 500ms 触发一次 `seekByDirection(dir, true)`，每次步进 = `seekStepSeconds × longPressSpeedFactor`；状态栏显示「倍速快进/快退 2.00×（每步 10.0 秒）」。松开或窗口失活即停止定时器并显示「已退出倍速快进/快退」。**此处的倍速是快进/快退定位速度的倍数，不改变音频播放速率/音调。**
- 新设置项（`Config`，JSON 持久化）：`seekStepSeconds` 默认 5（范围 1–120）、`longPressSpeed` 默认 true、`longPressSpeedFactor` 默认 2.0（范围 1.0–8.0）。首选项新增「播放器」分类页：步长 QSpinBox、长按倍速 QCheckBox + QDoubleSpinBox（勾选联动启用），改动即时 `saveConfig`；关闭窗口时调用 `saveCurrentConfig()` 保存全部设置。

### 实测（`echolrc-gui.exe`，Windows Vulkan+Qwen 构建，2026-12-25）

用 ffmpeg 将 `tests/fixtures/speech-zh.mp3` 循环拼为 63.684 秒的 `long.mp3`，通过自动化事件测试（播放→暂停后读 `player_->position()`）：

| 操作 | 结果（ms） | 说明 |
|---|---:|---|
| 初始 | 1190 | 时长 63684 |
| 点击进度条中点 | 31778（slider 499） | 约 50% 定位 |
| →（默认步长 5s） | 36778 | +5000 |
| ← | 31778 | −5000 |
| 按住 → 1300ms（默认 2×） | 56778 | +5s +10s +10s（450ms 后每 500ms 一步） |
| 松开 | 56778 | 不再变化 |
| 从 25% 拖到 75% | 48017（slider 754） | 约 75.4%，拖动生效 |

- 自定义配置 `seekStepSeconds=7, longPressSpeedFactor=3.0`：点击中点 31778 → 右 38778（+7000）；按住右 1300ms 到 63684（+7 +21 +21，夹紧时长末尾）；关闭后 config.json 仍为 7 / true / 3.0。
- 自定义配置 `seekStepSeconds=7, longPressSpeed=false, factor=3.0`：按住右 1300ms 停在 38778（仅首次 7 秒），不进入倍速。
- 首选项「播放器」页截图验证四个左侧分类与右侧控件正常渲染；主窗口截图验证进度条新样式/拉伸。
- 以上为代码级/自动事件测试结果；未做人工鼠标拖动长按体验测试。

---

# EchoLRC v0.6.1 发布说明

发布日期：2026-12-25 · 许可：GPL-3.0-or-later

## 本轮更新（v0.6.1）

**v0.6.1 是 v0.6.0（Qwen3-ASR 引擎）的修复版；v0.6.0 的 Release 已撤回，请使用 v0.6.1。**

### 三项修复

1. **拖入任务队列不再自动开始识别**：`dropEvent()` 去掉 `autoStartAfterAdd()`。拖入文件/文件夹只加入队列并提示「未自动开始，点击『开始识别』后再执行」。通过「添加音频文件…/添加文件夹…」对话框添加的路径保持原有自动开始行为（如希望全部手动，可再调整）。
2. **底部「暂停」现在真正暂停**：此前 `TaskQueue::pause()` 只把 `paused_=true`（不再领取新任务），正在运行的 whisper.cpp / Qwen3-ASR 识别并不会停，所以只有一个任务时看起来完全无效。现在任务运行时的取消检查同时看 `cancelActive_` 与 `paused_`；暂停会通过取消回调中止当前推理，在 `processTaskById` 中把该任务退回 `Pending`、进度清 0、消息「已暂停」，不算取消/失败；点「继续」后 worker 从头重新执行该任务（不是断点续算）。`cancelAll()` 仍优先标记 Cancelled。
3. **修复点击「播放」闪退（访问冲突 0xc0000005）**：Windows 事件日志与崩溃 dump 指向 `Qt6Core.dll` 的 `qt_qFindChild_helper`（RVA 0xc5404 / 导出 `_Z20qt_qFindChild_helper...`）。根因是 `onPlayerPosition()` 中 `centralWidget()->findChild<QLabel *>("clockLabel")`：本窗口从未调用 `setCentralWidget`，`centralWidget()` 恒为 nullptr，QMediaPlayer 一发出 `positionChanged` 就崩溃（0.5.1 已有此问题）。现改为 `this->findChild<QLabel *>("clockLabel")`。同时暂停按钮 tooltip 更新为「中止当前任务并挂起队列；继续时从头重新识别」。

### 界面交互改进（同一 v0.6.1）

- **任务列表勾选**：每个任务前有勾选框（点选/取消）；列表上方有「全选」三态复选框；「开始识别」只处理已勾选的 Pending/Failed/Cancelled 任务（未勾选不启动）。识别进行中勾选框会回退并提示，服务层 `setTaskChecked/setAllChecked` 也拒绝在存在 Running/exporting 任务时修改。
- **停止按钮**：队列按钮区新增「停止」——若正在识别，会挂起队列并取消当前推理，当前任务为「已取消」，其余已勾选待处理任务保留；可再次点击「开始识别」继续（已取消且仍勾选的任务会被重试）。「暂停」保持为可断点前挂起（重试从头）。
- **移除按勾选批量生效**：原「移除」改为「移除勾选」，删除所有已勾选任务；移除旧「清空」按钮（`onClear` 实现保留未使用）。
- **首选项对话框**：右侧上半部分的识别参数整体移入「设置 → 首选项…」(Ctrl+,)：`QDialog` 左栏分类（识别 / 导出与内嵌 / 高级），右栏对应页面。沿用原控件与信号，修改即时写入队列选项；有任务运行中（running/active）时页面整体禁用。设置 dock 不再存在；`面板` 菜单对应移除，布局改用新 key `ui/dockState_v062`。
- **默认布局**：右侧自上而下为 时间轴 → 歌词校对 → 播放器，播放器固定在右侧最底端（原识别参数位置腾出）。
- **帮助 → 模型下载…**：弹出页面（`QTextBrowser`，HTML 链接用系统浏览器打开），列有 Qwen3-ASR Q8_0/Q4_K_M、Silero VAD、上游 Qwen3-ASR、whisper.cpp GGUF、sherpa-onnx、faster-whisper 的说明与下载链接；应用自身不联网下载。

### 版本与打包

- 版本统一 **0.6.1**：CMake、`kVersion`、`app.rc/app.res`（FileVersion/ProductVersion 均 0.6.1）、NSIS、Android `versionCode 10 / versionName 0.6.1`、Linux 脚本与文档。
- 功能同 v0.6.0：新增 Qwen3-ASR-0.6B 引擎（transcribe.cpp + Silero VAD 句级时间；Windows Q8_0、Android Q4_K_M），Windows whisper.cpp Vulkan GPU 后端保留，whisper tiny 仍为可选回退。v0.6.0 的全部资产已重新构建为 0.6.1。
- 回归：MSVC 核心/CLI 单元测试通过；MinGW Vulkan+Qwen GUI/CLI 编译通过；Android 0.6.1 APK 重新签名构建（versionCode 10），Linux 4 包与 GUI 重新生成；本机实测 CLI `qwen3-asr`（中文 4.85s 样本约 1.3s）与英文样本句级时间正常。
- 已知限制同 v0.6.0（VAD 句级估算非逐词；Qwen 仅 CPU；Android 0.6.1 仅静态校验，构建时 adb 无设备；Windows 安装包约 977 MiB，APK 约 666 MB）。

---

# EchoLRC v0.6.0 发布说明

发布日期：2026-12-25 · 许可：GPL-3.0-or-later

## 本轮更新（v0.6.0）

**主题：新增内置 Qwen3-ASR-0.6B 高精度引擎（transcribe.cpp + Silero VAD 句级时间），替代原先默认的 whisper tiny。**

### 背景与模型

- 桌面端内置 **Qwen3-ASR-0.6B-Q8_0.gguf**（850,423,456 字节）；Android 内置 **Qwen3-ASR-0.6B-Q4_K_M.gguf**（589,560,480 字节）。两者来自用户提供的 `E:\模型\ASR`，是 [transcribe.cpp](https://github.com/handy-computer/transcribe.cpp) 的 GGUF（`general.architecture=qwen3_asr`、`stt.*` 元数据），不能用 whisper.cpp/sherpa-onnx 加载。
- 新增 **Silero VAD v6.2** 辅助模型 `silero-vad-v6.2-F32.gguf`（1,241,056 字节，transcribe.cpp 官方配套，MIT）。
- **关于时间戳**：Qwen3-ASR 模型本身不输出时间轴；官方带时间戳需要另一个 `Qwen3-ForcedAligner-0.6B`（transcribe.cpp 目前不支持）。本版本按用户选择采用 **VAD 分段估算句级时间**：Silero VAD 按停顿切成语音段（最长约 12 秒一段；连续语音会在最长停顿处再切），每段交给 Qwen3-ASR 识别；段内再按句末标点 `。！？；;!?…` 分成句，句子的起止时间按该段内 UTF-8 码点数比例分配。时间为**句级估算**，不是逐词/逐字 forced alignment；VAD 边界来自实际语音停顿。

### 实现

- 新增 `src/core/qwen3_asr.cpp`：调用 transcribe.cpp 的 C API（`transcribe_model_load_file` / `transcribe_session_init` / `transcribe_run`）与 VAD API（`transcribe_model_load_file` 的 VAD 角色 / `transcribe_vad_run`）；16kHz mono float PCM 输入；支持取消回调、进度提示、自动语言检测、语言提示（zh/en/yue/ja/ko 等 30 种）。
- 新引擎 id **`qwen3-asr`**：`Engine::Qwen3Asr`、`parseEngine`/`engineId`/`listEngines`、`classifyModel` 识别 `qwen3-asr` GGUF（`family="qwen3-asr"`，Silero 文件归为 `vad` 不显示为 ASR 模型）、CLI `--engine qwen3-asr` 与自动默认模型（桌面 Q8_0 优先）、GUI 引擎列表/英文描述/无模型提示；GUI 默认选 Q8_0，Android 默认选 Q4_K_M。
- `Config.defaultsRevision = 3`：带 Qwen 运行时的构建，新配置默认 `engine="qwen3-asr"`；旧配置（revision<3）若模型库中确有 Qwen 模型且原引擎是 whisper.cpp，则迁移到 qwen3-asr；无 Qwen 模型（如 Linux 构建）保持原默认。
- **Windows**：以 MinGW 13.1 将 transcribe.cpp 0.6.0 编成独立共享运行时（`libtranscribe.dll` + `ggml.dll` / `ggml-base.dll` / `ggml-cpu.dll`，静态隔离它自带的 ggml，避免与 whisper.cpp 的 ggml 符号冲突）；EchoLRC 以 `ECHOLRC_WITH_QWEN3_ASR=ON` 链接其导入库。Windows 0.5.2 的 Vulkan whisper 构建选项保留。transcribe.cpp 编译需 `_WIN32_WINNT=0x0601`（MinGW 13 头文件缺 `THREAD_POWER_THROTTLING_STATE`）；本仓库内 `third_party/transcribe/` 含其 C 头文件、LICENSE/THIRD-PARTY-LICENSES、Windows DLL 与导入库。Qwen3-ASR 引擎当前用 CPU（Q8_0 在 RTX 3060 环境 CPU 上 4.85s 样本约 0.86s，已足够快）；未给 transcribe.cpp 开 Vulkan。
- **Android**：用 NDK r27 交叉编译 transcribe.cpp 0.6.0 为 arm64-v8a 共享库（`libtranscribe.so` 37.8MB + `libggml*.so` 共 12.7MB）放入 `jniLibs/arm64-v8a`；`libasrcore.so` / `libecholrc_jni.so` 已重编并链接。`android/app/src/main/assets/models/` 打包 Q4_K_M 590MB 与 Silero VAD（`noCompress "gguf"`）；首次启动 `ModelStore.ensureBuiltinModel` 把二者复制到 `files/models` 并写 marker（`.builtin_qwen3_model_installed`），老安装升级也会补装；`ModelEntry` 将 qwen 模型归到 `qwen3-asr`，默认模型下拉优先选 Q4_K_M；Silero VAD 文件不显示为识别模型。Q4_K_M 大模型不进 git（`.gitignore` 忽略，打包前从本机复制）。
- `tests/unit_tests.cpp`：更新引擎数量为 4，新增 `parseEngine("qwen3-asr")` / `engineId` 断言。
- 文档：中英 README 增加 v0.6.0 段；`docs/BUILD.md` 增加 Qwen3-ASR/transcribe.cpp 构建说明；`docs/ARCHITECTURE.md`/`docs/RELEASE.md` 等同步；`docs/RELEASE_NOTES.md` 本段。

### 实测（Windows，本机 RTX 3060 / i7 级 CPU）

- `echolrc-cli.exe transcribe tests\fixtures\speech-zh.mp3 --engine qwen3-asr --model resources\models\Qwen3-ASR-0.6B-Q8_0.gguf --language auto --formats lrc,txt --out …` → exit 0，1.29s（4.85s 音频），生成：
  ```
  [00:00.16]今天天气很好。
  [00:02.02]我们一起去公园散步吧。
  ```
  （2 个 VAD/标点分段，简体中文 + 标点；Silero VAD 日志 `silero_vad: using cpu backend`，Qwen3-ASR 输出与官方 transcribe-cli 的整段文本一致）。
- 不给 `--engine/--model` 的新配置（带 Qwen 运行时的 Windows 构建）自动选中 `qwen3-asr` 与 `Qwen3-ASR-0.6B-Q8_0.gguf`：英文样本 `speech-en.wav`（9.35s）1.75s，3 个句级分段（Hello world. / This is a local speech recognition test. / The quick brown fox jumps over the lazy dog.），时间来自 VAD。
- 前端 transcribe-cli 单独对比（CPU，Q8_0）：4.85s 中文样本 `realtime: 6x (861.2 ms)`，输出 `今天天气很好，我们一起去公园散步吧。`、`detected-language: zh`；证明模型/运行时本身可用。

### 已知限制（重要）

- **Qwen3-ASR 的时间轴是 VAD 句级估算**，不是官方 ForcedAligner 的逐词时间；同一 VAD 段内多句按字符比例分时。背景音乐/连续唱腔可能让 VAD 边界偏移或整段兜底，需要校对；可修改 `qwen3_asr.cpp` 中的 `max_speech_ms` 等参数进一步调优。
- Qwen3-ASR 当前仅 CPU；不读取 `useGpu`/翻译选项（模型不支持 translate；transcribe.cpp 的 Qwen3-ASR 文档注明不支持 streaming/VAD 自带的 timestamps 等）。whisper.cpp 仍保留原有 Vulkan GPU 路径和作为可选回退引擎（安装包仍含 ggml-tiny）。
- Android 0.6.0 的 APK 仅做打包/签名/静态校验，**未在真机点测**（构建时 adb 无设备）；Q4_K_M + 4 个 JNI `.so` 的 Android 运行需要后续真机验证。仅 arm64-v8a。
- Windows 安装包体积显著增加（+Q8_0 850MB + VAD 1.2MB + 运行时 DLL），Android APK 从约 61MB 增至 666MB（Q4_K_M 590MB+VAD+运行时）；安装/首次启动需要相应磁盘空间与复制时间。
- transcribe.cpp 的模型路径在 Windows 用 `fopen` 系接口（非宽字符）；发布路径（安装目录/`files/models`）为 ASCII，正常；如把模型手动放到含中文的自定义路径可能加载失败，请用应用内导入（存到用户模型库）或英文路径。
- Linux 发布包仍为 whisper/ONNX 引擎，不含 Qwen 运行时与 Qwen 模型；`ECHOLRC_WITH_QWEN3_ASR` 默认 OFF（`third_party/transcribe/windows` 仅 Windows 运行时）。
- 其余既有局限见下文 v0.5.x 段。

---

# EchoLRC v0.5.2 发布说明

发布日期：2026-12-25 · 许可：GPL-3.0-or-later

## 本轮更新（v0.5.2）

**主题：Windows 版 whisper.cpp 启用 Vulkan GPU 后端，修复「勾选 GPU 加速但仍由 CPU 推理」。**

### 根因

- v0.5.1 及更早的 Windows 发布包在 CMake 配置时 `ECHOLRC_WITH_VULKAN=OFF`、`GGML_VULKAN=OFF`，**没有编译任何 whisper.cpp GPU 后端**。
- GUI 勾选「GPU 加速」只是把 `TranscribeOptions.useGpu=true` → `whisper_context_params.use_gpu=true` 传入；whisper.cpp 的 `whisper_backend_init_gpu()` 只枚举到 CPU，日志为 `device 0: CPU (type: 0)` / `no GPU found`，随后 `whisper_backend_init()` 仍加入 CPU 后端完成推理（静默回退）。CLI `--gpu` 同样无效。
- 该复选框只对 whisper.cpp 引擎生效；sherpa-onnx / faster-whisper 不读取 `useGpu`。

### 修复与变更

- Windows GUI/CLI 现在以 **Vulkan SDK 1.4.370.0**、`-DECHOLRC_WITH_VULKAN=ON` 重新构建，ggml Vulkan 后端（含 SPIR-V 着色器）静态链接进 `echolrc-gui.exe` / `echolrc-cli.exe`。可执行文件约 50 MB（此前约 32 MB）。
- Windows CI 增加「安装 Vulkan SDK」步骤，并在 GUI 配置时传入 `-DECHOLRC_WITH_VULKAN=ON`（所以 CI 的 Windows 便携产物也带 Vulkan 后端）。
- CMake 选项默认值仍为 OFF（Linux/ARM/Android 与普通桌面构建不强制要求 Vulkan SDK）；正式 Windows 发布包显式 ON。
- `docs/BUILD.md` 新增「Windows GPU（Vulkan）构建」：Vulkan SDK 所需文件、为什么源码/构建路径必须是纯 ASCII（ggml-vulkan 的着色器生成命令在含 `&` / 中文的路径下会被 cmd 拆坏：`'歌词生成软件_开发说明书' is not recognized` / `Error opening file ... (Invalid argument)`，可用 `mklink /J` 建 ASCII 目录联接）、完整命令和验证方法。
- 版本升至 **0.5.2**（Android `versionCode 8 / versionName 0.5.2`）；功能/修复与 0.5.1 相同（合并 PR #1：暂停死锁、防覆盖+原子导出、MP3 事务写、Android 取消/完成语义、长音频 PCM 分块，以及维护者跟进）。

### 实机验证（Windows，RTX 3060 Laptop / NVIDIA 576.88 / Vulkan 1.4.x）

- 用启用 Vulkan 的 `echolrc-cli.exe transcribe tests\fixtures\speech-zh.mp3 --model ggml-tiny-q5_1.bin --language zh --gpu`（在临时副本上）运行，stderr 出现：
  - `ggml_vulkan: Found 2 Vulkan devices:` → `0 = NVIDIA GeForce RTX 3060 Laptop GPU`、`1 = Intel(R) Iris(R) Xe Graphics`
  - `whisper_model_load: Vulkan0 total size = 31.57 MB`
  - `whisper_backend_init_gpu: using Vulkan0 backend`
- 同一 4.85 秒样本：v0.5.1（CPU，45.33s）→ v0.5.2 Vulkan 冷启动（含着色器缓存初始化）11.16s → 缓存复用 0.55s。CPU 与 Vulkan 的 LRC 文本/时间戳一致（仅标题来自文件名不同）。
- 12 秒真实歌曲片段：`--gpu` 总耗时约 1.1s；其间 `nvidia-smi` 采样显示显存 526→738 MiB，GPU 利用率有活动。
- 没有 Vulkan 设备时，whisper.cpp 会打印 `no GPU found` 并回退 CPU（不会再假装使用 GPU）。需安装可用的 GPU/Vulkan 驱动；无需另行安装 SDK。
- 本地 MSVC 核心/CLI/测试、Qt Vulkan GUI/CLI 编译通过；完整单元测试通过（含 PR 新增测试）；Android/ Linux 产物按 0.5.2 重新打包。

### 已知限制

- `useGpu` 仍只影响 whisper.cpp；sherpa-onnx / faster-whisper 的 GPU 路径未实现/未验证。
- GPU 设备由 whisper.cpp 默认选第 0 个 Vulkan 设备（本机为 RTX 3060 独显）；暂不提供设备选择 UI。
- Vulkan 首次运行需要编译/缓存着色器（本机约 11s，之后约 0.55s 同一样本）。
- 仅 Windows 发布包启用 Vulkan；Linux 发行包、Android 仍为原后端。
- Android 0.5.2 APK 仅静态校验（签名 v2/v3、versionCode 8、versionName 0.5.2、arm64-v8a、无 INTERNET）；真机交互/多引擎/GPU 仍待人工确认。

---

# EchoLRC v0.5.1 发布说明

发布日期：2026-12-23 · 许可：GPL-3.0-or-later

## 本轮更新（v0.5.1）

在 v0.5.0 基础上合并社区贡献者 YMY873 的 [PR #1 · Fix/reliability audit](https://github.com/lymemm/EchoLRC/pull/1)（3 个 commit，经维护者批准 CI 后三平台全部通过），并追加维护者跟进提交：

1. **修复桌面队列“暂停”死锁**：`TaskQueue::pause()` 曾在持有 `mutex_` 时调用 `notify()`（再次锁同一非递归互斥量）→ 点击暂停会让 UI 卡死。现在在锁外通知；新增带超时的队列暂停/恢复单测。
2. **导出不再静默覆盖已有歌词**：默认不覆盖——目标文件名已存在时统一采用 `song (2).lrc/.srt/...` 编号；新增显式 `--overwrite` 与 `ExportOptions::overwrite`。文本写出改为临时文件 + 原子发布（`src/core/file_transaction.h`），避免截断损坏；修复 `writeTextFile` 的路径/目录替换等边界。
3. **MP3 内嵌歌词改为事务式**：先在原 MP3 同目录的临时目录对副本写入，回读校验（USLT 全文 / SYLT 每句毫秒+文本）通过后才备份并用原子替换发布；各次重试都从原件重新复制，失败时原文件保持不变（不再需要用户手工恢复 `.bak`）；`Utf8FileStream` 修复 64 位大块读写、错误检测、`fsync`；Windows 改用宽字符 `_wsopen`。
4. **非 MP3 的混合导出**：启用 MP3 内嵌但输入不是 MP3 时，改为正常导出 LRC/SRT/VTT/TXT 并给 `ExportResult::warning`（“已跳过 MP3 内嵌歌词”），不再让整个任务导出失败。
5. **Android 取消/完成语义**：`cancelAll()` 现在通过 JNI `CancelListener` 真正中断当前任务（复制音频、FFmpeg 解码 interrupt_callback、Whisper 推理）；中途取消标 `CANCELLED` 并清理临时 WAV/输入副本；仅在导出/内嵌完成后才置 `DONE`（此前会提前写 DONE/100）。`TaskModel.saveAll` 改用 `AtomicFile`，RUNNING 状态先落盘，`START_NOT_STICKY`，并用主线程 Handler 串行化 worker 退出与新的启动请求，避免“退出时吃掉一次开始”。
6. **Android 长音频分块不再依赖 ffmpeg.exe**：新增 `src/core/standard_wav.h`，直接解析 16kHz/单声道/16-bit PCM WAV，按 300 秒 PCM 帧分块进入 `runWhisperPcm()`；`runWhisperEngine` 同用此读取器。修复 Android 上 >5 分钟音频分块因外部可执行文件不存在而失败。
7. **CLI / 路径修复**：`batch` 现在真正应用 `--out`（保留输入子目录结构）、`--prompt`、`--offset`、`--overwrite`；Windows 从 `CommandLineToArgvW` 取 Unicode argv；`findFfmpeg`/`findExecutable`/`defaultConfigPath` 使用宽字符环境；Qt 侧 `QFile::encodeName` 改 `toUtf8`（中文/emoji 路径），新增带非 ASCII 路径的回归测试。
8. **CI / 测试**：`ctest`（单元测试 + `tests/cli_smoke.cmake` 的 tiny 模型真实批量识别、--out 子目录、防覆盖/偏移）；Linux `ldd` 缺库检查、移除假的 Wayland 冒烟；Windows CI 补 `qoffscreen.dll`、GUI 离屏冒烟；Android CI 用 apksigner/aapt 校验 arm64、无 INTERNET 权限；MSVC 加 `/utf-8`。新增 `docs/MAINTENANCE_AUDIT.md`、`AGENTS.md`、`file_transaction.h`、`standard_wav.h`、`jni_helpers.h`、`cli_smoke.cmake` 与多项单测。
9. **维护者跟进（合并后同一 0.5.1 中）**
   - 以 PR 源码用 NDK 重新编译 `libecholrc_jni.so` / `libasrcore.so` 并更新 `android/app/src/main/jniLibs/arm64-v8a/`（PR 原提交只改 JNI C++，未更新预编译 `.so`，直接出包会在运行时找不到 `transcribeWavCancellable` / `convertToWavCancellable`）。
   - `reexportTask()` 覆盖语义：校对后点击「重新导出」只覆盖**本任务上一次导出的产物**（从其 `outputFiles` 推导基名，如 `song (2)`），不会生成新的 `song (3)`，也绝不覆盖目录里预先存在的手工同名歌词；新增回归测试。
   - Windows CI 的 `vcvars64.bat` 不再写死 `VS 2022 Enterprise` 路径：用 `vswhere -latest -products * -requires …VC.Tools.x86.x64 -property installationPath` 找到安装，再走相对子路径 `VC\Auxiliary\Build\vcvars64.bat`（Enterprise/Professional/Community 通用）。
   - 版本统一升至 **0.5.1**：CMake、`echolrc.h`、`app.rc/app.res`（windres -O coff）、NSIS `APP_VERSION`、Android `versionCode 7 / versionName 0.5.1`、Linux 打包脚本与文档/截图。

## 验证摘要（v0.5.1）

- **PR #1 CI**（已由维护者批准 `action_required`）：run [51232475120](https://github.com/lymemm/EchoLRC/actions/runs/51232475120) 的 Linux / Windows / Android 三个 job 全部 **success**（含 ctest、Linux GUI 离屏、Windows GUI 离屏、Android debug APK 签名/权限校验）。
- **本地**：MSVC 重编核心 + CLI + tests 通过，`echolrc-tests` 输出「全部单元测试通过」（含 PR 新增的暂停/防覆盖/MP3 事务/WAV 分块测试以及本轮的 reexport 覆盖回归测试）；MinGW Qt GUI 重编 `BUILD_OK`；NDK 重编 JNI 成功且新 `.so` 含新增 Cancellable 符号。
- **0.5.1 资产**：Windows 安装器、Android 0.5.1 release APK（versionCode 7 / 0.5.1，真机覆盖安装冷启动）、Linux GUI ELF（main push CI）、4 个 Linux deb/rpm 重打；SHA256 见 `dist/SHA256SUMS.txt` 与 Release 资产。

## 已知限制

- 贡献者的审计明确未做真机/多引擎验证：sherpa-onnx / faster-whisper 实际推理、GPU 加速、正式安装器的全部交互仍需人工确认。
- Android release APK 仍需使用仓库外 release keystore 重签；debug APK 不可覆盖正式版。
- v0.5.0 的界面行为在合并后保持不变（默认中文 / LRC+TXT / GPU+Syt 勾选、USLT/SYLT 拆分、模型分级等）；本次 PR 另外改了“不覆盖已存在导出文件”的默认策略，需要覆盖时使用 CLI `--overwrite` 或删除/改名旧文件；GUI 的「重新导出」按上述语义覆盖本任务上次产物。
- 其余 P2/P3（进度通知全量复制、分块重复加载模型、Wayland 实机、模型下载、多引擎矩阵）仍待后续版本。

---

# EchoLRC v0.5.0 发布说明

发布日期：2026-12-22 · 许可：GPL-3.0-or-later

## 本轮更新（v0.5.0）

针对 Windows 端实际使用反馈的 10 类问题逐项修复，并同步到共享核心、CLI 与 Android 端代码：

1. **任务队列可用性**
   - 导入音频（文件 / 文件夹 / 拖拽 / 项目目录）后**自动开始识别**，无需再手动点「开始识别」。
   - 点击「开始识别」时会把所有 **Failed / Cancelled** 任务自动重新排队（此前失败后按钮被禁用，无法重试）；按钮文字变为「▶ 开始识别 / 重试失败」。
   - 「移除」可删除失败、完成或运行中的任务（运行中的任务会先请求取消当前识别）；选中任务后即可移除。
   - 修复 Windows 可执行文件没有图标的问题：windres 必须用 `-O coff` 生成 COFF 资源对象；CMake 现将资源对象复制到构建目录并以相对路径传给 MinGW 链接器（规避中文路径问题）。`EchoLRC.exe` 的 FileVersion/ProductVersion 现正确显示 **0.5.0** 与图标。
2. **导出格式说明与 USLT / SYLT 拆分**
   - 为 LRC / SRT / VTT / TXT 增加 tooltip 及一行格式说明：「LRC=带时间标签歌词（可导入继续校对）；SRT=视频字幕；VTT=网页字幕；TXT=纯文本歌词」。
   - 「MP3 内嵌歌词」拆成两个独立勾选项：**SYLT（带时间轴同步歌词，默认勾选）** 与 **USLT（无时间轴纯文本歌词，默认不勾选）**；CLI 新增 `--embed-uslt` / `--embed-sylt`（`--embed` 仍同时写入两者），配置新增 `embedUslt` / `embedSylt` 字段并兼容旧 `embedMp3`。
3. **默认语言**：识别语言默认改为 **zh（中文）**；旧配置（language=auto 或缺失）首次升级时迁移为 zh。
4. **默认选项与精简参数**：默认勾选 **GPU 加速 / 写入前备份 / LRC / TXT / SYLT**；移除对转文字无用的「降噪」与「响度归一化」界面选项（固定关闭）。旧配置首次升级时应用以上 v0.5.0 默认值（`defaultsRevision` 2）。
5. **对导入 MP3 内嵌歌词的支持与写入校验**
   - 歌词校对工具栏新增「**导入 MP3 歌词**」按钮：读取当前 MP3 的 ID3v2 标签并载入校对表格；优先 **SYLT**（带时间轴），无 SYLT 时回退 **USLT**（LRC 文本；若为无时间轴纯文本则按行平均分配时长）。
   - 核心 `writeMp3Lyrics()` 现在每次写入后都**回读校验**：SYLT 比对句数、每句开始毫秒与文本；USLT 比对整段歌词文本。任一不一致即重试，**最多重试 3 次**（总尝试 4 次）；仍失败返回带用户指定文案的错误：`往 <文件>.mp3 文件中导入歌词失败，原因：“<原因>”`。该逻辑同时覆盖桌面导出、CLI `embed`、Android 原生写入与 Android 任务完成/重新导出路径。
   - 写入 USLT 时只替换 description=`EchoLRC` 的旧 USLT，避免重复帧；未勾选的标签保持原状；失败重试不会重复备份。
6. **SpinBox 上下箭头与对齐**：去掉 Qt 不支持的 QSS 边框三角形 hack（它会渲染成小方块），恢复 Fusion 原生上下箭头；「整体偏移(秒)」标签、输入框与同排按钮统一 28px 高度并垂直居中。
7. **歌词校对性能**：进度刷新不再每次重建整张歌词表格（仅在任务状态/句数/时长/错误变化时加载）；修改一句只更新发生变化的单元格并阻止信号递归；选中行不再全表解析时间。大幅降低识别进行中与编辑时的卡顿。
8. **其他推理引擎模型选择修复**：模型下拉框现在**只列出与当前推理引擎兼容的模型**（按 engine family 过滤），切换引擎会自动选该引擎可用的默认模型（whisper→tiny，sherpa→SenseVoice/Paraformer，faster-whisper→base）。不再把 `ggml-tiny-q5_1.bin` 显示给 sherpa-onnx / faster-whisper 并在运行时才报错；没有兼容模型时给出明确的导入指引（sherpa 需 `model.onnx` 或 `model.int8.onnx` + `tokens.txt`；faster-whisper 需 `model.bin`）。GPU 仅 whisper.cpp 生效。
9. **模型分级（依据《模型.xlsx》）**：识别参数新增「**模型分级**」下拉：全部分级 / 轻量级 / 均衡主力 / 高精度 / 中文优化，与「推理引擎 → 本地模型」两级联动过滤。映射：whisper.cpp 与 faster-whisper 的 tiny/base=轻量级、small/medium=均衡主力、large-v3-turbo=高精度；sherpa-onnx 的 SenseVoiceSmall、Paraformer-zh=中文优化，Whisper ONNX=均衡主力。分级文案同步为「轻量级 / 均衡主力 / 高精度 / 中文优化」。
10. **跨端同步与版本 0.5.0**
   - Windows 桌面、CLI 与 Android 共享核心的 USLT/SYLT 拆分、回读校验与重试、新默认值全部生效；Android 同步：默认中文、默认 LRC+TXT 格式项、默认勾选 SYLT 并新增 USLT 独立复选框、加入音频后自动开始识别、失败/取消任务点击「开始识别」自动重试（`RecognizeService.retryFailed`）。
   - `kVersion`、CMake 工程版本、Windows 资源（app.rc / app.res）、NSIS `APP_VERSION`、Android `versionCode 6 / versionName 0.5.0`、Linux 打包脚本全部升至 **0.5.0**。

## 验证摘要（v0.5.0）

- **构建**：`tools\build-win-gui.cmd` 与 `tools\build-win-core.cmd` 通过（Qt 6.11.2 MinGW / MSVC）；核心单元测试全部通过；GUI 内嵌资源生效（`FileVersion=0.5.0`、`ProductVersion=0.5.0`、`FileDescription=EchoLRC offline audio transcription and lyric generation`）。
- **默认值（离屏、全新隔离配置）**：`language=zh`、`formats=1001`（LRC+TXT）、`embedSylt=1`、`embedUslt=0`、`gpu=1`、`backup=1`（由界面/配置核对），模型下拉不再显示不兼容的 ggml 模型。
- **模型分级过滤（离屏，带测试模型库）**：whisper.cpp 全部 5 个分级模型；`light` → base+tiny；`balanced` → small+medium；`high` → large-v3-turbo；`chinese` → 无匹配（提示）；sherpa-onnx → paraformer-zh/sense-voice（中文优化）+ whisper-base（均衡主力）；faster-whisper → base（轻量级）、small/medium（均衡主力）、large-v3-turbo（高精度）。
- **真实音频端到端（用户提供的桌面《金主3.mp3》截取的 12 秒片段）**：经 GUI 测试钩子把两段音频加入队列 → **自动开始**、依次完成 2/2（含演示任务共 3 done / 0 failed）；生成 `clipA/B.lrc`、`clipA/B.txt`、`clipA/B.mp3.bak`；`clipA.mp3` 内嵌标签 `USLT: 无 / SYLT: 有（1 句）`（默认只 SYLT）并回读校验成功。
- **内嵌读写（真实 MP3 样本）**：`embed`（USLT+SYLT）、`embed --embed-uslt`（仅 USLT）、`embed --embed-sylt`（仅 SYLT）均“写入并回读校验成功”；`inspect` 能读出对应标签。
- **失败重试路径**：损坏 MP3 任务失败后由 onStart（模拟点击「开始识别」）重新排队并可再次进入识别；按钮在 failed>0 时保持可用。
- **布局回归**：既有 6 面板 QDockWidget 停靠布局测试（默认/标签页/浮动/隐藏 + 重启恢复）仍通过。

## 已知限制与说明（如实）

- **真实鼠标拖拽/双击停靠**仍依赖 Qt 原生 QDockWidget 标题栏，离屏无法验证真实交互手感；需要 Windows 桌面人工确认。
- **Android 真机**：0.5.0 的 APK 将重新构建并覆盖安装；未在真机上完整点测新增 UI（自动开始/重试/USLT 复选框/内嵌回读）；`libecholrc_jni.so` 已用 NDK 重新构建以暴露 `writeMp3LyricsEx`。
- **Linux**：核心与 CLI 由同一套源码构建；Linux GUI 由 CI 重新构建；未在真实 Linux 桌面/Wayland 环境实测 v0.5.0。
- **sherpa-onnx / faster-whisper 需要各自格式的模型**：安装包只内置 whisper.cpp 的 tiny（ggml）。界面现在不会把该模型显示给这两个引擎；要使用它们，需要按《模型.xlsx》/`MODEL_DOWNLOADS.md` 导入对应模型（如 SenseVoiceSmall / Paraformer-zh ONNX 或 faster-whisper CTranslate2 目录）。本轮没有额外下载或内置这些大模型。
- 模型分级中「中文优化」只在 sherpa-onnx（SenseVoice/Paraformer）有匹配模型；whisper.cpp / faster-whisper 下选择该分级会提示无匹配（符合《模型.xlsx》）。
- Windows 静默安装自动化验证仍受本机非管理员环境限制；实际安装请在本机 UAC 确认。
- 旧配置迁移只发生一次（`defaultsRevision` < 2）；迁移后你仍可在界面中改回任意默认项。

## 亮点

EchoLRC 0.5.0 是**纯本地离线**的音频转文字 / 歌词 / 字幕工具，覆盖 Windows x64 桌面端、Linux CLI 包与 Android arm64-v8a 应用。

- **可停靠工作区**：项目目录、任务队列、识别参数、播放器、时间轴、歌词校对六个 QDockWidget 工具窗口，可拖动停靠、合并标签、浮动、隐藏与布局持久化。
- **项目目录树**：选择文件夹作为项目根，懒加载目录树，双击/右键把音频加入队列。
- **多引擎全本地推理**：whisper.cpp、sherpa-onnx、faster-whisper（嵌入式 Python + CTranslate2），按引擎/分级筛选模型。
- **多格式输入、导出**：MP3/WAV/FLAC/M4A；LRC/SRT/VTT/TXT；USLT/SYLT 独立开关，写入后回读校验与重试。
- **离线隐私**：无账号、无遥测、无广告、无联网代码。

## 下载（待发布资产）

| 平台 | 文件 |
|---|---|
| Windows x64 | `EchoLRC-0.5.0-win64-setup.exe` |
| Linux x64 GUI | `EchoLRC-0.5.0-linux-x64-gui` |
| Linux x64 deb/rpm | `echolrc_0.5.0_amd64.deb` / `echolrc-0.5.0-1.x86_64.rpm` |
| Linux ARM64 deb/rpm | `echolrc_0.5.0_arm64.deb` / `echolrc-0.5.0-1.aarch64.rpm` |
| Android arm64-v8a | `EchoLRC-0.5.0-arm64-v8a-release.apk` |
| 模型直链清单 | `MODEL_DOWNLOADS.md` |

校验值见 `dist/SHA256SUMS.txt`。

## 快速开始

```text
echolrc transcribe song.mp3 --language zh --formats lrc,txt --embed-sylt
echolrc embed song.mp3 song.lrc --embed-sylt
echolrc inspect song.mp3
```

## 第三方与许可

GPL-3.0-or-later（EchoLRC 本体），whisper.cpp/ggml (MIT), sherpa-onnx (Apache-2.0), ONNX Runtime (MIT), faster-whisper (MIT), CTranslate2 (MIT), PyAV (BSD-3-Clause), miniz (MIT), TagLib (MPL-2.0 / LGPL-2.1), utfcpp (Boost-1.0), nlohmann/json (MIT), Qt (LGPL-3.0/GPL-3.0), FFmpeg (Windows GPL build; Android LGPL-2.1+), AndroidX/Material (Apache-2.0)。模型权重的许可由各自上游仓库决定，详见 `THIRD_PARTY_NOTICES.md`。

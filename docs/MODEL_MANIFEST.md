# EchoLRC 模型 Manifest 规范（草案 v1）

> 状态：**规范草案；v0.6.5.2 已落地内置模型部分**（`model-manifest/builtin-model.json`、Android ModelStore 读取/大小/SHA 校验、CI 脚本）。完整 C++ ModelRegistry 与 ASR/Alignment/Runtime 多类目 Manifest 仍是后续阶段；现有 `classifyModel` 文件名分类仍作 legacy fallback。

> v0.6.5.2 发布资源追溯：`builtin-model.json` 顶层 `releaseSources` 固定 `v0.6.3` 官方 Release APK（Android）/ setup（Windows）的 archive 大小与 SHA-256；`scripts/prepare_release_models.py` 仅对缺失/无效条目恢复，逐文件按本 Manifest size+SHA 校验；tag CI 恢复后才 `--require-all`，Android tag 构建后再 `--apk` 校验最终 APK 内资产。普通 main/PR CI 不下载大模型。
> **v0.6.6 Phase 1**：当前 Manifest/扫描/Android ModelStore 的审计与 ModelRegistry 目标设计（只文档，未实现）见 [MODEL_REGISTRY_ARCHITECTURE.md](MODEL_REGISTRY_ARCHITECTURE.md)、[MODEL_REGISTRY_DATABASE.md](MODEL_REGISTRY_DATABASE.md)、[MODEL_REGISTRY_MIGRATION.md](MODEL_REGISTRY_MIGRATION.md)、[MODEL_REGISTRY_IMPLEMENTATION_PLAN.md](MODEL_REGISTRY_IMPLEMENTATION_PLAN.md)。

## 1. 目的与边界

- 每个模型/模型包用一份 JSON Manifest 描述，不再依赖文件名猜测架构、任务或能力。
- **Manifest 只描述模型，不负责执行。** 能加载某模型仍需对应 Runtime Adapter；GGUF/ONNX 是容器格式，不代表模型架构相同。
- 现有文件名/扩展名分类保留为 legacy fallback；`models.cpp` 的 `classifyModel`、`parseEngine` 逐步迁到 Manifest 优先的 ModelRegistry。
- UI 根据 capabilities 显示能力，不再写死模型名。

## 2. 模型分类

| type | 用途 | 例子 |
|---|---|---|
| `asr` | 语音/歌声转写 | Whisper large-v3-turbo Q5_0、Qwen3-ASR-0.6B Q8_0、Fun-ASR-MLT-Nano |
| `alignment` | 语音/歌词强制对齐 | Qwen3-ForcedAligner-0.6B |
| `vad` | 语音活动检测 | Silero VAD v6.2 |
| `vocal` | 声音事件/气声 | 后续可选，不占六款 ASR 名额 |
| `runtime` | 运行时/Adapter 兼容描述（可选，后续） | whisper.cpp、transcribe.cpp、onnxruntime |

计划中的目录（阶段 3 落地时才创建/启用）：

```
model-manifest/
├── asr/          # whisper-turbo-q5.json、qwen3-0.6b-q8.json、funasr-mlt-q4.json ...
├── alignment/    # qwen3-aligner-q5.json ...
└── runtime/      # whisper.json、qwen3.json、funasr.json ...
```

## 3. Manifest 字段（schemaVersion 1 草案）

```json
{
  "schemaVersion": 1,
  "id": "qwen3-asr-0.6b-q8",
  "name": "Qwen3-ASR-0.6B Q8_0",
  "version": "1.0.0",
  "type": "asr",
  "runtime": "transcribe.cpp",
  "runtimeMinVersion": "待锁定",
  "architecture": "qwen3_asr",
  "format": "GGUF",
  "quantization": "Q8_0",
  "languages": ["zh", "en", "ja", "ko"],
  "capabilities": {
    "languageDetection": true,
    "singing": true,
    "backgroundMusic": true,
    "nativeTimestamps": false,
    "wordAlignment": false,
    "characterAlignment": false,
    "streaming": false,
    "vocalEvents": false
  },
  "files": [
    { "path": "model.gguf", "required": true, "sizeBytes": 0, "sha256": "待锁定" }
  ],
  "alignment": { "required": true, "preferredModel": "qwen3-forced-aligner-0.6b" },
  "limits": { "maxAudioSeconds": 0, "maxConcurrent": 1, "minRamBytes": 0 },
  "recommendedUse": "歌词/歌曲/多语言重点验证",
  "license": {
    "code": "见运行时许可证",
    "weights": "upstream-model-license",
    "conversion": "third-party-distribution",
    "source": "官方/转换来源 URL",
    "revision": "pinned commit/revision"
  }
}
```

必填/校验规则（草案）：

- `schemaVersion`、`id`、`name`、`version`、`type`、`runtime`、`format`、`files`、`license` 必填；`id` 全局唯一、仅小写字母/数字/`-`/`_`。
- `files[].path` 必须是包内相对路径，禁止绝对路径与 `..`；`required=true` 的每个文件必须存在且 SHA-256/size 匹配。
- `sha256` 必须是实际下载字节的哈希；不接受待定值进入 Release。每个文件需锁定实际字节数（见 Qwen3-ASR-1.7B 的 1,500,000,000 bytes 硬上限）。
- `capabilities` 描述真实能力，不以模型名推断；`nativeTimestamps=false` 的模型必须搭配 Alignment 或明确标注 Estimated 回退。
- `runtime` + `runtimeMinVersion` + `architecture` 共同决定 Adapter；未知架构必须报 `MODEL_UNSUPPORTED`，不能静默落到默认引擎。
- 许可证必须区分：代码许可证、模型权重许可证、第三方转换分发说明、来源与 revision（三者不是一回事）。
- `languages` 仅列经过验证的语言；Fun-ASR-MLT 的 31 语言等未验证前不写入正式清单。

## 4. 包与存储布局

模型包建议目录：

```
Qwen3-ASR-0.6B-Q8/
├── model.gguf
├── model.json          # 本 Manifest
├── LICENSE
└── SHA256SUMS.txt
```

安装后按模型 ID 保存，不再全部平铺：

```
<user-models>/
├── asr/<model-id>/...
├── alignment/<model-id>/...
├── vad/<model-id>/...
└── vocal/<model-id>/...
```

旧平铺的本地模型文件仍可读取（legacy fallback）；直到迁移工具能把它们关联到 Manifest/Adapter。Android 侧沿用应用私有目录 + SAF 导入，后续增加多文件/目录导入、进度、临时文件原子移动、磁盘空间预检查、SHA-256、失败回滚、卸载/升级、用户已导入模型保护。

## 5. 兼容等级

| 等级 | 范围 | 处理 |
|---|---|---|
| Level 1 | 官方适配模型（Release 提供、完整测试） | 完整支持；固定 runtime/Manifest/SHA/许可，需桌面与 Android 测试结果 |
| Level 2 | 用户自有、架构/运行时已支持（如任意 Whisper GGML、已知 Qwen3 GGUF） | 自动判断架构/能力；缺依赖明确提示；不一定列入官方清单 |
| Level 3 | 未知架构 | 不直接进入推理；需新增 Adapter / Runtime SDK，给开发文档 |

**不承诺任意模型文件自动可运行。**

## 6. 内置模型策略（待决策）

- 目标：安装包最多内置一款 ASR 模型，不内置 Alignment 模型；目标安装包 < 1.5 GB，硬上限 < 2 GB。Android 仅 arm64-v8a，避免多 ABI 堆叠；APK 应统计压缩后大小 + 安装后占用 + 首次复制临时空间。
- 候选内置：**Whisper large-v3-turbo Q5_0（约 574 MB）**；理由：现有 whisper.cpp 依赖，自带原生时间信息，无需新增运行时。若更偏歌词优先，也可评估 Qwen3-ASR-0.6B Q8_0，但首次安装无 Alignment 时时间戳只能是估算/原生段级，不是逐字对齐。
- **当前 v0.6.5.2 实际不是上述目标**：Windows 内置 Qwen3-ASR-0.6B-Q8_0（850 MB）+ Silero VAD + tiny 回退；Android 打包时加入 Qwen3-ASR-0.6B-Q4_K_M（约 590 MB）+ Silero VAD（两者为本地大文件，不入 git；git 只跟踪 tiny）。Android `ModelStore.java` 仍写死 `BUILTIN_QWEN_MODEL` / `VAD_MODEL`。是否切换内置 Whisper Turbo、如何迁移旧用户模型、如何更新 Android 资源，是阶段 1/决策项，不能直接假定。
- 其余五款 ASR + Alignment 模型应走独立 Release 资产/用户主动导入，不塞进主安装包。

## 7. 文档/CI 生成（后续）

Manifest 应成为单一事实来源，用脚本生成：`MODEL_DOWNLOADS.md` 的模型表/大小/SHA、README 支持语言表、Release 资产列表、`SHA256SUMS`、CI 的 Manifest 校验。CI 至少检查：声明的内置模型存在、字节数/SHA 匹配、Java/desktop 引用同一模型 ID、APK/安装包实际包含的模型与 Manifest 一致。未实现前，现有 `docs/MODEL_DOWNLOADS.md` 与 README 仍为人工维护的 0.6.5.2 事实文档。

## 8. 示例（目标形态，非已发布事实）

```json
{
  "schemaVersion": 1,
  "id": "whisper-large-v3-turbo-q5",
  "name": "Whisper large-v3-turbo Q5_0",
  "version": "1.0.0",
  "type": "asr",
  "runtime": "whisper.cpp",
  "architecture": "whisper",
  "format": "GGML",
  "quantization": "Q5_0",
  "languages": ["zh", "en", "ja", "ko"],
  "capabilities": { "nativeTimestamps": true, "singing": "unverified", "backgroundMusic": "unverified" },
  "files": [{ "path": "ggml-large-v3-turbo-q5_0.bin", "required": true, "sha256": "待锁定", "sizeBytes": 0 }],
  "license": { "weights": "待核实官方权重许可证", "source": "待锁定官方仓库", "revision": "待锁定" }
}
```

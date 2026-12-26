package com.lymemm.echolrc;

import android.content.Context;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;

import org.json.JSONArray;
import org.json.JSONObject;

import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.nio.file.AtomicMoveNotSupportedException;

/** 本地模型管理：应用私有目录保存用户导入的模型，首次运行从 APK assets 复制内置 tiny 模型。 */
public final class ModelStore {
    private ModelStore() {}

    public static File modelsDir(Context context) {
        File dir = new File(context.getFilesDir(), "models");
        if (!dir.exists()) dir.mkdirs();
        return dir;
    }

    public static File workDir(Context context) {
        File dir = new File(context.getFilesDir(), "work");
        if (!dir.exists()) dir.mkdirs();
        return dir;
    }

    public static File outputDir(Context context) {
        File dir = new File(context.getFilesDir(), "output");
        if (!dir.exists()) dir.mkdirs();
        return dir;
    }

    // v0.6.4：内置模型文件名/大小/SHA-256 唯一来源是 model-manifest/builtin-model.json
    // （Gradle 将该目录作为 assets 源合并进 APK，运行时读 asset builtin-model.json）。
    // 这两个常量仅在旧 asset 未含 manifest 时作为 legacy fallback。
    public static final String BUILTIN_QWEN_MODEL = "Qwen3-ASR-0.6B-Q4_K_M.gguf";
    public static final String VAD_MODEL = "silero-vad-v6.2-F32.gguf";
    private static final String BUILTIN_MANIFEST_ASSET = "builtin-model.json";

    public static final class BuiltinModel {
        public final String id;
        public final String fileName;
        public final String assetPath;
        public final long sizeBytes;
        public final long minSizeBytes;
        public final String sha256;

        BuiltinModel(String id, String fileName, String assetPath, long sizeBytes, long minSizeBytes, String sha256) {
            this.id = id;
            this.fileName = fileName;
            this.assetPath = assetPath;
            this.sizeBytes = sizeBytes;
            this.minSizeBytes = minSizeBytes;
            this.sha256 = sha256 == null ? "" : sha256.toLowerCase();
        }
    }

    private static byte[] readAssetBytes(Context context, String asset) {
        try (InputStream in = context.getAssets().open(asset)) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[64 * 1024];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            return out.toByteArray();
        } catch (Exception e) {
            return null;
        }
    }

    /** 从共享 Manifest 读取 Android 内置模型条目；旧 APK/单测缺少 assets 时返回 null，由调用方回退 legacy 常量。 */
    private static BuiltinModel manifestModel(Context context, String role) {
        try {
            byte[] raw = readAssetBytes(context, BUILTIN_MANIFEST_ASSET);
            if (raw == null) return null;
            JSONObject root = new JSONObject(new String(raw, StandardCharsets.UTF_8));
            JSONArray arr = root.getJSONArray("models");
            for (int i = 0; i < arr.length(); ++i) {
                JSONObject o = arr.getJSONObject(i);
                if (!"android".equals(o.optString("platform")) || !role.equals(o.optString("role"))) continue;
                return new BuiltinModel(o.optString("id"), o.optString("fileName"), o.optString("assetPath"),
                        o.optLong("sizeBytes", 0), o.optLong("minSizeBytes", 0), o.optString("sha256", ""));
            }
        } catch (Exception ignored) {
        }
        return null;
    }

    /** Android UI 默认选中的内置 ASR 文件名（来自 Manifest，与 ensureBuiltinModel 保持一致）。 */
    public static String builtinModelFileName(Context context, String role) {
        BuiltinModel m = manifestModel(context, role);
        if (m != null && !m.fileName.isEmpty()) return m.fileName;
        return "asr".equals(role) ? BUILTIN_QWEN_MODEL : VAD_MODEL;
    }

    // v0.6.5.2：启动验证缓存 <model>.verified 采用带完整性摘要的版本化格式并原子写入；
    // 正常启动（无 .bak）不进入恢复哈希路径——统一验证入口 isIntactVerified 优先读缓存，缓存失效才重算 SHA-256。
    private static final String VERIFY_CACHE_SUFFIX = ".verified";
    private static final String VERIFY_CACHE_MAGIC = "ELRC-VERIFY-1";
    public static volatile String lastBuiltinModelError = "";

    private static String sha256Text(String text) {
        try {
            MessageDigest md = MessageDigest.getInstance("SHA-256");
            byte[] digest = md.digest(text.getBytes(StandardCharsets.UTF_8));
            StringBuilder sb = new StringBuilder();
            for (byte b : digest) sb.append(String.format("%02x", b & 0xff));
            return sb.toString();
        } catch (Exception e) {
            return "";
        }
    }

    private static String verifyCachePayload(File f, BuiltinModel spec) {
        return VERIFY_CACHE_MAGIC + "|" + spec.sha256.toLowerCase() + "|" + f.length() + "|" + f.lastModified();
    }

    private static String verifyCacheContent(File f, BuiltinModel spec) {
        final String payload = verifyCachePayload(f, spec);
        return payload + "|" + sha256Text(payload) + "\n";
    }

    private static boolean validVerifyCache(File cache, File f, BuiltinModel spec) {
        if (!cache.isFile() || cache.length() <= 0 || cache.length() > 4096) return false;
        try {
            final String raw = new String(Files.readAllBytes(cache.toPath()), StandardCharsets.UTF_8);
            // 只接受完整、换行结束、带摘要且 payload 与当前文件 size/mtime/sha 完全一致的内容；截断/坏缓存直接忽略并重算。
            return raw.equals(verifyCacheContent(f, spec));
        } catch (Exception e) {
            return false;
        }
    }

    private static void writeVerifyCache(File f, BuiltinModel spec) {
        final File cache = new File(f.getAbsolutePath() + VERIFY_CACHE_SUFFIX);
        final File tmp = new File(cache.getAbsolutePath() + ".tmp");
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            out.write(verifyCacheContent(f, spec).getBytes(StandardCharsets.UTF_8));
            out.flush();
            out.getFD().sync();
        } catch (Exception e) {
            tmp.delete();
            return;
        }
        try {
            try {
                Files.move(tmp.toPath(), cache.toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
            } catch (AtomicMoveNotSupportedException e) {
                Files.move(tmp.toPath(), cache.toPath(), StandardCopyOption.REPLACE_EXISTING);
            }
        } catch (Exception e) {
            tmp.delete();  // 旧缓存保持原样；最坏情况下次重新哈希
        }
    }

    private static boolean isIntactVerified(File f, BuiltinModel spec) {
        if (spec == null) return f.isFile() && f.length() > 500L * 1024 * 1024;
        if (!f.isFile() || f.length() != spec.sizeBytes) return false;
        final File cache = new File(f.getAbsolutePath() + VERIFY_CACHE_SUFFIX);
        if (validVerifyCache(cache, f, spec)) return true;
        // 缓存缺失/损坏/mtime 或 size 变化：必须完整计算 SHA-256，成功后写回原子缓存。
        if (!ModelFileTransaction.matches(f, spec.sizeBytes, spec.sha256)) return false;
        writeVerifyCache(f, spec);
        return true;
    }

    /** 极旧 APK 无 manifest 时的 legacy 回退（无哈希校验，仅用于兼容旧资源）；0.6.4+ 的正常路径都有 Manifest。 */
    private static boolean copyLegacyAsset(Context context, String asset, File dest) {
        final File tmp = new File(dest.getAbsolutePath() + ".part");
        try (InputStream in = context.getAssets().open(asset); FileOutputStream out = new FileOutputStream(tmp)) {
            byte[] buf = new byte[4 * 1024 * 1024];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            out.flush();
            out.getFD().sync();
            if (dest.exists()) dest.delete();
            return tmp.renameTo(dest);
        } catch (Exception e) {
            tmp.delete();
            return false;
        }
    }

    private static File recoverBuiltinFile(File dest, BuiltinModel spec) {
        if (spec == null) return dest;
        final File backup = new File(dest.getAbsolutePath() + ".bak");
        // v0.6.5.2：没有 .bak 的正常启动绝不在这里调用 recoverBackup（它会对 dest 重算完整 SHA-256）。
        // 目标完整性统一由调用方的 isIntactVerified() 处理：优先 .verified 缓存，缓存失效才计算哈希。
        if (!backup.isFile()) return dest;
        if (isIntactVerified(dest, spec)) { backup.delete(); return dest; }  // 例如 swap 后崩溃：新文件有效，清 stale 备份
        final ModelFileTransaction.Outcome rec = ModelFileTransaction.recoverBackup(dest, backup, spec.sizeBytes, spec.sha256, ModelFileTransaction.NONE);
        if (!rec.ok) { lastBuiltinModelError = rec.error; return null; }
        if (rec.recovered) writeVerifyCache(dest, spec);  // recoverBackup 已校验；写缓存避免下一次再全量哈希
        return dest;
    }

    /**
     * v0.6.5.1：内置模型事务安装/恢复。
     * - 先用 recoverBackup 处理 .bak（dest 缺失/损坏但备份有效 → 回滚）；
     * - 再按 size/mtime 的验证缓存决定是否全量 SHA；缓存失效则重算；
     * - 重新复制走 ModelFileTransaction.install（.part→fsync→校验→备份→替换→回滚/报告失败）。
     * marker 只表示“用户主动删除后不自动重装”；有 .bak/.part 残余或损坏文件时仍恢复/修复。
     */
    private static File ensureBuiltinFile(Context context, File dir, String fallbackName, BuiltinModel spec, File marker, boolean respectDeletionMarker) {
        final String name = spec != null && !spec.fileName.isEmpty() ? spec.fileName : fallbackName;
        final File dest = new File(dir, name);
        final File backup = new File(dest.getAbsolutePath() + ".bak");
        final File part = new File(dest.getAbsolutePath() + ".part");
        if (spec != null) {
            if (recoverBuiltinFile(dest, spec) == null) return null;
            if (isIntactVerified(dest, spec)) {
                part.delete();
                return dest;
            }
        } else if (dest.isFile() && dest.length() > 500L * 1024 * 1024) {
            return dest;
        } else if (!dest.exists() && marker != null && marker.exists()) {
            return null;
        }
        if (respectDeletionMarker && !dest.exists() && marker != null && marker.exists() && !backup.exists() && !part.exists()) {
            return null;  // 用户明确删除且无崩溃残留
        }
        final String asset = spec != null && !spec.assetPath.isEmpty() ? spec.assetPath : "models/" + name;
        if (spec != null) {
            try (InputStream in = context.getAssets().open(asset)) {
                final ModelFileTransaction.Outcome inst = ModelFileTransaction.install(in, dest, spec.sizeBytes, spec.sha256, ModelFileTransaction.NONE);
                if (!inst.ok) { lastBuiltinModelError = inst.error; return null; }
                writeVerifyCache(dest, spec);
                return dest;
            } catch (Exception e) {
                lastBuiltinModelError = "cannot read asset " + asset + ": " + e;
                return null;
            }
        }
        if (!copyLegacyAsset(context, asset, dest)) { lastBuiltinModelError = "legacy asset copy failed"; return null; }
        return dest;
    }

    /**
     * 首次启动时从 assets 复制内置 Qwen3-ASR Q4_K_M（约 590 MB）与 Silero VAD；v0.6.5.1 起使用事务+恢复状态机。
     * 已有文件走验证缓存（mtime/size 变化才重算 SHA），减少启动耗时。
     */
    public static File ensureBuiltinModel(Context context) {
        lastBuiltinModelError = "";
        final File dir = modelsDir(context);
        final BuiltinModel asrSpec = manifestModel(context, "asr");
        final BuiltinModel vadSpec = manifestModel(context, "vad");
        final File dirMarker = new File(context.getFilesDir(), ".builtin_qwen3_model_installed");
        final File dest = ensureBuiltinFile(context, dir, BUILTIN_QWEN_MODEL, asrSpec, dirMarker, true);
        if (dest == null) return null;
        final String vadName = vadSpec != null && !vadSpec.fileName.isEmpty() ? vadSpec.fileName : VAD_MODEL;
        final File vadFile = ensureBuiltinFile(context, dir, vadName, vadSpec, null, false);
        if (vadFile == null) return null;
        try {
            if (!dirMarker.exists()) dirMarker.createNewFile();
        } catch (Exception ignored) {
        }
        return dest;
    }

    public static class ModelEntry {
        public File file;
        public String name;
        public String tier;
        public String note;
        public String engine = "whisper.cpp";
        public long bytes;

        public ModelEntry(File file) {
            this.file = file;
            this.name = file.getName();
            this.bytes = file.length();
            String lower = name.toLowerCase();
            if (lower.contains("qwen3-asr") || lower.contains("qwen3_asr")) {
                engine = "qwen3-asr";
                tier = "均衡级";
                note = "Qwen3-ASR 0.6B（transcribe.cpp GGUF）：简体中文+标点、30 语种；VAD 分段估算句级时间（内置，移动端 Q4_K_M）。";
            } else if (lower.contains("large")) {
                tier = "高精度级（不推荐移动端）";
                note = "large 系列：仅建议桌面高配设备；手机端可能内存不足，不作推荐。";
            } else if (lower.contains("medium")) {
                tier = "均衡级";
                note = "medium：质量较好，低配手机可能较慢。";
            } else if (lower.contains("small")) {
                tier = "均衡级";
                note = "small：推荐手机使用 Q5/Q8 量化版本。";
            } else if (lower.contains("base")) {
                tier = "轻量级";
                note = "base：老旧设备可用。";
            } else if (lower.contains("tiny")) {
                tier = "轻量级";
                note = "tiny：内置默认模型，速度最快，适合快速预览。";
            } else if (lower.endsWith(".onnx")) {
                tier = "中文专属 / 其他";
                note = "ONNX 模型（如 SenseVoice / Paraformer）；请通过 Release 模型包 ZIP 导入完整模型目录。";
            } else {
                tier = "其他";
                note = "未识别的模型文件，请确认是 ggml-*.bin 格式（whisper.cpp）。";
            }
        }

        public ModelEntry(File dir, boolean directoryModel) {
            this.file = dir;
            this.name = dir.getName();
            this.bytes = dirSize(dir);
            String lower = name.toLowerCase();
            if (directoryModel && new File(dir, "model.bin").isFile()) {
                engine = "faster-whisper";
                tier = lower.contains("large") ? "高精度级（桌面）" : "均衡级";
                note = "faster-whisper CTranslate2 模型目录（仅 Windows/Linux 桌面端支持）。";
            } else if (directoryModel) {
                engine = "sherpa-onnx";
                tier = (lower.contains("sense") || lower.contains("paraformer")) ? "中文专属" : "均衡级";
                note = "sherpa-onnx 内置引擎模型目录（SenseVoice / Paraformer / Whisper ONNX），完全离线。";
            } else {
                tier = "其他";
                note = "模型目录。";
            }
        }

        static long dirSize(File dir) {
            long total = 0;
            File[] files = dir.listFiles();
            if (files == null) return 0;
            for (File f : files) total += f.isDirectory() ? dirSize(f) : f.length();
            return total;
        }
    }

    public static List<ModelEntry> list(Context context) {
        List<ModelEntry> out = new ArrayList<>();
        File[] files = modelsDir(context).listFiles();
        if (files == null) return out;
        collect(modelsDir(context), out, 0);
        return out;
    }

    private static void collect(File dir, List<ModelEntry> out, int depth) {
        File[] files = dir.listFiles();
        if (files == null || depth > 3) return;
        for (File f : files) {
            if (f.isDirectory()) {
                boolean dirModel = new File(f, "model.bin").isFile() || new File(f, "tokens.txt").isFile()
                        || new File(f, "base-encoder.onnx").isFile() || new File(f, "base-encoder.int8.onnx").isFile();
                if (dirModel) {
                    out.add(new ModelEntry(f, true));
                } else {
                    collect(f, out, depth + 1);
                }
                continue;
            }
            if (!f.isFile()) continue;
            String lower = f.getName().toLowerCase();
            if (lower.contains("silero") || lower.contains("-vad-") || lower.endsWith("-vad.gguf")) continue;  // VAD 是分段辅助模型，不作为 ASR 模型列出
            if (lower.equals("config.json") || lower.equals("tokenizer.json") || lower.equals("vocabulary.txt")
                    || lower.equals("preprocessor_config.json") || lower.equals("tokens.txt") || lower.endsWith("-tokens.txt")) continue;
            if (lower.endsWith(".bin") || lower.endsWith(".gguf") || lower.endsWith(".onnx")) {
                out.add(new ModelEntry(f));
            }
        }
    }

    /** 将外部文件（经 SAF 打开后复制到私有目录的临时文件）导入模型目录。 */
    public static File importFrom(File source, Context context) {
        File dest = new File(modelsDir(context), source.getName());
        if (source.getAbsolutePath().equals(dest.getAbsolutePath())) return dest;
        try (InputStream in = new java.io.FileInputStream(source);
             OutputStream out = new FileOutputStream(dest)) {
            byte[] buf = new byte[1024 * 1024];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            return dest;
        } catch (Exception e) {
            return null;
        }
    }
}

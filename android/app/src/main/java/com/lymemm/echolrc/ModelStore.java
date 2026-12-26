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

    private static String sha256Hex(File file) {
        try (InputStream in = new java.io.FileInputStream(file)) {
            MessageDigest md = MessageDigest.getInstance("SHA-256");
            byte[] buf = new byte[4 * 1024 * 1024];
            int n;
            while ((n = in.read(buf)) > 0) md.update(buf, 0, n);
            StringBuilder sb = new StringBuilder();
            for (byte b : md.digest()) sb.append(String.format("%02x", b & 0xff));
            return sb.toString();
        } catch (Exception e) {
            return "";
        }
    }

    private static boolean verifyFile(File file, BuiltinModel expected) {
        if (!file.isFile() || file.length() != expected.sizeBytes) return false;
        if (expected.sha256.isEmpty()) return false;
        return expected.sha256.equals(sha256Hex(file));
    }

    /** 写入并校验 .part 后事务式替换：旧文件先改名备份，新文件 rename 成功才删备份，失败回滚旧文件。 */
    private static boolean copyAsset(Context context, String asset, File dest, BuiltinModel expected) {
        final File tmp = new File(dest.getAbsolutePath() + ".part");
        try (InputStream in = context.getAssets().open(asset);
             FileOutputStream out = new FileOutputStream(tmp)) {
            byte[] buf = new byte[4 * 1024 * 1024];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            out.flush();
            try { out.getFD().sync(); } catch (Exception ignored) {}
        } catch (Exception e) {
            if (tmp.exists()) tmp.delete();
            return false;
        }
        if (expected != null && !verifyFile(tmp, expected)) {
            tmp.delete();
            return false;
        }
        final File backup = new File(dest.getAbsolutePath() + ".bak");
        if (backup.exists()) backup.delete();
        final boolean hadDest = dest.exists();
        if (hadDest && !dest.renameTo(backup)) { tmp.delete(); return false; }
        if (!tmp.renameTo(dest)) {
            tmp.delete();
            if (hadDest) backup.renameTo(dest);
            return false;
        }
        if (hadDest) backup.delete();
        return true;
    }

    /**
     * 首次启动时从 assets 复制内置 Qwen3-ASR Q4_K_M（约 590 MB）与 Silero VAD。
     * v0.6.4：文件名、大小、SHA-256 由 builtin-model.json 提供。
     * v0.6.5：复制/替换前校验 .part 大小与 SHA-256；替换采用备份+回滚事务；已有损坏文件即使 marker 存在也修复；
     *           marker 只表示“用户主动删除后不再自动复制”，不表示文件一定健康。
     */
    public static File ensureBuiltinModel(Context context) {
        File dir = modelsDir(context);
        BuiltinModel asrSpec = manifestModel(context, "asr");
        BuiltinModel vadSpec = manifestModel(context, "vad");
        String asrName = asrSpec != null && !asrSpec.fileName.isEmpty() ? asrSpec.fileName : BUILTIN_QWEN_MODEL;
        String vadName = vadSpec != null && !vadSpec.fileName.isEmpty() ? vadSpec.fileName : VAD_MODEL;
        File dest = new File(dir, asrName);
        File marker = new File(context.getFilesDir(), ".builtin_qwen3_model_installed");
        if (!dest.exists() && marker.exists()) return null;  // 用户已主动删除，不自动重装
        boolean asrPresent = dest.isFile() && (asrSpec != null ? verifyFile(dest, asrSpec) : dest.length() > 500L * 1024 * 1024);
        if (!asrPresent) {
            String asrAsset = asrSpec != null && !asrSpec.assetPath.isEmpty() ? asrSpec.assetPath : "models/" + asrName;
            // copyAsset 内部会校验 .part 的 size/SHA256，先备份旧文件，再原子替换；失败回滚旧文件。
            if (!copyAsset(context, asrAsset, dest, asrSpec)) return null;
        }
        File vad = new File(dir, vadName);
        boolean vadPresent = vad.isFile() && (vadSpec != null ? verifyFile(vad, vadSpec) : vad.length() > 1024 * 1024);
        if (!vadPresent) {
            String vadAsset = vadSpec != null && !vadSpec.assetPath.isEmpty() ? vadSpec.assetPath : "models/" + vadName;
            if (!copyAsset(context, vadAsset, vad, vadSpec)) vad.delete();
        }
        try {
            if (!marker.exists()) marker.createNewFile();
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

package com.lymemm.echolrc;

import android.content.Context;
import androidx.appcompat.app.AppCompatActivity;
import android.content.res.Configuration;
import android.content.SharedPreferences;

import java.util.HashMap;
import java.util.Map;

/**
 * 界面语言与外观：中文（默认）/ English；深浅模式通过 AppCompatDelegate 的
 * MODE_NIGHT_YES / MODE_NIGHT_NO / MODE_NIGHT_FOLLOW_SYSTEM 切换。
 * 只保存应用内偏好（SharedPreferences echolrc_settings），不申请任何网络权限。
 */
public final class Prefs {
    public static final String FILE = "echolrc_settings";
    public static final String KEY_LANG = "ui_language";       // "zh" | "en"
    public static final String KEY_THEME = "ui_theme";         // "dark" | "light" | "auto"
    public static final String KEY_LOGGING = "logging_enabled"; // 默认 false

    private Prefs() {}

    public static SharedPreferences sp(Context c) {
        return c.getApplicationContext().getSharedPreferences(FILE, Context.MODE_PRIVATE);
    }

    public static String lang(Context c) {
        String v = sp(c).getString(KEY_LANG, "zh");
        return "en".equals(v) ? "en" : "zh";
    }

    public static boolean english(Context c) {
        return "en".equals(lang(c));
    }

    public static void setLang(Context c, String lang) {
        sp(c).edit().putString(KEY_LANG, "en".equals(lang) ? "en" : "zh").apply();
    }

    public static String theme(Context c) {
        String v = sp(c).getString(KEY_THEME, "auto");
        if ("dark".equals(v) || "light".equals(v) || "auto".equals(v)) return v;
        return "auto";
    }

    public static void setTheme(Context c, String theme) {
        sp(c).edit().putString(KEY_THEME, theme).apply();
    }

    /** 把界面主题偏好应用到 AppCompat（深/浅/跟随系统），供所有 Activity 调用。 */
    public static void applyTheme(Context c) {
        String t = theme(c);
        int mode = androidx.appcompat.app.AppCompatDelegate.MODE_NIGHT_FOLLOW_SYSTEM;
        if ("dark".equals(t)) mode = androidx.appcompat.app.AppCompatDelegate.MODE_NIGHT_YES;
        else if ("light".equals(t)) mode = androidx.appcompat.app.AppCompatDelegate.MODE_NIGHT_NO;
        androidx.appcompat.app.AppCompatDelegate.setDefaultNightMode(mode);
    }

    /** 构造一个按当前界面语言覆盖 Locale 的 Context（用于所有界面 getString / 资源）。 */
    public static Context ui(Context c) {
        Configuration cfg = new Configuration(c.getResources().getConfiguration());
        cfg.setLocale("en".equals(lang(c)) ? java.util.Locale.ENGLISH : java.util.Locale.SIMPLIFIED_CHINESE);
        return c.createConfigurationContext(cfg);
    }

    public static boolean logging(Context c) {
        return sp(c).getBoolean(KEY_LOGGING, false);
    }

    /** 当前实际是否深色（用于把中文状态词映射成英文等纯界面文案）。 */
    public static boolean isDark(Context c) {
        int mode = c.getApplicationContext().getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK;
        if (mode == Configuration.UI_MODE_NIGHT_YES) return true;
        if (mode == Configuration.UI_MODE_NIGHT_NO) return false;
        return (c.getApplicationContext().getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK) != Configuration.UI_MODE_NIGHT_NO;
    }

    /** 返回字符串资源：英文时取 values-en 的对应资源，中文取默认 values。 */
    public static String str(Context c, int resId) {
        Context ctx = c;
        if ("en".equals(lang(c))) {
            Configuration cfg = new Configuration(c.getResources().getConfiguration());
            cfg.setLocale(java.util.Locale.ENGLISH);
            ctx = c.createConfigurationContext(cfg);
        }
        return ctx.getString(resId);
    }

    /** 把核心/服务/模型层写入日志与任务记录的中文固定文案，按当前界面语言翻译（不改变持久化逻辑值）。 */
    private static final Map<String, String> MSG_EN = new HashMap<>();
    static {
        MSG_EN.put("等待识别", "Waiting");
        MSG_EN.put("识别中", "Transcribing");
        MSG_EN.put("已完成", "Done");
        MSG_EN.put("失败", "Failed");
        MSG_EN.put("已取消", "Cancelled");
        MSG_EN.put("完成", "Done");
        MSG_EN.put("空闲", "Idle");
        MSG_EN.put("任务不存在", "Task not found");
        MSG_EN.put("该任务还没有识别结果", "This task has no transcription result yet");
        MSG_EN.put("该任务尚未识别完成", "This task has not finished transcription yet");
        MSG_EN.put("上次任务进程已中断", "The previous task was interrupted");
        MSG_EN.put("应用在识别过程中被关闭或系统回收进程，可重新开始识别。", "The app was closed or its process reclaimed during transcription. You can start again.");
        MSG_EN.put("准备音频…", "Preparing audio…");
        MSG_EN.put("准备离线识别…", "Preparing offline transcription…");
        MSG_EN.put("解码音频（libffmpeg）…", "Decoding audio (libffmpeg)…");
        MSG_EN.put("加载本地模型…", "Loading local model…");
        MSG_EN.put("识别失败", "Transcription failed");
        MSG_EN.put("识别已中断", "Transcription interrupted");
        MSG_EN.put("写入歌词与字幕文件…", "Writing lyrics and subtitle files…");
        MSG_EN.put("写入 MP3 ID3v2 歌词标签（USLT+SYLT）…", "Writing MP3 ID3v2 lyrics tags (USLT+SYLT)…");
        MSG_EN.put("已暂停 · 回到应用点击继续", "Paused · return to the app and tap Resume");
        MSG_EN.put("未知错误", "Unknown error");
        MSG_EN.put("没有识别到语音内容（可能音频为静音或模型不匹配）", "No speech detected (the audio may be silent or the model unsuitable)");
        MSG_EN.put("无法读取音频文件（请重新选择文件，确认应用有访问权限）", "Cannot read the audio file. Pick it again and make sure the app has access.");
        MSG_EN.put("离线识别进度", "Offline transcription progress");
        MSG_EN.put("批量识别时的前台服务通知", "Foreground-service notification for batch transcription");
        MSG_EN.put("EchoLRC 离线识别", "EchoLRC offline transcription");
        MSG_EN.put("MP3 内嵌歌词：已写入 USLT+SYLT（私有目录副本；点击“导出到文件夹”可保存带标签的 MP3）", "MP3 lyrics embedded: wrote USLT+SYLT to the private copy. Tap “Export to folder” to save the tagged MP3.");
        MSG_EN.put("MP3 内嵌失败：", "MP3 embedding failed: ");
        MSG_EN.put("MP3 内嵌歌词仅支持 MP3 文件（当前：", "Embedded MP3 lyrics only support MP3 files (current: ");
        MSG_EN.put("），已跳过。", "); skipped.");
        MSG_EN.put("失败：", "Failed: ");
        MSG_EN.put("导出失败：", "Export failed: ");
        MSG_EN.put("识别过程异常：", "Transcription error: ");
        MSG_EN.put("任务未完成（服务停止或被系统中断），可重新开始识别。", "Task not finished (service stopped or interrupted by the system). You can start again.");
        MSG_EN.put("无效的本地结果", "Invalid native result");
        MSG_EN.put("歌词已导出，但 MP3 内嵌失败", "Lyrics exported, but MP3 tagging failed");
        MSG_EN.put("无法创建任务目录", "Could not create the task directory");
        MSG_EN.put("已跳过 MP3 内嵌歌词（输入不是 MP3）", "Skipped MP3 tagging for non-MP3 audio");
        MSG_EN.put("高精度级（不推荐移动端）", "High accuracy (not recommended on mobile)");
        MSG_EN.put("高精度级（桌面）", "High accuracy (desktop)");
        MSG_EN.put("均衡级", "Balanced");
        MSG_EN.put("轻量级", "Light");
        MSG_EN.put("中文专属", "Chinese-optimised");
        MSG_EN.put("中文专属 / 其他", "Chinese-optimised / Other");
        MSG_EN.put("其他", "Other");
        MSG_EN.put("large 系列：仅建议桌面高配设备；手机端可能内存不足，不作推荐。", "large series: only for well-specced desktops; may run out of memory on phones, not recommended.");
        MSG_EN.put("medium：质量较好，低配手机可能较慢。", "medium: good quality; may be slow on low-end phones.");
        MSG_EN.put("small：推荐手机使用 Q5/Q8 量化版本。", "small: Q5/Q8 quantised versions are recommended on phones.");
        MSG_EN.put("base：老旧设备可用。", "base: usable on older devices.");
        MSG_EN.put("tiny：内置默认模型，速度最快，适合快速预览。", "tiny: bundled default, fastest, good for quick previews.");
        MSG_EN.put("faster-whisper CTranslate2 模型目录（仅 Windows/Linux 桌面端支持）。", "faster-whisper CTranslate2 model folder (desktop Windows/Linux only).");
        MSG_EN.put("sherpa-onnx 内置引擎模型目录（SenseVoice / Paraformer / Whisper ONNX），完全离线。", "Built-in sherpa-onnx model folder (SenseVoice / Paraformer / Whisper ONNX), fully offline.");
        MSG_EN.put("ONNX 模型（如 SenseVoice / Paraformer）；请通过 Release 模型包 ZIP 导入完整模型目录。", "ONNX model (e.g. SenseVoice / Paraformer); import the complete model folder as a ZIP model pack.");
        MSG_EN.put("未识别的模型文件，请确认是 ggml-*.bin 格式（whisper.cpp）。", "Unrecognised model file; make sure it is a ggml-*.bin (whisper.cpp) file.");
        MSG_EN.put("模型目录。", "Model folder.");
    }

    /** 对固定短文案查表翻译；带参数/前缀的文案按前缀逐条翻译（见 {@link #msg(Context, String)} 的拼接规则）。 */
    public static String msg(Context c, String text) {
        if (text == null || text.isEmpty() || !english(c)) return text == null ? "" : text;
        String exact = MSG_EN.get(text);
        if (exact != null) return exact;
        // 前缀型动态文案
        String[][] prefixes = {
                {"已导入 sherpa-onnx 模型：", "Imported sherpa-onnx model: "},
                {"已跳过不支持的格式：", "Skipped unsupported formats: "},
                {"无法创建模型目录：", "Cannot create model directory: "},
                {"无法创建目录：", "Cannot create directory: "},
                {"无法打开模型包", "Cannot open the model pack"},
                {"无法打开文件：", "Cannot open file: "},
                {"无法打开目标文件夹", "Cannot open the target folder"},
                {"无法写入文件：", "Cannot write file: "},
                {"文件名不安全：", "Unsafe file name: "},
                {"复制失败：", "Copy failed: "},
                {"模型包包含不安全路径：", "Model pack contains an unsafe path: "},
                {"模型包包含越界路径：", "Model pack contains a path outside the model library: "},
                {"读取模型包失败：", "Failed to read the model pack: "},
                {"识别过程异常：", "Transcription error: "},
                {"导出失败：", "Export failed: "},
                {"失败：", "Failed: "},
                {"时间格式不正确：", "Invalid time format: "},
                {"（应为 mm:ss.xx 或 hh:mm:ss）", " (expected mm:ss.xx or hh:mm:ss)"},
                {"识别已中断", "Transcription interrupted"},
                {"正在导入 ", "Importing "},
        };
        for (String[] p : prefixes) {
            if (text.startsWith(p[0])) return p[1] + msg(c, text.substring(p[0].length()));
        }
        String[] suffix = {" 个任务", " 个", " 句", "，可直接选择使用", "（暂无模型，请点击“导入模型”）"};
        if (text.endsWith("，可直接选择使用")) {
            return text.substring(0, text.length() - "，可直接选择使用".length()) + " — ready to use";
        }
        String m = MSG_EN.get(text);
        return m != null ? m : text;
    }
}

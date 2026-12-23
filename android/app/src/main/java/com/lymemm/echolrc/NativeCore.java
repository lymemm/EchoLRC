package com.lymemm.echolrc;

import org.json.JSONArray;
import org.json.JSONObject;

/** JNI 桥接：与 libecholrc_jni.so（内含 libasrcore.so 与 libffmpeg.so）交互。 */
public final class NativeCore {
    public interface ProgressListener {
        void onProgress(int percent, String message);
    }

    public interface CancelListener {
        boolean isCancelled();
    }

    static {
        System.loadLibrary("ffmpeg");
        // 内置 sherpa-onnx 引擎：先加载共享 C++ 运行时与依赖，再加载 C API（libasrcore 通过 dlopen 使用）
        System.loadLibrary("c++_shared");
        System.loadLibrary("onnxruntime");
        System.loadLibrary("sherpa-onnx-c-api");
        System.loadLibrary("asrcore");
        System.loadLibrary("echolrc_jni");
    }

    private NativeCore() {}

    public static void init() {
        // 触发静态初始化，加载本地库
    }

    /** 识别已标准化为 16kHz 单声道 16bit PCM 的 WAV；返回 JSON 字符串。 */
    public static native String transcribeWav(String wavPath, String modelPath, String language,
                                              int threads, boolean useGpu, int maxChars,
                                              double offset, ProgressListener listener);

    /** 识别已标准化为 16kHz 单声道 16bit PCM 的 WAV；engine 为 whisper.cpp 或 sherpa-onnx。 */
    public static native String transcribeWavV2(String wavPath, String modelPath, String engine, String language,
                                                int threads, boolean useGpu, int maxChars,
                                                double offset, ProgressListener listener);

    public static native String transcribeWavCancellable(String wavPath, String modelPath, String engine, String language,
                                                        int threads, boolean useGpu, int maxChars, double offset,
                                                        ProgressListener listener, CancelListener cancellation);

    /** 把 LRC 文本转换为其他格式文件，返回 {ok, files[], error}。 */
    public static native String exportFormats(String lrcText, String audioName, String outDir,
                                              String formatsCsv, double offset);

    /** 写入 ID3v2 USLT + SYLT，返回 {ok, error}。（旧接口，保留兼容） */
    public static native String writeMp3Lyrics(String mp3Path, String lrcText, boolean backup);

    /** v0.5.0：按 USLT / SYLT 分别控制是否写入；核心写入后会回读校验并重试（最多 3 次）。返回 {ok, error}。 */
    public static native String writeMp3LyricsEx(String mp3Path, String lrcText, boolean backup, boolean writeUslt, boolean writeSylt);

    /** 读取 MP3 中已有的 USLT / SYLT。 */
    public static native String readMp3Lyrics(String mp3Path);

    /** 环境诊断。 */
    public static native String diagnostics();

    // ---------------------------------------------------------------- Java 侧辅助
    public static String defaultFormatsCsv() {
        return "lrc,txt";
    }

    public static JSONObject parseJson(String json) {
        try {
            return new JSONObject(json == null ? "{}" : json);
        } catch (Exception e) {
            try {
                return new JSONObject().put("ok", false).put("error", "无效的本地结果");
            } catch (Exception ignored) {
                return new JSONObject();
            }
        }
    }

    public static JSONArray segmentsOf(JSONObject result) {
        JSONArray arr = result.optJSONArray("segments");
        return arr == null ? new JSONArray() : arr;
    }
}

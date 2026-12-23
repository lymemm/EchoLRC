// EchoLRC Android JNI 桥接：将 libasrcore 的识别、导出与 MP3 标签能力暴露给 Java
#include "echolrc/echolrc.h"
#include "jni_helpers.h"

#include <jni.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace echolrc;
namespace fs = std::filesystem;

namespace {

std::string jsonEscape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

}  // namespace

static jstring transcribeWavImpl(JNIEnv *env, jstring jwav, jstring jmodel, const std::string &engine, jstring jlanguage,
                                 jint jthreads, jboolean juseGpu, jint jmaxChars, jdouble joffset, jobject callback,
                                 jobject cancellation = nullptr) {
    const std::string wavPath = echolrc::android::fromJava(env, jwav);
    const std::string modelPath = echolrc::android::fromJava(env, jmodel);
    const std::string language = echolrc::android::fromJava(env, jlanguage);

    TranscribeOptions opt;
    opt.engine = engine.empty() ? "whisper.cpp" : engine;
    opt.modelPath = modelPath;
    opt.language = language.empty() ? "auto" : language;
    opt.threads = static_cast<int>(jthreads);
    opt.useGpu = juseGpu;
    opt.maxSegmentChars = static_cast<int>(jmaxChars);
    opt.offsetSeconds = static_cast<double>(joffset);
    opt.denoise = false;
    opt.normalizeLoudness = false;

    echolrc::android::Callback progress(env, callback, "onProgress", "(ILjava/lang/String;)V");
    echolrc::android::Callback cancel(env, cancellation, "isCancelled", "()Z");
    auto started = std::chrono::steady_clock::now();
    TranscribeResult tr;
    try {
        tr = transcribeStandardWav(wavPath, opt,
            [&](int percent, const std::string &message) { progress.progress(percent, message); },
            [&]() { return cancel.cancelled(); });
    } catch (const std::exception &e) {
        tr.error = e.what();
    }
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();

    std::string json = "{\"ok\":" + std::string(tr.ok ? "true" : "false");
    json += ",\"error\":\"" + jsonEscape(tr.error) + "\"";
    json += ",\"cancelled\":" + std::string(tr.cancelled ? "true" : "false");
    json += ",\"duration\":" + std::to_string(tr.durationSeconds);
    json += ",\"elapsed\":" + std::to_string(elapsed);
    json += ",\"language\":\"" + jsonEscape(tr.language) + "\"";
    json += ",\"engine\":\"" + jsonEscape(tr.engine) + "\"";
    json += ",\"segments\":[";
    bool first = true;
    for (const auto &seg : tr.segments) {
        if (!first) json += ",";
        first = false;
        char buf[128];
        std::snprintf(buf, sizeof(buf), "{\"start\":%.3f,\"end\":%.3f,\"text\":\"", seg.start, seg.end);
        json += buf;
        json += jsonEscape(seg.text);
        json += "\"}";
    }
    json += "]}";
    return echolrc::android::toJava(env, json);
}

// 旧签名保持兼容（默认 whisper.cpp）
extern "C" JNIEXPORT jstring JNICALL Java_com_lymemm_echolrc_NativeCore_transcribeWav(
    JNIEnv *env, jclass, jstring jwav, jstring jmodel, jstring jlanguage, jint jthreads, jboolean juseGpu,
    jint jmaxChars, jdouble joffset, jobject callback) {
    return transcribeWavImpl(env, jwav, jmodel, "whisper.cpp", jlanguage, jthreads, juseGpu, jmaxChars, joffset, callback);
}

// 带引擎参数：whisper.cpp / sherpa-onnx（内置 sherpa 支持 SenseVoice/Paraformer/Whisper ONNX）
extern "C" JNIEXPORT jstring JNICALL Java_com_lymemm_echolrc_NativeCore_transcribeWavV2(
    JNIEnv *env, jclass, jstring jwav, jstring jmodel, jstring jengine, jstring jlanguage, jint jthreads, jboolean juseGpu,
    jint jmaxChars, jdouble joffset, jobject callback) {
    std::string engine = echolrc::android::fromJava(env, jengine);
    if (engine.empty()) engine = "whisper.cpp";
    return transcribeWavImpl(env, jwav, jmodel, engine, jlanguage, jthreads, juseGpu, jmaxChars, joffset, callback);
}

extern "C" JNIEXPORT jstring JNICALL Java_com_lymemm_echolrc_NativeCore_transcribeWavCancellable(
    JNIEnv *env, jclass, jstring jwav, jstring jmodel, jstring jengine, jstring jlanguage, jint jthreads, jboolean juseGpu,
    jint jmaxChars, jdouble joffset, jobject callback, jobject cancellation) {
    return transcribeWavImpl(env, jwav, jmodel, echolrc::android::fromJava(env, jengine), jlanguage, jthreads, juseGpu,
                             jmaxChars, joffset, callback, cancellation);
}

extern "C" JNIEXPORT jstring JNICALL Java_com_lymemm_echolrc_NativeCore_exportFormats(
    JNIEnv *env, jclass, jstring jlrcText, jstring jaudioName, jstring joutDir, jstring jformatsCsv, jdouble joffset) {
    const std::string lrcText = echolrc::android::fromJava(env, jlrcText);
    const std::string audioName = echolrc::android::fromJava(env, jaudioName);
    const std::string outDir = echolrc::android::fromJava(env, joutDir);
    const std::string csv = echolrc::android::fromJava(env, jformatsCsv);
    const double offset = static_cast<double>(joffset);

    auto segments = parseLrc(lrcText);
    // 如果传入的是整体偏移后的文本，通常再应用 offset 为 0；此处仅按原样转换（时间轴由 Java 改写过）
    (void)offset;
    ExportOptions eo;
    eo.outputDir = outDir;
    eo.overwrite = true;  // Android 每任务的私有 output/<id>，不是用户选中的 SAF 目录
    eo.formats = splitFormats(csv);
    if (eo.formats.empty()) eo.formats = {"lrc", "srt", "vtt", "txt"};
    eo.baseName = fs::u8path(audioName).stem().u8string();
    std::string baseTitle = eo.baseName.empty() ? "transcript" : eo.baseName;
    eo.metadata.title = baseTitle;

    std::error_code ec;
    fs::create_directories(fs::u8path(outDir), ec);
    if (segments.empty()) {
        return echolrc::android::toJava(env, "{\"ok\":false,\"error\":\"没有可导出的时间轴歌词\",\"files\":[]}");
    }
    ExportResult r = exportOutputs(audioName.empty() ? (fs::u8path(outDir) / "transcript").u8string() : audioName, segments, eo);
    // exportOutputs 以 audioPath 的 stem 为 base（audioName 可能是原始文件名），确保文件写出到 outDir
    std::string json = "{\"ok\":" + std::string(r.ok ? "true" : "false");
    json += ",\"error\":\"" + jsonEscape(r.error) + "\",\"files\":[";
    for (std::size_t i = 0; i < r.files.size(); ++i) {
        if (i) json += ",";
        json += "\"" + jsonEscape(r.files[i]) + "\"";
    }
    json += "]}";
    return echolrc::android::toJava(env, json);
}

extern "C" JNIEXPORT jstring JNICALL Java_com_lymemm_echolrc_NativeCore_writeMp3Lyrics(
    JNIEnv *env, jclass, jstring jmp3Path, jstring jlrcText, jboolean jbackup) {
    const std::string mp3 = echolrc::android::fromJava(env, jmp3Path);
    const std::string lrc = echolrc::android::fromJava(env, jlrcText);
    auto segments = parseLrc(lrc);
    if (segments.empty()) {
        return echolrc::android::toJava(env, "{\"ok\":false,\"error\":\"LRC 中没有可解析的时间轴歌词\"}");
    }
    LrcMetadata meta = parseLrcMetadata(lrc);
    if (meta.title.empty()) meta.title = fs::u8path(mp3).stem().u8string();
    std::string err;
    bool ok = writeMp3Lyrics(mp3, segments, meta, jbackup, &err);
    return echolrc::android::toJava(env, std::string("{\"ok\":") + (ok ? "true" : "false") + ",\"error\":\"" + jsonEscape(err) + "\"}");
}

extern "C" JNIEXPORT jstring JNICALL Java_com_lymemm_echolrc_NativeCore_writeMp3LyricsEx(
    JNIEnv *env, jclass, jstring jmp3Path, jstring jlrcText, jboolean jbackup, jboolean jwriteUslt, jboolean jwriteSylt) {
    const std::string mp3 = echolrc::android::fromJava(env, jmp3Path);
    const std::string lrc = echolrc::android::fromJava(env, jlrcText);
    auto segments = parseLrc(lrc);
    if (segments.empty()) {
        return echolrc::android::toJava(env, "{\"ok\":false,\"error\":\"LRC 中没有可解析的时间轴歌词\"}");
    }
    LrcMetadata meta = parseLrcMetadata(lrc);
    if (meta.title.empty()) meta.title = fs::u8path(mp3).stem().u8string();
    std::string err;
    bool ok = writeMp3Lyrics(mp3, segments, meta, jbackup, &err, jwriteUslt, jwriteSylt);
    return echolrc::android::toJava(env, std::string("{\"ok\":") + (ok ? "true" : "false") + ",\"error\":\"" + jsonEscape(err) + "\"}");
}

extern "C" JNIEXPORT jstring JNICALL Java_com_lymemm_echolrc_NativeCore_readMp3Lyrics(JNIEnv *env, jclass, jstring jmp3Path) {
    const std::string mp3 = echolrc::android::fromJava(env, jmp3Path);
    std::string err;
    EmbeddedLyrics lyr = readMp3Lyrics(mp3, &err);
    std::string json = "{\"hasUslt\":" + std::string(lyr.hasUslt ? "true" : "false");
    json += ",\"hasSylt\":" + std::string(lyr.hasSylt ? "true" : "false");
    json += ",\"usltText\":\"" + jsonEscape(lyr.usltText) + "\"";
    json += ",\"syltCount\":" + std::to_string(lyr.syltSegments.size());
    json += ",\"error\":\"" + jsonEscape(err) + "\"}";
    return echolrc::android::toJava(env, json);
}

extern "C" JNIEXPORT jstring JNICALL Java_com_lymemm_echolrc_NativeCore_diagnostics(JNIEnv *env, jclass) {
    Diagnostics d = diagnostics();
    std::string json = "{\"version\":\"" + jsonEscape(d.version) + "\"";
    json += ",\"platform\":\"" + jsonEscape(d.platform) + "\"";
    json += ",\"whisperEnabled\":" + std::string(d.whisperEnabled ? "true" : "false");
    json += ",\"taglibEnabled\":" + std::string(d.taglibEnabled ? "true" : "false");
    json += ",\"cpuThreads\":" + std::to_string(d.cpuThreads);
    json += "}";
    return echolrc::android::toJava(env, json);
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *, void *) {
    return JNI_VERSION_1_6;
}

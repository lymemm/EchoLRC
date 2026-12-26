// EchoLRC 核心单元测试（无第三方测试框架，返回非零表示失败）
#include "echolrc/echolrc.h"
#include "echolrc/audio/audio_pipeline.h"
#include "echolrc/audio/chunk_scheduler.h"
#include "echolrc/timeline_editor.h"
#include "core/file_transaction.h"
#include "core/standard_wav.h"
#include "task_queue.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

using namespace echolrc;
namespace fs = std::filesystem;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                                  \
    do {                                                                                             \
        if (!(cond)) {                                                                               \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << "  " << #cond << "\n";          \
            ++g_failures;                                                                            \
        }                                                                                            \
    } while (0)

#define CHECK_NEAR(a, b, eps) CHECK(std::fabs((a) - (b)) <= (eps))

std::vector<Segment> sample() {
    return {{0.0, 1.86, "今天天氣很好"}, {1.86, 4.34, "我們一起去公園散步吧"}, {4.34, 6.0, "Hello <world> & friends"}};
}

void testTimeFormats() {
    auto segs = sample();
    LrcMetadata meta{"Title", "Artist", "Album", "Tester"};
    std::string lrc = toLrc(segs, meta);
    CHECK(lrc.find("[ti:Title]") != std::string::npos);
    CHECK(lrc.find("[ar:Artist]") != std::string::npos);
    CHECK(lrc.find("[al:Album]") != std::string::npos);
    CHECK(lrc.find("[00:00.00]今天天氣很好") != std::string::npos);
    CHECK(lrc.find("[00:01.86]我們一起去公園散步吧") != std::string::npos);
    CHECK(lrc.find("[00:04.34]Hello <world> & friends") != std::string::npos);

    std::string srt = toSrt(segs);
    CHECK(srt.find("1\n00:00:00,000 --> 00:00:01,860\n今天天氣很好") != std::string::npos);
    CHECK(srt.find("3\n00:00:04,340 --> 00:00:06,000\nHello <world> & friends") != std::string::npos);

    std::string vtt = toVtt(segs);
    CHECK(vtt.rfind("WEBVTT\n\n", 0) == 0);
    CHECK(vtt.find("00:00:01.860 --> 00:00:04.340") != std::string::npos);
    CHECK(vtt.find("Hello &lt;world&gt; &amp; friends") != std::string::npos);

    std::string txt = toTxt(segs);
    CHECK(txt.find("今天天氣很好\n我們一起去公園散步吧\nHello <world> & friends\n") != std::string::npos);

    // 偏移（LRC [offset:] 与显式偏移）
    std::string shiftedLrc = toLrc(segs, meta, true, 0.5);
    CHECK(shiftedLrc.find("[offset:500]") != std::string::npos);
    CHECK(shiftedLrc.find("[00:00.50]") != std::string::npos);
    // 负偏移不产生负时间码
    auto neg = shiftSegments(segs, -10.0);
    // v0.6.5.1：负偏移整体钳到 0（Segment 与 Token 一致）；旧行为只钳输出时间码，见新约定测试
    CHECK(neg.front().start == 0.0 && neg.front().end == 0.0);
    std::string negLrc = toLrc(neg);
    CHECK(negLrc.find("[-") == std::string::npos);
    CHECK(negLrc.find("[00:00.00]") != std::string::npos);
    // 超过 1 小时
    std::vector<Segment> longSeg = {{3725.4, 3727.0, "late"}};
    CHECK(toLrc(longSeg).find("[62:05.40]late") != std::string::npos);
    CHECK(toSrt(longSeg).find("01:02:05,400 --> 01:02:07,000") != std::string::npos);
}

void testLrcParse() {
    // 标准 LRC、一行多标签、CRLF、元信息、无时间轴文本应忽略
    std::string text =
        "[ti:Test Song]\r\n[ar:Someone]\r\n[al:Demo]\r\n[by:me]\r\n"
        "[00:01.20]第一句\r\n"
        "[00:03.50][00:05.00]副歌\r\n"
        "[00:07.5]第三句\r\n"
        "普通文本行被忽略\r\n"
        "[01:00.123]精确毫秒\r\n"
        "[00:09:50]毫秒冒号格式\r\n";
    auto segs = parseLrc(text);
    auto meta = parseLrcMetadata(text);
    CHECK(meta.title == "Test Song");
    CHECK(meta.artist == "Someone");
    CHECK(meta.album == "Demo");
    CHECK(meta.by == "me");
    CHECK(segs.size() == 6);
    if (segs.size() == 6) {
        CHECK_NEAR(segs[0].start, 1.20, 1e-6);
        CHECK(segs[0].text == "第一句");
        CHECK(segs[0].end > segs[0].start);
        CHECK(segs[0].end <= segs[1].start + 1e-6);
        CHECK_NEAR(segs[1].start, 3.50, 1e-6);
        CHECK_NEAR(segs[2].start, 5.00, 1e-6);
        CHECK(segs[2].text == "副歌");
        CHECK_NEAR(segs[3].start, 7.5, 1e-6);
        CHECK_NEAR(segs[4].start, 9.50, 1e-6);
        CHECK_NEAR(segs[5].start, 60.123, 1e-6);
    }
    // LRC 往返：解析后再生成，时间码保持
    auto again = parseLrc(toLrc(sample()));
    CHECK(again.size() == 3);
    if (again.size() == 3) {
        CHECK_NEAR(again[0].start, 0.0, 0.01);
        CHECK_NEAR(again[1].start, 1.86, 0.011);
        CHECK_NEAR(again[2].start, 4.34, 0.011);
        CHECK(again[2].text == "Hello <world> & friends");
    }
    CHECK(parseLrc("").empty());
    CHECK(parseLrc("no timestamps at all").empty());
}

void testEditing() {
    auto segs = sample();
    auto out = shiftSegments(segs, 1.5);
    CHECK_NEAR(out[0].start, 1.5, 1e-9);
    CHECK_NEAR(out[0].end, 3.36, 1e-9);

    auto merged = segs;
    CHECK(mergeSegments(merged, 0));
    CHECK(merged.size() == 2);
    CHECK(merged[0].text == "今天天氣很好我們一起去公園散步吧");
    CHECK_NEAR(merged[0].end, 4.34, 1e-9);
    CHECK(!mergeSegments(merged, 1));  // 已是最后一句
    auto en = std::vector<Segment>{{0, 1, "Hello"}, {1, 2, "world"}};
    CHECK(mergeSegments(en, 0));
    CHECK(en[0].text == "Hello world");

    auto split = segs;
    CHECK(splitSegment(split, 0, 0.93));
    CHECK(split.size() == 4);
    CHECK_NEAR(split[0].end, 0.93, 1e-9);
    CHECK_NEAR(split[1].start, 0.93, 1e-9);
    CHECK_NEAR(split[1].end, 1.86, 1e-9);
    CHECK(split[0].text + split[1].text == "今天天氣很好");
    auto singleChar = std::vector<Segment>{{0, 1, "好"}};
    CHECK(!splitSegment(singleChar, 0, 0.5));  // 只有 1 个字符无法拆分

    auto splitText = std::vector<Segment>{{0, 4, "一二三四"}};
    CHECK(splitSegmentByText(splitText, 0, 2));
    CHECK(splitText.size() == 2);
    CHECK(splitText[0].text == "一二" && splitText[1].text == "三四");
    CHECK_NEAR(splitText[0].end, 2.0, 1e-9);
    CHECK_NEAR(splitText[1].start, 2.0, 1e-9);

    auto messy = std::vector<Segment>{{-1, 2, " a "}, {2, 2, "b"}, {5, 3, "  "}, {9, 12, "c"}, {10, 11, "d"}, {1, 1.2, "early"}};
    normalizeSegments(messy, 20.0);
    CHECK(messy.size() == 3);  // early 被前句包含、d 被 c 包含、空文本丢弃
    for (const auto &s : messy) {
        CHECK(!s.text.empty());
        CHECK(s.start >= 0.0);
        CHECK(s.end > s.start);
    }
    for (std::size_t i = 1; i < messy.size(); ++i) CHECK(messy[i].start >= messy[i - 1].start);
    // 切分超长句子
    auto longSeg = std::vector<Segment>{{10.0, 20.0, "第一句话在这里。第二句话也在这里。第三句话还在这里。"}};
    auto parts = splitLongSegments(longSeg, 10);
    CHECK(parts.size() >= 2);
    double prevEnd = 10.0;
    for (const auto &p : parts) {
        CHECK_NEAR(p.start, prevEnd, 1e-6);
        CHECK(p.end > p.start);
        CHECK(p.text.size() <= 10 * 3);  // 最多 10 个 UTF-8 汉字
        prevEnd = p.end;
    }
    CHECK_NEAR(prevEnd, 20.0, 1e-6);
}

void testModels() {
    ModelInfo tiny = classifyModel("ggml-tiny-q5_1.bin");
    CHECK(tiny.tier == "light");
    CHECK(tiny.mobileFriendly);
    CHECK(classifyModel("ggml-small-q5_0.bin").tier == "balanced");
    CHECK(classifyModel("ggml-large-v3-turbo-q5_0.bin").tier == "high");
    CHECK(!classifyModel("ggml-large-v3-turbo-q5_0.bin").mobileFriendly);
    ModelInfo cn = classifyModel("models/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-2024-07-17/model.int8.onnx");
    CHECK(cn.tier == "chinese");
    CHECK(cn.family == "sherpa-onnx");
    CHECK(classifyModel("ggml-base.bin").tier == "light");
    CHECK(tierLabel("balanced") == "均衡主力");
    CHECK(tierLabel("high") == "高精度");
    CHECK(tierLabel("chinese") == "中文优化");
    CHECK(tierLabel("light") == "轻量级");
    auto rec = recommendForDevice();
    CHECK(!rec.suggestedTiers.empty());
    CHECK(!rec.tierHint.empty());

    bool ok = false;
    CHECK(parseEngine("whisper.cpp", &ok) == Engine::WhisperCpp && ok);
    CHECK(parseEngine("sherpa-onnx", &ok) == Engine::SherpaOnnx && ok);
    CHECK(parseEngine("faster-whisper", &ok) == Engine::FasterWhisper && ok);
    CHECK(parseEngine("qwen3-asr", &ok) == Engine::Qwen3Asr && ok);
    CHECK(engineId(Engine::Qwen3Asr) == "qwen3-asr");
    CHECK(parseEngine("unknown-engine", &ok) == Engine::WhisperCpp && !ok);
    CHECK(engineId(Engine::WhisperCpp) == "whisper.cpp");
    auto engines = listEngines();
    CHECK(engines.size() == 4);
    CHECK(engines[0].available);
    CHECK(engines[1].id == "qwen3-asr");

    // 配置读写往返
    fs::path dir = fs::current_path() / "test-tmp-models";
    fs::create_directories(dir);
    Config c;
    c.engine = "sherpa-onnx";
    c.language = "zh";
    c.formats = {"lrc", "txt"};
    c.embedMp3 = true;
    c.backup = false;
    c.denoise = true;
    c.normalizeLoudness = true;
    c.threads = 4;
    c.offsetSeconds = 0.25;
    c.maxSegmentChars = 24;
    c.separationCommand = "my-sep {input} {output}";
    std::string path = (dir / "config.json").u8string();
    std::string err;
    CHECK(saveConfig(path, c, &err));
    Config loaded = loadConfig(path, &err);
    CHECK(loaded.engine == "sherpa-onnx");
    CHECK(loaded.language == "zh");
    CHECK(loaded.formats.size() == 2 && loaded.formats[1] == "txt");
    CHECK(loaded.embedMp3 && !loaded.backup && loaded.denoise && loaded.normalizeLoudness);
    CHECK(loaded.threads == 4);
    CHECK_NEAR(loaded.offsetSeconds, 0.25, 1e-9);
    CHECK(loaded.maxSegmentChars == 24);
    CHECK(loaded.separationCommand == "my-sep {input} {output}");
    auto missing = loadConfig((dir / "nope.json").u8string(), &err);
    CHECK(missing.engine == (hasQwen3AsrSupport() ? "qwen3-asr" : "whisper.cpp"));  // 默认引擎依构建是否启用 Qwen 运行时

    // 模型导入与扫描
    fs::path fakeModel = dir / "ggml-base.bin";
    writeTextFile(fakeModel.u8string(), std::string(1024, 'x'));
    fs::path modelsDir = dir / "library";
    ModelInfo imported;
    CHECK(importModel(fakeModel.u8string(), modelsDir.u8string(), &imported, &err));
    CHECK(imported.fileName == "ggml-base.bin");
    CHECK(fs::exists(modelsDir / "ggml-base.bin"));
    auto list = scanModels(modelsDir.u8string());
    CHECK(list.size() == 1);
    // 同名不同路径不覆盖
    fs::path otherDir = dir / "other";
    fs::create_directories(otherDir);
    fs::path otherModel = otherDir / "ggml-base.bin";
    writeTextFile(otherModel.u8string(), std::string(2048, 'y'));
    ModelInfo second;
    CHECK(importModel(otherModel.u8string(), modelsDir.u8string(), &second, &err));
    CHECK(second.fileName != "ggml-base.bin");
    auto list2 = scanModels(modelsDir.u8string());
    CHECK(list2.size() == 2);
    CHECK(!importModel((dir / "missing.bin").u8string(), modelsDir.u8string(), &second, &err));

    CHECK(splitFormats("lrc, srt").size() == 2);
    CHECK(splitFormats("all").size() == 4);
    CHECK(splitFormats("bogus,lrc,lrc").size() == 1);

    std::error_code ec;
    fs::remove_all(dir, ec);
}

void testExport() {
    std::error_code ec;
    detail::ScratchDirectory tmp;
    CHECK(tmp.create(fs::current_path(), ec));
    if (tmp.path.empty()) return;
    const auto wav = tmp.path / "sample.wav";
    const auto out = tmp.path / fs::u8path("歌词 导出 🎵");
    ExportOptions eo;
    eo.outputDir = out.u8string();
    eo.formats = {"lrc", "srt", "vtt", "txt"};
    eo.metadata.title = "测试歌曲";
    const auto original = out / "sample.lrc";
    CHECK(writeTextFile(original.u8string(), "手工校对"));
    CHECK(!writeTextFile(original.u8string(), "不能替换", nullptr, false));
    const auto first = exportOutputs(wav.u8string(), sample(), eo);
    CHECK(first.ok && first.files.size() == 4);
    CHECK(readTextFile(original.u8string()) == "手工校对");
    CHECK(readTextFile((out / "sample (2).lrc").u8string()).find("[ti:测试歌曲]") != std::string::npos);
    CHECK(fs::exists(out / "sample (2).srt"));

    const auto second = exportOutputs((tmp.path / "sample.flac").u8string(), sample(), eo);
    CHECK(second.ok && fs::exists(out / "sample (3).lrc"));
    CHECK(readTextFile(original.u8string()) == "手工校对");

    eo.overwrite = true;
    eo.embedMp3 = true;
    const auto explicitOverwrite = exportOutputs(wav.u8string(), sample(), eo);
    CHECK(explicitOverwrite.ok && explicitOverwrite.warning.find("MP3") != std::string::npos);
    CHECK(readTextFile(original.u8string()).find("今天天氣很好") != std::string::npos);
    CHECK(toTxt(sample()).substr(0, 3) == "\xEF\xBB\xBF");
    CHECK(!writeTextFile(out.u8string(), "目录不得被替换"));
    CHECK(fs::is_directory(out));
}

void testMp3Commit() {
    if (!diagnostics().taglibEnabled) return;
    std::error_code ec;
    detail::ScratchDirectory tmp;
    CHECK(tmp.create(fs::current_path(), ec));
    if (tmp.path.empty()) return;
    const auto mp3 = (tmp.path / fs::u8path("歌曲 🎵.mp3")).u8string();
    fs::copy_file(fs::u8path(ECHOLRC_TEST_FIXTURES) / "speech-zh.mp3", fs::u8path(mp3), ec);
    CHECK(!ec);
    if (ec) return;
    const auto original = readTextFile(mp3);
    CHECK(!original.empty());
    std::string error;
    const auto initial = readMp3Lyrics(mp3, &error);
    CHECK(writeMp3Lyrics(mp3, sample(), {}, true, &error, true, false));
    auto tagged = readMp3Lyrics(mp3, &error);
    CHECK(tagged.hasUslt && tagged.hasSylt == initial.hasSylt);
    CHECK(tagged.syltSegments.size() == initial.syltSegments.size());
    if (!initial.syltSegments.empty() && !tagged.syltSegments.empty())
        CHECK(tagged.syltSegments[0].text == initial.syltSegments[0].text);
    const auto text = tagged.usltText;
    CHECK(readTextFile(mp3 + ".bak") == original);
    CHECK(writeMp3Lyrics(mp3, sample(), {}, false, &error, false, true));
    tagged = readMp3Lyrics(mp3, &error);
    CHECK(tagged.hasSylt && tagged.syltSegments.size() == sample().size());
    CHECK(tagged.hasUslt && tagged.usltText == text);

    // 内含 NUL 的 SYLT 文本无法以 NUL 结尾的帧字段无损回读。
    const auto beforeFailure = readTextFile(mp3);
    CHECK(!writeMp3Lyrics(mp3, {{0, 1, std::string("left\0right", 10)}}, {}, true, &error, false, true));
    CHECK(readTextFile(mp3) == beforeFailure);
    CHECK(!fs::exists(fs::u8path(mp3 + ".bak2")));
    CHECK(!error.empty());
}

void testQueuePauseAndResume() {
    std::error_code ec;
    detail::ScratchDirectory tmp;
    CHECK(tmp.create(fs::current_path(), ec));
    if (tmp.path.empty()) return;
    const auto audio = (tmp.path / "queued.wav").u8string();
    CHECK(writeTextFile(audio, "fixture"));
    TaskQueue queue;
    QueueOptions options;
    options.ffmpegPath = (tmp.path / "no-ffmpeg").u8string();
    queue.setOptions(options);
    std::mutex doneMutex;
    std::condition_variable done;
    bool finished = false;
    std::atomic<unsigned> notified{0};
    queue.setListener([&](const QueueSnapshot &snapshot) {
        (void)queue.snapshot();  // 回调可以读队列，不能在队列锁内执行
        ++notified;
        if (snapshot.failed == 1) {
            std::lock_guard<std::mutex> lock(doneMutex);
            finished = true;
            done.notify_all();
        }
    });
    queue.pause();
    CHECK(queue.addFile(audio));
    queue.start();
    const auto paused = queue.snapshot();
    CHECK(paused.paused && paused.pending == 1 && paused.active == 0);
    if (paused.tasks.size() == 1) {
        const auto id = paused.tasks[0].id;
        queue.cancelAll();
        CHECK(queue.snapshot().tasks[0].state == TaskState::Cancelled);
        CHECK(queue.retryTask(id));
        CHECK(queue.snapshot().pending == 1);
    }
    queue.resume();
    {
        std::unique_lock<std::mutex> lock(doneMutex);
        CHECK(done.wait_for(lock, std::chrono::seconds(10), [&] { return finished; }));
    }
    // v0.6.3 回归：任务结束后 worker 线程仍存活等待新任务，但 running 必须为 false（以任务状态为准）。
    CHECK(queue.snapshot().active == 0);
    CHECK(queue.snapshot().running == false);
    CHECK(notified.load() > 2);
    queue.setListener({});
    queue.clear();
    CHECK(queue.snapshot().total == 0);
}

void testReexportOverwritesOwnOutputs() {
    std::error_code ec;
    detail::ScratchDirectory tmp;
    CHECK(tmp.create(fs::current_path(), ec));
    if (tmp.path.empty()) return;
    const auto audio = (tmp.path / fs::u8path("重导 歌词.mp3")).u8string();
    TaskQueue queue;
    const uint64_t id = queue.addSegments(audio, sample());
    // 预先存在别人的同名手工歌词：第一次导出不得覆盖，应使用编号。
    const auto manual = tmp.path / fs::u8path("重导 歌词.lrc");
    CHECK(writeTextFile(manual.u8string(), "manual lyrics"));
    std::string error;
    CHECK(queue.reexportTask(id, &error));
    auto snap = queue.snapshot();
    CHECK(snap.tasks.size() == 1 && snap.tasks[0].outputFiles.size() >= 4);
    const auto numbered = tmp.path / fs::u8path("重导 歌词 (2).lrc");
    CHECK(fs::exists(numbered));
    CHECK(readTextFile(manual.u8string()) == "manual lyrics");
    // 校对后再次「重新导出」：覆盖本任务上一次的编号产物，不产生 (3)，也不动别人的手工歌词。
    auto segs = snap.tasks[0].segments;
    if (!segs.empty()) segs[0].text = "校对后的新歌词";
    CHECK(queue.setTaskSegments(id, segs));
    CHECK(queue.reexportTask(id, &error));
    snap = queue.snapshot();
    CHECK(readTextFile(numbered.u8string()).find("校对后的新歌词") != std::string::npos);
    CHECK(!fs::exists(tmp.path / fs::u8path("重导 歌词 (3).lrc")));
    CHECK(readTextFile(manual.u8string()) == "manual lyrics");
    queue.clear();
}

void testStandardWavRanges() {
    std::error_code ec;
    detail::ScratchDirectory tmp;
    CHECK(tmp.create(fs::current_path(), ec));
    if (tmp.path.empty()) return;
    const auto audio = tmp.path / "long.wav";
    constexpr unsigned boundary = 16000 * 300;
    constexpr unsigned frames = boundary + 2;
    std::ofstream f(audio, std::ios::binary);
    auto writeInteger = [&](unsigned value, unsigned bytes) {
        for (unsigned i = 0; i < bytes; ++i) f.put(static_cast<char>((value >> (8 * i)) & 255));
    };
    f.write("RIFF", 4); writeInteger(46 + 2 * frames, 4); f.write("WAVEfmt ", 8);
    writeInteger(16, 4); writeInteger(1, 2); writeInteger(1, 2);
    writeInteger(16000, 4); writeInteger(32000, 4); writeInteger(2, 2); writeInteger(16, 2);
    f.write("JUNK", 4); writeInteger(1, 4); f.put('x'); f.put(0);  // 奇数长度 chunk 有一个填充字节
    f.write("data", 4); writeInteger(frames * 2, 4);
    f.seekp(54 + 2 * (boundary - 1));
    writeInteger(16384, 2); writeInteger(32768, 2); writeInteger(0, 2);
    f.close();
    detail::StandardWav wav(audio.u8string());
    CHECK(wav.frameCount() == frames);
    std::vector<float> data;
    CHECK(wav.readFrames(boundary - 1, 1, data));
    CHECK(data == std::vector<float>{0.5f});
    CHECK(wav.readFrames(boundary, 2, data));
    CHECK(data.size() == 2 && data[0] == -1.0f && data[1] == 0.0f);
    CHECK(!wav.readFrames(boundary, 3, data));
}

void testDiagnostics() {
    auto d = diagnostics();
    CHECK(d.version == std::string(kVersion));
    CHECK(d.cpuThreads > 0);
    CHECK(d.taglibEnabled);
    CHECK(d.whisperEnabled);
    CHECK(!d.platform.empty());
}

// ---------------- v0.6.4 P0/P1 回归 ----------------
void testUnifiedTimelineTypes() {
    Segment legacy{1.0, 2.0, "legacy text"};
    CHECK(legacy.timestampSource == TimestampSource::Unknown);
    CHECK(legacy.tokens.empty());
    legacy.timestampSource = TimestampSource::Estimated;
    legacy.tokens.push_back(Token{"a", 16000, 32000, 0.9f, TimestampSource::Native});
    CHECK(std::string(timestampSourceName(legacy.timestampSource)) == "estimated");
    CHECK(legacy.tokens.size() == 1 && legacy.tokens[0].startSample == 16000);
    CHECK(std::string(timestampSourceName(TimestampSource::Native)) == "native");
    CHECK(std::string(timestampSourceName(TimestampSource::ForcedAlignment)) == "forced_alignment");
    CHECK(std::string(timestampSourceName(TimestampSource::Manual)) == "manual");
    TranscriptText tt;
    CHECK(tt.empty());
    tt.rawText = "raw";
    CHECK(!tt.empty());
    auto segs = sample();
    auto shifted = shiftSegments(segs, 1.5);
    CHECK_NEAR(shifted[0].start, 1.5, 1e-9);
    // v0.6.5：shift 是用户整体移动时间轴 → Segment/Token 来源标 Manual（并更新 token 采样位置）
    segs[0].timestampSource = TimestampSource::Native;
    CHECK(timestampSourceName(shiftSegments(segs, 0.5)[0].timestampSource) == std::string("manual"));
}

void testAudioFilterChain() {
    CHECK(audio::buildAudioFilterChain(false, false).empty());
    CHECK(audio::buildAudioFilterChain(true, false) == "afftdn=nf=-25");
    CHECK(audio::buildAudioFilterChain(false, true) == "loudnorm=I=-16:TP=-1.5:LRA=11");
    CHECK(audio::buildAudioFilterChain(true, true) == "afftdn=nf=-25,loudnorm=I=-16:TP=-1.5:LRA=11");
}

void testChunkScheduler() {
    audio::ChunkPolicy p;
    p.targetFrames = 100;
    p.minimumFrames = 10;
    auto c = audio::planChunks(250, p);
    CHECK(c.size() == 3);
    if (c.size() == 3) {
        CHECK(c[0].beginSample == 0 && c[0].frameCount == 100);
        CHECK(c[1].beginSample == 100 && c[1].frameCount == 100);
        CHECK(c[2].beginSample == 200 && c[2].frameCount == 50);
    }
    auto merged = audio::planChunks(205, p);  // 尾块 5 < 10 → 并入前一块
    CHECK(merged.size() == 2);
    if (merged.size() == 2) CHECK(merged[1].beginSample == 100 && merged[1].frameCount == 105);
    CHECK(audio::planChunks(0, p).empty());
    const auto ws = audio::whisperSpeechPolicy();
    CHECK(ws.targetFrames == 4800000 && ws.minimumFrames == 1600);
    const auto oneChunkPlan = audio::planChunks(1000, ws);  // 小于一个块：整段一块\n    CHECK(oneChunkPlan.size() == 1 && oneChunkPlan[0].beginSample == 0 && oneChunkPlan[0].frameCount == 1000);
}

void testWhisperNativeTokens() {
#ifdef ECHOLRC_TEST_FIXTURES
    const fs::path root = fs::path(ECHOLRC_TEST_FIXTURES).parent_path().parent_path();
    const fs::path model = root / "resources" / "models" / "ggml-tiny-q5_1.bin";
    const fs::path wav = root / "tests" / "fixtures" / "speech-zh-16k.wav";
    if (!fs::exists(model) || !fs::exists(wav)) return;
    TranscribeOptions opt;
    opt.engine = "whisper.cpp";
    opt.modelPath = model.u8string();
    opt.language = "zh";
    opt.threads = 2;
    TranscribeResult r = runWhisperEngine(wav.u8string(), model.u8string(), opt, {}, {});
    if (!r.ok) {
        // 无 whisper 构建允许 skip；真正的 whisper 失败应被发现
        CHECK(r.error.find("未启用") != std::string::npos);
        return;
    }
    CHECK(!r.segments.empty());
    bool anyTokens = false;
    const double maxSamples = wavDurationSeconds(wav.u8string()) * 16000.0 + 16000.0;
    for (const auto &seg : r.segments) {
        CHECK(seg.timestampSource == TimestampSource::Native);
        CHECK(!seg.tokens.empty());
        for (const auto &tok : seg.tokens) {
            anyTokens = true;
            CHECK(tok.timestampSource == TimestampSource::Native);
            CHECK(tok.startSample >= 0);
            CHECK(tok.endSample >= tok.startSample);
            CHECK(static_cast<double>(tok.endSample) <= maxSamples);
            CHECK(!tok.text.empty());
        }
    }
    CHECK(anyTokens);
#endif
}

// ---------------- v0.6.5 时间轴与编辑一致性回归 ----------------
Segment tokenSegment();
void testTimelineClock() {
    const TimelineClock c = asrTimelineClock(48000);
    CHECK(c.sampleRate == 16000 && c.totalSamples == 48000);
    CHECK(isValidTimelineClock(c));
    CHECK_NEAR(samplesToSeconds(16000, c), 1.0, 1e-12);
    CHECK(secondsToSamples(1.5, c) == 24000);
    CHECK(samplesToSeconds(c.totalSamples, c) == 3.0);
    int64_t a = -100, b = 99999;
    CHECK(clampSampleRange(&a, &b, c));
    CHECK(a == 0 && b == 48000);
    CHECK(clampSampleRange(&a, &b, c));
    // v0.6.5.1 边界防御：NaN/Inf/非法采样率/极端时长/空区间
    CHECK(secondsToSamples(std::numeric_limits<double>::quiet_NaN(), c) == 0);
    CHECK(secondsToSamples(std::numeric_limits<double>::infinity(), c) == 0);
    CHECK(secondsToSamples(-std::numeric_limits<double>::infinity(), c) == 0);
    TimelineClock bad; bad.sampleRate = 0; bad.totalSamples = 100;
    CHECK(!isValidTimelineClock(bad));
    CHECK(secondsToSamples(1.0, bad) == 0);
    CHECK(samplesToSeconds(100, bad) == 0.0);
    CHECK(secondsToSamples(-0.5, c) == -8000);
    CHECK(secondsToSamples(1e300, c) == std::numeric_limits<int64_t>::max());
    CHECK(secondsToSamples(-1e300, c) == std::numeric_limits<int64_t>::min());
    int64_t ea = 100, eb = 100;
    CHECK(!clampSampleRange(&ea, &eb, c));
    CHECK(ea == 100 && eb == 100);
    // 极端/负偏移约定：有限负偏移整体钳到 0；NaN/Inf 不修改；极大有限偏移不溢出
    auto neg = TimelineEditor::shift({tokenSegment()}, -1.5);
    CHECK(neg.size() == 1 && neg[0].start == 0.0);
    CHECK_NEAR(neg[0].end, 2.5, 1e-9);
    for (const auto &tok : neg[0].tokens) CHECK(tok.startSample >= 0 && tok.endSample >= tok.startSample);
    CHECK(neg[0].tokens.back().endSample == 40000);
    auto rawSeg = tokenSegment();
    auto infShift = TimelineEditor::shift({rawSeg}, std::numeric_limits<double>::infinity());
    CHECK(infShift[0].start == rawSeg.start && infShift[0].timestampSource == TimestampSource::Native);
    auto hugeShift = TimelineEditor::shift({rawSeg}, 1e300);
    CHECK(hugeShift[0].tokens.back().startSample >= 0);
    auto hugeNeg = TimelineEditor::shift({rawSeg}, -1e300);
    CHECK(hugeNeg[0].start == 0.0 && hugeNeg[0].end == 0.0);
    for (const auto &tok : hugeNeg[0].tokens) CHECK(tok.startSample == 0 && tok.endSample == 0);
}

void testTimelineBoundaryReviewFixes() {
    // A：长句切分落在 Token 边界时，必须优先用 Token 时间（不按字符比例均匀分配）。
    // 中文/英文不均匀时长：tok1 0.1–0.3s，tok2 0.3–4.0s；若按字符比例会得到 2.0s。
    Segment uneven; uneven.start = 0.0; uneven.end = 4.0; uneven.text = "abcdef"; uneven.timestampSource = TimestampSource::Native;
    uneven.texts.rawText = uneven.texts.normalizedText = uneven.texts.editedText = uneven.text;
    uneven.tokens.push_back(Token{"abc", 1600, 4800, 0.9f, TimestampSource::Native});
    uneven.tokens.push_back(Token{"def", 4800, 64000, 0.9f, TimestampSource::Native});
    auto pieces = TimelineEditor::splitLong({uneven}, 3);
    CHECK(pieces.size() == 2 && pieces[0].text == "abc" && pieces[1].text == "def");
    if (pieces.size() == 2) {
        CHECK_NEAR(pieces[0].end, 0.3, 1e-6);
        CHECK_NEAR(pieces[1].start, 0.3, 1e-6);
        CHECK(pieces[0].timestampSource == TimestampSource::Estimated && pieces[1].timestampSource == TimestampSource::Estimated);
        CHECK(pieces[0].tokens.size() == 1 && pieces[0].tokens[0].timestampSource == TimestampSource::Native);
        CHECK(pieces[1].tokens.size() == 1 && pieces[1].tokens[0].timestampSource == TimestampSource::Native);
    }

    // B：无时间戳 Token 在文本映射失败拆分时不能被丢弃
    std::vector<Segment> missing(1);
    missing[0].start = 0; missing[0].end = 4; missing[0].text = "abcd"; missing[0].timestampSource = TimestampSource::Native;
    missing[0].tokens.push_back(Token{"旧0", -1, -1, 0.5f, TimestampSource::Unknown});
    missing[0].tokens.push_back(Token{"旧1", -1, -1, 0.5f, TimestampSource::Native});
    CHECK(TimelineEditor::splitByText(missing, 0, 2));  // token 文本非 "abcd"：走时间 fallback
    int kept = static_cast<int>(missing[0].tokens.size() + (missing.size() > 1 ? missing[1].tokens.size() : 0));
    CHECK(kept == 2);
    if (missing.size() > 1) {
        bool hasUnknown = false;
        for (const auto &t : missing[0].tokens) hasUnknown |= (t.timestampSource == TimestampSource::Unknown);
        CHECK(hasUnknown);  // 不清空、不冒充 Native/Estimated
    }

    // C：归一化改变 Segment 边界后，Segment 来源必须降级（不再 Native）
    std::vector<Segment> clampNorm(1);
    clampNorm[0].start = 0; clampNorm[0].end = 4; clampNorm[0].text = "abc"; clampNorm[0].timestampSource = TimestampSource::Native;
    clampNorm[0].tokens.push_back(Token{"abc", 0, 64000, 0.9f, TimestampSource::Native});
    TimelineEditor::normalize(clampNorm, 2.0);
    CHECK(clampNorm.size() == 1 && clampNorm[0].end == 2.0);
    CHECK(clampNorm[0].timestampSource == TimestampSource::Estimated);
    CHECK(clampNorm[0].tokens.size() == 1 && clampNorm[0].tokens[0].timestampSource == TimestampSource::Estimated);
    CHECK(clampNorm[0].tokens[0].endSample == 32000);
    // 重叠截断前句也应降级
    std::vector<Segment> overlap;
    Segment o1; o1.start = 0; o1.end = 3; o1.text = "a"; o1.timestampSource = TimestampSource::Native;
    Segment o2; o2.start = 1; o2.end = 4; o2.text = "b"; o2.timestampSource = TimestampSource::Native;
    overlap.push_back(o1); overlap.push_back(o2);
    TimelineEditor::normalize(overlap);
    CHECK(overlap.size() == 2);
    CHECK(overlap[0].timestampSource == TimestampSource::Estimated);
    CHECK(overlap[1].timestampSource == TimestampSource::Native);  // 后段边界未被改；仅被截断的前段降级
}

Segment tokenSegment() {
    Segment s;
    s.start = 0.0; s.end = 4.0; s.text = "你好世界";
    s.timestampSource = TimestampSource::Native;
    s.confidence = 0.8f;
    s.texts.rawText = s.text; s.texts.normalizedText = s.text; s.texts.editedText = s.text;
    const char *txt[4] = {"你", "好", "世", "界"};
    for (int i = 0; i < 4; ++i) s.tokens.push_back(Token{txt[i], i * 16000, (i + 1) * 16000, 0.9f, TimestampSource::Native});
    return s;
}

void testTokenEditConsistency() {
    // shift: segment + tokens shift by sampled delta, source becomes Manual
    auto shifted = TimelineEditor::shift({tokenSegment()}, 0.5);
    CHECK(shifted.size() == 1);
    CHECK_NEAR(shifted[0].start, 0.5, 1e-9); CHECK_NEAR(shifted[0].end, 4.5, 1e-9);
    CHECK(shifted[0].timestampSource == TimestampSource::Manual);
    CHECK(shifted[0].tokens.size() == 4 && shifted[0].tokens[0].startSample == 8000 && shifted[0].tokens[3].endSample == 72000);
    CHECK(shifted[0].tokens[0].timestampSource == TimestampSource::Manual);
    CHECK(shifted[0].texts.rawText == "你好世界");

    // merge: two token groups preserved in order, combined text and three-state text
    std::vector<Segment> pair;
    Segment a; a.start = 0; a.end = 1; a.text = "Hello"; a.timestampSource = TimestampSource::Native;
    a.texts.rawText = "Hello"; a.texts.normalizedText = "Hello"; a.texts.editedText = "Hello";
    a.tokens.push_back(Token{"Hello", 0, 16000, 0.9f, TimestampSource::Native});
    Segment b; b.start = 1.2; b.end = 2.5; b.text = "world"; b.timestampSource = TimestampSource::Native;
    b.texts.rawText = "world"; b.texts.normalizedText = "world"; b.texts.editedText = "world";
    b.tokens.push_back(Token{"world", 18000, 40000, 0.8f, TimestampSource::Native});
    pair.push_back(a); pair.push_back(b);
    CHECK(TimelineEditor::merge(pair, 0));
    CHECK(pair.size() == 1 && pair[0].text == "Hello world");
    CHECK(pair[0].tokens.size() == 2 && pair[0].tokens[0].text == "Hello" && pair[0].tokens[1].startSample == 18000);
    CHECK(pair[0].tokens[1].timestampSource == TimestampSource::Native);
    CHECK(pair[0].timestampSource == TimestampSource::Manual);
    CHECK(pair[0].texts.rawText == "Hello world" && pair[0].texts.editedText == "Hello world");

    // split by text exactly on a token boundary: token groups split, new boundary uses token time
    std::vector<Segment> v{tokenSegment()};
    CHECK(TimelineEditor::splitByText(v, 0, 2));
    CHECK(v.size() == 2 && v[0].text == "你好" && v[1].text == "世界");
    CHECK(v[0].tokens.size() == 2 && v[1].tokens.size() == 2);
    CHECK(v[1].tokens[0].text == "世" && v[1].tokens[0].startSample == 32000);
    CHECK_NEAR(v[0].end, 2.0, 1e-6); CHECK_NEAR(v[1].start, 2.0, 1e-6);
    CHECK(v[0].timestampSource == TimestampSource::Manual && v[1].timestampSource == TimestampSource::Manual);
    CHECK(v[0].tokens[0].timestampSource == TimestampSource::Native);

    // split inside a token: token is not dropped, pieces get proportional estimated sample range
    std::vector<Segment> inside(1);
    inside[0].start = 0; inside[0].end = 4; inside[0].text = "Hello";
    inside[0].timestampSource = TimestampSource::Native; inside[0].confidence = 0.8f;
    inside[0].texts.rawText = inside[0].texts.normalizedText = inside[0].texts.editedText = "Hello";
    inside[0].tokens.push_back(Token{"Hel", 0, 30000, 0.9f, TimestampSource::Native});
    inside[0].tokens.push_back(Token{"lo", 30000, 64000, 0.9f, TimestampSource::Native});
    CHECK(TimelineEditor::splitByText(inside, 0, 2));
    CHECK(inside.size() == 2 && inside[0].text == "He" && inside[1].text == "llo");
    CHECK(inside[0].tokens.size() == 1 && inside[0].tokens[0].text == "He");
    CHECK(inside[0].tokens[0].timestampSource == TimestampSource::Estimated);
    CHECK(inside[1].tokens.size() == 2);
    CHECK(inside[1].tokens[0].text == "l" && inside[1].tokens[0].timestampSource == TimestampSource::Estimated);
    CHECK(inside[1].tokens[1].text == "lo" && inside[1].tokens[1].timestampSource == TimestampSource::Native);
    CHECK(inside[0].tokens[0].startSample == 0 && inside[0].tokens[0].endSample == 20000);
    CHECK(inside[1].tokens[0].startSample == 20000 && inside[1].tokens[0].endSample == 30000);
    CHECK_NEAR(inside[0].end, 1.25, 1e-6); CHECK_NEAR(inside[1].start, 1.25, 1e-6);
    CHECK(inside[1].texts.rawText == "llo");

    // splitSegment by time picks nearest token boundary
    std::vector<Segment> byTime{tokenSegment()};
    CHECK(TimelineEditor::split(byTime, 0, 1.3));
    CHECK(byTime.size() == 2 && byTime[0].text == "你" && byTime[1].text == "好世界");
    CHECK_NEAR(byTime[1].start, 1.0, 1e-6);
    CHECK(byTime[0].tokens.size() == 1 && byTime[1].tokens.size() == 3);

    // long auto split: original tokens preserved; pieces cut inside token become Estimated; raw/normalized/edited split too
    std::vector<Segment> longSeg(1);
    longSeg[0].start = 0; longSeg[0].end = 4; longSeg[0].text = "abcdefghij";
    longSeg[0].timestampSource = TimestampSource::Native; longSeg[0].confidence = 0.7f;
    longSeg[0].texts.rawText = longSeg[0].texts.normalizedText = longSeg[0].texts.editedText = "abcdefghij";
    longSeg[0].tokens.push_back(Token{"abcdefghij", 0, 64000, 0.9f, TimestampSource::Native});
    auto parts = TimelineEditor::splitLong(longSeg, 5);
    CHECK(parts.size() == 2 && parts[0].text == "abcde" && parts[1].text == "fghij");
    CHECK(parts.size() == 2 && parts[0].tokens.size() == 1 && parts[1].tokens.size() == 1);
    if (parts.size() == 2 && parts[0].tokens.size() == 1 && parts[1].tokens.size() == 1) {
        CHECK(parts[0].tokens[0].text == "abcde" && parts[1].tokens[0].text == "fghij");
        CHECK(parts[0].tokens[0].timestampSource == TimestampSource::Estimated);
        CHECK(parts[1].tokens[0].timestampSource == TimestampSource::Estimated);
        CHECK(parts[0].tokens[0].startSample == 0 && parts[0].tokens[0].endSample == 32000);
        CHECK(parts[1].tokens[0].startSample == 32000 && parts[1].tokens[0].endSample == 64000);
    }
    CHECK(parts.size() == 2 && parts[0].texts.rawText == "abcde" && parts[1].texts.editedText == "fghij");
    CHECK(parts.size() == 2 && parts[0].timestampSource == TimestampSource::Estimated && parts[1].timestampSource == TimestampSource::Estimated);

    // edited text (token map no longer matches) still preserves tokens via time fallback, but demoted to Estimated
    std::vector<Segment> edited{tokenSegment()};
    edited[0].text = "编辑后的文本";
    edited[0].texts.editedText = edited[0].text;
    CHECK(TimelineEditor::splitByText(edited, 0, 2));  // split edited text by char
    int tokenCount = 0; bool anyEstimated = false;
    for (const auto &sg : edited) for (const auto &tok : sg.tokens) { ++tokenCount; anyEstimated |= tok.timestampSource == TimestampSource::Estimated; }
    CHECK(tokenCount == 4 && anyEstimated);

    // normalize clamps token range to segment bounds and flags changed token as Estimated
    std::vector<Segment> norm(1);
    norm[0].start = 0; norm[0].end = 4; norm[0].text = "abc";
    norm[0].tokens.push_back(Token{"abc", 0, 64000, 0.9f, TimestampSource::Native});
    TimelineEditor::normalize(norm, 2.0);
    CHECK(norm.size() == 1 && norm[0].tokens.size() == 1);
    if (norm.size() == 1 && norm[0].tokens.size() == 1) {
        CHECK(norm[0].tokens[0].endSample == 32000);
        CHECK(norm[0].tokens[0].timestampSource == TimestampSource::Estimated);
    }
}

}  // namespace

int main() {
    testTimeFormats();
    testLrcParse();
    testEditing();
    testModels();
    testExport();
    testMp3Commit();
    testQueuePauseAndResume();
    testReexportOverwritesOwnOutputs();
    testStandardWavRanges();
    testDiagnostics();
    testUnifiedTimelineTypes();
    testAudioFilterChain();
    testChunkScheduler();
    testWhisperNativeTokens();
    testTimelineClock();
    testTokenEditConsistency();
    testTimelineBoundaryReviewFixes();
    if (g_failures == 0) {
        std::cout << "全部单元测试通过\n";
        return 0;
    }
    std::cerr << g_failures << " 个断言失败\n";
    return 1;
}

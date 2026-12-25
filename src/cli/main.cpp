// echolrc-cli：命令行版本 MVP（单文件/批量识别、LRC/SRT/VTT/TXT 导出、MP3 标签、模型管理）
#include "echolrc/echolrc.h"
#include "echolrc/log.hpp"
#include "task_queue.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

using namespace echolrc;
namespace fs = std::filesystem;

namespace {

#ifdef _WIN32
// 将 Windows 控制台切换为 UTF-8 输出，保证中文正常显示
void enableUtf8Console() { SetConsoleOutputCP(CP_UTF8); }
#else
void enableUtf8Console() {}
#endif

void printUsage() {
    std::cout <<
        "EchoLRC " << kVersion << " — 离线跨平台音频转文字 & 歌词生成（纯本地，无网络）\n\n"
        "用法:\n"
        "  echolrc transcribe <音频文件> [选项]       识别单个文件并导出歌词/字幕\n"
        "  echolrc batch <文件夹> [选项]              批量识别文件夹（MP3/WAV/FLAC/M4A，递归）\n"
        "  echolrc lrc <文件.lrc> [--out <dir>] [--overwrite]  把已有 LRC 转成 SRT/VTT/TXT\n"
        "  echolrc embed <音频.mp3> <文件.lrc>        将 LRC 同步歌词写入 MP3 ID3v2（USLT+SYLT）\n"
        "  echolrc inspect <音频.mp3>                 读取 MP3 中已内嵌的 USLT/SYLT\n"
        "  echolrc models [--dir <models>]            列出模型及分级建议\n"
        "  echolrc import <模型文件或目录> [--dir <models>]  导入本地模型（复制，不联网）\n"
        "  echolrc import-pack <模型包.zip> [--dir <models>]  解压导入 Release 模型包（ggml/sherpa/faster-whisper，一键导入）\n"
        "  echolrc engines                            列出可用 ASR 引擎\n"
        "  echolrc config show | set <key>=<value>    查看/修改本地配置\n"
        "  echolrc doctor                             显示环境信息（FFmpeg、核心库能力、线程数）\n"
        "  echolrc --version\n\n"
        "识别选项:\n"
        "  --model <path>          本地模型路径（qwen3-asr 用 Qwen3-ASR-0.6B-*.gguf，同目录需 silero-vad-v6.2-F32.gguf；whisper.cpp 用 ggml-*.bin；sherpa-onnx 用模型目录；faster-whisper 用 CTranslate2 目录）\n"
        "  --engine <id>           qwen3-asr（内置 Qwen3-ASR-0.6B GGUF + Silero VAD 句级时间）| whisper.cpp（内置）| sherpa-onnx（内置）| faster-whisper（内置嵌入式运行环境适配器）\n"
        "  --language <lang>       识别语言，如 zh / en / auto（v0.5.0 默认 zh 中文）\n"
        "  --formats <list>        输出格式：lrc,srt,vtt,txt 或 all（默认 lrc,srt,vtt,txt）\n"
        "  --out <dir>             输出目录（默认与音频同目录；批量保留输入子目录）\n"
        "  --overwrite             允许覆盖已有文本产物（默认自动编号，不覆盖）\n"
        "  --embed                 同时将 USLT + SYLT 歌词写入 MP3（自动备份并回读校验）\n"
        "  --embed-uslt            仅写入无时间轴歌词 ID3v2 USLT\n"
        "  --embed-sylt            仅写入带时间轴同步歌词 ID3v2 SYLT（v0.5.0 默认）\n"
        "  --no-backup             写入 MP3 前不备份原文件\n"
        "  --offset <seconds>      整体时间轴偏移（可正可负）\n"
        "  --translate             翻译为英文（whisper.cpp translate）\n"
        "  --denoise               启用 FFmpeg 降噪（afftdn）\n"
        "  --normalize             启用响度归一化（loudnorm）\n"
        "  --max-chars <n>         超过 n 个字符的句子自动按时间比例拆分\n"
        "  --threads <n>           推理线程数（默认 CPU 逻辑线程数）\n"
        "  --prompt <text>         initial prompt（可作为热词/上下文提示）\n"
        "  --ffmpeg <path>         指定 ffmpeg 路径（或设置 ECHOLRC_FFMPEG）\n"
        "  --gpu                   whisper.cpp 尝试使用 GPU（需以 ECHOLRC_WITH_VULKAN=ON 构建）\n"
        "  --quiet                 不打印进度\n";
}

struct Args {
    std::vector<std::string> positional;
    std::string model, engine, language, formats, out, offset, maxChars, threads, prompt, ffmpeg, dir;
    bool embed = false;          // --embed：同时写入 USLT 与 SYLT（兼容旧行为）
    bool embedUslt = false;      // --embed-uslt：仅写入无时间轴歌词 USLT
    bool embedSylt = false;      // --embed-sylt：仅写入同步歌词 SYLT
    bool backup = true;
    bool overwrite = false;
    bool translate = false;
    bool denoise = false;
    bool normalize = false;
    bool gpu = false;
    bool quiet = false;
    bool help = false;
    bool version = false;
};

bool parseArgs(int argc, char **argv, Args *a, std::string *error) {
    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        auto need = [&](const std::string &name, std::string *dst) -> bool {
            if (i + 1 >= argc) {
                *error = "选项 " + name + " 缺少参数";
                return false;
            }
            *dst = argv[++i];
            return true;
        };
        if (arg == "--model") { if (!need(arg, &a->model)) return false; }
        else if (arg == "--engine") { if (!need(arg, &a->engine)) return false; }
        else if (arg == "--language" || arg == "-l") { if (!need(arg, &a->language)) return false; }
        else if (arg == "--formats" || arg == "--format" || arg == "-f") { if (!need(arg, &a->formats)) return false; }
        else if (arg == "--out" || arg == "-o") { if (!need(arg, &a->out)) return false; }
        else if (arg == "--offset") { if (!need(arg, &a->offset)) return false; }
        else if (arg == "--max-chars") { if (!need(arg, &a->maxChars)) return false; }
        else if (arg == "--threads") { if (!need(arg, &a->threads)) return false; }
        else if (arg == "--prompt") { if (!need(arg, &a->prompt)) return false; }
        else if (arg == "--ffmpeg") { if (!need(arg, &a->ffmpeg)) return false; }
        else if (arg == "--dir") { if (!need(arg, &a->dir)) return false; }
        else if (arg == "--embed") a->embed = true;
        else if (arg == "--embed-uslt") a->embedUslt = true;
        else if (arg == "--embed-sylt") a->embedSylt = true;
        else if (arg == "--no-backup") a->backup = false;
        else if (arg == "--overwrite") a->overwrite = true;
        else if (arg == "--translate") a->translate = true;
        else if (arg == "--denoise") a->denoise = true;
        else if (arg == "--normalize") a->normalize = true;
        else if (arg == "--gpu") a->gpu = true;
        else if (arg == "--quiet" || arg == "-q") a->quiet = true;
        else if (arg == "--help" || arg == "-h") a->help = true;
        else if (arg == "--version" || arg == "-v") a->version = true;
        else if (!arg.empty() && arg[0] == '-') {
            *error = "未知选项: " + arg;
            return false;
        } else {
            a->positional.push_back(arg);
        }
    }
    return true;
}

std::string defaultModelsDir() {
    // 用户可写模型库：大模型包与手动导入都保存到这里（不需要管理员权限）；内置只读模型由 scanModelLibraries 合并。
    return defaultUserModelsDir();
}

std::string defaultModelInDir(const std::string &dir) {
    auto models = scanModels(dir);
    // 优先 tiny（随仓库/安装包内置），其次按文件名排序
    for (const auto &m : models)
        if (m.family == "whisper.cpp" && m.fileName.find("tiny") != std::string::npos) return m.path;
    for (const auto &m : models)
        if (m.family == "whisper.cpp") return m.path;
    return {};
}

bool isQwenEngineId(const std::string &e) {
    return e == "qwen3-asr" || e == "qwen3_asr" || e == "qwen3asr" || e == "qwen3" || e.rfind("qwen3-asr-", 0) == 0;
}

std::string defaultQwenModelInDir(const std::string &dir) {
    auto models = scanModels(dir);
    for (const auto &m : models)
        if (m.family == "qwen3-asr" && m.fileName.find("q8_0") != std::string::npos) return m.path;
    for (const auto &m : models)
        if (m.family == "qwen3-asr") return m.path;
    return {};
}

int cmdDoctor() {
    Diagnostics d = diagnostics();
    std::cout << "EchoLRC " << d.version << "\n"
              << "平台: " << d.platform << "\n"
              << "whisper.cpp: " << (d.whisperEnabled ? "已启用（内置源码）" : "未启用") << "\n"
              << "TagLib: " << (d.taglibEnabled ? std::string("已启用 ") + ECHOLRC_TAGLIB_VERSION : std::string("未启用")) << "\n"
              << "FFmpeg: " << (d.ffmpegPath.empty() ? "未找到（请安装并加入 PATH，或设置 --ffmpeg）" : d.ffmpegPath) << "\n"
              << "CPU 逻辑线程: " << d.cpuThreads << "\n";
    std::cout << "本地日志: " << (Logger::instance().isOpen() ? "已开启（" + Logger::instance().filePath() + "）" : "未开启（默认关闭；在 config set logging=true 或 GUI 设置中开启）") << "\n";
    std::string modelsDir = defaultModelsDir();
    std::cout << "模型目录: " << modelsDir << "\n";
    for (const auto &m : scanModels(modelsDir)) {
        std::cout << "  - " << m.fileName << " [" << tierLabel(m.tier) << "] " << (m.bytes / 1024 / 1024) << " MB\n";
    }
    return d.whisperEnabled && d.taglibEnabled ? 0 : 2;
}

int cmdModels(const Args &a) {
    std::string dir = a.dir.empty() ? defaultModelsDir() : a.dir;
    std::cout << "用户模型库: " << defaultUserModelsDir() << "\n";
    if (!a.dir.empty()) std::cout << "指定模型目录: " << dir << "\n";
    std::cout << "内置模型目录: " << defaultBundledModelsDir() << "\n";
    auto rec = recommendForDevice();
    std::cout << "设备建议: " << rec.deviceSummary << "\n  " << rec.tierHint << "\n";
    auto models = scanModelLibraries(a.dir);
    if (models.empty()) {
        std::cout << "（目录中暂无模型。可用 echolrc import <本地模型> --dir <dir> 手动导入，软件不会联网下载。）\n";
        return 1;
    }
    for (const auto &m : models) {
        std::cout << "- " << m.fileName << " | " << m.family << " | " << tierLabel(m.tier) << " | "
                  << (m.bytes / 1024.0 / 1024.0) << " MB\n    " << m.note << "\n    " << m.path << "\n";
    }
    return 0;
}

int cmdConfig(const Args &a) {
    std::string cfgPath = defaultConfigPath();
    if (a.positional.empty() || a.positional[0] == "show") {
        Config c = loadConfig(cfgPath);
        std::cout << "配置文件: " << cfgPath << "\n"
                  << "engine=" << c.engine << "\nlanguage=" << c.language << "\nmodelDir=" << c.modelDir
                  << "\noutputDir=" << c.outputDir << "\nffmpegPath=" << c.ffmpegPath
                  << "\nseparationCommand=" << c.separationCommand << "\nembedMp3=" << ((c.embedUslt || c.embedSylt) ? "true" : "false")
                  << "\nembedUslt=" << (c.embedUslt ? "true" : "false") << "\nembedSylt=" << (c.embedSylt ? "true" : "false")
                  << "\nbackup=" << (c.backup ? "true" : "false") << "\ndenoise=" << (c.denoise ? "true" : "false")
                  << "\nnormalizeLoudness=" << (c.normalizeLoudness ? "true" : "false")
                  << "\ntranslate=" << (c.translate ? "true" : "false") << "\nuseGpu=" << (c.useGpu ? "true" : "false")
                  << "\nthreads=" << c.threads << "\nmaxSegmentChars=" << c.maxSegmentChars
                  << "\nlogging=" << (c.logging ? "true" : "false") << "\nformats=";
        for (std::size_t i = 0; i < c.formats.size(); ++i) std::cout << (i ? "," : "") << c.formats[i];
        std::cout << "\n";
        return 0;
    }
    if (a.positional[0] == "set") {
        if (a.positional.size() < 2) {
            std::cerr << "用法: echolrc config set <key>=<value> ...\n";
            return 2;
        }
        Config c = loadConfig(cfgPath);
        for (std::size_t i = 1; i < a.positional.size(); ++i) {
            auto eq = a.positional[i].find('=');
            if (eq == std::string::npos) {
                std::cerr << "配置项格式应为 key=value: " << a.positional[i] << "\n";
                return 2;
            }
            std::string k = a.positional[i].substr(0, eq);
            std::string v = a.positional[i].substr(eq + 1);
            if (k == "engine") c.engine = v;
            else if (k == "language") c.language = v;
            else if (k == "modelDir") c.modelDir = v;
            else if (k == "outputDir") c.outputDir = v;
            else if (k == "ffmpegPath") c.ffmpegPath = v;
            else if (k == "separationCommand") c.separationCommand = v;
            else if (k == "formats") c.formats = splitFormats(v);
            else if (k == "embedMp3") { c.embedUslt = c.embedSylt = (v == "true" || v == "1"); }
            else if (k == "embedUslt") c.embedUslt = (v == "true" || v == "1");
            else if (k == "embedSylt") c.embedSylt = (v == "true" || v == "1");
            else if (k == "backup") c.backup = (v == "true" || v == "1");
            else if (k == "denoise") c.denoise = (v == "true" || v == "1");
            else if (k == "normalizeLoudness") c.normalizeLoudness = (v == "true" || v == "1");
            else if (k == "translate") c.translate = (v == "true" || v == "1");
            else if (k == "useGpu") c.useGpu = (v == "true" || v == "1");
            else if (k == "threads") c.threads = std::atoi(v.c_str());
            else if (k == "maxSegmentChars") c.maxSegmentChars = std::atoi(v.c_str());
            else if (k == "logging") c.logging = (v == "true" || v == "1");
            else { std::cerr << "未知配置项: " << k << "\n"; return 2; }
        }
        c.embedMp3 = c.embedUslt || c.embedSylt;
        std::string err;
        if (!saveConfig(cfgPath, c, &err)) {
            std::cerr << err << "\n";
            return 1;
        }
        std::cout << "已保存: " << cfgPath << "\n";
        return 0;
    }
    printUsage();
    return 2;
}

int cmdEmbed(const Args &a) {
    if (a.positional.size() < 2) {
        std::cerr << "用法: echolrc embed <音频.mp3> <文件.lrc>\n";
        return 2;
    }
    bool ok = false;
    std::string lrcText = readTextFile(a.positional[1], &ok);
    if (!ok) {
        std::cerr << "无法读取 LRC 文件: " << a.positional[1] << "\n";
        return 1;
    }
    auto segments = parseLrc(lrcText);
    if (segments.empty()) {
        std::cerr << "LRC 中没有可解析的时间轴歌词\n";
        return 1;
    }
    LrcMetadata meta = parseLrcMetadata(lrcText);
    if (meta.title.empty()) meta.title = fs::u8path(a.positional[0]).stem().u8string();
    std::string err;
    bool writeUslt = a.embed || a.embedUslt || (!a.embedSylt);
    bool writeSylt = a.embed || a.embedSylt || (!a.embedUslt);
    if (!writeMp3Lyrics(a.positional[0], segments, meta, a.backup, &err, writeUslt, writeSylt)) {
        std::cerr << "写入失败: " << err << "\n";
        return 1;
    }
    std::cout << "已写入并回读校验 MP3 ID3v2（" << (writeUslt ? "USLT" : "") << (writeUslt && writeSylt ? " + " : "")
              << (writeSylt ? "SYLT" : "") << "，共 " << segments.size() << " 句）: " << a.positional[0] << "\n";
    if (a.backup) std::cout << "已保留原文件备份（*.bak）\n";
    return 0;
}

int cmdInspect(const Args &a) {
    if (a.positional.empty()) return 2;
    std::string err;
    EmbeddedLyrics lyr = readMp3Lyrics(a.positional[0], &err);
    if (!err.empty() && !lyr.hasUslt && !lyr.hasSylt) {
        std::cerr << err << "\n";
        return 1;
    }
    std::cout << "USLT: " << (lyr.hasUslt ? "有" : "无") << "\n";
    if (lyr.hasUslt) std::cout << lyr.usltText << "\n";
    std::cout << "SYLT: " << (lyr.hasSylt ? "有" : "无") << "（" << lyr.syltSegments.size() << " 句）\n";
    std::vector<Segment> syltDisplay = lyr.syltSegments;
    normalizeSegments(syltDisplay);  // readMp3Lyrics 保留原始开始时间，显示时补 end
    for (const auto &s : syltDisplay) std::cout << "  [" << s.start << " - " << s.end << "] " << s.text << "\n";
    return (lyr.hasUslt && lyr.hasSylt) ? 0 : 1;
}

int cmdLrcConvert(const Args &a) {
    if (a.positional.empty()) {
        std::cerr << "用法: echolrc lrc <文件.lrc> [--out <dir>]\n";
        return 2;
    }
    bool ok = false;
    std::string text = readTextFile(a.positional[0], &ok);
    if (!ok) {
        std::cerr << "无法读取: " << a.positional[0] << "\n";
        return 1;
    }
    auto segments = parseLrc(text);
    if (segments.empty()) {
        std::cerr << "LRC 中没有可解析的时间轴歌词\n";
        return 1;
    }
    ExportOptions eo;
    eo.outputDir = a.out;
    eo.overwrite = a.overwrite;
    eo.formats = a.formats.empty() ? std::vector<std::string>{"srt", "vtt", "txt"} : splitFormats(a.formats);
    eo.metadata = parseLrcMetadata(text);
    ExportResult r = exportOutputs(a.positional[0], segments, eo);
    if (!r.ok) {
        std::cerr << r.error << "\n";
        return 1;
    }
    for (const auto &f : r.files) std::cout << "已生成: " << f << "\n";
    return 0;
}

int cmdImport(const Args &a) {
    if (a.positional.empty()) {
        std::cerr << "用法: echolrc import <模型文件或目录> [--dir <models>]\n";
        return 2;
    }
    std::string dir = a.dir.empty() ? defaultModelsDir() : a.dir;
    const std::string source = a.positional[0];
    std::string lowerSource = source;
    std::transform(lowerSource.begin(), lowerSource.end(), lowerSource.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lowerSource.size() >= 4 && lowerSource.compare(lowerSource.size() - 4, 4, ".zip") == 0) {
        std::vector<ModelInfo> imported;
        std::string packErr;
        if (!importModelPack(source, dir, &imported, &packErr)) {
            std::cerr << "导入模型包失败: " << packErr << "\n";
            return 1;
        }
        std::cout << "模型包已导入到 " << dir << "，当前模型库共 " << imported.size() << " 个模型:\n";
        for (const auto &m : imported) {
            std::cout << "- " << m.fileName << " | " << m.family << " | " << tierLabel(m.tier) << " | "
                      << (m.bytes / 1024.0 / 1024.0) << " MB\n";
        }
        return 0;
    }
    ModelInfo info;
    std::string err;
    if (!importModel(a.positional[0], dir, &info, &err)) {
        std::cerr << err << "\n";
        return 1;
    }
    std::cout << "已导入: " << info.path << "\n  类型: " << info.family << " | 分级: " << tierLabel(info.tier)
              << " | " << (info.bytes / 1024.0 / 1024.0) << " MB\n  " << info.note << "\n";
    return 0;
}

int cmdEngines() {
    for (const auto &e : listEngines()) {
        std::cout << "- " << e.id << " | " << (e.available ? "可用" : "未配置") << "\n    " << e.name << "\n    "
                  << e.description << "\n";
        if (!e.available && !e.unavailableReason.empty()) std::cout << "    ⚠ " << e.unavailableReason << "\n";
    }
    return 0;
}

int runSingle(const std::string &audio, const Args &a, const Config &config) {
    std::string err;
    TranscribeOptions opt;
    opt.engine = a.engine.empty() ? config.engine : a.engine;
    opt.language = a.language.empty() ? config.language : a.language;
    std::string modelsDir = a.dir.empty() ? (config.modelDir.empty() ? defaultModelsDir() : config.modelDir) : a.dir;
    if (!a.model.empty()) {
        opt.modelPath = resolveModelPath(a.model, opt.engine);
        if (opt.modelPath.empty() && a.model.find('/') == std::string::npos && a.model.find('\\') == std::string::npos &&
            opt.engine != "whisper.cpp") {
            opt.modelPath = a.model;
        }
    } else if (opt.engine == "sherpa-onnx" || opt.engine == "sherpa" || opt.engine == "sensevoice" || opt.engine == "paraformer") {
        opt.modelPath = "sense-voice";  // 内置默认 sherpa-onnx 中文模型（resolveSherpaModelDir 会解析到安装目录）
    } else if (opt.engine == "faster-whisper" || opt.engine == "faster_whisper" || opt.engine == "fasterwhisper") {
        opt.modelPath = "base";  // 内置默认 faster-whisper 模型目录名
    } else if (isQwenEngineId(opt.engine)) {
        opt.modelPath = defaultQwenModelInDir(defaultBundledModelsDir());
        if (opt.modelPath.empty()) opt.modelPath = defaultQwenModelInDir(defaultUserModelsDir());
    } else {
        opt.modelPath = defaultModelInDir(defaultBundledModelsDir());
        if (opt.modelPath.empty()) opt.modelPath = defaultModelInDir(defaultUserModelsDir());
    }
    if (opt.engine == "whisper.cpp" && opt.modelPath.empty()) {
        std::cerr << "未找到 whisper.cpp 模型。请用 --model 指定 ggml-*.bin，或执行: echolrc import <模型> --dir "
                  << modelsDir << "\n";
        return 2;
    }
    if (isQwenEngineId(opt.engine) && opt.modelPath.empty()) {
        std::cerr << "未找到 Qwen3-ASR 模型（Qwen3-ASR-0.6B-*.gguf，transcribe.cpp GGUF）。请用 --model 指定，并把 silero-vad-v6.2-F32.gguf 放在同目录。\n";
        return 2;
    }
    if (!a.threads.empty()) opt.threads = std::atoi(a.threads.c_str());
    else opt.threads = config.threads;
    if (!a.prompt.empty()) opt.initialPrompt = a.prompt;
    if (!a.offset.empty()) opt.offsetSeconds = std::atof(a.offset.c_str());
    else opt.offsetSeconds = config.offsetSeconds;
    if (!a.maxChars.empty()) opt.maxSegmentChars = std::atoi(a.maxChars.c_str());
    else opt.maxSegmentChars = config.maxSegmentChars;
    opt.translate = a.translate || config.translate;
    opt.denoise = a.denoise || config.denoise;
    opt.normalizeLoudness = a.normalize || config.normalizeLoudness;
    opt.useGpu = a.gpu || config.useGpu;
    opt.ffmpegPath = !a.ffmpeg.empty() ? a.ffmpeg : config.ffmpegPath;
    opt.separationCommand = config.separationCommand;

    auto t0 = std::chrono::steady_clock::now();
    int lastPercent = -1;
    TranscribeResult tr = transcribeFile(audio, opt, [&](int percent, const std::string &message) {
        if (a.quiet) return;
        if (percent == 100 || percent / 10 != lastPercent) {
            lastPercent = percent / 10;
            std::cerr << "[" << percent << "%] " << message << "\n";
        }
    });
    if (!tr.ok) {
        std::cerr << "识别失败: " << tr.error << "\n";
        return 1;
    }
    ExportOptions eo;
    eo.outputDir = a.out.empty() ? config.outputDir : a.out;
    eo.overwrite = a.overwrite;
    eo.formats = a.formats.empty() ? config.formats : splitFormats(a.formats);
    eo.embedUslt = a.embed || a.embedUslt || config.embedUslt;
    eo.embedSylt = a.embed || a.embedSylt || config.embedSylt;
    eo.embedMp3 = eo.embedUslt || eo.embedSylt;
    eo.backup = a.backup && config.backup;
    eo.metadata.title = fs::u8path(audio).stem().u8string();
    ExportResult er = exportOutputs(audio, tr.segments, eo);
    if (!er.ok) {
        std::cerr << "导出失败: " << er.error << "\n";
        for (const auto &f : er.files) std::cerr << "  已生成: " << f << "\n";
        return 1;
    }
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::cout << "识别完成: " << audio << "\n"
              << "  引擎: " << tr.engine << " | 模型: " << fs::u8path(tr.modelPath).filename().u8string() << "\n"
              << "  时长: " << tr.durationSeconds << "s | 分段: " << tr.segments.size() << " | 分块: " << tr.chunkCount
              << " | 耗时: " << elapsed << "s\n";
    for (const auto &f : er.files) std::cout << "  输出: " << f << "\n";
    if (!er.warning.empty()) std::cerr << er.warning << "\n";
    return 0;
}

int runBatch(const std::string &folder, const Args &a, const Config &config) {
    std::string dir = a.dir.empty() ? (config.modelDir.empty() ? defaultModelsDir() : config.modelDir) : a.dir;
    std::string engine = a.engine.empty() ? config.engine : a.engine;
    std::string model;
    if (!a.model.empty()) {
        model = resolveModelPath(a.model, engine);
        if (model.empty() && a.model.find('/') == std::string::npos && a.model.find('\\') == std::string::npos &&
            engine != "whisper.cpp") model = a.model;
    }
    else if (engine == "sherpa-onnx" || engine == "sherpa" || engine == "sensevoice" || engine == "paraformer") model = "sense-voice";
    else if (engine == "faster-whisper" || engine == "faster_whisper" || engine == "fasterwhisper") model = "base";
    else if (isQwenEngineId(engine)) {
        model = defaultQwenModelInDir(defaultBundledModelsDir());
        if (model.empty()) model = defaultQwenModelInDir(defaultUserModelsDir());
    } else {
        model = defaultModelInDir(defaultBundledModelsDir());
        if (model.empty()) model = defaultModelInDir(defaultUserModelsDir());
    }
    if (engine == "whisper.cpp" && model.empty()) {
        std::cerr << "未找到 whisper.cpp 模型。请用 --model 指定，或先导入模型。\n";
        return 2;
    }
    if (isQwenEngineId(engine) && model.empty()) {
        std::cerr << "未找到 Qwen3-ASR 模型（Qwen3-ASR-0.6B-*.gguf，transcribe.cpp GGUF）。请用 --model 指定，并把 silero-vad-v6.2-F32.gguf 放在同目录。\n";
        return 2;
    }
    QueueOptions qo;
    qo.engine = engine;
    qo.modelPath = model;
    qo.language = a.language.empty() ? config.language : a.language;
    qo.ffmpegPath = !a.ffmpeg.empty() ? a.ffmpeg : config.ffmpegPath;
    qo.formats = a.formats.empty() ? config.formats : splitFormats(a.formats);
    qo.embedUslt = a.embed || a.embedUslt || config.embedUslt;
    qo.embedSylt = a.embed || a.embedSylt || config.embedSylt;
    qo.embedMp3 = qo.embedUslt || qo.embedSylt;
    qo.backup = a.backup && config.backup;
    qo.denoise = a.denoise || config.denoise;
    qo.normalizeLoudness = a.normalize || config.normalizeLoudness;
    qo.translate = a.translate || config.translate;
    qo.useGpu = a.gpu || config.useGpu;
    qo.threads = !a.threads.empty() ? std::atoi(a.threads.c_str()) : config.threads;
    qo.maxSegmentChars = !a.maxChars.empty() ? std::atoi(a.maxChars.c_str()) : config.maxSegmentChars;
    qo.separationCommand = config.separationCommand;
    qo.outputDir = a.out.empty() ? config.outputDir : a.out;
    qo.inputRoot = folder;
    qo.initialPrompt = a.prompt;
    qo.offsetSeconds = a.offset.empty() ? config.offsetSeconds : std::atof(a.offset.c_str());
    qo.overwrite = a.overwrite;

    TaskQueue queue;
    queue.setOptions(qo);
    auto files = queue.addFolder(folder, true);
    if (files.empty()) {
        std::cerr << "文件夹中没有支持的音频文件（MP3/WAV/FLAC/M4A）: " << folder << "\n";
        return 1;
    }
    std::cout << "批量任务: " << files.size() << " 个音频文件\n";
    int lastDone = -1;
    queue.setListener([&](const QueueSnapshot &snap) {
        if (a.quiet) return;
        if (snap.completed != lastDone) {
            lastDone = snap.completed;
            std::cout << "已完成 " << snap.completed << "/" << snap.total << "（失败 " << snap.failed << "）\n";
        }
    });
    queue.start();
    for (;;) {
        QueueSnapshot snap = queue.snapshot();
        if (snap.active == 0 && snap.pending == 0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    auto finalSnap = queue.snapshot();
    int failed = 0;
    for (const auto &t : finalSnap.tasks) {
        if (t.state == TaskState::Done) {
            std::cout << "✔ " << fs::u8path(t.inputPath).filename().u8string() << " — " << t.segments.size() << " 句\n";
            if (!t.warning.empty()) std::cerr << "    " << t.warning << "\n";
        } else {
            ++failed;
            std::cout << "✘ " << fs::u8path(t.inputPath).filename().u8string() << " — " << t.error << "\n";
        }
        for (const auto &f : t.outputFiles) std::cout << "    " << f << "\n";
    }
    std::cout << "批量识别结束: 成功 " << finalSnap.completed << "，失败 " << failed << "\n";
    return failed == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char **argv) {
    enableUtf8Console();
#ifdef _WIN32
    // Windows 的窄字符 argv 使用系统代码页，改从命令行保留路径的 Unicode。
    auto *wideArgs = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!wideArgs) return 2;
    std::vector<std::string> utf8Args;
    for (int i = 0; i < argc; ++i) utf8Args.push_back(fs::path(wideArgs[i]).u8string());
    LocalFree(wideArgs);
    std::vector<char *> utf8Argv;
    for (auto &arg : utf8Args) utf8Argv.push_back(arg.data());
    utf8Argv.push_back(nullptr);
    argv = utf8Argv.data();
#endif
    // 本地日志默认关闭：仅当配置文件 logging=true（`echolrc config set logging=true`）或显式设置 ECHOLRC_LOG_DIR 时才写出日志文件
    {
        // 只有设置项 logging=true 才写日志；ECHOLRC_LOG_DIR 仅覆盖日志目录，不再隐式开启日志
        const Config cfg = loadConfig(defaultConfigPath());
        if (cfg.logging) {
            Logger &logger = Logger::instance();
            if (openDefaultLog("cli").empty()) std::cerr << "日志初始化失败: " << logger.lastError() << "\n";
            else if (argc > 1) logInfo("cli", std::string("命令: echolrc ") + argv[1]);
        }
    }
    if (argc < 2) {
        printUsage();
        return 2;
    }
    std::string cmd = argv[1];
    if (cmd == "--version" || cmd == "-v" || cmd == "version") {
        std::cout << "EchoLRC " << kVersion << "\n";
        return 0;
    }
    if (cmd == "--help" || cmd == "-h" || cmd == "help") {
        printUsage();
        return 0;
    }
    if (cmd == "doctor") return cmdDoctor();
    if (cmd == "engines") return cmdEngines();

    Args a;
    std::string parseError;
    if (!parseArgs(argc, argv, &a, &parseError)) {
        std::cerr << parseError << "\n";
        return 2;
    }
    if (a.help) {
        printUsage();
        return 0;
    }
    Config config = loadConfig(defaultConfigPath());

    if (cmd == "transcribe") {
        if (a.positional.empty()) {
            std::cerr << "用法: echolrc transcribe <音频文件> [选项]\n";
            return 2;
        }
        return runSingle(a.positional[0], a, config);
    }
    if (cmd == "batch") {
        if (a.positional.empty()) {
            std::cerr << "用法: echolrc batch <文件夹> [选项]\n";
            return 2;
        }
        return runBatch(a.positional[0], a, config);
    }
    if (cmd == "embed") return cmdEmbed(a);
    if (cmd == "inspect") return cmdInspect(a);
    if (cmd == "lrc") return cmdLrcConvert(a);
    if (cmd == "models") return cmdModels(a);
    if (cmd == "import" || cmd == "import-pack") return cmdImport(a);
    if (cmd == "config") return cmdConfig(a);
    std::cerr << "未知命令: " << cmd << "\n\n";
    printUsage();
    return 2;
}

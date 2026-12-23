// 输出文件导出、MP3 内嵌歌词（ID3v2 USLT + SYLT，TagLib 实现）与环境诊断
#include "echolrc/echolrc.h"
#include "file_transaction.h"
#include "echolrc/log.hpp"

#include "transcribe_internal.h"

#include <algorithm>
#include <cmath>
#include <climits>
#include <cstdio>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef ECHOLRC_HAVE_TAGLIB
#include <taglib/taglib.h>
#include <taglib/mpegfile.h>
#include <taglib/tbytevector.h>
#include <taglib/tstring.h>
#include <taglib/tiostream.h>
#include <taglib/tfile.h>
#include <taglib/id3v2tag.h>
#include <taglib/synchronizedlyricsframe.h>
#include <taglib/unsynchronizedlyricsframe.h>
#endif

namespace echolrc {

namespace fs = std::filesystem;

bool hasTagLibSupport() {
#ifdef ECHOLRC_HAVE_TAGLIB
    return true;
#else
    return false;
#endif
}

std::string getTagLibVersion() {
#ifdef ECHOLRC_HAVE_TAGLIB
    return std::to_string(TAGLIB_MAJOR_VERSION) + "." + std::to_string(TAGLIB_MINOR_VERSION) + "." +
           std::to_string(TAGLIB_PATCH_VERSION);
#else
    return "disabled";
#endif
}

namespace {

std::string backupPathFor(const std::string &path) {
    std::string candidate = path + ".bak";
    std::error_code ec;
    int n = 1;
    while (fs::exists(fs::u8path(candidate), ec)) candidate = path + ".bak" + std::to_string(++n);
    return candidate;
}

bool copyBackup(const std::string &source, std::string *backupCreated, std::string *error) {
    std::error_code ec;
    std::string backup = backupPathFor(source);
    fs::copy_file(fs::u8path(source), fs::u8path(backup), fs::copy_options::none, ec);
    if (ec) {
        if (error) *error = "备份原文件失败: " + ec.message();
        return false;
    }
    if (backupCreated) *backupCreated = backup;
    return true;
}

#ifdef ECHOLRC_HAVE_TAGLIB
// TagLib 内部字节流：以 UTF-8 原始路径在 Win32 / POSIX 下都能打开，避免中文路径问题
class Utf8FileStream : public TagLib::IOStream {
public:
    Utf8FileStream(const std::string &path, bool allowWrite) {
#ifdef _WIN32
        int flags = allowWrite ? (_O_RDWR | _O_BINARY) : (_O_RDONLY | _O_BINARY);
        const auto native = fs::u8path(path);
#ifdef __MINGW32__
        fd_ = ::_wsopen(native.c_str(), flags, _SH_DENYNO, _S_IREAD | _S_IWRITE);
#else
        _wsopen_s(&fd_, native.c_str(), flags, _SH_DENYNO, _S_IREAD | _S_IWRITE);
#endif
#else
        fd_ = ::open(path.c_str(), allowWrite ? O_RDWR : O_RDONLY, 0644);
#endif
    }
    ~Utf8FileStream() override { close(); }

    void close() {
        if (fd_ >= 0) {
#ifdef _WIN32
            ::_close(fd_);
#else
            ::close(fd_);
#endif
        }
        fd_ = -1;
    }

    TagLib::FileName name() const override { return emptyName_; }

    TagLib::ByteVector readBlock(size_t length) override {
        if (fd_ < 0 || length == 0) return {};
        std::string buf(length, '\0');
        std::size_t offset = 0;
        while (offset < length) {
            const auto block = std::min<std::size_t>(length - offset, INT_MAX);
#ifdef _WIN32
            const int n = ::_read(fd_, buf.data() + offset, static_cast<unsigned int>(block));
#else
            const ssize_t n = ::read(fd_, buf.data() + offset, block);
#endif
            if (n < 0) failed_ = true;
            if (n <= 0) break;
            offset += static_cast<std::size_t>(n);
        }
        return TagLib::ByteVector(buf.data(), offset);
    }

    void writeBlock(const TagLib::ByteVector &data) override {
        if (fd_ < 0) return;
        const char *p = data.data();
        std::size_t left = data.size();
        while (left > 0) {
#ifdef _WIN32
            int n = ::_write(fd_, p, static_cast<unsigned int>(std::min<std::size_t>(left, INT_MAX)));
#else
            ssize_t n = ::write(fd_, p, left);
#endif
            if (n <= 0) { failed_ = true; break; }
            p += n;
            left -= static_cast<std::size_t>(n);
        }
    }

    void insert(const TagLib::ByteVector &data, TagLib::offset_t start = 0, size_t replaceLength = 0) override {
        if (fd_ < 0) return;
        const TagLib::offset_t total = length();
        const TagLib::offset_t tailPos = start + static_cast<TagLib::offset_t>(replaceLength);
        TagLib::ByteVector tail;
        if (tailPos < total) {
            seek(tailPos);
            const auto tailLength = static_cast<std::size_t>(total - tailPos);
            tail = readBlock(tailLength);
            if (tail.size() != tailLength) { failed_ = true; return; }
        }
        truncate(start);
        seek(start);
        writeBlock(data);
        if (!tail.isEmpty()) writeBlock(tail);
    }

    void removeBlock(TagLib::offset_t start = 0, size_t removeLength = 0) override {
        insert(TagLib::ByteVector(), start, removeLength);
    }

    bool readOnly() const override { return fd_ < 0; }
    bool isOpen() const override { return fd_ >= 0; }

    void seek(TagLib::offset_t offset, Position p = Beginning) override {
        if (fd_ < 0) return;
        int whence = p == Beginning ? SEEK_SET : (p == Current ? SEEK_CUR : SEEK_END);
#ifdef _WIN32
        if (::_lseeki64(fd_, offset, whence) < 0) failed_ = true;
#else
        if (::lseek(fd_, offset, whence) < 0) failed_ = true;
#endif
    }

    TagLib::offset_t tell() const override {
        if (fd_ < 0) return -1;
#ifdef _WIN32
        return ::_lseeki64(fd_, 0, SEEK_CUR);
#else
        return ::lseek(fd_, 0, SEEK_CUR);
#endif
    }

    TagLib::offset_t length() override {
        if (fd_ < 0) return 0;
#ifdef _WIN32
        __int64 cur = ::_lseeki64(fd_, 0, SEEK_CUR);
        __int64 end = ::_lseeki64(fd_, 0, SEEK_END);
        ::_lseeki64(fd_, cur, SEEK_SET);
        return end;
#else
        off_t cur = ::lseek(fd_, 0, SEEK_CUR);
        off_t end = ::lseek(fd_, 0, SEEK_END);
        ::lseek(fd_, cur, SEEK_SET);
        return end;
#endif
    }

    void truncate(TagLib::offset_t len) override {
        if (fd_ < 0) return;
#ifdef _WIN32
        if (_chsize_s(fd_, len) != 0) failed_ = true;
#else
        if (ftruncate(fd_, len) != 0) failed_ = true;
#endif
    }

    bool sync() {
#ifdef _WIN32
        return !failed_ && ::_commit(fd_) == 0;
#else
        return !failed_ && ::fsync(fd_) == 0;
#endif
    }

private:
    int fd_ = -1;
    bool failed_ = false;
#ifdef _WIN32
    TagLib::FileName emptyName_{L""};
#else
    TagLib::FileName emptyName_{""};
#endif
};

TagLib::String toTagString(const std::string &utf8) { return TagLib::String(utf8, TagLib::String::UTF8); }
std::string fromTagString(const TagLib::String &s) { return s.to8Bit(true); }
std::string byteVectorToStd(const TagLib::ByteVector &bv) { return std::string(bv.data(), bv.size()); }
#endif

// v0.5.0：内嵌歌词写入后的回读校验
std::string normalizeEolTrim(std::string s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n') continue;
            out.push_back('\n');
        } else out.push_back(s[i]);
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ' || out.back() == '\t')) out.pop_back();
    return out;
}

bool verifyEmbeddedLyrics(const std::string &mp3Path, const std::vector<Segment> &segments, const LrcMetadata &meta,
                          bool checkUslt, bool checkSylt, std::string *reason) {
    std::string rerr;
    EmbeddedLyrics got = readMp3Lyrics(mp3Path, &rerr);
    if (checkSylt) {
        if (!got.hasSylt) { if (reason) *reason = "回读未找到 SYLT 同步歌词标签"; return false; }
        std::vector<std::pair<long long, std::string>> expected;
        for (const auto &seg : segments) {
            std::string text = trim(seg.text);
            for (char &c : text) if (c == '\r' || c == '\n') c = ' ';
            if (text.empty()) continue;
            expected.push_back({static_cast<long long>(std::llround(std::max(0.0, seg.start) * 1000.0)), text});
        }
        if (got.syltSegments.size() != expected.size()) {
            if (reason) *reason = "SYLT 回读句数不一致（写入 " + std::to_string(expected.size()) + " 句，回读 " + std::to_string(got.syltSegments.size()) + " 句）";
            return false;
        }
        for (std::size_t i = 0; i < expected.size(); ++i) {
            const long long ms = static_cast<long long>(std::llround(got.syltSegments[i].start * 1000.0));
            if (ms != expected[i].first || trim(got.syltSegments[i].text) != expected[i].second) {
                if (reason) *reason = "SYLT 回读第 " + std::to_string(i + 1) + " 句的时间/文本与写入内容不一致";
                return false;
            }
        }
    }
    if (checkUslt) {
        if (!got.hasUslt) { if (reason) *reason = "回读未找到 USLT 歌词标签"; return false; }
        const std::string want = normalizeEolTrim(toLrc(segments, meta, true, 0.0));
        if (normalizeEolTrim(got.usltText) != want) {
            if (reason) *reason = "USLT 回读文本与写入内容不一致";
            return false;
        }
    }
    return true;
}

}  // namespace

bool writeMp3Lyrics(const std::string &mp3Path, const std::vector<Segment> &segments, const LrcMetadata &meta,
                    bool backup, std::string *error, bool writeUslt, bool writeSylt) {
#ifdef ECHOLRC_HAVE_TAGLIB
    std::error_code ec;
    const auto original = fs::u8path(mp3Path);
    if (!fs::is_regular_file(fs::symlink_status(original, ec))) {
        if (error) *error = "仅支持普通 MP3 文件（不跟随符号链接）: " + mp3Path;
        return false;
    }
    std::string lower = original.extension().u8string();
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower != ".mp3") {
        if (error) *error = "仅 MP3 文件支持 ID3v2 USLT/SYLT 内嵌（当前文件: " + lower + "）";
        return false;
    }
    if (!writeUslt && !writeSylt) return true;
    detail::ScratchDirectory scratch;
    if (!scratch.create(original.parent_path(), ec)) {
        if (error) *error = "无法创建 MP3 写入临时目录: " + ec.message();
        return false;
    }
    const auto staged = scratch.path / "tagged.mp3";
    const std::string stagedPath = staged.u8string();

    // 每次从原件重新复制；只有回读通过才允许替换原件。
    std::string lastReason = "未知错误";
    for (int attempt = 0; attempt <= 3; ++attempt) {
        if (!fs::copy_file(original, staged, fs::copy_options::overwrite_existing, ec)) {
            if (error) *error = "无法复制 MP3 到临时目录: " + ec.message();
            return false;
        }
        std::string reason;
        bool wrote = false;
        {
            Utf8FileStream stream(stagedPath, true);
            if (!stream.isOpen()) {
                reason = "无法打开 MP3 文件进行写入: " + mp3Path;
            } else {
                TagLib::MPEG::File file(&stream, true, TagLib::AudioProperties::Fast);
                if (!file.isValid()) {
                    reason = "无法解析 MP3 文件（可能已损坏）";
                } else if (TagLib::ID3v2::Tag *tag = file.ID3v2Tag(true)) {
                    // 仅替换本次要写的 EchoLRC 标签；未勾选的标签保持原状
                    TagLib::ID3v2::FrameList toRemove;
                    const TagLib::ID3v2::FrameListMap &frames = tag->frameListMap();
                    for (auto it = frames.begin(); it != frames.end(); ++it) {
                        const std::string id = byteVectorToStd(it->first);
                        if (id == "SYLT" && writeSylt) {
                            for (const auto &f : it->second) toRemove.append(f);
                        } else if (id == "USLT" && writeUslt) {
                            for (const auto &f : it->second) {
                                auto *u = dynamic_cast<TagLib::ID3v2::UnsynchronizedLyricsFrame *>(f);
                                if (u && fromTagString(u->description()) == "EchoLRC") toRemove.append(f);
                            }
                        }
                    }
                    for (const auto &f : toRemove) tag->removeFrame(f);

                    if (writeUslt) {
                        const std::string lrcText = toLrc(segments, meta, true, 0.0);
                        auto *uslt = new TagLib::ID3v2::UnsynchronizedLyricsFrame(TagLib::String::UTF8);
                        uslt->setLanguage(TagLib::ByteVector("eng"));
                        uslt->setDescription(toTagString("EchoLRC"));
                        uslt->setText(toTagString(lrcText));
                        tag->addFrame(uslt);
                    }
                    if (writeSylt) {
                        auto *sylt = new TagLib::ID3v2::SynchronizedLyricsFrame(TagLib::String::UTF8);
                        sylt->setLanguage(TagLib::ByteVector("eng"));
                        sylt->setTimestampFormat(TagLib::ID3v2::SynchronizedLyricsFrame::AbsoluteMilliseconds);
                        sylt->setType(TagLib::ID3v2::SynchronizedLyricsFrame::Lyrics);
                        sylt->setDescription(toTagString("EchoLRC"));
                        TagLib::ID3v2::SynchronizedLyricsFrame::SynchedTextList list;
                        for (const auto &seg : segments) {
                            std::string text = trim(seg.text);
                            if (text.empty()) continue;
                            for (char &c : text)
                                if (c == '\r' || c == '\n') c = ' ';
                            unsigned int ms = static_cast<unsigned int>(std::max(0.0, seg.start) * 1000.0 + 0.5);
                            list.append(TagLib::ID3v2::SynchronizedLyricsFrame::SynchedText(ms, toTagString(text)));
                        }
                        sylt->setSynchedText(list);
                        tag->addFrame(sylt);
                    }
                    // 仅在缺失时补充基本标题/艺术家，不覆盖用户原有标签
                    if (!meta.title.empty() && tag->title().isEmpty()) tag->setTitle(toTagString(meta.title));
                    if (!meta.artist.empty() && tag->artist().isEmpty()) tag->setArtist(toTagString(meta.artist));
                    if (!file.save(TagLib::MPEG::File::ID3v2, TagLib::File::StripNone, TagLib::ID3v2::v4) || !stream.sync()) {
                        reason = "写入 ID3v2 标签失败（MP3 可能只读或被占用）";
                    } else {
                        wrote = true;
                    }
                } else {
                    reason = "无法创建 ID3v2 标签";
                }
            }
        }
        if (wrote) {
            std::string vreason;
            if (verifyEmbeddedLyrics(stagedPath, segments, meta, writeUslt, writeSylt, &vreason)) {
                if (backup && !copyBackup(mp3Path, nullptr, error)) return false;
                if (detail::publishFile(staged, original, true, ec)) return true;
                if (error) *error = "无法替换 MP3，未提交歌词: " + ec.message();
                return false;
            }
            reason = vreason;
        }
        lastReason = reason.empty() ? "未知错误" : reason;
    }
    if (error) *error = "往 " + mp3Path + " 文件中导入歌词失败，原因：“" + lastReason + "”";
    return false;
#else
    (void)mp3Path;
    (void)segments;
    (void)meta;
    (void)backup;
    (void)writeUslt;
    (void)writeSylt;
    if (error) *error = "构建时未启用 TagLib（ECHOLRC_WITH_TAGLIB=OFF），无法写入 MP3 歌词标签";
    return false;
#endif
}

EmbeddedLyrics readMp3Lyrics(const std::string &mp3Path, std::string *error) {
    EmbeddedLyrics lyrics;
#ifdef ECHOLRC_HAVE_TAGLIB
    Utf8FileStream stream(mp3Path, false);
    if (!stream.isOpen()) {
        if (error) *error = "无法打开 MP3 文件: " + mp3Path;
        return lyrics;
    }
    TagLib::MPEG::File file(&stream, true, TagLib::AudioProperties::Fast);
    if (!file.isValid()) {
        if (error) *error = "无法解析 MP3 文件";
        return lyrics;
    }
    TagLib::ID3v2::Tag *tag = file.ID3v2Tag(false);
    if (!tag) return lyrics;
    TagLib::ID3v2::FrameList usltFrames = tag->frameList("USLT");
    for (const auto &frame : usltFrames) {
        if (auto *uslt = dynamic_cast<TagLib::ID3v2::UnsynchronizedLyricsFrame *>(frame)) {
            lyrics.hasUslt = true;
            lyrics.usltText = fromTagString(uslt->text());
            break;
        }
    }
    TagLib::ID3v2::FrameList syltFrames = tag->frameList("SYLT");
    for (const auto &frame : syltFrames) {
        if (auto *sylt = dynamic_cast<TagLib::ID3v2::SynchronizedLyricsFrame *>(frame)) {
            lyrics.hasSylt = true;
            const auto &entries = sylt->synchedText();
            for (const auto &entry : entries) {
                Segment seg;
                seg.start = static_cast<double>(entry.time) / 1000.0;
                seg.end = seg.start;
                seg.text = fromTagString(entry.text);
                lyrics.syltSegments.push_back(std::move(seg));
            }
            break;
        }
    }
    return lyrics;
#else
    (void)mp3Path;
    if (error) *error = "构建时未启用 TagLib";
    return lyrics;
#endif
}

ExportResult exportOutputs(const std::string &audioPath, const std::vector<Segment> &segments,
                           const ExportOptions &options) {
    ExportResult result;
    std::error_code ec;
    fs::path audio(fs::u8path(audioPath));
    fs::path outDir = options.outputDir.empty() ? audio.parent_path() : fs::u8path(options.outputDir);
    if (outDir.empty()) outDir = fs::current_path();
    fs::create_directories(outDir, ec);
    if (ec) {
        result.error = "无法创建输出目录: " + outDir.u8string();
        logError("export", result.error);
        return result;
    }
    std::string base = options.baseName.empty() ? audio.stem().u8string() : options.baseName;
    if (base.empty()) base = "transcript";
    const auto basePath = fs::u8path(base);
    if (basePath.has_root_path() || basePath.has_parent_path() || basePath == "." || basePath == "..") {
        result.error = "导出文件名必须是单个文件名: " + base;
        return result;
    }
    std::vector<std::string> formats;
    for (const auto &fmt : options.formats) {
        if ((fmt == "lrc" || fmt == "srt" || fmt == "vtt" || fmt == "txt") &&
            std::find(formats.begin(), formats.end(), fmt) == formats.end()) formats.push_back(fmt);
    }
    if (!options.overwrite && !formats.empty()) {
        const std::string originalBase = base;
        for (unsigned suffix = 2;; ++suffix) {
            bool occupied = false;
            for (const auto &fmt : formats) {
                const auto target = outDir / fs::u8path(base + "." + fmt);
                auto status = fs::symlink_status(target, ec);
                if (ec && ec != std::errc::no_such_file_or_directory) {
                    result.error = "无法检查导出目标: " + target.u8string() + "；" + ec.message();
                    return result;
                }
                if (status.type() != fs::file_type::not_found) { occupied = true; break; }
            }
            if (!occupied) break;
            base = originalBase + " (" + std::to_string(suffix) + ")";
        }
    }

    for (const auto &fmt : formats) {
        std::string content;
        if (fmt == "lrc") content = toLrc(segments, options.metadata, true, 0.0);
        else if (fmt == "srt") content = toSrt(segments);
        else if (fmt == "vtt") content = toVtt(segments);
        else if (fmt == "txt") content = toTxt(segments);
        else continue;
        fs::path target = outDir / fs::u8path(base + "." + fmt);
        std::string err;
        if (!writeTextFile(target.u8string(), content, &err, options.overwrite)) {
            result.error = err;
            logError("export", "写出失败: " + target.u8string() + "；" + err);
            return result;
        }
        result.files.push_back(target.u8string());
    }

    bool wantUslt = options.embedUslt;
    bool wantSylt = options.embedSylt;
    if (!wantUslt && !wantSylt && options.embedMp3) { wantUslt = true; wantSylt = true; }  // v0.4.x 旧调用兼容
    if (wantUslt || wantSylt) {
        std::string ext = audio.extension().u8string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".mp3") {
            std::string err;
            if (!writeMp3Lyrics(audioPath, segments, options.metadata, options.backup, &err, wantUslt, wantSylt)) {
                result.error = err;
                logError("export", "MP3 内嵌歌词写入失败: " + audioPath + "；" + err);
                return result;
            }
            std::string what;
            if (wantUslt) what += "USLT";
            if (wantSylt) what += (what.empty() ? "" : "+") + std::string("SYLT");
            result.files.push_back(audioPath + " (ID3v2 " + what + ")");
        } else {
            result.warning = "已跳过 MP3 内嵌歌词（当前输入: " + ext + "）";
            logInfo("export", result.warning);
        }
    }
    result.ok = true;
    logInfo("export", "导出完成：" + std::to_string(result.files.size()) + " 个文件 → " + outDir.u8string());
    return result;
}

Diagnostics diagnostics() {
    Diagnostics d;
    d.version = kVersion;
    d.ffmpegPath = findFfmpeg();
    d.taglibEnabled = hasTagLibSupport();
    d.whisperEnabled = hasWhisperSupport();
    d.cpuThreads = static_cast<int>(std::thread::hardware_concurrency());
#ifdef _WIN32
    d.platform = "Windows x64";
#elif defined(__ANDROID__)
    d.platform = "Android arm64-v8a";
#elif defined(__aarch64__)
    d.platform = "Linux ARM64";
#else
    d.platform = "Linux x64";
#endif
    return d;
}

}  // namespace echolrc

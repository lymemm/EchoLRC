// 时间轴与歌词/字幕文件生成、解析与编辑
#include "echolrc/echolrc.h"
#include "file_transaction.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <regex>
#include <sstream>

namespace echolrc {

std::string trim(const std::string &text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(begin, end - begin);
}

bool writeTextFile(const std::string &path, const std::string &content, std::string *error, bool overwrite) {
    std::error_code ec;
    const auto destination = std::filesystem::u8path(path);
    const auto parent = destination.parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    detail::ScratchDirectory scratch;
    if (ec || !scratch.create(parent, ec)) {
        if (error) *error = "无法创建临时写入目录: " + path + "；" + ec.message();
        return false;
    }
    const auto staged = scratch.path / "output";
    std::ofstream out(staged, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (error) *error = "无法写入文件: " + path;
        return false;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.close();
    if (!out) {
        if (error) *error = "写入失败: " + path;
        return false;
    }
    if (detail::publishFile(staged, destination, overwrite, ec)) return true;
    if (error) *error = "无法提交文件: " + path + "；" + ec.message();
    return false;
}

std::string readTextFile(const std::string &path, bool *ok) {
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (!in) {
        if (ok) *ok = false;
        return {};
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (ok) *ok = true;
    // 去掉 UTF-8 BOM
    std::string s = ss.str();
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF && static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF)
        s.erase(0, 3);
    return s;
}

namespace {

// 生成 LRC 分钟:秒.百分秒；负时间钳制为 0
std::string lrcTime(double seconds) {
    if (seconds < 0) seconds = 0;
    const long long cs = static_cast<long long>(std::llround(seconds * 100.0));
    const long long mm = cs / 6000;
    const long long ss = (cs / 100) % 60;
    const long long frac = cs % 100;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "[%02lld:%02lld.%02lld]", mm, ss, frac);
    return buf;
}

std::string srtTime(double seconds) {
    if (seconds < 0) seconds = 0;
    const long long ms = static_cast<long long>(std::llround(seconds * 1000.0));
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%02lld:%02lld:%02lld,%03lld", ms / 3600000, (ms / 60000) % 60, (ms / 1000) % 60,
                  ms % 1000);
    return buf;
}

std::string vttTime(double seconds) {
    if (seconds < 0) seconds = 0;
    const long long ms = static_cast<long long>(std::llround(seconds * 1000.0));
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%02lld:%02lld:%02lld.%03lld", ms / 3600000, (ms / 60000) % 60, (ms / 1000) % 60,
                  ms % 1000);
    return buf;
}

std::string replaceNewlines(const std::string &text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        if (c == '\r') continue;
        if (c == '\n') {
            if (!out.empty() && out.back() == ' ') {
                out.pop_back();
                continue;
            }
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return trim(out);
}

// 按 UTF-8 码点切分（不破坏多字节字符），加权估算宽度
std::vector<std::string> utf8Codepoints(const std::string &text) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < text.size();) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        std::size_t len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > text.size()) len = text.size() - i;
        out.push_back(text.substr(i, len));
        i += len;
    }
    return out;
}

}  // namespace

std::string toLrc(const std::vector<Segment> &segments, const LrcMetadata &meta, bool includeMetadata,
                  double offsetSeconds) {
    std::string out;
    if (includeMetadata) {
        if (!meta.title.empty()) out += "[ti:" + meta.title + "]\n";
        if (!meta.artist.empty()) out += "[ar:" + meta.artist + "]\n";
        if (!meta.album.empty()) out += "[al:" + meta.album + "]\n";
        out += "[by:" + (meta.by.empty() ? std::string("EchoLRC") : meta.by) + "]\n";
        if (std::fabs(offsetSeconds) > 1e-9)
            out += "[offset:" + std::to_string(static_cast<long long>(std::llround(offsetSeconds * 1000.0))) + "]\n";
    }
    for (const auto &seg : segments) {
        std::string text = replaceNewlines(seg.text);
        if (text.empty()) continue;
        out += lrcTime(seg.start + offsetSeconds) + text + "\n";
    }
    return out;
}

std::string toSrt(const std::vector<Segment> &segments, double offsetSeconds) {
    std::string out;
    int index = 0;
    for (const auto &seg : segments) {
        std::string text = replaceNewlines(seg.text);
        if (text.empty()) continue;
        ++index;
        out += std::to_string(index) + "\n";
        out += srtTime(seg.start + offsetSeconds) + " --> " + srtTime(seg.end + offsetSeconds) + "\n";
        out += text + "\n\n";
    }
    return out;
}

std::string toVtt(const std::vector<Segment> &segments, double offsetSeconds) {
    std::string out = "WEBVTT\n\n";
    for (const auto &seg : segments) {
        std::string text = escapeVtt(replaceNewlines(seg.text));
        if (text.empty()) continue;
        out += vttTime(seg.start + offsetSeconds) + " --> " + vttTime(seg.end + offsetSeconds) + "\n";
        out += text + "\n\n";
    }
    return out;
}

std::string toTxt(const std::vector<Segment> &segments, double /*offsetSeconds*/) {
    std::string out;
    for (const auto &seg : segments) {
        std::string text = replaceNewlines(seg.text);
        if (!text.empty()) out += text + "\n";
    }
    if (out.size() < 3 || out.substr(out.size() - 3) != "\xEF\xBB\xBF") out.insert(0, "\xEF\xBB\xBF");
    return out;
}

std::string escapeVtt(const std::string &text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (char c : text) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            default: out.push_back(c);
        }
    }
    return out;
}

namespace {

bool parseLrcTimestamp(const std::string &body, double *seconds) {
    // 支持 mm:ss / mm:ss.xx / mm:ss.xxx / mm:ss:xx（LRC 旧式百分秒）/ h:mm:ss.xx
    std::size_t p1 = body.find(':');
    if (p1 == std::string::npos) return false;
    std::size_t p2 = body.find(':', p1 + 1);
    try {
        if (p2 == std::string::npos) {
            long long m = std::stoll(body.substr(0, p1));
            std::string rest = body.substr(p1 + 1);
            std::size_t dot = rest.find('.');
            if (dot == std::string::npos) {
                *seconds = static_cast<double>(m * 60) + std::stod(rest);
            } else {
                long long s = std::stoll(rest.substr(0, dot));
                std::string frac = rest.substr(dot + 1);
                double fracSec = frac.empty() ? 0.0 : std::stod("0." + frac);
                *seconds = static_cast<double>(m * 60 + s) + fracSec;
            }
            return true;
        }
        std::size_t p3 = body.find(':', p2 + 1);
        std::string seg1 = body.substr(p1 + 1, p2 - p1 - 1);
        std::string seg2 = body.substr(p2 + 1);
        // 旧式 mm:ss:xx：第二段是两位秒数，第三段是百分秒
        if (p3 == std::string::npos && seg1.size() <= 2 && seg1.find('.') == std::string::npos &&
            seg2.find('.') == std::string::npos && body.find('.') == std::string::npos) {
            long long m = std::stoll(body.substr(0, p1));
            long long s = std::stoll(seg1);
            std::string frac = seg2;
            long long f = frac.empty() ? 0 : std::stoll(frac);
            double fracSec = static_cast<double>(f) / std::pow(10.0, static_cast<double>(frac.size()));
            *seconds = static_cast<double>(m * 60 + s) + fracSec;
            return true;
        }
        // h:mm:ss(.xxx)
        long long h = std::stoll(body.substr(0, p1));
        long long m = std::stoll(seg1);
        std::size_t dot = seg2.find('.');
        long long s = dot == std::string::npos ? std::stoll(seg2) : std::stoll(seg2.substr(0, dot));
        double fracSec = 0.0;
        if (dot != std::string::npos) {
            std::string frac = seg2.substr(dot + 1);
            if (!frac.empty()) fracSec = std::stod("0." + frac);
        }
        *seconds = static_cast<double>(h * 3600 + m * 60 + s) + fracSec;
        return true;
    } catch (...) {
        return false;
    }
}

std::string unescapeXml(const std::string &text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '&') {
            auto semi = text.find(';', i);
            if (semi != std::string::npos) {
                std::string ent = text.substr(i + 1, semi - i - 1);
                if (ent == "amp") { out.push_back('&'); i = semi; continue; }
                if (ent == "lt") { out.push_back('<'); i = semi; continue; }
                if (ent == "gt") { out.push_back('>'); i = semi; continue; }
                if (ent == "quot") { out.push_back('"'); i = semi; continue; }
                if (ent == "apos") { out.push_back('\''); i = semi; continue; }
            }
        }
        out.push_back(text[i]);
    }
    return out;
}

}  // namespace

LrcMetadata parseLrcMetadata(const std::string &lrc) {
    LrcMetadata meta;
    std::istringstream in(lrc);
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.size() < 6 || line.front() != '[') continue;
        auto close = line.find(']');
        if (close == std::string::npos) continue;
        std::string key = line.substr(1, close - 1);
        auto colon = key.find(':');
        if (colon == std::string::npos) continue;
        std::string tag = key.substr(0, colon);
        std::string value = trim(key.substr(colon + 1));
        if (tag == "ti") meta.title = value;
        else if (tag == "ar") meta.artist = value;
        else if (tag == "al") meta.album = value;
        else if (tag == "by") meta.by = value;
    }
    return meta;
}

std::vector<Segment> parseLrc(const std::string &lrc) {
    std::vector<Segment> out;
    std::istringstream in(lrc);
    std::string line;
    static const std::regex tagRe(R"(^\s*\[(\d{1,3}:\d{1,2}(?:[.:]\d{1,3})?)\])");
    while (std::getline(in, line)) {
        // 去掉行尾 \r（CRLF 文本）
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string rest = trim(line);
        std::vector<double> times;
        std::smatch m;
        while (std::regex_search(rest, m, tagRe)) {
            double sec = 0;
            std::string stamp = m[1].str();
            // 兼容标准 mm:ss.xx 及 mm:ss:xx
            if (parseLrcTimestamp(stamp, &sec)) times.push_back(sec);
            rest = rest.substr(static_cast<std::size_t>(m.length()));
            rest = trim(rest);
        }
        if (times.empty()) continue;
        std::string text = trim(rest);
        if (text.empty()) continue;
        for (double t : times) {
            Segment s;
            s.start = t;
            s.end = t;
            s.text = text;
            out.push_back(s);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const Segment &a, const Segment &b) { return a.start < b.start; });
    for (std::size_t i = 0; i + 1 < out.size(); ++i) {
        if (out[i].end <= out[i].start) out[i].end = out[i + 1].start;
    }
    if (!out.empty() && out.back().end <= out.back().start) out.back().end = out.back().start + 5.0;
    (void)unescapeXml;
    return out;
}

std::vector<Segment> shiftSegments(const std::vector<Segment> &segments, double deltaSeconds) {
    auto out = segments;
    for (auto &seg : out) {
        seg.start += deltaSeconds;
        seg.end += deltaSeconds;
    }
    return out;
}

bool mergeSegments(std::vector<Segment> &segments, std::size_t index) {
    if (index + 1 >= segments.size()) return false;
    Segment &a = segments[index];
    Segment &b = segments[index + 1];
    std::string left = trim(a.text);
    std::string right = trim(b.text);
    // 英文之间补空格；CJK 直接拼接
    bool needSpace = !left.empty() && !right.empty();
    if (needSpace) {
        unsigned char last = static_cast<unsigned char>(left.back());
        unsigned char first = static_cast<unsigned char>(right.front());
        bool cjkLast = last >= 0x80;
        bool cjkFirst = first >= 0x80;
        if (cjkLast || cjkFirst) needSpace = false;
    }
    a.text = left + (needSpace ? " " : "") + right;
    a.end = std::max(a.end, b.end);
    a.timestampSource = TimestampSource::Manual;
    segments.erase(segments.begin() + static_cast<std::ptrdiff_t>(index + 1));
    return true;
}

bool splitSegment(std::vector<Segment> &segments, std::size_t index, double atSeconds) {
    if (index >= segments.size()) return false;
    Segment &seg = segments[index];
    const double duration = seg.end - seg.start;
    if (duration <= 0.0) return false;
    if (atSeconds <= seg.start + 0.05 || atSeconds >= seg.end - 0.05) {
        atSeconds = seg.start + duration / 2.0;
    }
    std::string text = trim(seg.text);
    const auto cps = utf8Codepoints(text);
    if (cps.size() < 2) return false;
    const double ratio = (atSeconds - seg.start) / duration;
    std::size_t pos = static_cast<std::size_t>(std::floor(static_cast<double>(cps.size()) * ratio));
    if (pos < 1) pos = cps.size() / 2;
    if (pos >= cps.size()) pos = cps.size() / 2;
    std::string left, right;
    for (std::size_t i = 0; i < cps.size(); ++i) (i < pos ? left : right) += cps[i];
    Segment second;
    second.start = atSeconds;
    second.end = seg.end;
    second.text = trim(right);
    second.timestampSource = TimestampSource::Manual;
    seg.end = atSeconds;
    seg.text = trim(left);
    seg.timestampSource = TimestampSource::Manual;
    segments.insert(segments.begin() + static_cast<std::ptrdiff_t>(index + 1), second);
    return true;
}

bool splitSegmentByText(std::vector<Segment> &segments, std::size_t index, std::size_t charPos) {
    if (index >= segments.size()) return false;
    Segment &seg = segments[index];
    std::string text = trim(seg.text);
    const auto cps = utf8Codepoints(text);
    if (charPos == 0 || charPos >= cps.size()) return false;
    double duration = seg.end - seg.start;
    if (duration <= 0.0) duration = 1.0;
    const double at = seg.start + duration * static_cast<double>(charPos) / static_cast<double>(cps.size());
    std::string left, right;
    for (std::size_t i = 0; i < cps.size(); ++i) (i < charPos ? left : right) += cps[i];
    Segment second;
    second.start = at;
    second.end = seg.start + duration;
    second.text = trim(right);
    second.timestampSource = TimestampSource::Manual;
    seg.end = at;
    seg.text = trim(left);
    seg.timestampSource = TimestampSource::Manual;
    segments.insert(segments.begin() + static_cast<std::ptrdiff_t>(index + 1), second);
    return true;
}

void normalizeSegments(std::vector<Segment> &segments, double audioDuration) {
    std::vector<Segment> sorted;
    sorted.reserve(segments.size());
    for (auto seg : segments) {
        seg.text = trim(seg.text);
        if (seg.text.empty()) continue;
        if (seg.start < 0) seg.start = 0;
        if (seg.end < 0) seg.end = 0;
        if (audioDuration > 0) {
            if (seg.start > audioDuration) seg.start = audioDuration;
            if (seg.end > audioDuration) seg.end = audioDuration;
        }
        if (seg.end < seg.start) seg.end = seg.start;
        sorted.push_back(seg);
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](const Segment &a, const Segment &b) { return a.start < b.start; });

    std::vector<Segment> cleaned;
    cleaned.reserve(sorted.size());
    for (auto seg : sorted) {
        if (!cleaned.empty()) {
            Segment &prev = cleaned.back();
            if (seg.start < prev.end - 1e-6) {
                if (seg.start <= prev.start + 1e-6 && seg.end <= prev.end + 1e-6) continue;  // 完全重叠
                if (seg.end <= prev.end + 1e-6) continue;                                   // 被前句包含
                if (seg.start > prev.start + 0.05) prev.end = seg.start;                    // 截断前句保持单调
                else seg.start = prev.end;                                                  // 起点过近，顺延
            }
        }
        if (seg.end - seg.start <= 1e-6) {
            double nextStart = audioDuration > seg.start ? audioDuration : seg.start + 2.0;
            for (std::size_t i = 0; i < sorted.size(); ++i)
                if (sorted[i].start > seg.start + 1e-6) { nextStart = std::min(nextStart, sorted[i].start); break; }
            double end = std::min(nextStart, seg.start + 2.0);
            if (end <= seg.start + 1e-6) end = seg.start + 0.3;
            seg.end = end;
        }
        cleaned.push_back(seg);
    }
    for (std::size_t i = 1; i < cleaned.size(); ++i)
        if (cleaned[i].start < cleaned[i - 1].end) cleaned[i - 1].end = cleaned[i].start;
    for (auto &seg : cleaned)
        if (seg.end <= seg.start + 1e-6) seg.end = seg.start + 0.3;
    segments = std::move(cleaned);
}
std::vector<Segment> splitLongSegments(const std::vector<Segment> &segments, std::size_t maxChars) {
    if (maxChars == 0) return segments;
    std::vector<Segment> out;
    for (const auto &seg : segments) {
        const auto cps = utf8Codepoints(seg.text);
        if (cps.size() <= maxChars) {
            out.push_back(seg);
            continue;
        }
        std::size_t begin = 0;
        const double duration = std::max(0.0, seg.end - seg.start);
        while (begin < cps.size()) {
            std::size_t end = std::min(cps.size(), begin + maxChars);
            if (end < cps.size()) {
                for (std::size_t k = end; k > begin + maxChars / 2; --k) {
                    const std::string &c = cps[k - 1];
                    bool isPunct = c == "，" || c == "。" || c == "！" || c == "？" || c == "；" || c == "," ||
                                   c == "." || c == "?" || c == "!" || c == ";" || c == "、" || c == " ";
                    if (isPunct) {
                        end = k;
                        break;
                    }
                }
            }
            Segment part;
            part.start = seg.start + duration * static_cast<double>(begin) / static_cast<double>(cps.size());
            part.end = seg.start + duration * static_cast<double>(end) / static_cast<double>(cps.size());
            for (std::size_t i = begin; i < end; ++i) part.text += cps[i];
            part.text = trim(part.text);
            part.timestampSource = TimestampSource::Estimated;  // 按字符宽度估算的再切分
            if (!part.text.empty()) out.push_back(part);
            begin = end;
        }
    }
    return out;
}

}  // namespace echolrc
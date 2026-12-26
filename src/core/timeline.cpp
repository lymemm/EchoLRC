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

// ---------------- v0.6.5 Token/文本三态编辑辅助（匿名命名空间） ----------------
struct TokenDisplayMap {
    bool exact = false;                       // token 文本与 Segment::text 对应（忽略首尾空白）
    std::vector<std::vector<std::string>> rawCps;
    std::vector<std::size_t> rawBegin, rawEnd;       // token raw text 中可见区间的 cp 偏移
    std::vector<std::size_t> dispBegin, dispEnd;     // trim 后 displayed text 的 cp 区间
};

std::string joinCodepoints(const std::vector<std::string> &cps, std::size_t begin, std::size_t end) {
    std::string out;
    for (std::size_t i = begin; i < end && i < cps.size(); ++i) out += cps[i];
    return out;
}

std::string sliceDisplayText(const std::string &text, std::size_t beginCp, std::size_t endCp) {
    const auto cps = utf8Codepoints(text);
    if (beginCp > cps.size()) beginCp = cps.size();
    if (endCp > cps.size()) endCp = cps.size();
    if (endCp < beginCp) endCp = beginCp;
    return joinCodepoints(cps, beginCp, endCp);
}

// 将 token 文本映射到 trim(seg.text) 的码点偏移。首尾空白 token 不可见部分不参与；映射失败(exact=false)时调用方回退时间分配。
TokenDisplayMap buildTokenDisplayMap(const std::vector<Token> &tokens, const std::string &segText) {
    TokenDisplayMap map;
    map.rawBegin.assign(tokens.size(), 0); map.rawEnd.assign(tokens.size(), 0);
    map.dispBegin.assign(tokens.size(), 0); map.dispEnd.assign(tokens.size(), 0);
    map.rawCps.reserve(tokens.size());
    std::vector<std::string> joined;
    for (const auto &t : tokens) {
        map.rawCps.push_back(utf8Codepoints(t.text));
        for (const auto &c : map.rawCps.back()) joined.push_back(c);
    }
    std::vector<std::string> disp = utf8Codepoints(segText);
    std::string joinedText, dispText;
    for (const auto &c : joined) joinedText += c;
    for (const auto &c : disp) dispText += c;
    if (trim(joinedText) != trim(dispText)) return map;
    std::size_t js = 0, je = joined.size();
    while (js < je && trim(joined[js]).empty()) ++js;
    while (je > js && trim(joined[je - 1]).empty()) --je;
    std::size_t ds = 0, de = disp.size();
    while (ds < de && trim(disp[ds]).empty()) ++ds;
    while (de > ds && trim(disp[de - 1]).empty()) --de;
    if (je - js != de - ds) return map;
    map.exact = true;
    std::size_t pos = 0;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const std::size_t len = map.rawCps[i].size();
        const std::size_t rs = pos, re = pos + len;
        pos = re;
        const std::size_t a = std::max(rs, js), b = std::min(re, je);
        if (b <= a) continue;  // 只在首尾空白里出现
        map.rawBegin[i] = a - rs; map.rawEnd[i] = b - rs;
        map.dispBegin[i] = (a - js) + ds; map.dispEnd[i] = (b - js) + ds;
    }
    return map;
}

// 按显示文本的码点区间 [beginCp,endCp) 切取 token；精确映射时按 token 边界/内部比例切，否则返回空并让调用方 fallback。
std::vector<Token> sliceTokensExact(const std::vector<Token> &tokens, const TokenDisplayMap &map,
                                    std::size_t beginCp, std::size_t endCp) {
    std::vector<Token> out;
    if (!map.exact) return out;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const Token &tok = tokens[i];
        const std::size_t a = map.dispBegin[i], b = map.dispEnd[i];
        if (b <= a || b <= beginCp || a >= endCp) continue;
        const std::size_t ovA = std::max(a, beginCp), ovB = std::min(b, endCp);
        if (ovA == a && ovB == b) { out.push_back(tok); continue; }
        const std::size_t rawA = map.rawBegin[i] + (ovA - a);
        const std::size_t rawB = map.rawBegin[i] + (ovB - a);
        if (rawB <= rawA) continue;
        Token piece = tok;
        piece.text = joinCodepoints(map.rawCps[i], rawA, rawB);
        const int64_t startS = tok.startSample, endS = tok.endSample;
        if (startS >= 0 && endS >= startS) {
            const double len = static_cast<double>(std::max<std::size_t>(1, b - a));
            piece.startSample = startS + static_cast<int64_t>(std::llround((endS - startS) * static_cast<double>(ovA - a) / len));
            piece.endSample = startS + static_cast<int64_t>(std::llround((endS - startS) * static_cast<double>(ovB - a) / len));
            if (piece.endSample < piece.startSample) piece.endSample = piece.startSample;
        } else { piece.startSample = -1; piece.endSample = -1; }
        piece.timestampSource = TimestampSource::Estimated;  // token 内部按字符比例估算
        out.push_back(std::move(piece));
    }
    return out;
}

// 无法建立文本↔token 对应时：按时间中点分配到 [rangeStartSample, rangeEndSample)（末段包含终点），不丢原始 token，但标 Estimated。
std::vector<Token> tokensByTimeRange(const std::vector<Token> &tokens, int64_t rangeStartSample, int64_t rangeEndSample, bool lastRange) {
    std::vector<Token> out;
    for (const auto &tok : tokens) {
        const int64_t mid = (tok.startSample >= 0 && tok.endSample >= 0) ? tok.startSample + (tok.endSample - tok.startSample) / 2 : tok.startSample;
        if (mid < 0) continue;  // 无时间信息的 token 不能安全分配；上层会在编码时标 total source Estimated
        const bool afterStart = mid >= rangeStartSample;
        const bool beforeEnd = lastRange ? mid <= rangeEndSample : mid < rangeEndSample;
        if (afterStart && beforeEnd) { Token t = tok; t.timestampSource = TimestampSource::Estimated; out.push_back(std::move(t)); }
    }
    return out;
}

std::string joinTextFields(const std::string &left, const std::string &right, bool needSpace) {
    return left + (needSpace ? " " : "") + right;
}

// 给兼容期三态文本做初始值填充（raw/normalized/edited 全空时）
void seedTranscriptText(Segment &seg) {
    if (seg.texts.empty()) {
        seg.texts.rawText = seg.text;
        seg.texts.normalizedText = seg.text;
        seg.texts.editedText = seg.text;
    }
}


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

// 把三态文本按 seg.text 的码点位置 [0,pos) / [pos,n) 切分；若某个文本与 seg.text 码点数不一致，保留完整原文在左段、右段留空，避免丢信息。
std::pair<std::string, std::string> splitStateField(const std::string &src, const std::vector<std::string> &displayCps, std::size_t pos) {
    const auto c = utf8Codepoints(src);
    if (c.size() == displayCps.size()) return {joinCodepoints(c, 0, pos), joinCodepoints(c, pos, c.size())};
    return {src, std::string()};
}

// 按显示文本码点位置把一个 Segment 拆成两段；同时维护 Token（精确映射）与三态文本。
// 调用前 seg.text 已 trim、pos 在 (0,cps.size())，atSeconds 在 seg 的起止内。
void splitSegmentAtDisplayChar(std::vector<Segment> &segments, std::size_t index, std::size_t pos, double atSeconds) {
    Segment &seg = segments[index];
    seedTranscriptText(seg);
    const std::string originalText = trim(seg.text);
    const auto cps = utf8Codepoints(originalText);
    if (pos == 0 || pos >= cps.size()) return;
    std::string left = joinCodepoints(cps, 0, pos), right = joinCodepoints(cps, pos, cps.size());
    const auto rawSplit = splitStateField(seg.texts.rawText, cps, pos);
    const auto normSplit = splitStateField(seg.texts.normalizedText, cps, pos);
    const auto editSplit = splitStateField(seg.texts.editedText, cps, pos);
    const auto map = buildTokenDisplayMap(seg.tokens, originalText);
    const int64_t segStartS = secondsToSamples(seg.start, kAsrTimelineSampleRate);
    const int64_t segEndS = secondsToSamples(seg.end, kAsrTimelineSampleRate);
    const int64_t splitS = secondsToSamples(atSeconds, kAsrTimelineSampleRate);
    Segment second;
    second.start = atSeconds;
    second.end = seg.end;
    second.text = trim(right);
    second.timestampSource = TimestampSource::Manual;
    second.confidence = seg.confidence;
    second.texts.rawText = rawSplit.second; second.texts.normalizedText = normSplit.second; second.texts.editedText = editSplit.second;
    if (map.exact) {
        second.tokens = sliceTokensExact(seg.tokens, map, pos, cps.size());
        seg.tokens = sliceTokensExact(seg.tokens, map, 0, pos);
    } else {
        // 文本已被编辑或 token 文本不匹配：原始 tokens 仍按时间归属保留，但不再声称与编辑文本精确 Native 对应。
        second.tokens = tokensByTimeRange(seg.tokens, splitS, segEndS, true);
        seg.tokens = tokensByTimeRange(seg.tokens, segStartS, splitS, false);
    }
    seg.end = atSeconds;
    seg.text = trim(left);
    seg.timestampSource = TimestampSource::Manual;
    seg.texts.rawText = rawSplit.first; seg.texts.normalizedText = normSplit.first; seg.texts.editedText = editSplit.first;
    segments.insert(segments.begin() + static_cast<std::ptrdiff_t>(index + 1), std::move(second));
}

// 精确映射下找与 atSeconds 最近的 token 边界（返回 display 码点位置）；失败返回 false。
bool nearestTokenBoundary(const Segment &seg, const std::string &displayText, double atSeconds, std::size_t *pos, double *boundarySeconds) {
    if (seg.tokens.empty()) return false;
    const auto map = buildTokenDisplayMap(seg.tokens, displayText);
    if (!map.exact) return false;
    const auto cps = utf8Codepoints(displayText);
    bool found = false; double bestDist = 1e100;
    for (std::size_t i = 0; i + 1 < seg.tokens.size(); ++i) {
        const std::size_t cp = map.dispEnd[i];
        if (cp == 0 || cp >= cps.size()) continue;
        const auto &ta = seg.tokens[i], &tb = seg.tokens[i + 1];
        if (ta.endSample < 0 || tb.startSample < 0) continue;
        const double t = samplesToSeconds((ta.endSample + tb.startSample) / 2, kAsrTimelineSampleRate);
        if (t <= seg.start + 0.05 || t >= seg.end - 0.05) continue;
        const double d = std::fabs(t - atSeconds);
        if (d < bestDist) { bestDist = d; *pos = cp; *boundarySeconds = t; found = true; }
    }
    return found;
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
    if (std::fabs(deltaSeconds) < 1e-12) return out;
    const int64_t deltaSamples = secondsToSamples(deltaSeconds, kAsrTimelineSampleRate);
    for (auto &seg : out) {
        seg.start += deltaSeconds;
        seg.end += deltaSeconds;
        seg.timestampSource = TimestampSource::Manual;  // 用户整体移动时间轴
        for (auto &tok : seg.tokens) {
            if (tok.startSample >= 0) tok.startSample = std::max<int64_t>(0, tok.startSample + deltaSamples);
            if (tok.endSample >= 0) tok.endSample = std::max<int64_t>(0, tok.endSample + deltaSamples);
            if (tok.endSample >= 0 && tok.endSample < tok.startSample) tok.endSample = tok.startSample;
            tok.timestampSource = TimestampSource::Manual;
        }
    }
    return out;
}

bool mergeSegments(std::vector<Segment> &segments, std::size_t index) {
    if (index + 1 >= segments.size()) return false;
    Segment &a = segments[index];
    Segment &b = segments[index + 1];
    seedTranscriptText(a); seedTranscriptText(b);
    const std::string left = trim(a.text), right = trim(b.text);
    // 英文之间补空格；CJK 直接拼接
    bool needSpace = !left.empty() && !right.empty();
    if (needSpace) {
        const unsigned char last = static_cast<unsigned char>(left.back());
        const unsigned char first = static_cast<unsigned char>(right.front());
        if (last >= 0x80 || first >= 0x80) needSpace = false;  // CJK（近似按 UTF-8 高位字节）直接拼接
    }
    auto join = [needSpace](const std::string &l, const std::string &r) { return joinTextFields(l, r, needSpace); };
    a.text = join(left, right);
    a.texts.rawText = join(a.texts.rawText, b.texts.rawText);
    a.texts.normalizedText = join(a.texts.normalizedText, b.texts.normalizedText);
    a.texts.editedText = join(a.texts.editedText, b.texts.editedText);
    // v0.6.5：合并两组 Token 并保留各自原始时间（Native/Estimated 来源不丢）；Segment 本身标 Manual。
    a.tokens.insert(a.tokens.end(), b.tokens.begin(), b.tokens.end());
    a.end = std::max(a.end, b.end);
    a.timestampSource = TimestampSource::Manual;
    if (a.confidence >= 0.0f && b.confidence >= 0.0f) a.confidence = std::max(a.confidence, b.confidence);
    segments.erase(segments.begin() + static_cast<std::ptrdiff_t>(index + 1));
    return true;
}

bool splitSegment(std::vector<Segment> &segments, std::size_t index, double atSeconds) {
    if (index >= segments.size()) return false;
    Segment &seg = segments[index];
    const double duration = seg.end - seg.start;
    if (duration <= 0.0) return false;
    seedTranscriptText(seg);
    const std::string text = trim(seg.text);
    const auto cps = utf8Codepoints(text);
    if (cps.size() < 2) return false;
    double splitAt = atSeconds;
    if (splitAt <= seg.start + 0.05 || splitAt >= seg.end - 0.05) splitAt = seg.start + duration / 2.0;
    std::size_t pos = 0;
    double tokenBoundaryT = 0.0;
    std::size_t tokenPos = 0;
    const bool usedTokenBoundary = nearestTokenBoundary(seg, text, splitAt, &tokenPos, &tokenBoundaryT);
    if (usedTokenBoundary) { pos = tokenPos; splitAt = tokenBoundaryT; }
    else {
        const double ratio = (splitAt - seg.start) / duration;
        pos = static_cast<std::size_t>(std::floor(static_cast<double>(cps.size()) * ratio));
        if (pos < 1) pos = cps.size() / 2;
        if (pos >= cps.size()) pos = cps.size() / 2;
        splitAt = seg.start + duration * static_cast<double>(pos) / static_cast<double>(cps.size());
    }
    if (pos < 1 || pos >= cps.size()) return false;
    splitSegmentAtDisplayChar(segments, index, pos, splitAt);
    return true;
}

bool splitSegmentByText(std::vector<Segment> &segments, std::size_t index, std::size_t charPos) {
    if (index >= segments.size()) return false;
    Segment &seg = segments[index];
    seedTranscriptText(seg);
    const std::string text = trim(seg.text);
    const auto cps = utf8Codepoints(text);
    if (charPos == 0 || charPos >= cps.size()) return false;
    double duration = seg.end - seg.start;
    if (duration <= 0.0) duration = 1.0;
    double at = seg.start + duration * static_cast<double>(charPos) / static_cast<double>(cps.size());
    // 若用户按字符位置正好落在 token 边界上，用原生 token 时间校准（仅精确文本映射时）。
    const auto map = buildTokenDisplayMap(seg.tokens, text);
    if (map.exact) {
        bool atTokenBoundary = false;
        for (std::size_t i = 0; i + 1 < seg.tokens.size(); ++i) {
            if (map.dispEnd[i] != charPos) continue;
            if (seg.tokens[i].endSample >= 0 && seg.tokens[i + 1].startSample >= 0) {
                const double t = samplesToSeconds((seg.tokens[i].endSample + seg.tokens[i + 1].startSample) / 2, kAsrTimelineSampleRate);
                if (t > seg.start + 0.05 && t < seg.end - 0.05) { at = t; atTokenBoundary = true; }
                break;
            }
        }
        if (!atTokenBoundary) {
            // 字符位置落在 token 内部：在 token 起止间按码点比例插值采样位置（切片处标 Estimated）。
            for (std::size_t i = 0; i < seg.tokens.size(); ++i) {
                if (charPos <= map.dispBegin[i] || charPos >= map.dispEnd[i]) continue;
                const auto &tok = seg.tokens[i];
                if (tok.startSample < 0 || tok.endSample < tok.startSample) break;
                const double ratio = static_cast<double>(charPos - map.dispBegin[i]) / static_cast<double>(std::max<std::size_t>(1, map.dispEnd[i] - map.dispBegin[i]));
                const double t = samplesToSeconds(tok.startSample + static_cast<int64_t>(std::llround((tok.endSample - tok.startSample) * ratio)), kAsrTimelineSampleRate);
                if (t > seg.start && t < seg.end) at = t;
                break;
            }
        }
    }
    splitSegmentAtDisplayChar(segments, index, charPos, at);
    return true;
}

void normalizeSegments(std::vector<Segment> &segments, double audioDuration) {
    std::vector<Segment> sorted;
    sorted.reserve(segments.size());
    for (auto seg : segments) {
        seedTranscriptText(seg);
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
    // v0.6.5：归一化修正 Segment 边界后同步裁剪 Token，避免 token 落在 Segment 显示区间之外。
    for (auto &seg : cleaned) {
        const int64_t s = secondsToSamples(seg.start, kAsrTimelineSampleRate);
        const int64_t e = secondsToSamples(seg.end, kAsrTimelineSampleRate);
        std::vector<Token> kept;
        kept.reserve(seg.tokens.size());
        for (auto tok : seg.tokens) {
            if (tok.startSample < 0 || tok.endSample < 0) { kept.push_back(std::move(tok)); continue; }
            if (tok.endSample < tok.startSample) std::swap(tok.startSample, tok.endSample);
            if (tok.endSample <= s || tok.startSample >= e) continue;
            const int64_t a = std::max(s, tok.startSample), b = std::min(e, tok.endSample);
            if (a != tok.startSample || b != tok.endSample) tok.timestampSource = TimestampSource::Estimated;
            tok.startSample = a; tok.endSample = b;
            if (tok.endSample > tok.startSample) kept.push_back(std::move(tok));
        }
        seg.tokens = std::move(kept);
    }
    segments = std::move(cleaned);
}

std::vector<Segment> splitLongSegments(const std::vector<Segment> &segments, std::size_t maxChars) {
    if (maxChars == 0) return segments;
    std::vector<Segment> out;
    for (const auto &original : segments) {
        const std::string displayText = trim(original.text);
        const auto cps = utf8Codepoints(displayText);
        if (cps.size() <= maxChars) { out.push_back(original); continue; }
        Segment src = original;
        src.text = displayText;
        seedTranscriptText(src);
        const auto map = buildTokenDisplayMap(src.tokens, displayText);
        const double duration = std::max(0.0, src.end - src.start);
        auto sliceState = [&](const std::string &field, std::size_t begin, std::size_t end) -> std::string {
            const auto fieldCps = utf8Codepoints(field);
            if (fieldCps.size() == cps.size()) return joinCodepoints(fieldCps, begin, end);
            return begin == 0 ? field : std::string();  // 与显示文本长度不同（已编辑）时原文保留在第一段，不丢原始信息
        };
        std::size_t begin = 0;
        while (begin < cps.size()) {
            std::size_t end = std::min(cps.size(), begin + maxChars);
            if (end < cps.size()) {
                for (std::size_t k = end; k > begin + maxChars / 2; --k) {
                    const std::string &c = cps[k - 1];
                    bool isPunct = c == "，" || c == "。" || c == "！" || c == "？" || c == "；" || c == "," ||
                                   c == "." || c == "?" || c == "!" || c == ";" || c == "、" || c == " ";
                    if (isPunct) { end = k; break; }
                }
            }
            Segment part;
            part.start = src.start + duration * static_cast<double>(begin) / static_cast<double>(cps.size());
            part.end = src.start + duration * static_cast<double>(end) / static_cast<double>(cps.size());
            part.text = trim(joinCodepoints(cps, begin, end));
            part.timestampSource = TimestampSource::Estimated;  // 按字符宽度估算的再切分（Segment 来源）
            part.confidence = src.confidence;
            part.texts.rawText = sliceState(src.texts.rawText, begin, end);
            part.texts.normalizedText = sliceState(src.texts.normalizedText, begin, end);
            part.texts.editedText = sliceState(src.texts.editedText, begin, end);
            if (!src.tokens.empty()) {
                if (map.exact) part.tokens = sliceTokensExact(src.tokens, map, begin, end);
                else part.tokens = tokensByTimeRange(src.tokens, secondsToSamples(part.start, kAsrTimelineSampleRate), secondsToSamples(part.end, kAsrTimelineSampleRate), end == cps.size());
            }
            if (!part.text.empty()) out.push_back(std::move(part));
            begin = end;
        }
    }
    return out;
}

}  // namespace echolrc
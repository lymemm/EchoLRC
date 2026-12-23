// 本地进程执行、FFmpeg 查找与 WAV 时长探测
#include "echolrc/echolrc.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#endif

namespace echolrc {

namespace fs = std::filesystem;

namespace {

#ifdef _WIN32
std::wstring widen(const std::string &s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

// 按 Windows 命令行规则为单个参数加引号
std::wstring quoteWinArg(const std::string &arg) {
    std::wstring w = widen(arg);
    if (w.empty()) return L"\"\"";
    bool needQuote = w.find_first_of(L" \t\n\v\"") != std::wstring::npos;
    if (!needQuote) return w;
    std::wstring out = L"\"";
    for (auto it = w.begin();; ++it) {
        std::size_t backslashes = 0;
        while (it != w.end() && *it == L'\\') {
            ++it;
            ++backslashes;
        }
        if (it == w.end()) {
            out.append(backslashes * 2, L'\\');
            break;
        } else if (*it == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(*it);
        }
    }
    out.push_back(L'"');
    return out;
}
#endif

}  // namespace

ProcessResult runProcessArgs(const std::vector<std::string> &args) {
    ProcessResult result;
    if (args.empty()) {
        result.output = "空命令";
        return result;
    }
#ifdef _WIN32
    std::wstring cmdline;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i) cmdline.push_back(L' ');
        cmdline += quoteWinArg(args[i]);
    }
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE readPipe = nullptr, writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) {
        result.output = "CreatePipe 失败";
        return result;
    }
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = writePipe;
    si.hStdError = writePipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutableCmd(cmdline.begin(), cmdline.end());
    mutableCmd.push_back(L'\0');
    BOOL ok = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(writePipe);
    if (!ok) {
        CloseHandle(readPipe);
        result.output = "无法启动进程: " + args[0];
        return result;
    }
    std::string output;
    std::array<char, 4096> buf{};
    DWORD readBytes = 0;
    while (ReadFile(readPipe, buf.data(), static_cast<DWORD>(buf.size()), &readBytes, nullptr) && readBytes > 0) {
        output.append(buf.data(), readBytes);
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(readPipe);
    result.exitCode = static_cast<int>(code);
    result.output = output;
#else
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        result.output = "pipe 失败";
        return result;
    }
    std::vector<char *> argv;
    argv.reserve(args.size() + 1);
    for (const auto &a : args) argv.push_back(const_cast<char *>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = fork();
    if (pid == 0) {
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[0]);
        close(pipefd[1]);
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            close(devnull);
        }
        execvp(argv[0], argv.data());
        _exit(127);
    }
    close(pipefd[1]);
    std::string output;
    std::array<char, 4096> buf{};
    ssize_t n;
    while ((n = read(pipefd[0], buf.data(), buf.size())) > 0) output.append(buf.data(), static_cast<std::size_t>(n));
    close(pipefd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (pid < 0) {
        result.exitCode = -1;
        result.output = "fork 失败";
    } else if (WIFEXITED(status)) {
        result.exitCode = WEXITSTATUS(status);
    } else {
        result.exitCode = -1;
    }
    result.output = output;
#endif
    return result;
}

namespace {

std::string runShell(const std::string &command) {
#ifdef _WIN32
    return runProcessArgs({"cmd.exe", "/d", "/s", "/c", command}).output;
#else
    return runProcessArgs({"/bin/sh", "-c", command}).output;
#endif
}

std::string findExecutable(const std::string &name) {
#ifdef _WIN32
    const wchar_t *pathEnv = _wgetenv(L"PATH");
    if (!pathEnv) return {};
    std::wstringstream paths(pathEnv);
    std::wstring dir;
    const wchar_t sep = L';';
#else
    const char *pathEnv = std::getenv("PATH");
    if (!pathEnv) return {};
    std::stringstream paths(pathEnv);
    std::string dir;
    const char sep = ':';
#endif
    while (std::getline(paths, dir, sep)) {
        if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') dir = dir.substr(1, dir.size() - 2);
        if (dir.empty()) continue;
        std::error_code ec;
        const auto candidate = fs::path(dir) / name;
        if (fs::is_regular_file(candidate, ec)) return candidate.u8string();
    }
    return {};
}

}  // namespace

std::string findFfmpeg(const std::string &explicitPath) {
    std::error_code ec;
    if (!explicitPath.empty()) {
        if (fs::is_regular_file(fs::u8path(explicitPath), ec)) return explicitPath;
    }
#ifdef _WIN32
    const wchar_t *env = _wgetenv(L"ECHOLRC_FFMPEG");
#else
    const char *env = std::getenv("ECHOLRC_FFMPEG");
#endif
    if (env && *env) {
        fs::path p(env);
        if (fs::is_regular_file(p, ec)) return p.u8string();
        // 允许配置为目录
        fs::path candidate = p / "ffmpeg.exe";
        if (fs::is_regular_file(candidate, ec)) return candidate.u8string();
        fs::path candidate2 = p / "ffmpeg";
        if (fs::is_regular_file(candidate2, ec)) return candidate2.u8string();
    }
#ifdef _WIN32
    // 与可执行文件同目录的 ffmpeg（便携版）
    wchar_t modulePath[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
    if (n > 0) {
        fs::path exeDir = fs::path(std::wstring(modulePath, n)).parent_path();
        for (const wchar_t *sub : {L"ffmpeg.exe", L"ffmpeg\\bin\\ffmpeg.exe", L"..\\ffmpeg\\bin\\ffmpeg.exe"}) {
            fs::path c = exeDir / sub;
            if (fs::is_regular_file(c, ec)) return c.u8string();
        }
    }
    const wchar_t *local = _wgetenv(L"LOCALAPPDATA");
    if (local && *local) {
        fs::path base = fs::path(local) / "Microsoft" / "WinGet" / "Links" / "ffmpeg.exe";
        if (fs::exists(base, ec)) return base.u8string();
    }
    std::string found = findExecutable("ffmpeg.exe");
    if (!found.empty()) return found;
#else
    std::string found = findExecutable("ffmpeg");
    if (!found.empty()) return found;
#endif
    return {};
}

double wavDurationSeconds(const std::string &wavPath) {
    std::ifstream in(fs::u8path(wavPath), std::ios::binary);
    if (!in) return 0.0;
    char riff[12];
    in.read(riff, 12);
    if (!in || std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0) return 0.0;
    unsigned int byteRate = 0;
    unsigned long long dataSize = 0;
    bool hasFmt = false;
    while (in) {
        char id[4];
        std::uint32_t size = 0;
        in.read(id, 4);
        in.read(reinterpret_cast<char *>(&size), 4);
        if (!in) break;
        if (std::memcmp(id, "fmt ", 4) == 0 && size >= 16) {
            unsigned short format = 0, channels = 0, blockAlign = 0, bits = 0;
            std::uint32_t sampleRate = 0;
            in.read(reinterpret_cast<char *>(&format), 2);
            in.read(reinterpret_cast<char *>(&channels), 2);
            in.read(reinterpret_cast<char *>(&sampleRate), 4);
            in.read(reinterpret_cast<char *>(&byteRate), 4);
            in.read(reinterpret_cast<char *>(&blockAlign), 2);
            in.read(reinterpret_cast<char *>(&bits), 2);
            hasFmt = (byteRate > 0);
            if (size > 16) in.seekg(static_cast<std::streamoff>(size - 16), std::ios::cur);
        } else if (std::memcmp(id, "data", 4) == 0) {
            // 可能是不完整写入的 data 长度（例如流式 WAV 的 0 或 0xFFFFFFFF），按文件剩余字节计算
            std::streamoff dataPos = in.tellg();
            if (dataPos < 0) break;
            in.seekg(0, std::ios::end);
            std::streamoff fileSize = in.tellg();
            unsigned long long remaining = fileSize > dataPos ? static_cast<unsigned long long>(fileSize - dataPos) : 0;
            dataSize = (size == 0 || size == 0xFFFFFFFFu || size > remaining) ? remaining : size;
            break;
        } else {
            in.seekg(static_cast<std::streamoff>(size + (size & 1)), std::ios::cur);
        }
    }
    if (!hasFmt || byteRate == 0) return 0.0;
    return static_cast<double>(dataSize) / static_cast<double>(byteRate);
}

bool probeAudioDuration(const std::string &stdWavPath, double *durationSeconds) {
    if (!durationSeconds) return false;
    double d = wavDurationSeconds(stdWavPath);
    if (d > 0.0) {
        *durationSeconds = d;
        return true;
    }
    return false;
}

std::string findFfprobe(const std::string &ffmpegPath) {
    if (!ffmpegPath.empty()) {
        fs::path p(fs::u8path(ffmpegPath));
        std::string name = p.filename().u8string();
        std::string probeName = (name == "ffmpeg.exe") ? "ffprobe.exe" : "ffprobe";
        fs::path candidate = p.parent_path() / probeName;
        std::error_code ec;
        if (fs::exists(candidate, ec)) return candidate.u8string();
    }
    return findExecutable("ffprobe.exe").empty() ? findExecutable("ffprobe") : findExecutable("ffprobe.exe");
}

}  // namespace echolrc

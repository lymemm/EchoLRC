// 应用服务层：任务队列（单文件/批量文件夹、暂停、继续、取消、清空、进度回调、异常捕获）
#pragma once

#include "echolrc/echolrc.h"

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace echolrc {

enum class TaskState { Pending, Running, Done, Failed, Cancelled, Paused };

struct TaskItem {
    uint64_t id = 0;
    bool checked = true;  // v0.6.2 任务列表勾选框：开始识别只处理 checked 的 Pending 任务
    std::string inputPath;
    std::string outputDir;
    std::vector<std::string> formats;
    bool embedMp3 = false;
    bool embedUslt = false;
    bool embedSylt = false;
    bool backup = true;
    TaskState state = TaskState::Pending;
    int progress = 0;
    std::string message;
    std::string error;
    std::string warning;
    bool exporting = false;  // 提交产物期间不能移除任务
    std::string engine;
    std::string modelPath;
    std::vector<std::string> outputFiles;
    std::vector<Segment> segments;
    double duration = 0.0;
};

struct QueueOptions {
    std::string engine = "whisper.cpp";
    std::string modelPath;
    std::string language = "auto";
    std::string ffmpegPath;
    std::string separationCommand;
    std::string initialPrompt;
    double offsetSeconds = 0.0;
    std::string outputDir;
    std::string inputRoot;
    bool overwrite = false;
    std::vector<std::string> formats = {"lrc", "srt", "vtt", "txt"};
    bool embedMp3 = false;
    bool embedUslt = false;
    bool embedSylt = false;
    bool backup = true;
    bool denoise = false;
    bool normalizeLoudness = false;
    bool translate = false;
    bool useGpu = false;
    int threads = 0;
    int maxSegmentChars = 0;
    bool force = false;  // 是否重新识别已识别的文件
};

struct QueueSnapshot {
    std::vector<TaskItem> tasks;
    // v0.6.3：running 只表示存在 TaskState::Running 的任务（真实识别忙碌）；
    // 不能用 worker 线程存活来表示——线程启动后会一直等待下一个任务，空闲时 workerRunning_ 仍为 true。
    bool running = false;
    bool paused = false;
    int completed = 0;
    int failed = 0;
    int active = 0;
    int pending = 0;
    int total = 0;
};

using QueueListener = std::function<void(const QueueSnapshot &)>;

class TaskQueue {
public:
    TaskQueue();
    ~TaskQueue();
    TaskQueue(const TaskQueue &) = delete;
    TaskQueue &operator=(const TaskQueue &) = delete;

    void setOptions(const QueueOptions &options);
    QueueOptions options() const;
    void setListener(QueueListener listener);

    // 添加单个文件；内部校验扩展名与存在性
    bool addFile(const std::string &audioPath, std::string *error = nullptr);
    // 递归扫描文件夹中的 MP3/WAV/FLAC/M4A
    std::vector<std::string> addFolder(const std::string &folder, bool recursive = true);
    // 预先加入外部识别结果（例如从已有 .lrc 加载后重新导出/校对）
    uint64_t addSegments(const std::string &sourceName, const std::vector<Segment> &segments);

    void start();
    void pause();
    void resume();
    void cancelActive();
    void cancelAll();
    void removeDone();
    void clear(bool cancelRunning = true);
    bool removeTask(uint64_t id);
    // 任务勾选（仅当没有 Running 任务时允许修改；GUI 在识别期间禁用勾选）
    bool setTaskChecked(uint64_t id, bool checked);
    void setAllChecked(bool checked);

    // 编辑任务结果（GUI 时间轴校对）
    bool shiftTask(uint64_t id, double deltaSeconds);
    bool mergeTask(uint64_t id, std::size_t index);
    bool splitTask(uint64_t id, std::size_t index, double atSeconds);
    bool setTaskSegments(uint64_t id, const std::vector<Segment> &segments);
    bool reexportTask(uint64_t id, std::string *error = nullptr);
    bool retryTask(uint64_t id);

    QueueSnapshot snapshot() const;
    static std::vector<std::string> scanAudioFiles(const std::string &folder, bool recursive = true);
    static bool isSupportedAudio(const std::string &path, bool includeSeparated = true);

private:
    void workerLoop();
    void processTaskById(uint64_t taskId);
    QueueSnapshot snapshotLocked() const;
    void notify();
    bool findNextPendingLocked(std::size_t *index);

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::thread worker_;
    bool workerRunning_ = false;
    bool stopping_ = false;
    bool paused_ = false;
    bool cancelActive_ = false;
    QueueOptions options_;
    std::vector<TaskItem> tasks_;
    uint64_t nextId_ = 1;
    QueueListener listener_;
};

}  // namespace echolrc

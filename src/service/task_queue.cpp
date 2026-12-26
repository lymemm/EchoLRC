// 应用服务层：任务队列实现（工作线程串行执行，支持暂停/继续/取消/清空、进度回调）
#include "task_queue.h"

#include "echolrc/log.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <exception>
#include <filesystem>

namespace echolrc {

namespace fs = std::filesystem;

TaskQueue::TaskQueue() = default;

TaskQueue::~TaskQueue() {
    setListener({});
    clear(true);
}

void TaskQueue::setOptions(const QueueOptions &options) {
    std::lock_guard<std::mutex> lock(mutex_);
    options_ = options;
}

QueueOptions TaskQueue::options() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return options_;
}

void TaskQueue::setListener(QueueListener listener) {
    std::lock_guard<std::mutex> lock(mutex_);
    listener_ = std::move(listener);
}

bool TaskQueue::isSupportedAudio(const std::string &path, bool includeSeparated) {
    std::string ext = fs::u8path(path).extension().u8string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == ".mp3" || ext == ".wav" || ext == ".flac" || ext == ".m4a") return true;
    if (includeSeparated && (ext == ".aac" || ext == ".ogg" || ext == ".opus" || ext == ".wma")) return true;
    return false;
}

std::vector<std::string> TaskQueue::scanAudioFiles(const std::string &folder, bool recursive) {
    std::vector<std::string> files;
    std::error_code ec;
    fs::path root(fs::u8path(folder));
    if (!fs::exists(root, ec)) return files;
    auto consider = [&](const fs::directory_entry &entry) {
        if (!entry.is_regular_file(ec)) return;
        std::string name = entry.path().filename().u8string();
        if (name.rfind("echolrc-", 0) == 0) return;  // 忽略临时预处理产物
        if (isSupportedAudio(entry.path().u8string(), false)) files.push_back(entry.path().u8string());
    };
    if (fs::is_regular_file(root, ec)) {
        if (isSupportedAudio(root.u8string(), false)) files.push_back(root.u8string());
    } else if (recursive) {
        for (const auto &entry : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec))
            consider(entry);
    } else {
        for (const auto &entry : fs::directory_iterator(root, fs::directory_options::skip_permission_denied, ec))
            consider(entry);
    }
    std::sort(files.begin(), files.end());
    return files;
}

bool TaskQueue::addFile(const std::string &audioPath, std::string *error) {
    std::error_code ec;
    if (!fs::exists(fs::u8path(audioPath), ec) || !fs::is_regular_file(fs::u8path(audioPath), ec)) {
        if (error) *error = "音频文件不存在: " + audioPath;
        return false;
    }
    if (!isSupportedAudio(audioPath, false)) {
        if (error) *error = "不支持的音频格式（支持 MP3/WAV/FLAC/M4A）: " + audioPath;
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &t : tasks_) {
        if (t.inputPath == audioPath &&
            (t.state == TaskState::Pending || t.state == TaskState::Running || t.state == TaskState::Done))
            return true;  // 已在队列中且待处理或已成功，避免重复
    }
    TaskItem item;
    item.id = nextId_++;
    item.inputPath = audioPath;
    item.formats = options_.formats;
    item.embedMp3 = options_.embedMp3;
    item.embedUslt = options_.embedUslt;
    item.embedSylt = options_.embedSylt;
    item.backup = options_.backup;
    item.engine = options_.engine;
    item.modelPath = options_.modelPath;
    item.message = "等待中";
    tasks_.push_back(item);
    cv_.notify_all();
    return true;
}

std::vector<std::string> TaskQueue::addFolder(const std::string &folder, bool recursive) {
    auto files = scanAudioFiles(folder, recursive);
    std::vector<std::string> added;
    for (const auto &f : files) {
        if (addFile(f)) added.push_back(f);
    }
    return added;
}

uint64_t TaskQueue::addSegments(const std::string &sourceName, const std::vector<Segment> &segments) {
    std::lock_guard<std::mutex> lock(mutex_);
    TaskItem item;
    item.id = nextId_++;
    item.inputPath = sourceName;
    item.state = TaskState::Done;
    item.progress = 100;
    item.message = "已载入识别结果";
    item.formats = options_.formats;
    item.embedMp3 = options_.embedMp3;
    item.embedUslt = options_.embedUslt;
    item.embedSylt = options_.embedSylt;
    item.backup = options_.backup;
    item.segments = segments;
    item.duration = segments.empty() ? 0.0 : segments.back().end;
    tasks_.push_back(item);
    return item.id;
}

void TaskQueue::start() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_ || worker_.joinable()) return;
    worker_ = std::thread(&TaskQueue::workerLoop, this);
    workerRunning_ = true;
}

void TaskQueue::pause() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        paused_ = true;
        for (auto &t : tasks_)
            if (t.state == TaskState::Pending) t.message = "已暂停";
    }
    notify();
}

void TaskQueue::resume() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        paused_ = false;
        for (auto &t : tasks_)
            if (t.state == TaskState::Pending) t.message = "等待中";
        cv_.notify_all();
    }
    notify();
}

void TaskQueue::cancelActive() {
    std::lock_guard<std::mutex> lock(mutex_);
    cancelActive_ = true;
}

void TaskQueue::cancelAll() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cancelActive_ = true;
        for (auto &t : tasks_) {
            if (t.state == TaskState::Pending) {
                t.state = TaskState::Cancelled;
                t.message = "已取消";
            } else if (t.state == TaskState::Running && !t.exporting) {
                t.message = "正在取消…";
            }
        }
        cv_.notify_all();
    }
    notify();
}

void TaskQueue::removeDone() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tasks_.erase(std::remove_if(tasks_.begin(), tasks_.end(),
                                    [](const TaskItem &t) {
                                        return t.state == TaskState::Done || t.state == TaskState::Failed ||
                                               t.state == TaskState::Cancelled;
                                    }),
                     tasks_.end());
    }
    notify();
}

void TaskQueue::clear(bool cancelRunning) {
    if (cancelRunning) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            cancelActive_ = true;
            stopping_ = true;
            for (auto &t : tasks_)
                if (t.state == TaskState::Pending) {
                    t.state = TaskState::Cancelled;
                    t.message = "已取消";
                }
            cv_.notify_all();
        }
        std::thread toJoin;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (worker_.joinable()) toJoin = std::move(worker_);
        }
        if (toJoin.joinable()) toJoin.join();
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tasks_.clear();
        cancelActive_ = false;
        stopping_ = false;
        paused_ = false;
    }
    notify();
}

bool TaskQueue::removeTask(uint64_t id) {
    bool removed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = tasks_.begin(); it != tasks_.end(); ++it) {
            if (it->id == id) {
                if (it->exporting) return false;  // 已开始提交产物，不能撤回
                // v0.5.0：运行中的任务也允许移除；先请求取消当前识别，工作线程完成当前调用后不会再回写已删除的任务
                if (it->state == TaskState::Running) cancelActive_ = true;
                tasks_.erase(it);
                removed = true;
                break;
            }
        }
    }
    if (removed) notify();
    return removed;
}

bool TaskQueue::shiftTask(uint64_t id, double deltaSeconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &t : tasks_) {
        if (t.id == id && t.state != TaskState::Running) {
            t.segments = TimelineEditor::shift(t.segments, deltaSeconds);
            TimelineEditor::normalize(t.segments, t.duration > 0 ? t.duration + std::max(0.0, deltaSeconds) : 0.0);
            return true;
        }
    }
    return false;
}

bool TaskQueue::mergeTask(uint64_t id, std::size_t index) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &t : tasks_) {
        if (t.id == id && t.state != TaskState::Running) return TimelineEditor::merge(t.segments, index);
    }
    return false;
}

bool TaskQueue::splitTask(uint64_t id, std::size_t index, double atSeconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &t : tasks_) {
        if (t.id == id && t.state != TaskState::Running) return TimelineEditor::split(t.segments, index, atSeconds);
    }
    return false;
}

bool TaskQueue::setTaskSegments(uint64_t id, const std::vector<Segment> &segments) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &t : tasks_) {
        if (t.id == id && t.state != TaskState::Running) {
            t.segments = segments;
            TimelineEditor::normalize(t.segments, t.duration);
            return true;
        }
    }
    return false;
}

bool TaskQueue::reexportTask(uint64_t id, std::string *error) {
    TaskItem copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        bool found = false;
        for (const auto &t : tasks_) {
            if (t.id == id && !t.segments.empty() && t.state != TaskState::Running) {
                copy = t;
                found = true;
                break;
            }
        }
        if (!found) {
            if (error) *error = "任务不存在";
            return false;
        }
    }
    ExportOptions eo;
    eo.outputDir = copy.outputDir;
    eo.formats = copy.formats;
    eo.embedMp3 = copy.embedUslt || copy.embedSylt;
    eo.embedUslt = copy.embedUslt;
    eo.embedSylt = copy.embedSylt;
    eo.backup = copy.backup;
    eo.metadata.title = fs::u8path(copy.inputPath).stem().u8string();
    // 重新导出（人工校对后的「重新导出」）应覆盖“本任务上一次导出的产物”，
    // 而不是因为默认的防覆盖编号策略生成另一份 song (2).lrc，更不能覆盖别人的同名手工歌词。
    // 从上次输出的文本文件反推基名（例如 "song" 或 "song (2)"），只在确实已有本任务产物时启用覆盖。
    if (!copy.outputFiles.empty()) {
        for (const auto &f : copy.outputFiles) {
            const auto p = fs::u8path(f);
            const std::string ext = p.extension().u8string();
            if (ext == ".lrc" || ext == ".srt" || ext == ".vtt" || ext == ".txt") {
                const std::string name = p.filename().u8string();
                if (name.size() > ext.size()) eo.baseName = name.substr(0, name.size() - ext.size());
                break;
            }
        }
        eo.overwrite = true;
    }
    ExportResult r = exportOutputs(copy.inputPath, copy.segments, eo);
    if (!r.ok) {
        if (error) *error = r.error;
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto &t : tasks_) {
            if (t.id == id) {
                t.outputFiles = r.files;
                t.warning = r.warning;
                t.message = r.warning.empty() ? "已重新导出" : r.warning;
                break;
            }
        }
    }
    return true;
}

bool TaskQueue::retryTask(uint64_t id) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        bool found = false;
        for (auto &t : tasks_) {
            if (t.id == id && (t.state == TaskState::Failed || t.state == TaskState::Cancelled)) {
                t.state = TaskState::Pending;
                t.error.clear();
                t.warning.clear();
                t.progress = 0;
                t.message = "等待重试";
                found = true;
                cv_.notify_all();
                break;
            }
        }
        if (!found) return false;
    }
    notify();
    return true;
}

bool TaskQueue::findNextPendingLocked(std::size_t *index) {
    for (std::size_t i = 0; i < tasks_.size(); ++i) {
        if (tasks_[i].state == TaskState::Pending && tasks_[i].checked) {
            *index = i;
            return true;
        }
    }
    return false;
}

bool TaskQueue::setTaskChecked(uint64_t id, bool checked) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // 识别进行中禁止改动勾选（GUI 也会把勾选框置空/回退，这里是服务层兜底）
        for (const auto &t : tasks_) if (t.state == TaskState::Running || t.exporting) return false;
        for (auto &t : tasks_) {
            if (t.id == id) { t.checked = checked; changed = true; break; }
        }
        if (changed && checked && !paused_) cv_.notify_all();
    }
    if (changed) notify();
    return changed;
}

void TaskQueue::setAllChecked(bool checked) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        bool hasRunning = false;
        for (const auto &t : tasks_) if (t.state == TaskState::Running || t.exporting) hasRunning = true;
        if (hasRunning) return;
        for (auto &t : tasks_) t.checked = checked;
        if (checked && !paused_) cv_.notify_all();
    }
    notify();
}

QueueSnapshot TaskQueue::snapshotLocked() const {
    QueueSnapshot snap;
    snap.tasks = tasks_;
    snap.paused = paused_;
    snap.running = false;
    for (const auto &t : snap.tasks) {
        ++snap.total;
        switch (t.state) {
            case TaskState::Done: ++snap.completed; break;
            case TaskState::Failed: ++snap.failed; break;
            case TaskState::Running: ++snap.active; snap.running = true; break;
            case TaskState::Pending: ++snap.pending; break;
            default: break;
        }
    }
    return snap;
}

QueueSnapshot TaskQueue::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshotLocked();
}

void TaskQueue::notify() {
    QueueListener listener;
    QueueSnapshot snap;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        listener = listener_;
        if (!listener) return;
        snap = snapshotLocked();
    }
    try {
        listener(snap);
    } catch (...) {
        // 监听器异常不得影响工作线程
    }
}

void TaskQueue::processTaskById(uint64_t taskId) {
    TaskItem local;
    QueueOptions opts;
    bool exists = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto &t : tasks_) {
            if (t.id == taskId) {
                local = t;
                exists = true;
                break;
            }
        }
        if (!exists) return;
        opts = options_;
        for (auto &t : tasks_) {
            if (t.id == taskId) {
                t.engine = opts.engine;
                t.modelPath = opts.modelPath;
                t.formats = opts.formats;
                t.embedMp3 = opts.embedMp3 || opts.embedUslt || opts.embedSylt;
                t.embedUslt = opts.embedUslt;
                t.embedSylt = opts.embedSylt;
                t.backup = opts.backup;
                break;
            }
        }
    }

    TranscribeOptions to;
    to.engine = opts.engine;
    to.modelPath = opts.modelPath;
    to.language = opts.language;
    to.initialPrompt = opts.initialPrompt;
    to.offsetSeconds = opts.offsetSeconds;
    to.threads = opts.threads;
    to.translate = opts.translate;
    to.useGpu = opts.useGpu;
    to.normalizeLoudness = opts.normalizeLoudness;
    to.denoise = opts.denoise;
    to.maxSegmentChars = opts.maxSegmentChars;
    to.ffmpegPath = opts.ffmpegPath;
    to.separationCommand = opts.separationCommand;

    // 调用方持有 mutex_ 时才查找并使用任务指针。
    // v0.6.1：暂停不仅要阻止领取新任务，还要中止当前正在进行的识别；
    // 把当前任务退回 Pending（继续时从头重新识别）。
    std::atomic<bool> pauseAborted{false};
    auto findTaskLocked = [this, taskId]() -> TaskItem * {
        for (auto &t : tasks_)
            if (t.id == taskId) return &t;
        return nullptr;
    };

    logInfo("queue", "开始识别: task=" + std::to_string(taskId) + " file=" + local.inputPath + " engine=" + to.engine + " model=" + to.modelPath +
                       " language=" + to.language + " threads=" + std::to_string(to.threads) + " gpu=" + (to.useGpu ? "1" : "0") +
                       " translate=" + (to.translate ? "1" : "0") + " offset=" + std::to_string(to.offsetSeconds) + " maxSegmentChars=" + std::to_string(to.maxSegmentChars));
    TranscribeResult tr = transcribeFile(
        local.inputPath, to,
        [this, taskId](int percent, const std::string &message) {
            int newPercent = 0;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (auto &t : tasks_) {
                    if (t.id == taskId) {
                        t.progress = std::max(t.progress, std::min(99, percent));
                        t.message = message;
                        newPercent = t.progress;
                        break;
                    }
                }
            }
            logDebug("queue", "进度: task=" + std::to_string(taskId) + " progress=" + std::to_string(newPercent) + "% msg=" + message);
            notify();
        },
        [this, &pauseAborted]() -> bool {
            std::lock_guard<std::mutex> lock(mutex_);
            if (cancelActive_) return true;
            if (paused_) {
                pauseAborted.store(true);
                return true;
            }
            return false;
        });
    logInfo("queue", "识别返回: task=" + std::to_string(taskId) + " ok=" + (tr.ok ? "1" : "0") + " cancelled=" + (tr.cancelled ? "1" : "0") +
                       " duration=" + std::to_string(tr.durationSeconds) + "s elapsed=" + std::to_string(tr.elapsedSeconds) + "s chunks=" + std::to_string(tr.chunkCount) +
                       " segments=" + std::to_string(tr.segments.size()) + " language=" + tr.language + " engine=" + tr.engine +
                       (tr.error.empty() ? "" : " error=" + tr.error));

    ExportOptions eo;
    eo.outputDir = opts.outputDir;
    if (!opts.outputDir.empty() && !opts.inputRoot.empty()) {
        const auto parent = fs::u8path(local.inputPath).parent_path().lexically_normal();
        const auto root = fs::u8path(opts.inputRoot).lexically_normal();
        const auto relative = parent.lexically_relative(root);
        if (!relative.empty() && *relative.begin() != ".." && relative != ".")
            eo.outputDir = (fs::u8path(opts.outputDir) / relative).u8string();
    }
    eo.overwrite = opts.overwrite;
    eo.formats = opts.formats;
    eo.embedMp3 = opts.embedMp3;
    eo.embedUslt = opts.embedUslt;
    eo.embedSylt = opts.embedSylt;
    eo.backup = opts.backup;
    eo.metadata.title = fs::u8path(local.inputPath).stem().u8string();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto *task = findTaskLocked();
        if (!task) return;
        if (cancelActive_) {
            task->state = TaskState::Cancelled;
            task->message = "已取消";
            logInfo("queue", "任务已取消: task=" + std::to_string(taskId) + "（cancelActive）");
            return;
        }
        if (pauseAborted.load() || (paused_ && tr.cancelled)) {
            // 暂停中止：退回待处理，等「继续」时重新开始；不算失败/取消。
            task->state = TaskState::Pending;
            task->progress = 0;
            task->error.clear();
            task->message = paused_ ? "已暂停" : "等待继续";
            logInfo("queue", "任务因暂停退回 Pending: task=" + std::to_string(taskId) + " paused=" + (paused_ ? "1" : "0"));
            return;
        }
        if (tr.cancelled) {
            task->state = TaskState::Cancelled;
            task->message = "已取消";
            logInfo("queue", "任务已取消: task=" + std::to_string(taskId) + "（tr.cancelled）");
            return;
        }
        if (!tr.ok) {
            task->state = TaskState::Failed;
            task->error = tr.error;
            task->message = "失败：" + tr.error;
            logError("queue", "任务识别失败: task=" + std::to_string(taskId) + " error=" + tr.error);
            return;
        }
        task->duration = tr.durationSeconds;
        task->engine = tr.engine.empty() ? opts.engine : tr.engine;
        task->modelPath = tr.modelPath.empty() ? opts.modelPath : tr.modelPath;
        task->exporting = true;
        task->message = "正在导出…";
    }
    logInfo("queue", "开始导出: task=" + std::to_string(taskId) + " formats=" + [&eo]() { std::string f; for (const auto &x : eo.formats) { if (!f.empty()) f += ","; f += x; } return f; }() +
                       " outputDir=" + eo.outputDir + " embedUslt=" + (eo.embedUslt ? "1" : "0") + " embedSylt=" + (eo.embedSylt ? "1" : "0") +
                       " backup=" + (eo.backup ? "1" : "0"));
    notify();
    ExportResult er = exportOutputs(local.inputPath, tr.segments, eo);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto *task = findTaskLocked();
        if (!task) return;
        task->exporting = false;
        task->segments = std::move(tr.segments);
        task->outputDir = eo.outputDir;
        task->outputFiles = std::move(er.files);
        task->warning = er.warning;
        if (!er.ok) {
            task->state = TaskState::Failed;
            task->error = er.error;
            task->message = "导出失败：" + er.error;
            logError("queue", "任务导出失败: task=" + std::to_string(taskId) + " error=" + er.error);
            return;
        }
        task->progress = 100;
        task->state = TaskState::Done;
        task->message = er.warning.empty() ? "完成" : er.warning;
        logInfo("queue", "任务完成: task=" + std::to_string(taskId) + " segments=" + std::to_string(task->segments.size()) + " outputs=" + std::to_string(task->outputFiles.size()) +
                           " duration=" + std::to_string(task->duration) + "s" + (er.warning.empty() ? "" : " warning=" + er.warning));
    }
}

void TaskQueue::workerLoop() {
    logInfo("queue", "workerLoop 进入（任务线程启动，空闲等待时仍存活；不代表正在识别）");
    for (;;) {
        std::size_t index = 0;
        uint64_t taskId = 0;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this, &index]() {
                return stopping_ || (!paused_ && findNextPendingLocked(&index));
            });
            if (stopping_) break;
            if (paused_) continue;
            if (!findNextPendingLocked(&index)) continue;
            tasks_[index].state = TaskState::Running;
            tasks_[index].message = "准备中…";
            tasks_[index].progress = 1;
            taskId = tasks_[index].id;
            const std::string pickedPath = tasks_[index].inputPath;
            cancelActive_ = false;
            logInfo("queue", "领取任务: task=" + std::to_string(taskId) + " file=" + pickedPath + " engine=" + options_.engine + " model=" + options_.modelPath);
        }
        notify();
        try {
            processTaskById(taskId);
        } catch (const std::exception &e) {
            std::lock_guard<std::mutex> lock(mutex_);
            for (auto &task : tasks_) {
                if (task.id != taskId) continue;
                task.exporting = false;
                task.state = TaskState::Failed;
                task.error = e.what();
                task.message = "任务异常：" + task.error;
                break;
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(mutex_);
            for (auto &task : tasks_) {
                if (task.id != taskId) continue;
                task.exporting = false;
                task.state = TaskState::Failed;
                task.error = "未知异常";
                task.message = "任务异常：未知异常";
                break;
            }
        }
        {
            // v0.6.3：processTaskById 返回后任务必须已离开 Running（Done/Failed/Cancelled/Pending）。
            // 兜底防止任何未覆盖路径把任务永远留在「识别中」，同时让首选项/勾选状态恢复到正确值。
            std::lock_guard<std::mutex> lock(mutex_);
            for (auto &task : tasks_) {
                if (task.id != taskId) continue;
                if (task.state == TaskState::Running && !task.exporting) {
                    task.exporting = false;
                    task.state = TaskState::Failed;
                    task.error = "任务处理已返回但状态仍为 Running";
                    task.message = "任务异常：" + task.error;
                }
                break;
            }
        }
        notify();
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        workerRunning_ = false;
    }
    logInfo("queue", "workerLoop 退出");
}

}  // namespace echolrc

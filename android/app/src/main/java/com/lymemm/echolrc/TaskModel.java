package com.lymemm.echolrc;

import android.util.AtomicFile;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;

/** 任务模型与本地 JSON 序列化（不联网、私有目录、线程安全）。 */
public class TaskModel {
    public static final String STATE_PENDING = "PENDING";
    public static final String STATE_RUNNING = "RUNNING";
    public static final String STATE_DONE = "DONE";
    public static final String STATE_FAILED = "FAILED";
    public static final String STATE_CANCELLED = "CANCELLED";

    public long id;
    /** 每个任务独立持有同一把锁：工作线程更新字段时同步，UI 线程读取/保存安全。 */
    public final Object lock = new Object();
    public String displayName = "";
    public String sourceUri = "";
    public String audioPath = "";
    public String outputDir = "";
    public String state = STATE_PENDING;
    public int progress = 0;
    public String message = "等待识别";
    public String error = "";
    public String lrcText = "";
    public String title = "";
    public double duration = 0;
    public String language = "";
    public String engine = "whisper.cpp";
    public String formats = "lrc,txt";
    public boolean embedMp3 = false;
    public boolean embedUslt = false;   // v0.5.0：USLT（纯文本歌词）
    public boolean embedSylt = false;   // v0.5.0：SYLT（带时间轴同步歌词）
    public boolean backup = true;
    public String mp3Path = "";
    public String mp3Uri = "";
    public String embedResult = "";
    public boolean isMp3 = false;

    /** 在工作线程持锁时把字段复制成可序列化的 JSON。 */
    public JSONObject toJsonLocked() {
        JSONObject o = new JSONObject();
        try {
            o.put("id", id).put("displayName", displayName).put("sourceUri", sourceUri).put("audioPath", audioPath)
                    .put("outputDir", outputDir).put("state", state).put("progress", progress).put("message", message)
                    .put("error", error).put("lrcText", lrcText).put("title", title).put("duration", duration)
                    .put("language", language).put("engine", engine).put("formats", formats)
                    .put("embedMp3", embedMp3).put("embedUslt", embedUslt).put("embedSylt", embedSylt)
                    .put("backup", backup).put("mp3Path", mp3Path).put("mp3Uri", mp3Uri)
                    .put("embedResult", embedResult).put("isMp3", isMp3);
        } catch (Exception ignored) {
        }
        return o;
    }

    public JSONObject toJson() {
        synchronized (lock) {
            return toJsonLocked();
        }
    }

    public static TaskModel fromJson(JSONObject o) {
        TaskModel t = new TaskModel();
        t.id = o.optLong("id");
        t.displayName = o.optString("displayName");
        t.sourceUri = o.optString("sourceUri");
        t.audioPath = o.optString("audioPath");
        t.outputDir = o.optString("outputDir");
        t.state = o.optString("state", STATE_PENDING);
        t.progress = o.optInt("progress");
        t.message = o.optString("message");
        t.error = o.optString("error");
        t.lrcText = o.optString("lrcText");
        t.title = o.optString("title");
        t.duration = o.optDouble("duration");
        t.language = o.optString("language");
        t.engine = o.optString("engine", "whisper.cpp");
        t.formats = o.optString("formats", "lrc,txt");
        t.embedMp3 = o.optBoolean("embedMp3");
        t.embedUslt = o.optBoolean("embedUslt", false);
        t.embedSylt = o.optBoolean("embedSylt", t.embedMp3);  // 旧任务只有 embedMp3 时迁移为仅 SYLT
        t.backup = o.optBoolean("backup", true);
        t.mp3Path = o.optString("mp3Path");
        t.mp3Uri = o.optString("mp3Uri");
        t.embedResult = o.optString("embedResult");
        t.isMp3 = o.optBoolean("isMp3");
        return t;
    }

    public String stateLabel() {
        switch (state) {
            case STATE_PENDING: return "等待识别";
            case STATE_RUNNING: return "识别中";
            case STATE_DONE: return "已完成";
            case STATE_FAILED: return "失败";
            case STATE_CANCELLED: return "已取消";
            default: return state;
        }
    }

    /** 调用方须对任务持锁。 */
    public static void saveAll(File file, java.util.List<TaskModel> tasks) {
        java.util.List<TaskModel> copy = new ArrayList<>();
        synchronized (tasks) {
            copy.addAll(tasks);
        }
        JSONArray arr = new JSONArray();
        for (TaskModel t : copy) arr.put(t.toJson());
        AtomicFile atomic = new AtomicFile(file);
        FileOutputStream out = null;
        try {
            out = atomic.startWrite();
            out.write(arr.toString().getBytes(StandardCharsets.UTF_8));
            atomic.finishWrite(out);
        } catch (Exception e) {
            if (out != null) atomic.failWrite(out);
            Log.w("EchoLRC", "Cannot persist task state", e);
        }
    }

    public static java.util.List<TaskModel> loadAll(File file) {
        java.util.List<TaskModel> out = new ArrayList<>();
        try {
            JSONArray arr = new JSONArray(new String(new AtomicFile(file).readFully(), StandardCharsets.UTF_8));
            for (int i = 0; i < arr.length(); i++) {
                TaskModel t = TaskModel.fromJson(arr.optJSONObject(i));
                if (STATE_RUNNING.equals(t.state)) {
                    t.state = STATE_FAILED;
                    t.message = "上次任务进程已中断";
                    t.error = "应用在识别过程中被关闭或系统回收进程，可重新开始识别。";
                    t.progress = 0;
                }
                out.add(t);
            }
        } catch (Exception ignored) {
        }
        return out;
    }}

package com.lymemm.echolrc;

import android.app.AlertDialog;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.text.InputType;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.ListView;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.annotation.Nullable;
import androidx.appcompat.app.AppCompatActivity;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** EchoLRC Android 主界面：SAF 选音频/导入模型、参数选择、任务队列、前台服务识别与导出。 */
public class MainActivity extends AppCompatActivity {
    private static final String[] LANGUAGES = {"zh", "auto", "en", "yue", "ja", "ko"};
    private static final String[] FORMAT_LABELS = {"format_lrc_txt", "format_all", "format_lrc_srt", "format_lrc", "format_lrc_srt_vtt", "format_txt"};
    private static final String[] FORMAT_VALUES = {"lrc,txt", "lrc,srt,vtt,txt", "lrc,srt", "lrc", "lrc,srt,vtt", "txt"};

    @Override
    protected void attachBaseContext(Context newBase) {
        super.attachBaseContext(Prefs.ui(newBase));
    }


    private Spinner spinnerModel, spinnerLanguage, spinnerFormats;
    private CheckBox checkEmbed, checkUslt;
    private TextView textModelHint, textTaskHeader, textEmpty;
    private ListView listTasks;
    private Button btnStart, btnPause;
    private TaskAdapter adapter;
    private List<TaskModel> shown = new ArrayList<>();
    private List<ModelStore.ModelEntry> models = new ArrayList<>();
    private String preferredModelName = null;

    private final BroadcastReceiver stateReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            refreshUi();
        }
    };

    private final ActivityResultLauncher<String[]> audioPicker =
            registerForActivityResult(new ActivityResultContracts.OpenMultipleDocuments(), uris -> {
                if (uris == null || uris.isEmpty()) {
                    Toast.makeText(this, R.string.toast_no_files, Toast.LENGTH_SHORT).show();
                    return;
                }
                int added = 0;
                for (Uri uri : uris) {
                    String name = displayName(uri);
                    if (!isSupportedName(name)) {
                        Toast.makeText(MainActivity.this, Prefs.msg(this,"已跳过不支持的格式：") + name, Toast.LENGTH_SHORT).show();
                        continue;
                    }
                    try {
                        getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                    } catch (Exception ignored) {
                    }
                    RecognizeService.addTask(this, name, uri.toString());
                    ++added;
                }
                adapter.notifyDataSetChanged();
                refreshUi();
                if (added > 0) {
                    Toast.makeText(this, Prefs.msg(this,"已添加 ") + added + Prefs.msg(this," 个音频，自动开始识别"), Toast.LENGTH_SHORT).show();
                    startRecognition();  // v0.5.0：加入音频后自动开始识别（与桌面端一致）
                }
            });

    private final ActivityResultLauncher<String[]> modelPicker =
            registerForActivityResult(new ActivityResultContracts.OpenMultipleDocuments(), uris -> {
                if (uris == null || uris.isEmpty()) return;
                final List<Uri> picked = new ArrayList<>(uris);
                // 情况 1：模型包 ZIP（一个或多个）→ 后台解压
                final List<Uri> zips = new ArrayList<>();
                for (Uri u : picked) if (displayName(u).toLowerCase().endsWith(".zip")) zips.add(u);
                if (!zips.isEmpty()) {
                    Toast.makeText(this, Prefs.msg(this,"正在导入模型包，请稍候…"), Toast.LENGTH_LONG).show();
                    new Thread(() -> {
                        String firstError = null;
                        for (Uri z : zips) {
                            String err = importModelPack(z);
                            if (err != null && firstError == null) firstError = displayName(z) + "：" + err;
                        }
                        final String error = firstError;
                        runOnUiThread(() -> {
                            if (error == null) {
                                Toast.makeText(this, Prefs.msg(this,"模型包已导入，可直接选择使用"), Toast.LENGTH_LONG).show();
                                preferredModelName = null;
                                loadModels();
                            } else {
                                new AlertDialog.Builder(this).setTitle(Prefs.msg(this,"模型包导入失败")).setMessage(error)
                                        .setPositiveButton(Prefs.msg(this,"确定"), null).show();
                                loadModels();
                            }
                        });
                    }, "echolrc-import-pack").start();
                    return;
                }
                // 情况 2：选中的是 ggml-*.bin / *.gguf（whisper.cpp 模型）→ 直接放到模型库根
                boolean anyGgml = false;
                for (Uri u : picked) {
                    String l = displayName(u).toLowerCase();
                    if (l.startsWith("ggml-") && (l.endsWith(".bin") || l.endsWith(".gguf"))) anyGgml = true;
                }
                if (anyGgml) {
                    Toast.makeText(this, Prefs.msg(this,"正在导入 whisper.cpp 模型…"), Toast.LENGTH_SHORT).show();
                    new Thread(() -> {
                        String err = importSafFiles(picked, ModelStore.modelsDir(this), "whisper");
                        runOnUiThread(() -> {
                            if (err == null) {
                                Toast.makeText(this, Prefs.msg(this,"模型已导入，可直接选择使用"), Toast.LENGTH_LONG).show();
                                loadModels();
                            } else {
                                new AlertDialog.Builder(this).setTitle(Prefs.msg(this,"导入模型失败")).setMessage(err)
                                        .setPositiveButton(Prefs.msg(this,"确定"), null).show();
                            }
                        });
                    }, "echolrc-import-files").start();
                    return;
                }
                // 情况 3：sherpa-onnx 原始模型文件（model.onnx / model.int8.onnx / tokens.txt / *-encoder.onnx 等）→ 放入对应名称的模型目录
                boolean anyOnnx = false;
                for (Uri u : picked) {
                    String l = displayName(u).toLowerCase();
                    if (l.endsWith(".onnx") || l.equals("tokens.txt") || l.endsWith("-tokens.txt")) anyOnnx = true;
                }
                if (!anyOnnx) {
                    Toast.makeText(this, Prefs.msg(this,"请选择 ggml-*.bin、.onnx 模型文件、tokens.txt 或模型包 ZIP（faster-whisper 仅桌面端支持）"), Toast.LENGTH_LONG).show();
                    return;
                }
                final String[] kinds = {Prefs.msg(this,"SenseVoice（SenseVoiceSmall，中文/多语种）"), Prefs.msg(this,"Paraformer（中文，需目录名 paraformer-zh）"), Prefs.msg(this,"Whisper ONNX（base-encoder/decoder）")};
                final String[] dirs = {"sense-voice", "paraformer-zh", "whisper-base"};
                new AlertDialog.Builder(this).setTitle(Prefs.msg(this,"选择 sherpa-onnx 模型类型"))
                        .setItems(kinds, (d, which) -> {
                            Toast.makeText(this, Prefs.msg(this,"正在导入 ") + dirs[which] + Prefs.msg(this," 模型…"), Toast.LENGTH_SHORT).show();
                            new Thread(() -> {
                                File target = new File(new File(ModelStore.modelsDir(this), "sherpa"), dirs[which]);
                                String err = importSafFiles(picked, target, "sherpa");
                                runOnUiThread(() -> {
                                    if (err == null) {
                                        Toast.makeText(this, Prefs.msg(this,"已导入 sherpa-onnx 模型：") + dirs[which] + Prefs.msg(this,"，可直接选择使用"), Toast.LENGTH_LONG).show();
                                        preferredModelName = dirs[which];
                                        loadModels();
                                    } else {
                                        new AlertDialog.Builder(this).setTitle(Prefs.msg(this,"导入模型失败")).setMessage(err)
                                                .setPositiveButton(Prefs.msg(this,"确定"), null).show();
                                    }
                                });
                            }, "echolrc-import-files").start();
                        }).show();
            });

    /** 把通过 SAF 选中的散文件复制到指定目录；mode=whisper 仅复制 ggml-*.bin/*.gguf，mode=sherpa 复制所有模型相关文件。 */
    private String importSafFiles(List<Uri> uris, File targetDir, String mode) {
        if (!targetDir.exists() && !targetDir.mkdirs()) return Prefs.msg(this,"无法创建模型目录：") + targetDir.getAbsolutePath();
        int copied = 0;
        byte[] buf = new byte[1024 * 1024];
        for (Uri uri : uris) {
            String name = displayName(uri);
            String lower = name.toLowerCase();
            if (mode.equals("whisper")) {
                if (!(lower.startsWith("ggml-") && (lower.endsWith(".bin") || lower.endsWith(".gguf")))) continue;
            } else if (!(lower.endsWith(".onnx") || lower.equals("tokens.txt") || lower.endsWith("-tokens.txt")
                    || lower.equals("tokens.json") || lower.equals("config.yaml") || lower.equals("am.mvn")
                    || lower.equals("config.json") || lower.equals("model.bin"))) {
                continue;
            }
            if (name.contains("/") || name.contains("\\") || name.contains("..")) return Prefs.msg(this,"文件名不安全：") + name;
            File dest = new File(targetDir, name);
            File part = new File(targetDir, name + ".part");
            try (InputStream in = getContentResolver().openInputStream(uri);
                 OutputStream out = new FileOutputStream(part)) {
                if (in == null) return Prefs.msg(this,"无法打开文件：") + name;
                int n;
                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            } catch (Exception e) {
                part.delete();
                return Prefs.msg(this,"复制失败：") + name + "（" + e.getMessage() + "）";
            }
            if (dest.exists()) dest.delete();
            if (!part.renameTo(dest)) return Prefs.msg(this,"无法写入文件：") + name;
            copied++;
        }
        if (copied == 0) return Prefs.msg(this,"没有可导入的模型文件");
        return null;
    }

    private final ActivityResultLauncher<Uri> folderPicker =
            registerForActivityResult(new ActivityResultContracts.OpenDocumentTree(), treeUri -> {
                if (treeUri == null) return;
                exportSelectedTask(treeUri);
            });

    private long exportTaskId = -1;

    @Override
    protected void onCreate(@Nullable Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_main);

        spinnerModel = findViewById(R.id.spinnerModel);
        spinnerLanguage = findViewById(R.id.spinnerLanguage);
        spinnerFormats = findViewById(R.id.spinnerFormats);
        checkEmbed = findViewById(R.id.checkEmbed);
        checkUslt = findViewById(R.id.checkUslt);
        textModelHint = findViewById(R.id.textModelHint);
        // 识别设置折叠：点击标题行展开/收起（持久化于 SharedPreferences）
        {
            final android.view.View settingsCard = findViewById(R.id.settingsCard);
            final TextView settingsChevron = findViewById(R.id.settingsChevron);
            final boolean[] expanded = {Prefs.sp(this).getBoolean("settings_expanded", true)};
            settingsCard.setVisibility(expanded[0] ? android.view.View.VISIBLE : android.view.View.GONE);
            settingsChevron.setText(expanded[0] ? "▾" : "▸");
            findViewById(R.id.settingsToggle).setOnClickListener(v -> {
                expanded[0] = !expanded[0];
                settingsCard.setVisibility(expanded[0] ? android.view.View.VISIBLE : android.view.View.GONE);
                settingsChevron.setText(expanded[0] ? "▾" : "▸");
                Prefs.sp(this).edit().putBoolean("settings_expanded", expanded[0]).apply();
            });
        }

        textTaskHeader = findViewById(R.id.textTaskHeader);
        textEmpty = findViewById(R.id.textEmpty);
        listTasks = findViewById(R.id.listTasks);
        btnStart = findViewById(R.id.btnStart);
        btnPause = findViewById(R.id.btnPause);

        ArrayAdapter<String> langAdapter = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, LANGUAGES);
        langAdapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        spinnerLanguage.setAdapter(langAdapter);

        String[] fmtLabels = new String[FORMAT_LABELS.length];
        for (int i = 0; i < FORMAT_LABELS.length; ++i) fmtLabels[i] = getString(getResources().getIdentifier(FORMAT_LABELS[i], "string", getPackageName()));
        ArrayAdapter<String> fmtAdapter = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, fmtLabels);
        fmtAdapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        spinnerFormats.setAdapter(fmtAdapter);

        adapter = new TaskAdapter(this, shown, new TaskAdapter.Listener() {
            @Override
            public void onEdit(TaskModel task) {
                if (task == null) { Toast.makeText(MainActivity.this, Prefs.msg(MainActivity.this,"任务不存在"), Toast.LENGTH_SHORT).show(); return; }
                if (TaskModel.STATE_RUNNING.equals(task.state)) {
                    Toast.makeText(MainActivity.this, R.string.toast_task_running, Toast.LENGTH_SHORT).show();
                    return;
                }
                if (task.lrcText == null || task.lrcText.isEmpty()) {
                    Toast.makeText(MainActivity.this, Prefs.msg(MainActivity.this,"该任务还没有识别结果"), Toast.LENGTH_SHORT).show();
                    return;
                }
                Intent i = new Intent(MainActivity.this, LyricsEditActivity.class);
                i.putExtra(LyricsEditActivity.EXTRA_TASK_ID, task.id);
                startActivity(i);
            }

            @Override
            public void onExport(TaskModel task) {
                if (!TaskModel.STATE_DONE.equals(task.state) && (task.lrcText == null || task.lrcText.isEmpty())) {
                    Toast.makeText(MainActivity.this, Prefs.msg(MainActivity.this,"该任务尚未识别完成"), Toast.LENGTH_SHORT).show();
                    return;
                }
                exportTaskId = task.id;
                folderPicker.launch(null);
            }

            @Override
            public void onDelete(TaskModel task) {
                if (RecognizeService.removeTask(MainActivity.this, task.id)) refreshUi();
            }
        });
        listTasks.setAdapter(adapter);

        findViewById(R.id.btnSettings).setOnClickListener(v -> showSettingsDialog());
        findViewById(R.id.btnAddAudio).setOnClickListener(v -> audioPicker.launch(new String[]{"audio/*"}));
        findViewById(R.id.btnImportModel).setOnClickListener(v -> modelPicker.launch(new String[]{"*/*"}));
        btnStart.setOnClickListener(v -> startRecognition());
        btnPause.setOnClickListener(v -> {
            if (RecognizeService.isPaused()) {
                RecognizeService.resumeService(this);
                Toast.makeText(this, R.string.toast_resumed, Toast.LENGTH_SHORT).show();
            } else {
                RecognizeService.pauseService(this);
                Toast.makeText(this, R.string.toast_paused, Toast.LENGTH_SHORT).show();
            }
            refreshUi();
        });
        findViewById(R.id.btnCancel).setOnClickListener(v -> {
            RecognizeService.cancelAll(this);
            refreshUi();
        });
        findViewById(R.id.btnClear).setOnClickListener(v -> new AlertDialog.Builder(this)
                .setTitle(R.string.clear_finished)
                .setMessage(R.string.toast_clear_confirm)
                .setPositiveButton(android.R.string.ok, (d, w) -> {
                    RecognizeService.clearFinished(this);
                    Toast.makeText(this, R.string.toast_clear_done, Toast.LENGTH_SHORT).show();
                    refreshUi();
                })
                .setNegativeButton(android.R.string.cancel, null)
                .show());

        // 首次启动：复制内置 tiny 模型（打包在 assets/models）
        new Thread(() -> {
            ModelStore.ensureBuiltinModel(getApplicationContext());
            runOnUiThread(this::loadModels);
        }, "echolrc-model-bootstrap").start();

        String advice = Prefs.msg(this, "设备建议：CPU ") + Runtime.getRuntime().availableProcessors() + Prefs.msg(this, " 线程 · 推荐 tiny / base 轻量级或 small-Q5 均衡级（≤4GB 内存设备优先 tiny）；不推荐 large 系列，易内存不足。模型由你手动选择，程序不会自动联网下载。");
        ((TextView) findViewById(R.id.textDeviceAdvice)).setText(advice);
        textModelHint.setText(getString(R.string.model_hint_placeholder));
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
    }

    @Override
    protected void onResume() {
        super.onResume();
        IntentFilter filter = new IntentFilter(RecognizeService.ACTION_STATE);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            registerReceiver(stateReceiver, filter, RECEIVER_NOT_EXPORTED);
        } else {
            registerReceiver(stateReceiver, filter);
        }
        refreshUi();
    }

    @Override
    protected void onPause() {
        super.onPause();
        try {
            unregisterReceiver(stateReceiver);
        } catch (Exception ignored) {
        }
        syncOptions();
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        RecognizeService.clearFinished(getApplicationContext());
    }

    /** 顶栏设置按钮：界面语言、外观主题、本地日志（默认关闭）。 */
    private void showSettingsDialog() {
        final String[] themeItems = {getString(R.string.settings_theme_dark), getString(R.string.settings_theme_light), getString(R.string.settings_theme_auto)};
        final String[] themeValues = {"dark", "light", "auto"};
        // 简单三级入口：语言 / 外观 / 日志
        String[] entries = {"语言：" + (Prefs.english(this) ? "English" : "简体中文"),
                "外观：" + themeItems[Math.max(0, java.util.Arrays.asList(themeValues).indexOf(Prefs.theme(this)))],
                "本地日志：" + (Prefs.logging(this) ? "开" : "关（默认）") + "  —  " + getString(R.string.settings_logging_desc)};
        if (Prefs.english(this)) {
            entries = new String[]{"Language: English", "Appearance: " + RenderLang.themeEn(Prefs.theme(this)),
                    "Local logs: " + (Prefs.logging(this) ? "on" : "off (default)") + "  —  " + getString(R.string.settings_logging_desc)};
        }
        new android.app.AlertDialog.Builder(this).setTitle(R.string.settings_title)
                .setItems(entries, (d, which) -> {
                    if (which == 0) chooseLanguage();
                    else if (which == 1) chooseTheme(themeItems, themeValues);
                    else chooseLogging();
                }).setNegativeButton(R.string.settings_close, null).show();
    }

    private void chooseLanguage() {
        String[] langs = {getString(R.string.language_zh), getString(R.string.language_en)};
        new android.app.AlertDialog.Builder(this).setTitle(R.string.settings_language)
                .setSingleChoiceItems(langs, Prefs.english(this) ? 1 : 0, (d, which) -> {
                    d.dismiss();
                    String lang = which == 1 ? "en" : "zh";
                    if (!lang.equals(Prefs.lang(this))) {
                        Prefs.setLang(this, lang);
                        recreate();
                    }
                }).setNegativeButton(R.string.settings_close, null).show();
    }

    private void chooseTheme(String[] items, String[] values) {
        int cur = Math.max(0, java.util.Arrays.asList(values).indexOf(Prefs.theme(this)));
        new android.app.AlertDialog.Builder(this).setTitle(R.string.settings_theme)
                .setSingleChoiceItems(items, cur, (d, which) -> {
                    d.dismiss();
                    Prefs.setTheme(this, values[which]);
                    Prefs.applyTheme(this); // AppCompatDelegate 触发重建
                }).setNegativeButton(R.string.settings_close, null).show();
    }

    private void chooseLogging() {
        boolean on = Prefs.logging(this);
        new android.app.AlertDialog.Builder(this).setTitle(R.string.settings_logging)
                .setMessage(R.string.settings_logging_desc)
                .setPositiveButton(on ? R.string.settings_log_disabled : R.string.settings_log_enabled, (d, w) -> {
                    AppLog.setEnabled(this.getApplicationContext(), !on);
                    Toast.makeText(this, on ? R.string.settings_log_disabled : R.string.settings_log_enabled, Toast.LENGTH_SHORT).show();
                }).setNegativeButton(R.string.settings_close, null).show();
    }

    private boolean isSupportedName(String name) {
        String lower = name.toLowerCase();
        return lower.endsWith(".mp3") || lower.endsWith(".wav") || lower.endsWith(".flac") || lower.endsWith(".m4a");
    }

    private String displayName(Uri uri) {
        String name = null;
        try (android.database.Cursor cursor = getContentResolver().query(uri, null, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                int idx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (idx >= 0) name = cursor.getString(idx);
            }
        } catch (Exception ignored) {
        }
        if (name == null) {
            String last = uri.getLastPathSegment();
            name = last == null ? "audio" : last.substring(last.lastIndexOf('/') + 1);
        }
        return name;
    }

    private void loadModels() {
        models = new ArrayList<>();
        for (ModelStore.ModelEntry m : ModelStore.list(this)) {
            // Android 仅内置 whisper.cpp 与 sherpa-onnx；faster-whisper 模型目录不列出（由桌面端使用）
            if (!"faster-whisper".equals(m.engine)) models.add(m);
        }
        List<String> labels = new ArrayList<>();
        for (ModelStore.ModelEntry m : models) {
            double mb = m.bytes / 1024.0 / 1024.0;
            labels.add(m.name + "  [" + Prefs.msg(this, m.tier) + ", " + String.format(java.util.Locale.US, "%.0f", mb) + " MB]");
        }
        if (labels.isEmpty()) labels.add(Prefs.msg(this,"（暂无模型，请点击“导入模型”）"));
        ArrayAdapter<String> modelAdapter = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, labels);
        modelAdapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        spinnerModel.setAdapter(modelAdapter);
        spinnerModel.setSelection(0);
        int selectedIndex = 0;
        final String builtinAsrName = ModelStore.builtinModelFileName(this, "asr");
        for (int i = 0; i < models.size(); ++i) {
            if (preferredModelName != null && preferredModelName.equals(models.get(i).name)) { selectedIndex = i; break; }
            if ("base".equals(models.get(i).name) && "faster-whisper".equals(models.get(i).engine)) { selectedIndex = i; break; }
            if ("sense-voice".equals(models.get(i).name) && "sherpa-onnx".equals(models.get(i).engine)) { selectedIndex = i; break; }
            if (builtinAsrName.equals(models.get(i).name)) { selectedIndex = i; break; }
            if ("ggml-tiny-q5_1.bin".equals(models.get(i).name)) { selectedIndex = i; break; }
        }
        if (!models.isEmpty()) spinnerModel.setSelection(selectedIndex);
        updateModelHint();
        spinnerModel.setOnItemSelectedListener(new android.widget.AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(android.widget.AdapterView<?> parent, android.view.View view, int position, long id) {
                updateModelHint();
            }

            @Override
            public void onNothingSelected(android.widget.AdapterView<?> parent) {
            }
        });
        syncOptions();
    }

    private String selectedModelPath() {
        int pos = spinnerModel.getSelectedItemPosition();
        if (pos < 0 || pos >= models.size()) return "";
        return models.get(pos).file.getAbsolutePath();
    }

    private void updateModelHint() {
        int pos = spinnerModel.getSelectedItemPosition();
        if (pos >= 0 && pos < models.size()) {
            ModelStore.ModelEntry m = models.get(pos);
            textModelHint.setText(Prefs.msg(this, m.tier) + " · " + Prefs.msg(this, m.note));
        } else {
            textModelHint.setText(R.string.model_hint_placeholder);
        }
    }

    private void syncOptions() {
        RecognizeService.TaskOptions o = new RecognizeService.TaskOptions();
        o.modelPath = selectedModelPath();
        int modelPos = spinnerModel.getSelectedItemPosition();
        o.engine = (modelPos >= 0 && modelPos < models.size()) ? models.get(modelPos).engine : "whisper.cpp";
        o.language = String.valueOf(spinnerLanguage.getSelectedItem());
        o.threads = Math.max(1, Math.min(Runtime.getRuntime().availableProcessors(), 6));
        o.formats = FORMAT_VALUES[Math.max(0, spinnerFormats.getSelectedItemPosition())];
        o.embedSylt = checkEmbed.isChecked();   // checkEmbed = SYLT（默认勾选）
        o.embedUslt = checkUslt.isChecked();     // checkUslt = USLT（默认不勾选）
        o.embedMp3 = o.embedSylt || o.embedUslt;
        o.backup = true;
        RecognizeService.setOptions(o);
    }

    /** 将 Release 模型包 ZIP 解压到私有模型目录；包内路径相对于模型库根（ggml-*.bin / sherpa/<名>/ / faster-whisper/<名>/）。 */
    private String importModelPack(Uri packUri) {
        File root = ModelStore.modelsDir(this);
        int files = 0;
        try (InputStream raw = getContentResolver().openInputStream(packUri);
             ZipInputStream zip = new ZipInputStream(raw)) {
            if (raw == null) return Prefs.msg(this,"无法打开模型包");
            String rootPath = root.getCanonicalPath();
            ZipEntry entry;
            byte[] buf = new byte[1024 * 1024];
            while ((entry = zip.getNextEntry()) != null) {
                String rel = entry.getName().replace('\\', '/');
                while (rel.startsWith("./")) rel = rel.substring(2);
                while (rel.startsWith("/")) rel = rel.substring(1);
                if (rel.isEmpty()) continue;
                if (rel.contains("..") || rel.contains(":")) return Prefs.msg(this,"模型包包含不安全路径：") + entry.getName();
                File target = new File(root, rel);
                String targetPath = target.getCanonicalPath();
                if (!targetPath.equals(rootPath) && !targetPath.startsWith(rootPath + File.separator)) {
                    return Prefs.msg(this,"模型包包含越界路径：") + entry.getName();
                }
                if (entry.isDirectory()) {
                    if (!target.exists() && !target.mkdirs()) return Prefs.msg(this,"无法创建目录：") + rel;
                    continue;
                }
                File parent = target.getParentFile();
                if (parent != null && !parent.exists() && !parent.mkdirs()) return Prefs.msg(this,"无法创建目录：") + rel;
                File part = new File(target.getPath() + ".part");
                try (OutputStream out = new FileOutputStream(part)) {
                    int n;
                    while ((n = zip.read(buf)) > 0) out.write(buf, 0, n);
                }
                if (target.exists()) target.delete();
                if (!part.renameTo(target)) return Prefs.msg(this,"无法写入文件：") + rel;
                ++files;
            }
        } catch (Exception e) {
            return Prefs.msg(this,"读取模型包失败：") + e.getMessage();
        }
        if (files == 0) return Prefs.msg(this,"模型包为空或不是有效 ZIP");
        return null;
    }

    private void startRecognition() {
        Recognise: {
            syncOptions();
            RecognizeService.TaskOptions o = RecognizeService.getOptions();
            if (o.modelPath == null || o.modelPath.isEmpty()) {
                Toast.makeText(this, R.string.toast_no_model, Toast.LENGTH_LONG).show();
                break Recognise;
            }
            RecognizeService.retryFailed(this);  // v0.5.0：点击“开始识别”时自动重试 FAILED / CANCELLED 任务
            List<TaskModel> tasks = RecognizeService.snapshot(this);
            int pending = 0;
            for (TaskModel t : tasks) if (TaskModel.STATE_PENDING.equals(t.state)) ++pending;
            if (pending == 0) {
                Toast.makeText(this, R.string.toast_no_tasks, Toast.LENGTH_LONG).show();
                break Recognise;
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                // 通知权限为用户可选项，拒绝也不影响前台服务识别
                try {
                    requestPermissions(new String[]{android.Manifest.permission.POST_NOTIFICATIONS}, 7);
                } catch (Exception ignored) {
                }
            }
            RecognizeService.start(this);
            Toast.makeText(this, Prefs.msg(this,"开始离线识别：") + pending + Prefs.msg(this," 个任务"), Toast.LENGTH_SHORT).show();
            btnStart.postDelayed(this::refreshUi, 400);
        }
    }

    private void refreshUi() {
        if (isDestroyed()) return;
        List<TaskModel> tasks = RecognizeService.snapshot(this);
        shown.clear();
        shown.addAll(tasks);
        adapter.notifyDataSetChanged();
        boolean empty = tasks.isEmpty();
        textEmpty.setVisibility(empty ? android.view.View.VISIBLE : android.view.View.GONE);
        textTaskHeader.setText(Prefs.msg(this,"任务队列 · 共 ") + tasks.size() + " 个" + (RecognizeService.isRunning() ? Prefs.msg(this," · 前台服务运行中") : ""));
        btnPause.setText(RecognizeService.isPaused() ? getString(R.string.resume) : getString(R.string.pause));
        btnPause.setEnabled(RecognizeService.isRunning() || RecognizeService.isPaused());
        btnStart.setEnabled(true);
        adapter.notifyDataSetChanged();
    }

    /** 把任务的导出文件写入用户选择的 SAF 目录（LRC/SRT/VTT/TXT 以及可选的 MP3 内嵌副本）。 */
    private void exportSelectedTask(Uri treeUri) {
        TaskModel task = RecognizeService.findTask(this, exportTaskId);
        if (task == null) return;
        RecognizeService.TaskOptions o = RecognizeService.getOptions();
        // 按用户选择的格式重新写出到应用私有导出目录，再复制到 SAF 目录
        JSONObject exp = NativeCore.parseJson(NativeCore.exportFormats(task.lrcText, task.title, task.outputDir, o.formats, 0));
        if (!exp.optBoolean("ok", false)) {
            Toast.makeText(MainActivity.this, getString(R.string.toast_export_failed, exp.optString("error", "")), Toast.LENGTH_LONG).show();
            return;
        }
        try {
            androidx.documentfile.provider.DocumentFile dir = androidx.documentfile.provider.DocumentFile.fromTreeUri(this, treeUri);
            if (dir == null) throw new IllegalStateException(Prefs.msg(this,"无法打开目标文件夹"));
            int count = 0;
            JSONArray files = exp.optJSONArray("files");
            for (int i = 0; files != null && i < files.length(); i++) {
                File src = new File(files.optString(i));
                if (!src.exists()) continue;
                String mime = src.getName().endsWith(".lrc") ? "text/plain" : src.getName().endsWith(".srt") ? "application/x-subrip" : src.getName().endsWith(".vtt") ? "text/vtt" : "text/plain";
                androidx.documentfile.provider.DocumentFile dest = dir.createFile(mime, src.getName());
                if (dest == null) continue;
                try (InputStream in = new java.io.FileInputStream(src); OutputStream out = getContentResolver().openOutputStream(dest.getUri())) {
                    if (out == null) continue;
                    byte[] buf = new byte[65536];
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                }
                ++count;
            }
            // 可选：MP3 内嵌歌词。写入私有目录副本并导出副本；是否覆盖原文件由用户自行操作（SAF 原件由用户决定）
            if ((o.embedUslt || o.embedSylt) && task.isMp3 && task.mp3Path != null && !task.mp3Path.isEmpty()) {
                JSONObject emb = NativeCore.parseJson(NativeCore.writeMp3LyricsEx(task.mp3Path, task.lrcText, true, o.embedUslt, o.embedSylt));
                if (emb.optBoolean("ok", false)) {
                    File mp3 = new File(task.mp3Path);
                    androidx.documentfile.provider.DocumentFile dest = dir.createFile("audio/mpeg", task.title + ".tagged.mp3");
                    if (dest != null) {
                        try (InputStream in = new java.io.FileInputStream(mp3); OutputStream out = getContentResolver().openOutputStream(dest.getUri())) {
                            if (out != null) {
                                byte[] buf = new byte[1024 * 1024];
                                int n;
                                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                            }
                        }
                        ++count;
                    }
                }
            }
            Toast.makeText(this, getString(R.string.toast_export_done, count), Toast.LENGTH_LONG).show();
        } catch (Exception e) {
            Toast.makeText(this, getString(R.string.toast_export_failed, String.valueOf(e.getMessage())), Toast.LENGTH_LONG).show();
        }
    }

    /** 设置对话框里少量动态文案（不改全局 Locale 的固定英文）。 */
    static final class RenderLang {
        static String themeEn(String v) {
            if ("dark".equals(v)) return "Dark";
            if ("light".equals(v)) return "Light";
            return "Follow system";
        }
    }
}

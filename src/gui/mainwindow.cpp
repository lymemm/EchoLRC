// EchoLRC 桌面端主窗口实现
#include "mainwindow.h"

#include "timelineview.h"
#include "ui.h"
#include "echolrc/log.hpp"
#include "controls.h"
#include "flowlayout.h"
#include "projectpanel.h"

#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QCoreApplication>
#include <QIcon>
#include <QLinearGradient>
#include <QPainter>
#include <QPixmap>
#include <QAudioOutput>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QStackedWidget>
#include <QTextBrowser>
#include <QDockWidget>
#include <QEvent>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QStyleOptionSlider>
#include <QSysInfo>
#include <QCursor>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScreen>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTableWidget>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QSettings>
#include <QStyle>
#include <QSignalBlocker>
#include <QUrl>
#include <QVBoxLayout>
#include <QTimer>
#include <QWhatsThis>
#include <QActionGroup>
#include <QAction>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <vector>

using namespace echolrc;
namespace fs = std::filesystem;

// ---------------------------------------------------------------- 图标与样式
namespace {

QIcon makeAppIcon() {
    QPixmap pix(128, 128);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient g(0, 0, 128, 128);
    g.setColorAt(0.0, ui::color(ui::Tone::Accent));
    g.setColorAt(1.0, ui::color(ui::Tone::AccentPressed));
    p.setBrush(g);
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(QRectF(4, 4, 120, 120), 30, 30);
    QPen pen(QColor("#FFFFFF"), 8, Qt::SolidLine, Qt::RoundCap);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    for (int i = 0; i < 5; ++i) {
        int x = 34 + i * 15;
        int h = (i == 2) ? 46 : (i == 1 || i == 3) ? 32 : 18;
        p.drawLine(x, 64 - h / 2, x, 64 + h / 2);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 196, 87));
    p.drawEllipse(QPointF(94, 94), 13, 13);
    p.setPen(QPen(ui::color(ui::Tone::BorderStrong), 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawLine(QPointF(94, 87), QPointF(94, 94));
    p.drawLine(QPointF(94, 94), QPointF(100, 98));
    return QIcon(pix);
}

QString statusText(TaskState s) {
    switch (s) {
        case TaskState::Pending: return ui::tr("待处理");
        case TaskState::Running: return ui::tr("识别中");
        case TaskState::Done: return ui::tr("已完成");
        case TaskState::Failed: return ui::tr("失败");
        case TaskState::Cancelled: return ui::tr("已取消");
        case TaskState::Paused: return ui::tr("已暂停");
    }
    return {};
}

QString formatTime(double seconds) {
    if (seconds < 0) seconds = 0;
    const int ms = static_cast<int>(std::llround(seconds * 1000.0));
    return QString("%1:%2.%3")
        .arg(ms / 60000, 2, 10, QChar('0'))
        .arg((ms / 1000) % 60, 2, 10, QChar('0'))
        .arg(ms % 1000, 3, 10, QChar('0'));
}


QString engineDescriptionEn(const std::string &id) {
    if (id == "whisper.cpp") return QStringLiteral("MIT. Fully local C/C++ inference on CPU (optional Vulkan/CUDA acceleration); Windows / Linux / Android, sentence-level timestamps.");
    if (id == "sherpa-onnx") return QStringLiteral("Apache-2.0 / MIT. Built-in sherpa-onnx offline inference via the C API (dlopen). Supports SenseVoiceSmall, Paraformer and Whisper ONNX models on Windows / Linux / Android.");
    if (id == "qwen3-asr") return QStringLiteral("transcribe.cpp (MIT, ggml). Qwen3-ASR-0.6B GGUF: simplifier Chinese with punctuation and 30-language auto detection. No native timestamps: Silero VAD splits speech pauses and assigns sentence-level estimates. Windows 0.6.0 ships Q8_0; Android ships Q4_K_M.");
    if (id == "faster-whisper") return QStringLiteral("Desktop only (Windows / Linux). CPU int8 (or GPU). Bundled embedded Python 3.12 with faster-whisper 1.2.1 / CTranslate2 4.9.4 / PyAV 15.1.0 and an adapter; not available on Android.");
    return QString();
}

QString unavailableReasonEn(const std::string &id) {
    if (id == "faster-whisper") return QStringLiteral("No usable faster-whisper runtime (Android has none; on desktops the embedded Python runtime is missing). It will not download anything.");
    return QStringLiteral("Engine is not available in this build.");
}

QString recommendationEn() {
    auto rec = recommendForDevice();
    const QString tiers = rec.suggestedTiers.empty() ? QStringLiteral("tiny / base")
        : (rec.suggestedTiers.size() > 1 && rec.suggestedTiers[0] == "light"
               ? QStringLiteral("tiny / base for quick preview, small / medium for balanced quality")
               : QString::fromStdString(rec.suggestedTiers[0]));
    return QStringLiteral("Suggested tiers: ") + tiers +
           QStringLiteral(". Device summary: ") + QString::fromStdString(rec.deviceSummary) + QStringLiteral(".");
}

QString diagnosticsTextEn() {
    auto d = diagnostics();
    auto rec = recommendForDevice();
    return QStringLiteral("Version: %1\nPlatform: %2\nLogical CPU threads: %3\nwhisper.cpp inference: %4\nTagLib: %5\nFFmpeg: %6\nModel folder: %7\n"
                          "\nDevice advice: %8\n%9\n\nPrivacy: no network requests; transcription, export and tag writing are all local.")
        .arg(QString::fromStdString(d.version), QString::fromStdString(d.platform))
        .arg(d.cpuThreads)
        .arg(d.whisperEnabled ? QStringLiteral("Enabled") : QStringLiteral("Disabled"))
        .arg(d.taglibEnabled ? QStringLiteral("Enabled") : QStringLiteral("Disabled"))
        .arg(QString::fromStdString(d.ffmpegPath.empty() ? std::string("not found") : d.ffmpegPath))
        .arg(QString::fromStdString(defaultBundledModelsDir()), QString::fromStdString(rec.deviceSummary), QString::fromStdString(rec.tierHint));
}

}  // namespace


namespace {
// v0.6.2：播放器进度条——支持点击/拖动即时定位；高度加大的命中区域，宽度随布局伸缩。
class SeekSlider : public QSlider {
public:
    explicit SeekSlider(Qt::Orientation orientation, QWidget *parent = nullptr) : QSlider(orientation, parent) {
        setCursor(Qt::PointingHandCursor);
        setMinimumHeight(24);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    std::function<void(int)> onSeek;

protected:
    int valueForX(int x) const {
        QStyleOptionSlider opt;
        initStyleOption(&opt);
        const QRect groove = style()->subControlRect(QStyle::CC_Slider, &opt, QStyle::SC_SliderGroove, this);
        const QRect handle = style()->subControlRect(QStyle::CC_Slider, &opt, QStyle::SC_SliderHandle, this);
        const int span = std::max(1, groove.width() - handle.width());
        const int pos = std::clamp(x - groove.x() - handle.width() / 2, 0, span);
        return QStyle::sliderValueFromPosition(minimum(), maximum(), pos, span);
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton && maximum() > minimum()) {
            const int v = valueForX(static_cast<int>(e->position().x()));
            setSliderDown(true);
            setSliderPosition(v);
            if (onSeek) onSeek(v);
            e->accept();
            return;
        }
        QSlider::mousePressEvent(e);
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (isSliderDown() && (e->buttons() & Qt::LeftButton) && maximum() > minimum()) {
            const int v = valueForX(static_cast<int>(e->position().x()));
            setSliderPosition(v);
            if (onSeek) onSeek(v);
            e->accept();
            return;
        }
        QSlider::mouseMoveEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton && isSliderDown() && maximum() > minimum()) {
            const int v = valueForX(static_cast<int>(e->position().x()));
            setSliderPosition(v);
            setSliderDown(false);
            if (onSeek) onSeek(v);
            e->accept();
            return;
        }
        QSlider::mouseReleaseEvent(e);
    }
};
}  // namespace

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
    setWindowTitle(ui::tr("EchoLRC · 离线音频转文字与歌词生成"));
    setWindowIcon(makeAppIcon());
    setMinimumSize(860, 560);
    resize(1420, 880);
    setAcceptDrops(true);
    {
        // 恢复界面偏好（在构建控件前读取，供语言下拉框/主题下拉框初始化）
        const std::unique_ptr<QSettings> _settings(ui::appSettings());
        const QSettings &settings = *_settings;
        uiTheme_ = settings.value(QStringLiteral("ui/theme"), QStringLiteral("dark")).toString();
        if (uiTheme_ != QLatin1String("dark") && uiTheme_ != QLatin1String("light") && uiTheme_ != QLatin1String("auto")) uiTheme_ = QStringLiteral("dark");
        const QString envLang = qEnvironmentVariable("ECHOLRC_UI_LANG");
        if (envLang == QLatin1String("en") || envLang == QLatin1String("zh")) ui::setEnglish(envLang == QLatin1String("en"));
        else ui::setEnglish(settings.value(QStringLiteral("ui/language"), QStringLiteral("zh")).toString() == QLatin1String("en"));
        const QString envTheme = qEnvironmentVariable("ECHOLRC_UI_THEME");
        if (envTheme == QLatin1String("dark") || envTheme == QLatin1String("light")) {
            uiTheme_ = envTheme;
            ui::setDark(uiTheme_ != QLatin1String("light"));
        } else if (uiTheme_ == QLatin1String("auto")) {
            const QColor w = palette().color(QPalette::Window);
            ui::setDark(w.lightness() < 128);
        } else ui::setDark(uiTheme_ != QLatin1String("light"));
        pendingStartupTheme_ = true;
    }

    player_ = std::make_unique<QMediaPlayer>(this);
    audioOutput_ = std::make_unique<QAudioOutput>(this);
    player_->setAudioOutput(audioOutput_.get());
    audioOutput_->setVolume(0.8f);

    // v0.6.2：左右方向键快退/快进；长按按倍速连续快进/快退（选项与倍速在首选项）。
    seekHoldTimer_ = new QTimer(this);
    seekHoldTimer_->setSingleShot(true);
    seekHoldTimer_->setInterval(450);
    seekRepeatTimer_ = new QTimer(this);
    seekRepeatTimer_->setInterval(500);
    connect(seekHoldTimer_, &QTimer::timeout, this, [this]() {
        if (seekKeyDirection_ == 0 || !longPressSpeedCheck_ || !longPressSpeedCheck_->isChecked()) return;
        seekKeyAccelerating_ = true;
        seekByDirection(seekKeyDirection_, true);
        if (seekRepeatTimer_) seekRepeatTimer_->start();
    });
    connect(seekRepeatTimer_, &QTimer::timeout, this, [this]() {
        if (seekKeyDirection_ == 0) { if (seekRepeatTimer_) seekRepeatTimer_->stop(); return; }
        seekByDirection(seekKeyDirection_, true);
    });
    qApp->installEventFilter(this);

    {
        const Config startupCfg = loadConfig(defaultConfigPath());
        if (startupCfg.logging) {
            openDefaultLog("gui");
            if (qEnvironmentVariableIsEmpty("ECHOLRC_LOG_LEVEL")) Logger::instance().setLevel(echolrc::LogLevel::Debug);
        } else Logger::instance().close();
    }
    buildUi();
    buildMenu();
    restoreLayoutState();
    applyConfigToUi();
    syncOptionsToQueue();
    queue_.setListener([this](const QueueSnapshot &snap) {
        // 工作线程回调 → 主线程（QueuedConnection 由 QMetaObject 保证）
        QMetaObject::invokeMethod(
            this, [this, snap]() { applySnapshot(snap); }, Qt::QueuedConnection);
    });
    connect(player_.get(), &QMediaPlayer::positionChanged, this, &MainWindow::onPlayerPosition);
    connect(player_.get(), &QMediaPlayer::durationChanged, this, &MainWindow::onPlayerDuration);
    updateTransport();
    if (pendingStartupTheme_) applyTheme(uiTheme_);
    logRuntimeSummary(QStringLiteral("startup"));
    logInfo("gui", "主窗口初始化完成，进入事件循环");
    statusBar()->showMessage(ui::tr("就绪 · 完全离线运行，不上传任何音频或文本"));
}

MainWindow::~MainWindow() {
    if (player_) player_->stop();
    queue_.clear(true);
}

void MainWindow::buildMenu() {
    QMenu *file = menuBar()->addMenu(ui::tr("文件(&F)"));
    file->addAction(ui::tr("添加音频文件…"), this, &MainWindow::onAddFiles, QKeySequence("Ctrl+O"));
    file->addAction(ui::tr("添加文件夹…"), this, &MainWindow::onAddFolder, QKeySequence("Ctrl+Shift+O"));
    file->addAction(ui::tr("导入 LRC 继续校对…"), this, &MainWindow::onLoadLrc);
    file->addSeparator();
    // v0.6.3：导入模型入口移到「设置」菜单
    file->addAction(ui::tr("导出当前结果到文件夹…"), this, &MainWindow::onExportToDir);
    file->addAction(ui::tr("重新导出当前文件…"), this, &MainWindow::onExportFile);
    file->addSeparator();
    file->addAction(ui::tr("退出"), this, &QWidget::close, QKeySequence("Ctrl+Q"));

    QMenu *edit = menuBar()->addMenu(ui::tr("编辑(&E)"));
    edit->addAction(ui::tr("合并所选句与下一句"), this, &MainWindow::onMerge, QKeySequence("Ctrl+M"));
    edit->addAction(ui::tr("拆分所选句（按时间中点）"), this, &MainWindow::onSplit, QKeySequence("Ctrl+K"));
    edit->addAction(ui::tr("时间轴整体 -0.5 秒"), this, [this]() { onShift(-0.5); });
    edit->addAction(ui::tr("时间轴整体 +0.5 秒"), this, [this]() { onShift(0.5); });

    // 窗口(&W)：可停靠工具窗口的显隐开关 + 恢复默认布局
    QMenu *windowMenu = menuBar()->addMenu(ui::tr("窗口(&W)"));
    auto addPanelAction = [&](const char *labelZh, int panelIndex) {
        QAction *act = windowMenu->addAction(ui::tr(labelZh));
        act->setCheckable(true);
        act->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+%1").arg(panelIndex + 1)));
        connect(act, &QAction::triggered, this, [this, panelIndex](bool checked) { onPanelToggle(panelIndex, checked); });
        return act;
    };
    panelActionProject_ = addPanelAction("项目目录", 0);
    panelActionQueue_ = addPanelAction("任务队列", 1);
    // v0.6.2：识别参数已移入「设置 → 首选项」对话框，不再是 dock
    panelActionTransport_ = addPanelAction("播放器", 2);
    panelActionTimeline_ = addPanelAction("时间轴", 3);
    panelActionEditor_ = addPanelAction("歌词校对", 4);
    windowMenu->addSeparator();
    panelActionResetLayout_ = windowMenu->addAction(ui::tr("恢复默认布局"));
    connect(panelActionResetLayout_, &QAction::triggered, this, &MainWindow::resetLayout);

    QMenu *settings = menuBar()->addMenu(ui::tr("设置(&S)"));
    QMenu *langMenu = settings->addMenu(ui::tr("界面语言"));
    QActionGroup *langGroup = new QActionGroup(this);
    QAction *zhAct = langMenu->addAction(QStringLiteral("简体中文"));
    zhAct->setCheckable(true); zhAct->setData(QStringLiteral("zh")); langGroup->addAction(zhAct);
    QAction *enAct = langMenu->addAction(QStringLiteral("English"));
    enAct->setCheckable(true); enAct->setData(QStringLiteral("en")); langGroup->addAction(enAct);
    zhAct->setChecked(!ui::english()); enAct->setChecked(ui::english());
    connect(langGroup, &QActionGroup::triggered, this, [this](QAction *a) { setUiLanguage(a->data().toString()); });
    QMenu *themeMenu = settings->addMenu(ui::tr("外观主题"));
    QActionGroup *themeGroup = new QActionGroup(this);
    for (const auto &pair : {std::make_pair(ui::tr("深色"), QStringLiteral("dark")), std::make_pair(ui::tr("浅色"), QStringLiteral("light")), std::make_pair(ui::tr("跟随系统"), QStringLiteral("auto"))}) {
        QAction *a = themeMenu->addAction(pair.first);
        a->setCheckable(true); a->setData(pair.second); themeGroup->addAction(a);
        a->setChecked(pair.second == uiTheme_);
        connect(a, &QAction::triggered, this, [this, d = pair.second]() { applyTheme(d); });
    }
    settings->addSeparator();
    settings->addAction(ui::tr("首选项…"), this, &MainWindow::onPreferences, QKeySequence("Ctrl+,"));
    settings->addSeparator();
    // v0.6.3：导入模型与写入日志的入口统一移到设置/首选项
    settings->addAction(ui::tr("导入模型…"), this, &MainWindow::onImportModel);
    settings->addAction(ui::tr("导入解压后的模型文件夹…"), this, &MainWindow::onImportModelFolder);

    QMenu *help = menuBar()->addMenu(ui::tr("帮助(&H)"));
    help->addAction(ui::tr("模型下载…"), this, &MainWindow::onModelDownloads);
    help->addAction(ui::tr("环境诊断…"), this, &MainWindow::onDiagnostics);
    help->addAction(ui::tr("关于 EchoLRC…"), this, &MainWindow::onAbout);
    syncPanelActions();
}

namespace {

QToolButton *makeHeaderButton(const QString &glyph, const QString &tooltip, const QString &objectName) {
    auto *b = new QToolButton();
    b->setObjectName(objectName);
    b->setText(glyph);
    b->setToolTip(tooltip);
    b->setAutoRaise(true);
    b->setCursor(Qt::PointingHandCursor);
    b->setFocusPolicy(Qt::TabFocus);
    b->setFixedSize(24, 24);
    return b;
}

QFrame *makeDivider() {
    auto *d = new QFrame();
    d->setObjectName("divider");
    d->setFrameShape(QFrame::NoFrame);
    d->setFixedHeight(1);
    return d;
}

// 紧凑字段标签（表单左侧）
QLabel *makeFieldLabel(const QString &text) {
    auto *l = new QLabel(text);
    l->setObjectName("fieldLabel");
    l->setMinimumWidth(60);
    l->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    return l;
}

}  // namespace

void MainWindow::buildUi() {
    // ---------- JetBrains 风格工具窗口工作区 ----------
    // 不再使用固定 QSplitter 布局：每个区域都是 QDockWidget，可拖动到左右、上下、底部停靠、合并为标签页或浮动为独立窗口；
    // 大小由用户拖动分隔线决定并持久化到 QSettings（ui/dockState + ui/dockGeometry）。
    if (!layoutSaveTimer_) {
        layoutSaveTimer_ = new QTimer(this);
        layoutSaveTimer_->setSingleShot(true);
        layoutSaveTimer_->setInterval(350);
        connect(layoutSaveTimer_, &QTimer::timeout, this, &MainWindow::saveLayoutState);
    }
    setDockNestingEnabled(true);
    setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowTabbedDocks | QMainWindow::AllowNestedDocks);
    setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
    setCorner(Qt::TopLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::TopRightCorner, Qt::RightDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);

    auto makeDock = [this](const QString &title, const QString &name, QWidget *content, int index, Qt::DockWidgetAreas areas = Qt::AllDockWidgetAreas) -> QDockWidget * {
        auto *dock = new QDockWidget(title, this);
        dock->setObjectName(name);
        dock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
        dock->setAllowedAreas(areas);
        content->setParent(nullptr);
        dock->setWidget(content);
        // 使用 QDockWidget 原生标题栏：Qt 自带完整的拖拽停靠、双击浮动、标签合并、右键可停靠区域菜单与无障碍支持
        connect(dock, &QDockWidget::visibilityChanged, this, [this](bool) {
            if (restoringLayout_) return;
            syncPanelActions();
            scheduleSaveLayout();
        });
        connect(dock, &QDockWidget::topLevelChanged, this, [this](bool) {
            if (restoringLayout_) return;
            scheduleSaveLayout();
        });
        return dock;
    };

    // ============================================================
    // 0) 项目目录工具窗口（JetBrains Project 视图）：选择文件夹作为项目根，懒加载目录树
    // ============================================================
    projectPanel_ = new ProjectPanel();
    projectPanel_->setObjectName("projectPanel");
    connect(projectPanel_, &ProjectPanel::audioFilesRequested, this, &MainWindow::addAudioPaths);
    connect(projectPanel_, &ProjectPanel::folderRequested, this, &MainWindow::addFolderPath);
    dockProject_ = makeDock(ui::tr("项目"), QStringLiteral("dockProject"), projectPanel_, 0);
    dockProject_->setMinimumWidth(170);
    {
        const std::unique_ptr<QSettings> _st(ui::appSettings());
        const QSettings &st = *_st;
        const QString savedDir = st.value(QStringLiteral("ui/projectDir")).toString();
        if (!savedDir.isEmpty()) projectPanel_->setRootPath(savedDir, true);
    }

    // ============================================================
    // 1) 任务队列工具窗口
    // ============================================================
    auto *queueContent = new QWidget();
    queueContent->setObjectName("dockContent");
    queueContent_ = queueContent;
    auto *leftLay = new QVBoxLayout(queueContent);
    leftLay->setContentsMargins(0, 0, 0, 0);
    leftLay->setSpacing(0);

    // 工具条：自适应（宽度不足折行）
    auto *toolRow = new QHBoxLayout();
    toolRow->setContentsMargins(10, 6, 10, 6);
    toolRow->setSpacing(6);
    auto *addFilesBtn = new QPushButton(ui::tr("＋ 音频文件"));
    addFilesBtn->setObjectName("primaryCompact");
    auto *addFolderBtn = new QPushButton(ui::tr("▤ 文件夹"));
    addFolderBtn->setObjectName("toolButton");
    addFilesBtn->setToolTip(ui::tr("添加 MP3 / WAV / FLAC / M4A 文件，也可以直接拖入窗口"));
    addFolderBtn->setToolTip(ui::tr("递归添加文件夹内所有支持的音频"));
    connect(addFilesBtn, &QPushButton::clicked, this, &MainWindow::onAddFiles);
    connect(addFolderBtn, &QPushButton::clicked, this, &MainWindow::onAddFolder);
    toolRow->addWidget(addFilesBtn);
    toolRow->addWidget(addFolderBtn);
    toolRow->addStretch(1);
    leftLay->addLayout(toolRow);

    taskList_ = new QListWidget();
    taskList_->setSelectionMode(QAbstractItemView::SingleSelection);
    taskList_->setMinimumWidth(0);
    taskList_->setMinimumHeight(40);
    taskList_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    taskList_->setToolTip(ui::tr("选中任务后可在右侧校对歌词时间轴与文本"));
    taskList_->setFrameShape(QFrame::NoFrame);
    taskList_->setFont(QApplication::font());
    connect(taskList_, &QListWidget::itemSelectionChanged, this, [this]() {
        uint64_t id = selectedTaskId();
        if (id) loadTaskIntoEditor(id);
    });
    connect(taskList_, &QListWidget::itemChanged, this, &MainWindow::onTaskItemChanged);
    {
        auto *listWrap = new QVBoxLayout();
        listWrap->setContentsMargins(0, 0, 0, 0);
        // v0.6.2：任务勾选框（开始识别只处理勾选的任务）+ 全选
        auto *selectRow = new QHBoxLayout();
        selectAllCheck_ = new QCheckBox(ui::tr("全选"));
        selectAllCheck_->setObjectName("selectAllTasks");
        selectAllCheck_->setTristate(true);
        selectAllCheck_->setToolTip(ui::tr("全选/取消全选；识别进行中不能改动勾选"));
        // v0.6.3：三态 QCheckBox 的用户点击顺序是 Checked→Unchecked→PartiallyChecked→Checked。
        // 只有点击后变为 Unchecked 才表示取消全选；从 Unchecked→PartiallyChecked 的点击必须按“全选”处理，
        // 否则“取消全选后再点全选”会因 st==PartiallyChecked 被判成取消而毫无变化。
        connect(selectAllCheck_, &QCheckBox::stateChanged, this, [this](int st) { onSelectAllToggled(st != Qt::Unchecked); });
        selectRow->addWidget(selectAllCheck_);
        selectRow->addStretch(1);
        listWrap->addLayout(selectRow);
        listWrap->addWidget(taskList_, 1);
        leftLay->addLayout(listWrap, 1);
    }

    auto *footer = new QFrame();
    footer->setObjectName("queueFooter");
    auto *footLay = new QVBoxLayout(footer);
    footLay->setContentsMargins(10, 2, 10, 10);
    footLay->setSpacing(8);
    auto *progressRow = new QHBoxLayout();
    progressRow->setSpacing(8);
    currentProgress_ = new QProgressBar();
    currentProgress_->setRange(0, 100);
    currentProgress_->setValue(0);
    currentProgress_->setFormat("%p%");
    currentProgress_->setTextVisible(true);
    progressRow->addWidget(currentProgress_, 1);
    footLay->addLayout(progressRow);

    queueSummary_ = new ElidedLabel(ui::tr("0 个任务"));
    queueSummary_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    queueSummary_->setObjectName("muted");
    footLay->addWidget(queueSummary_);

    auto *ctrlOuter = new QWidget();
    auto *ctrlRow = new FlowLayout(ctrlOuter, 6, 6);
    startButton_ = new QPushButton(ui::tr("▶ 开始识别"));
    startButton_->setObjectName("primaryCompact");
    startButton_->setToolTip(ui::tr("开始处理队列。首次识别前请确认已选择本地模型"));
    pauseButton_ = new QPushButton(ui::tr("暂停"));
    pauseButton_->setObjectName("toolButton");
    pauseButton_->setToolTip(ui::tr("暂停：中止当前任务并挂起队列；再次点击继续（当前任务会从头重新识别）"));
    // v0.6.2：新增「停止」（中止当前识别并挂起队列）；「清空」移除（移除按勾选项批量生效）。
    stopButton_ = new QPushButton(ui::tr("停止"));
    stopButton_->setObjectName("toolButton");
    stopButton_->setToolTip(ui::tr("停止：中止当前正在进行的识别并挂起队列（其余勾选任务保持待处理）"));
    auto *removeBtn = new QPushButton(ui::tr("移除勾选"));
    removeBtn->setObjectName("toolButton");
    removeBtn->setToolTip(ui::tr("移除所有已勾选的任务"));
    connect(startButton_, &QPushButton::clicked, this, &MainWindow::onStart);
    connect(pauseButton_, &QPushButton::clicked, this, &MainWindow::onPauseResume);
    connect(stopButton_, &QPushButton::clicked, this, &MainWindow::onStop);
    connect(removeBtn, &QPushButton::clicked, this, &MainWindow::onRemoveTask);
    ctrlRow->addWidget(startButton_);
    ctrlRow->addWidget(pauseButton_);
    ctrlRow->addWidget(stopButton_);
    ctrlRow->addWidget(removeBtn);
    footLay->addWidget(ctrlOuter);

    auto *tip = new QLabel(ui::tr("歌词为 AI 初稿，建议人工校对后再发布。原文件写入歌词前会自动备份（*.bak）。"));
    tip->setWordWrap(true);
    tip->setObjectName("muted");
    footLay->addWidget(tip);
    leftLay->addWidget(footer);

    dockQueue_ = makeDock(ui::tr("任务队列"), QStringLiteral("dockQueue"), queueContent, 1);
    dockQueue_->setMinimumWidth(200);

    // ============================================================
    // 2) 识别参数（放入滚动区以支持任意停靠高度/窄宽度；窄宽度自动由 4 列切为 2 列表单）
    // ============================================================
    settingsBody_ = new QWidget();
    settingsBody_->setObjectName("settingsBody");
    auto *settingsBodyLay = new QVBoxLayout(settingsBody_);
    settingsBodyLay->setContentsMargins(10, 6, 10, 10);
    settingsBodyLay->setSpacing(8);
    settingsBody_->installEventFilter(this);

    engineCombo_ = new AppComboBox();
    for (const auto &e : listEngines()) {
        QString name = QString::fromStdString(e.name);
        if (ui::english()) {
            if (e.id == "whisper.cpp") name = QStringLiteral("whisper.cpp (general)");
            else if (e.id == "sherpa-onnx") name = QStringLiteral("sherpa-onnx (built-in · Chinese-optimised)");
            else if (e.id == "faster-whisper") name = QStringLiteral("faster-whisper / WhisperX (desktop, built-in runtime)");
        }
        engineCombo_->addItem(name, QString::fromStdString(e.id));
    }
    engineCombo_->setToolTip(ui::tr("由你手动选择推理引擎，程序不会自动切换或联网下载"));
    connect(engineCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onEngineChanged);
    engineCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    modelCombo_ = new AppComboBox();
    modelCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    modelCombo_->setMinimumWidth(76);
    modelCombo_->setToolTip(ui::tr("模型来自本地模型目录；可点击右侧按钮导入任意本地模型"));
    // v0.5.0 模型分级（依据《模型.xlsx》：whisper.cpp / faster-whisper 的 tiny·base=轻量级，small·medium=均衡主力，large=高精度；sherpa-onnx 的 SenseVoiceSmall·Paraformer-zh=中文优化）
    tierCombo_ = new AppComboBox();
    tierCombo_->addItem(ui::tr("全部分级"), QStringLiteral("all"));
    tierCombo_->addItem(ui::tr("轻量级"), QStringLiteral("light"));
    tierCombo_->addItem(ui::tr("均衡主力"), QStringLiteral("balanced"));
    tierCombo_->addItem(ui::tr("高精度"), QStringLiteral("high"));
    tierCombo_->addItem(ui::tr("中文优化"), QStringLiteral("chinese"));
    tierCombo_->setToolTip(ui::tr("按模型分级筛选本地模型：轻量级 / 均衡主力 / 高精度 / 中文优化"));
    tierCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    tierCombo_->setMinimumWidth(76);
    connect(tierCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onTierChanged);
    languageCombo_ = new AppComboBox();
    languageCombo_->addItems({"zh", "auto", "en", "yue", "ja", "ko", "fr", "de", "es", "ru"});
    languageCombo_->styleEditable();
    languageCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    languageCombo_->setMinimumWidth(76);
    languageCombo_->setToolTip(ui::tr("auto 为自动检测；也可手动输入 onnx 语言代码"));
    threadsSpin_ = new QSpinBox();
    threadsSpin_->setRange(0, 128);
    threadsSpin_->setSpecialValueText(ui::tr("自动"));
    threadsSpin_->setToolTip(ui::tr("0 = 自动使用全部 CPU 逻辑线程"));
    threadsSpin_->setMinimumHeight(30);
    threadsSpin_->setMinimumWidth(76);
    threadsSpin_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    settingsGrid_ = new QGridLayout();
    settingsGrid_->setContentsMargins(0, 0, 0, 0);
    settingsGrid_->setHorizontalSpacing(8);
    settingsGrid_->setVerticalSpacing(8);
    engineLabel_ = makeFieldLabel(ui::tr("推理引擎"));
    modelLabel_ = makeFieldLabel(ui::tr("本地模型"));
    tierLabel_ = makeFieldLabel(ui::tr("模型分级"));
    languageLabel_ = makeFieldLabel(ui::tr("识别语言"));
    threadsLabel_ = makeFieldLabel(ui::tr("CPU 线程"));
    engineHint_ = new QLabel();
    engineHint_->setObjectName("muted");
    engineHint_->setWordWrap(true);
    engineHint_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    auto *recWidget = new QWidget();
    recWidget->setObjectName("recommendRow");
    recWidget->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto *recRow = new QHBoxLayout(recWidget);
    recRow->setContentsMargins(0, 0, 0, 0);
    recRow->setSpacing(8);
    auto *recTag = new QLabel(ui::tr("设备建议"));
    recTag->setObjectName("recommendPill");
    recTag->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    recommendLabel_ = new QLabel();
    recommendLabel_->setObjectName("muted");
    recommendLabel_->setWordWrap(true);
    recommendLabel_->setMinimumWidth(40);
    recommendLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    recRow->addWidget(recTag, 0, Qt::AlignTop);
    recRow->addWidget(recommendLabel_, 1);
    recommendRow_ = recWidget;
    settingsFormCols_ = 4;
    relayoutSettingsForm();

    // 导出格式行（流式布局：窄窗口自动折行）
    auto *fmtFlowHost = new QWidget();
    fmtFlowHost->setObjectName("thinToolbar");
    auto *fmtRow = new FlowLayout(fmtFlowHost, 12, 6);
    auto *fmtLabel = new QLabel(ui::tr("导出格式"));
    fmtLabel->setObjectName("fieldLabel");
    fmtLabel->setMinimumWidth(60);
    fmtLrc_ = new AppCheckBox("LRC");
    fmtLrc_->setToolTip(ui::tr("LRC：带 [mm:ss.xx] 时间标签的逐行歌词，可再次导入校对（推荐）"));
    fmtSrt_ = new AppCheckBox("SRT");
    fmtSrt_->setToolTip(ui::tr("SRT：视频字幕格式，带序号与起止时间"));
    fmtVtt_ = new AppCheckBox("VTT");
    fmtVtt_->setToolTip(ui::tr("VTT：网页字幕格式 WebVTT"));
    fmtTxt_ = new AppCheckBox("TXT");
    fmtTxt_->setToolTip(ui::tr("TXT：纯文本歌词，无时间标签"));
    fmtRow->addWidget(fmtLabel);
    fmtRow->addWidget(fmtLrc_);
    fmtRow->addWidget(fmtSrt_);
    fmtRow->addWidget(fmtVtt_);
    fmtRow->addWidget(fmtTxt_);
    // v0.5.0：USLT / SYLT 拆分为两个独立选项，默认勾选 SYLT（同步时间轴歌词）
    embedSyltCheck_ = new AppCheckBox(ui::tr("MP3 内嵌同步歌词（SYLT）"));
    embedSyltCheck_->setToolTip(ui::tr("把带时间轴的同步歌词写入 MP3 的 ID3v2 SYLT 标签（默认勾选）；写入后回读校验，失败自动重试最多 3 次"));
    embedSyltCheck_->setChecked(true);
    embedUsltCheck_ = new AppCheckBox(ui::tr("MP3 内嵌纯文本歌词（USLT）"));
    embedUsltCheck_->setToolTip(ui::tr("把不带时间轴的纯文本歌词写入 MP3 的 ID3v2 USLT 标签；与 SYLT 可分别勾选"));
    fmtRow->addWidget(embedSyltCheck_);
    fmtRow->addWidget(embedUsltCheck_);
    auto *fmtHint = new QLabel(ui::tr("格式说明：LRC = 带时间标签歌词（可导入继续校对）；SRT = 视频字幕；VTT = 网页字幕；TXT = 纯文本歌词。"));
    fmtHint->setObjectName("muted");
    fmtHint->setWordWrap(true);

    auto *advFlowHost = new QWidget();
    advFlowHost->setObjectName("thinToolbar");
    auto *advRow = new FlowLayout(advFlowHost, 14, 6);
    backupCheck_ = new AppCheckBox(ui::tr("写入前备份"));
    backupCheck_->setChecked(true);
    backupCheck_->setToolTip(ui::tr("修改 MP3 标签 / 重新识别前，自动把原文件备份为 *.bak"));
    gpuCheck_ = new AppCheckBox(ui::tr("GPU 加速"));
    gpuCheck_->setToolTip(ui::tr("默认勾选。仅 whisper.cpp 在支持 GPU 的构建下生效（其他引擎忽略该项）"));
    gpuCheck_->setChecked(true);
    translateCheck_ = new AppCheckBox(ui::tr("翻译为英文"));
    for (QCheckBox *c : {static_cast<QCheckBox *>(fmtLrc_), static_cast<QCheckBox *>(fmtSrt_), static_cast<QCheckBox *>(fmtVtt_), static_cast<QCheckBox *>(fmtTxt_), static_cast<QCheckBox *>(embedSyltCheck_), static_cast<QCheckBox *>(embedUsltCheck_), static_cast<QCheckBox *>(backupCheck_), static_cast<QCheckBox *>(gpuCheck_), static_cast<QCheckBox *>(translateCheck_)})
        connect(c, &QCheckBox::toggled, this, &MainWindow::syncOptionsToQueue);
    advRow->addWidget(backupCheck_);
    advRow->addWidget(gpuCheck_);
    advRow->addWidget(translateCheck_);
    // v0.6.2：识别参数移入「设置 → 首选项」对话框：左侧分类、右侧页面，控件沿用原对象（改动即时生效）。
    auto *recognizePage = new QWidget();
    auto *recognizePageLay = new QVBoxLayout(recognizePage);
    recognizePageLay->setContentsMargins(0, 0, 0, 0);
    recognizePageLay->setSpacing(8);
    recognizePageLay->addLayout(settingsGrid_);
    recognizePageLay->addStretch(1);
    auto *outputPage = new QWidget();
    auto *outputPageLay = new QVBoxLayout(outputPage);
    outputPageLay->setContentsMargins(0, 0, 0, 0);
    outputPageLay->setSpacing(8);
    outputPageLay->addWidget(fmtFlowHost);
    outputPageLay->addWidget(fmtHint);
    outputPageLay->addStretch(1);
    auto *advancedPage = new QWidget();
    auto *advancedPageLay = new QVBoxLayout(advancedPage);
    advancedPageLay->setContentsMargins(0, 0, 0, 0);
    advancedPageLay->setSpacing(8);
    advancedPageLay->addWidget(advFlowHost);
    advancedPageLay->addStretch(1);
    auto *playerPage = new QWidget();
    auto *playerPageLay = new QGridLayout(playerPage);
    playerPageLay->setContentsMargins(0, 0, 0, 0);
    playerPageLay->setHorizontalSpacing(10);
    playerPageLay->setVerticalSpacing(10);
    auto *seekLabel = makeFieldLabel(ui::tr("快进/快退步长"));
    seekStepSpin_ = new QSpinBox();
    seekStepSpin_->setRange(1, 120);
    seekStepSpin_->setValue(5);
    seekStepSpin_->setSuffix(ui::tr(" 秒"));
    seekStepSpin_->setMinimumWidth(110);
    seekStepSpin_->setToolTip(ui::tr("播放时按一次 ←/→ 快退/快进的秒数"));
    longPressSpeedCheck_ = new AppCheckBox(ui::tr("长按方向键倍速连续快进/快退"));
    longPressSpeedCheck_->setChecked(true);
    longPressSpeedCheck_->setToolTip(ui::tr("按住 ←/→ 约 0.45 秒后，按倍速连续定位（不改变音频音调）"));
    auto *speedLabel = makeFieldLabel(ui::tr("长按倍速"));
    longPressSpeedSpin_ = new QDoubleSpinBox();
    longPressSpeedSpin_->setRange(1.0, 8.0);
    longPressSpeedSpin_->setDecimals(2);
    longPressSpeedSpin_->setSingleStep(0.25);
    longPressSpeedSpin_->setValue(2.0);
    longPressSpeedSpin_->setSuffix(QStringLiteral(" ×"));
    longPressSpeedSpin_->setMinimumWidth(110);
    longPressSpeedSpin_->setToolTip(ui::tr("长按时每一步的定位距离 = 快进/快退步长 × 倍速，每 0.5 秒重复"));
    auto *playerHint = new QLabel(ui::tr("播放时按 ←/→ 快退/快进；按住约 0.45 秒后按「长按倍速」连续快进/快退。输入框聚焦时方向键仍用于移动光标。"));
    playerHint->setObjectName("muted");
    playerHint->setWordWrap(true);
    playerPageLay->addWidget(seekLabel, 0, 0);
    playerPageLay->addWidget(seekStepSpin_, 0, 1);
    playerPageLay->addWidget(longPressSpeedCheck_, 1, 0, 1, 2);
    playerPageLay->addWidget(speedLabel, 2, 0);
    playerPageLay->addWidget(longPressSpeedSpin_, 2, 1);
    playerPageLay->addWidget(playerHint, 3, 0, 1, 2);
    playerPageLay->setColumnStretch(2, 1);
    playerPageLay->setRowStretch(4, 1);
    connect(longPressSpeedCheck_, &QCheckBox::toggled, longPressSpeedSpin_, &QWidget::setEnabled);
    connect(seekStepSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { savePlayerSettings(); });
    connect(longPressSpeedCheck_, &QCheckBox::toggled, this, [this](bool) { savePlayerSettings(); });
    connect(longPressSpeedSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { savePlayerSettings(); });

    // v0.6.3：日志页——「写入本地日志」从设置菜单移入首选项；开启后使用 Debug 级详细日志。
    auto *logPage = new QWidget();
    auto *logPageLay = new QVBoxLayout(logPage);
    logPageLay->setContentsMargins(0, 0, 0, 0);
    logPageLay->setSpacing(10);
    logCheck_ = new AppCheckBox(ui::tr("写入详细本地日志（默认关闭）"));
    logCheck_->setObjectName("logCheck");
    logCheck_->setToolTip(ui::tr("开启后按天写入 EchoLRC-Logs/echolrc-YYYYMMDD.log（仅本机，默认关闭）"));
    connect(logCheck_, &QCheckBox::toggled, this, &MainWindow::onToggleLogging);
    auto *logHint = new QLabel(ui::tr("开启后按天写入 EchoLRC-Logs/echolrc-YYYYMMDD.log（仅保存在本机，默认关闭，最多保留 14 天）。\n"
                                      "详细日志包含：启动环境（版本/Qt/系统/路径/所选模型）、界面操作、任务状态变化、进度、引擎与模型、识别耗时与分段统计、导出文件/错误、Qt 消息、未处理异常与崩溃地址/栈回溯。\n"
                                      "环境变量 ECHOLRC_LOG_LEVEL 可覆盖默认的 Debug 级别（如 info/warn/error）；ECHOLRC_LOG_DIR 可覆盖日志目录。"));
    logHint->setObjectName("muted");
    logHint->setWordWrap(true);
    logHint->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *openLogDirBtn = new QPushButton(ui::tr("打开日志文件夹"));
    openLogDirBtn->setObjectName("toolButton");
    connect(openLogDirBtn, &QPushButton::clicked, this, []() {
        const QString dir = QString::fromStdString(echolrc::defaultLogDirectory());
        if (!dir.isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    logPageLay->addWidget(logCheck_);
    logPageLay->addWidget(logHint);
    logPageLay->addWidget(openLogDirBtn, 0, Qt::AlignLeft);
    logPageLay->addStretch(1);

    prefsPages_ = new QStackedWidget();
    prefsPages_->addWidget(recognizePage);
    prefsPages_->addWidget(outputPage);
    prefsPages_->addWidget(playerPage);
    prefsPages_->addWidget(advancedPage);
    prefsPages_->addWidget(logPage);
    settingsBodyLay->addWidget(prefsPages_, 1);

    auto *settingsScroll = new QScrollArea();
    settingsScroll->setObjectName("settingsScroll");
    settingsScroll->setWidgetResizable(true);
    settingsScroll->setFrameShape(QFrame::NoFrame);
    settingsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    settingsScroll->setWidget(settingsBody_);
    prefsDialog_ = new QDialog(this);
    prefsDialog_->setWindowTitle(ui::tr("首选项"));
    prefsDialog_->setModal(false);
    prefsDialog_->setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    auto *prefsOuter = new QHBoxLayout(prefsDialog_);
    prefsOuter->setContentsMargins(8, 8, 8, 8);
    prefsOuter->setSpacing(8);
    prefsCategoryList_ = new QListWidget(prefsDialog_);
    prefsCategoryList_->setObjectName("prefsCategoryList");
    prefsCategoryList_->setFixedWidth(140);
    prefsCategoryList_->addItems({ui::tr("识别"), ui::tr("导出与内嵌"), ui::tr("播放器"), ui::tr("高级"), ui::tr("日志")});
    connect(prefsCategoryList_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (prefsPages_ && row >= 0) prefsPages_->setCurrentIndex(row);
    });
    prefsOuter->addWidget(prefsCategoryList_);
    prefsOuter->addWidget(settingsScroll, 1);
    prefsDialog_->resize(760, 560);
    prefsCategoryList_->setCurrentRow(0);
    dockSettings_ = nullptr;

    // ============================================================
    // 3) 播放器（紧凑单行工具条：播放、文件名、进度滑块、时间）
    // ============================================================
    auto *transport = new QWidget();
    transport->setObjectName("transportBody");
    auto *trLay = new QHBoxLayout(transport);
    trLay->setContentsMargins(10, 6, 10, 8);
    trLay->setSpacing(8);
    playButton_ = new QPushButton(QStringLiteral("▶"));
    playButton_->setObjectName("playButton");
    playButton_->setToolTip(ui::tr("试听所选任务的音频（本地播放）"));
    connect(playButton_, &QPushButton::clicked, this, &MainWindow::onPlayPause);
    nowPlayingLabel_ = new ElidedLabel(ui::tr("未加载音频"));
    nowPlayingLabel_->setObjectName("nowPlaying");
    nowPlayingLabel_->setMinimumWidth(40);
    nowPlayingLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    nowPlayingLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *seekSlider = new SeekSlider(Qt::Horizontal);
    positionSlider_ = seekSlider;
    positionSlider_->setObjectName("positionSlider");
    positionSlider_->setRange(0, 1000);
    positionSlider_->setSingleStep(10);
    positionSlider_->setPageStep(50);
    positionSlider_->setMinimumWidth(80);
    positionSlider_->setMinimumHeight(24);
    positionSlider_->setFocusPolicy(Qt::NoFocus);
    positionSlider_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    positionSlider_->setToolTip(ui::tr("点击或拖动跳转播放位置；←/→ 快退/快进（步长与长按倍速可在「设置 → 首选项 → 播放器」调整）"));
    seekSlider->onSeek = [this](int value) {
        if (player_ && player_->duration() > 0)
            player_->setPosition(static_cast<qint64>(value) * player_->duration() / 1000);
    };
    auto *clockLabel = new QLabel(QStringLiteral("00:00 / 00:00"));
    clockLabel->setObjectName("clockLabel");
    clockLabel->setMinimumWidth(90);
    clockLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    trLay->addWidget(playButton_);
    trLay->addWidget(nowPlayingLabel_, 1);
    trLay->addWidget(positionSlider_, 4);
    trLay->addWidget(clockLabel);
    dockTransport_ = makeDock(ui::tr("播放器"), QStringLiteral("dockTransport"), transport, 3);
    dockTransport_->setMinimumWidth(210);

    // ============================================================
    // 4) 时间轴
    // ============================================================
    auto *timelineBody = new QWidget();
    timelineBody->setObjectName("timelineBody");
    auto *tlLay = new QVBoxLayout(timelineBody);
    tlLay->setContentsMargins(10, 6, 10, 8);
    tlLay->setSpacing(0);
    timeline_ = new TimelineView();
    timeline_->setDuration(0);
    timeline_->setMinimumHeight(66);
    timeline_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    connect(timeline_, &TimelineView::segmentClicked, this, &MainWindow::onTimelineClicked);
    tlLay->addWidget(timeline_, 1);
    dockTimeline_ = makeDock(ui::tr("时间轴"), QStringLiteral("dockTimeline"), timelineBody, 4);
    dockTimeline_->setMinimumHeight(100);
    dockTimeline_->setToolTip(ui::tr("拖动播放器定位试听 · 点击字幕块选中微调"));

    // ============================================================
    // 5) 歌词与时间轴校对
    // ============================================================
    auto *editorBody = new QWidget();
    editorBody->setObjectName("editorBody");
    auto *editorLay = new QVBoxLayout(editorBody);
    editorLay->setContentsMargins(10, 6, 10, 8);
    editorLay->setSpacing(4);
    {
        auto *infoRow = new QHBoxLayout();
        infoRow->setContentsMargins(0, 0, 0, 0);
        infoRow->setSpacing(8);
        editorTitle_ = new ElidedLabel(ui::tr("歌词与时间轴校对"));
        editorTitle_->setMinimumWidth(56);
        editorTitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        editorTitle_->setObjectName("sectionTitle");
        editorMeta_ = new ElidedLabel(ui::tr("添加音频并识别后在此校对"));
        editorMeta_->setObjectName("editorMetaLabel");
        editorMeta_->setMinimumWidth(40);
        editorMeta_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        infoRow->addWidget(editorTitle_, 2);
        infoRow->addWidget(editorMeta_, 3);
        editorLay->addLayout(infoRow);
    }
    auto *editorTools = new QWidget();
    editorTools->setObjectName("editorToolbar");
    auto *editorBar = new FlowLayout(editorTools, 6, 6);
    editorBar->setContentsMargins(0, 0, 0, 4);
    auto *shiftLabel = new QLabel(ui::tr("整体偏移(秒)"));
    shiftLabel->setObjectName("fieldLabel");
    shiftLabel->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
    shiftLabel->setFixedHeight(28);
    offsetSpin_ = new QDoubleSpinBox();
    offsetSpin_->setRange(-3600.0, 3600.0);
    offsetSpin_->setSingleStep(0.1);
    offsetSpin_->setDecimals(2);
    offsetSpin_->setFixedWidth(84);
    offsetSpin_->setFixedHeight(28);
    offsetSpin_->setButtonSymbols(QAbstractSpinBox::UpDownArrows);
    offsetSpin_->setToolTip(ui::tr("把全部句子的时间轴同时平移；用于校正整体时间漂移"));
    auto makeSmallBtn = [this](const QString &text, const QString &tip) {
        auto *btn = new QPushButton(text);
        btn->setObjectName("smallButton");
        btn->setFixedHeight(28);
        btn->setToolTip(tip);
        return btn;
    };
    auto *shiftBtn = makeSmallBtn(ui::tr("应用偏移"), ui::tr("把全部句子的时间轴按上面的秒数整体平移"));
    connect(shiftBtn, &QPushButton::clicked, this, [this]() { onShift(offsetSpin_->value()); });
    auto *mergeBtn = makeSmallBtn(ui::tr("合并下一句"), ui::tr("把选中句与下一句合并（Ctrl+M）"));
    auto *splitBtn = makeSmallBtn(ui::tr("拆分"), ui::tr("按时间轴选中句的中点拆分为两句（Ctrl+K）"));
    connect(mergeBtn, &QPushButton::clicked, this, &MainWindow::onMerge);
    connect(splitBtn, &QPushButton::clicked, this, &MainWindow::onSplit);
    auto *reexportBtn = makeSmallBtn(ui::tr("重新导出"), ui::tr("按修改后的歌词重新写出当前任务的所有格式"));
    connect(reexportBtn, &QPushButton::clicked, this, &MainWindow::onExportFile);
    // v0.5.0：从当前 MP3 的 ID3v2 读取内嵌歌词（SYLT 优先，其次 USLT）载入校对表格
    auto *importEmbedBtn = makeSmallBtn(ui::tr("导入 MP3 歌词"), ui::tr("读取当前 MP3 内嵌的 ID3v2 歌词（优先 SYLT 同步歌词，其次 USLT 纯文本歌词）并载入校对表格"));
    connect(importEmbedBtn, &QPushButton::clicked, this, &MainWindow::importEmbeddedLyrics);
    editorBar->addWidget(shiftLabel);
    editorBar->addWidget(offsetSpin_);
    editorBar->addWidget(shiftBtn);
    editorBar->addWidget(mergeBtn);
    editorBar->addWidget(splitBtn);
    editorBar->addWidget(reexportBtn);
    editorBar->addWidget(importEmbedBtn);
    editorLay->addWidget(editorTools);

    segmentTable_ = new QTableWidget(0, 4);
    segmentTable_->setHorizontalHeaderLabels({ui::tr("开始"), ui::tr("结束"), ui::tr("时长"), ui::tr("歌词文本")});
    segmentTable_->verticalHeader()->setVisible(false);
    segmentTable_->verticalHeader()->setDefaultSectionSize(34);
    segmentTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    segmentTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    segmentTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    segmentTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    segmentTable_->horizontalHeader()->setHighlightSections(false);
    segmentTable_->horizontalHeader()->setMinimumSectionSize(48);
    segmentTable_->setShowGrid(false);
    segmentTable_->setAlternatingRowColors(true);
    segmentTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    segmentTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    segmentTable_->setFrameShape(QFrame::NoFrame);
    segmentTable_->setMinimumHeight(56);
    segmentTable_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed | QAbstractItemView::SelectedClicked);
    segmentTable_->setToolTip(ui::tr("双击时间或歌词文本即可修改；提交后自动按规范整理（去重叠/修正顺序）"));
    connect(segmentTable_, &QTableWidget::cellChanged, this, &MainWindow::onSegmentCellChanged);
    connect(segmentTable_, &QTableWidget::itemSelectionChanged, this, &MainWindow::onSegmentSelectionChanged);
    editorLay->addWidget(segmentTable_, 1);
    detailLabel_ = new QLabel(ui::tr("暂无结果"));
    detailLabel_->setObjectName("muted");
    detailLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    detailLabel_->setWordWrap(true);
    editorLay->addWidget(detailLabel_);
    dockEditor_ = makeDock(ui::tr("歌词校对"), QStringLiteral("dockEditor"), editorBody, 5);
    dockEditor_->setMinimumHeight(150);

    docks_ = {dockProject_, dockQueue_, dockTransport_, dockTimeline_, dockEditor_};
    applyDefaultDockLayout();

    auto *offline = new QLabel(ui::tr("离线 · 无网络请求"));
    offline->setObjectName("statusText");
    statusBar()->setSizeGripEnabled(false);
    statusBar()->addPermanentWidget(offline);
}

void MainWindow::relayoutSettingsForm() {
    if (!settingsGrid_ || !settingsBody_) return;
    const int w = settingsBody_->width() > 0 ? settingsBody_->width() : settingsBody_->sizeHint().width();
    const int cols = w < 470 ? 2 : 4;
    if (cols == settingsFormCols_ && settingsGrid_->count() > 0) return;
    settingsFormCols_ = cols;
    // v0.5.0：5 组字段 —— 推理引擎 / 本地模型 / 模型分级 / 识别语言 / CPU 线程
    QWidget *labels[] = {engineLabel_, modelLabel_, tierLabel_, languageLabel_, threadsLabel_};
    QWidget *fields[] = {engineCombo_, modelCombo_, tierCombo_, languageCombo_, threadsSpin_};
    for (QWidget *x : {static_cast<QWidget *>(engineLabel_), static_cast<QWidget *>(modelLabel_), static_cast<QWidget *>(tierLabel_), static_cast<QWidget *>(languageLabel_), static_cast<QWidget *>(threadsLabel_), static_cast<QWidget *>(engineCombo_), static_cast<QWidget *>(modelCombo_), static_cast<QWidget *>(tierCombo_), static_cast<QWidget *>(languageCombo_), static_cast<QWidget *>(threadsSpin_), static_cast<QWidget *>(engineHint_), static_cast<QWidget *>(recommendRow_)})
        settingsGrid_->removeWidget(x);
    for (int c = 0; c < 4; ++c) {
        settingsGrid_->setColumnStretch(c, 0);
        settingsGrid_->setColumnMinimumWidth(c, 0);
    }
    if (cols == 4) {
        settingsGrid_->setColumnMinimumWidth(0, 60);
        settingsGrid_->setColumnMinimumWidth(2, 60);
        settingsGrid_->setColumnStretch(1, 3);
        settingsGrid_->setColumnStretch(3, 2);
        settingsGrid_->addWidget(engineLabel_, 0, 0);
        settingsGrid_->addWidget(engineCombo_, 0, 1);
        settingsGrid_->addWidget(modelLabel_, 0, 2);
        settingsGrid_->addWidget(modelCombo_, 0, 3);
        settingsGrid_->addWidget(tierLabel_, 1, 0);
        settingsGrid_->addWidget(tierCombo_, 1, 1);
        settingsGrid_->addWidget(languageLabel_, 1, 2);
        settingsGrid_->addWidget(languageCombo_, 1, 3);
        settingsGrid_->addWidget(threadsLabel_, 2, 0);
        settingsGrid_->addWidget(threadsSpin_, 2, 1);
        settingsGrid_->addWidget(engineHint_, 3, 0, 1, 4);
        settingsGrid_->addWidget(recommendRow_, 4, 0, 1, 4);
        threadsSpin_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    } else {
        settingsGrid_->setColumnMinimumWidth(0, 64);
        settingsGrid_->setColumnStretch(1, 1);
        for (int r = 0; r < 5; ++r) {
            settingsGrid_->addWidget(labels[r], r, 0);
            settingsGrid_->addWidget(fields[r], r, 1);
        }
        settingsGrid_->addWidget(engineHint_, 5, 0, 1, 2);
        settingsGrid_->addWidget(recommendRow_, 6, 0, 1, 2);
        threadsSpin_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    settingsGrid_->invalidate();
    settingsBody_->updateGeometry();
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
    if (watched == settingsBody_ && event->type() == QEvent::Resize) {
        const int cols = settingsBody_->width() < 470 ? 2 : 4;
        if (cols != settingsFormCols_) relayoutSettingsForm();
    }
    // v0.6.2：窗口激活时左右方向键快退/快进（文本输入控件聚焦时不抢占，仍用于移动光标）。
    if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) {
        if (handlePlayerSeekKey(static_cast<QKeyEvent *>(event))) return true;
    }
    if (watched == this && event->type() == QEvent::WindowDeactivate) {
        seekKeyDirection_ = 0;
        stopSeekKeyHold();
    }
    return QMainWindow::eventFilter(watched, event);
}

bool MainWindow::handlePlayerSeekKey(QKeyEvent *event) {
    if (!event) return false;
    const int key = event->key();
    if (key != Qt::Key_Left && key != Qt::Key_Right) return false;
    const bool press = event->type() == QEvent::KeyPress;
    const bool release = event->type() == QEvent::KeyRelease;
    if (!press && !release) return false;
    if (press && (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) return false;
    // 仅在主窗口激活时生效；首选项/模型下载等对话框打开时不抢占方向键。
    if (QWidget *active = QApplication::activeWindow(); active && active != this) return false;
    if (!player_ || player_->duration() <= 0) {
        if (release) { seekKeyDirection_ = 0; stopSeekKeyHold(); }
        return false;
    }
    const QWidget *fw = QApplication::focusWidget();
    if (fw && fw != this && (qobject_cast<const QLineEdit *>(fw) || qobject_cast<const QAbstractSpinBox *>(fw) ||
                             fw->inherits("QTextEdit") || fw->inherits("QPlainTextEdit"))) {
        if (release) { seekKeyDirection_ = 0; stopSeekKeyHold(); }
        return false;
    }
    const int direction = (key == Qt::Key_Right) ? 1 : -1;
    if (release) {
        // 长按结束（忽略 Qt 的 auto-repeat 释放事件）
        if (!event->isAutoRepeat() && seekKeyDirection_ == direction) {
            seekKeyDirection_ = 0;
            stopSeekKeyHold();
        }
        return true;
    }
    if (event->isAutoRepeat()) return true;  // 自己控制长按节奏，避免系统重复过快
    if (seekKeyDirection_ != 0) return true;  // 已按着一个方向键
    seekKeyDirection_ = direction;
    seekKeyAccelerating_ = false;
    seekByDirection(direction, false);
    if (seekHoldTimer_) seekHoldTimer_->start();
    return true;
}

void MainWindow::seekByDirection(int direction, bool accelerated) {
    if (!player_ || player_->duration() <= 0) return;
    const int step = seekStepSpin_ ? seekStepSpin_->value() : 5;
    const double mult = accelerated && longPressSpeedSpin_ ? longPressSpeedSpin_->value() : 1.0;
    const double seconds = static_cast<double>(step) * mult;
    const qint64 target = std::clamp(static_cast<qint64>(player_->position() + static_cast<qint64>(direction * seconds * 1000.0)),
                                       static_cast<qint64>(0), player_->duration());
    player_->setPosition(target);
    logDebug("player", std::string("方向键") + (accelerated ? "长按倍速" : "") + (direction > 0 ? "快进" : "快退") + ": step=" + std::to_string(step) +
                          "s mult=" + std::to_string(mult) + " target=" + std::to_string(target) + "ms duration=" + std::to_string(player_->duration()) + "ms");
    if (accelerated)
        statusBar()->showMessage((direction > 0 ? ui::tr("倍速快进 %1×（每步 %2 秒）") : ui::tr("倍速快退 %1×（每步 %2 秒）"))
                                     .arg(mult, 0, 'f', 2).arg(seconds, 0, 'f', 1), 1800);
    else
        statusBar()->showMessage((direction > 0 ? ui::tr("快进 %1 秒") : ui::tr("快退 %1 秒")).arg(step), 1500);
}

void MainWindow::stopSeekKeyHold() {
    if (seekHoldTimer_) seekHoldTimer_->stop();
    if (seekRepeatTimer_) seekRepeatTimer_->stop();
    if (seekKeyAccelerating_) {
        seekKeyAccelerating_ = false;
        statusBar()->showMessage(ui::tr("已退出倍速快进/快退"), 1500);
    }
}

void MainWindow::savePlayerSettings() {
    Config cfg = loadConfig(defaultConfigPath());
    if (seekStepSpin_) cfg.seekStepSeconds = seekStepSpin_->value();
    if (longPressSpeedCheck_) cfg.longPressSpeed = longPressSpeedCheck_->isChecked();
    if (longPressSpeedSpin_) cfg.longPressSpeedFactor = longPressSpeedSpin_->value();
    saveConfig(defaultConfigPath(), cfg);
}


void MainWindow::applyDefaultDockLayout() {
    if (docks_.isEmpty()) return;
    const bool wasRestoring = restoringLayout_;
    restoringLayout_ = true;
    // 先把浮动窗口收回来、显示全部面板并解除旧的标签组合
    for (QDockWidget *d : docks_) {
        if (!d) continue;
        if (d->isFloating()) d->setFloating(false);
        d->show();
    }
    for (QDockWidget *d : docks_) removeDockWidget(d);

    // 左列：项目目录（上） + 任务队列（下）上下分栏
    addDockWidget(Qt::LeftDockWidgetArea, dockProject_);
    splitDockWidget(dockProject_, dockQueue_, Qt::Vertical);
    // 右列（v0.6.2）：时间轴 / 歌词校对 / 播放器（默认播放器在最底端；识别参数已移入首选项）
    addDockWidget(Qt::RightDockWidgetArea, dockTimeline_);
    splitDockWidget(dockTimeline_, dockEditor_, Qt::Vertical);
    splitDockWidget(dockEditor_, dockTransport_, Qt::Vertical);
    for (QDockWidget *d : docks_) {
        if (d) d->show();
    }
    restoringLayout_ = wasRestoring;
    syncPanelActions();
}

void MainWindow::applyDefaultLayoutSizes() {
    if (docks_.isEmpty()) return;
    // 只在面板处于停靠状态时设置尺寸（浮动的面板不参与 resizeDocks）
    bool allDocked = true;
    for (QDockWidget *d : docks_) if (!d || d->isFloating()) { allDocked = false; break; }
    if (!allDocked) { dockSizesPending_ = false; return; }
    const int mb = menuBar() ? menuBar()->sizeHint().height() : 0;
    const int sb = statusBar() ? statusBar()->sizeHint().height() : 0;
    // 可用高度（QMainWindow 内容区）扣除菜单栏、状态栏与 3 条分隔线；绝不让请求高度超过可用空间，
    // 否则 QMainWindow 会在空间不足时把最后一个面板自动折叠隐藏（曾导致默认布局看不到歌词校对面板）。
    const int avail = std::max(420, height() - mb - sb - 10);
    int w = width();
    bool narrow = w < 1080;
    // 左列宽：常规 335px；窄窗口（<1080）缩为 280px；极窄 (<940) 为 250px
    int leftW = w >= 1080 ? 335 : (w >= 940 ? 280 : 250);
    const int rightW = std::max(480, w - leftW - 5);
    resizeDocks({dockProject_, dockQueue_, dockTransport_, dockTimeline_, dockEditor_},
                {leftW, leftW, rightW, rightW, rightW}, Qt::Horizontal);
    // 右列垂直分配（v0.6.2）：时间轴、歌词校对占上方，播放器固定在右侧最底端
    const int hTransport = std::clamp(static_cast<int>(avail * 0.085), 56, 84);
    const int hTimeline = std::clamp(static_cast<int>(avail * 0.22), 110, 190);
    const int hEditor = std::max(110, avail - hTransport - hTimeline - 12);
    resizeDocks({dockTimeline_, dockEditor_, dockTransport_},
                {hTimeline, hEditor, hTransport}, Qt::Vertical);
    // 左列：项目目录约 38%，任务队列约 62%（多留空间给队列）
    const int hProject = std::clamp(static_cast<int>(avail * 0.38), 120, 360);
    resizeDocks({dockProject_, dockQueue_}, {hProject, std::max(140, avail - hProject - 5)}, Qt::Vertical);
    dockSizesPending_ = false;
    (void)narrow;
}

void MainWindow::onDocksChanged() {
    syncPanelActions();
    scheduleSaveLayout();
}

void MainWindow::scheduleSaveLayout() {
    if (restoringLayout_ || !layoutSaveTimer_) return;
    layoutSaveTimer_->start();
}

void MainWindow::addAudioPaths(const QStringList &files) {
    int added = 0;
    for (const QString &f : files) {
        std::string err;
        if (queue_.addFile(f.toUtf8().toStdString(), &err)) { ++added; logInfo("gui", "添加音频成功: " + f.toStdString()); }
        else { logWarn("gui", "添加音频失败: " + f.toStdString() + " 原因: " + err); statusBar()->showMessage(QString::fromStdString(err), 5000); }
    }
    logInfo("gui", "用户添加音频完成: 请求=" + std::to_string(files.size()) + " 成功=" + std::to_string(added));
    if (added > 0) statusBar()->showMessage(ui::tr("已添加 %1 个音频文件（勾选后点击「开始识别」）").arg(added), 4000);
    applySnapshot(queue_.snapshot());
}

void MainWindow::addFolderPath(const QString &dir) {
    if (dir.isEmpty()) return;
    auto files = queue_.addFolder(dir.toUtf8().toStdString(), true);
    if (files.empty()) {
        statusBar()->showMessage(ui::tr("该文件夹内没有支持的音频文件（MP3/WAV/FLAC/M4A）"), 5000);
        return;
    }
    statusBar()->showMessage(ui::tr("已从文件夹添加 %1 个音频文件（勾选后点击「开始识别」）").arg(files.size()), 4000);
    logInfo("gui", "用户添加文件夹: " + dir.toStdString() + " 音频数=" + std::to_string(files.size()));
    applySnapshot(queue_.snapshot());
}

bool MainWindow::panelVisible(int index) const {
    if (index < 0 || index >= docks_.size()) return false;
    QDockWidget *d = docks_[index];
    return d && !d->isHidden();
}

void MainWindow::onPanelToggle(int index, bool visible) {
    if (index < 0 || index >= docks_.size()) return;
    QDockWidget *d = docks_[index];
    if (!d) return;
    if (visible) {
        d->show();
        d->raise();
    } else {
        d->hide();
    }
    syncPanelActions();
    scheduleSaveLayout();
}

int MainWindow::visibleMask() const {
    int mask = 0;
    for (int i = 0; i < docks_.size(); ++i) if (panelVisible(i)) mask |= (1 << i);
    return mask;
}

void MainWindow::syncPanelActions() {
    QAction *acts[5] = {panelActionProject_, panelActionQueue_, panelActionTransport_, panelActionTimeline_, panelActionEditor_};
    for (int i = 0; i < 5; ++i) {
        if (acts[i]) {
            const QSignalBlocker b(acts[i]);
            acts[i]->setChecked(panelVisible(i));
        }
    }
}

void MainWindow::resetLayout() {
    if (docks_.isEmpty()) return;
    applyDefaultDockLayout();
    dockSizesPending_ = true;
    QTimer::singleShot(80, this, [this]() {
        if (!dockSizesPending_) return;
        applyDefaultLayoutSizes();
        scheduleSaveLayout();
        statusBar()->showMessage(ui::tr("当前布局已恢复为默认"), 3000);
    });
}

void MainWindow::saveLayoutState() {
    if (restoringLayout_ || docks_.isEmpty()) return;
    const std::unique_ptr<QSettings> _settings(ui::appSettings());
    QSettings &settings = *_settings;
    settings.setValue(QStringLiteral("ui/dockState_v062"), saveState(1));
    settings.setValue(QStringLiteral("ui/dockGeometry"), saveGeometry());
    settings.setValue(QStringLiteral("ui/panelVisible"), visibleMask());
    settings.remove(QStringLiteral("ui/mainSizes"));
    settings.remove(QStringLiteral("ui/rightSizes"));
}

void MainWindow::restoreLayoutState() {
    if (docks_.isEmpty()) return;
    restoringLayout_ = true;
    const std::unique_ptr<QSettings> _settings(ui::appSettings());
    QSettings &settings = *_settings;
    bool restored = false;
    const QByteArray st = settings.value(QStringLiteral("ui/dockState_v062")).toByteArray();
    if (!st.isEmpty()) restored = restoreState(st, 1);
    if (!st.isEmpty() && !restored) {
        // 旧版本保存的是 QSplitter 尺寸，不能直接迁移到 QDockWidget 布局：忽略并回到默认布局
        restoreGeometry(settings.value(QStringLiteral("ui/dockGeometry")).toByteArray());
    }
    const QString envMask = qEnvironmentVariable("ECHOLRC_UI_PANELS");
    if (!envMask.isEmpty()) {
        const int mask = envMask.toInt();
        for (int i = 0; i < docks_.size(); ++i) docks_[i]->setVisible(mask & (1 << i));
        restored = false;
    }
    // 说明：旧版（0.4.0 及以前）用 ui/panelVisible 位掩码 + QSplitter 尺寸保存布局；新版（0.4.1 起）用 ui/dockState（QMainWindow::saveState）
    // 保存完全自由的停靠/浮动/标签化布局。若迁移旧位掩码（只有 5 位，第 6 位歌词校对为 0）会把歌词校对面板误隐藏，
    // 因此没有 ui/dockState 时一律使用默认布局（全部面板可见），不再读取旧位掩码。
    if (!envMask.isEmpty() || !restored) {
        dockSizesPending_ = true;
        applyDefaultLayoutSizesPending();
    } else {
        dockSizesPending_ = false;
    }
    restoringLayout_ = false;
    syncPanelActions();
}

void MainWindow::applyDefaultLayoutSizesPending() {
    // 等 QMainWindow 完成首轮布局与显示后再调整，否则会被初始均分布局覆盖
    QTimer::singleShot(80, this, [this]() {
        if (dockSizesPending_) applyDefaultLayoutSizes();
    });
}

void MainWindow::showEvent(QShowEvent *event) {
    QMainWindow::showEvent(event);
    if (dockSizesPending_) {
        QTimer::singleShot(80, this, [this]() {
            if (dockSizesPending_) applyDefaultLayoutSizes();
        });
    }
}


void MainWindow::applyConfigToUi() {
    const std::string cfgPath = defaultConfigPath();
    Config cfg = loadConfig(cfgPath);
    // 若没有配置文件则采用空配置的默认值
    int idx = engineCombo_->findData(QString::fromStdString(cfg.engine));
    if (idx >= 0) engineCombo_->setCurrentIndex(idx);
    languageCombo_->setCurrentText(QString::fromStdString(cfg.language.empty() ? "auto" : cfg.language));
    threadsSpin_->setValue(cfg.threads);
    if (seekStepSpin_) seekStepSpin_->setValue(cfg.seekStepSeconds);
    if (longPressSpeedCheck_) longPressSpeedCheck_->setChecked(cfg.longPressSpeed);
    if (longPressSpeedSpin_) longPressSpeedSpin_->setValue(cfg.longPressSpeedFactor);
    if (logCheck_) { const QSignalBlocker lb(logCheck_); logCheck_->setChecked(cfg.logging); }
    fmtLrc_->setChecked(std::find(cfg.formats.begin(), cfg.formats.end(), "lrc") != cfg.formats.end());
    fmtSrt_->setChecked(std::find(cfg.formats.begin(), cfg.formats.end(), "srt") != cfg.formats.end());
    fmtVtt_->setChecked(std::find(cfg.formats.begin(), cfg.formats.end(), "vtt") != cfg.formats.end());
    fmtTxt_->setChecked(std::find(cfg.formats.begin(), cfg.formats.end(), "txt") != cfg.formats.end());
    embedSyltCheck_->setChecked(cfg.embedSylt);
    embedUsltCheck_->setChecked(cfg.embedUslt);
    backupCheck_->setChecked(cfg.backup);
    gpuCheck_->setChecked(cfg.useGpu);
    translateCheck_->setChecked(cfg.translate);
    refreshModels();
    onEngineChanged();
}

std::string MainWindow::modelsDir() const {
    // 优先使用模型目录内已有模型的目录（Tiny 内置模型包）
    std::vector<std::string> candidates;
#ifdef Q_OS_WIN
    candidates.push_back((QCoreApplication::applicationDirPath() + "/models").toStdString());
    candidates.push_back((QCoreApplication::applicationDirPath() + "/resources/models").toStdString());
    candidates.push_back((QCoreApplication::applicationDirPath() + "/../share/echolrc/models").toStdString());
#else
    candidates.push_back((QCoreApplication::applicationDirPath() + "/models").toStdString());
    candidates.push_back("/usr/share/echolrc/models");
    candidates.push_back("/usr/local/share/echolrc/models");
#endif
    candidates.push_back((QDir::currentPath() + "/resources/models").toStdString());
    candidates.push_back((QDir::currentPath() + "/models").toStdString());
    const std::string configDir = fs::u8path(defaultConfigPath()).parent_path().u8string() + "/models";
    candidates.push_back(configDir);
    for (const auto &c : candidates) {
        std::error_code ec;
        if (fs::exists(fs::u8path(c), ec) && !scanModels(c).empty()) return c;
    }
    std::error_code ec;
    fs::create_directories(fs::u8path(configDir), ec);
    return configDir;
}

void MainWindow::refreshModels() { rebuildModelCombo(true); }

std::string MainWindow::defaultModelPath() const { return modelCombo_->currentData().toString().toStdString(); }

Engine MainWindow::selectedEngine() const { return parseEngine(engineCombo_->currentData().toString().toStdString()); }

// 仅保留与当前推理引擎兼容且符合「模型分级」筛选的模型。
// v0.5.0：不再把 ggml-tiny（whisper.cpp 模型）错误地保留在 sherpa-onnx / faster-whisper 引擎下导致运行时报错。
void MainWindow::rebuildModelCombo(bool keepSelection) {
    const std::string prev = keepSelection ? defaultModelPath() : std::string();
    const std::string eng = engineId(selectedEngine());
    const QString tierFilter = tierCombo_ ? tierCombo_->currentData().toString() : QStringLiteral("all");
    modelCombo_->blockSignals(true);
    modelCombo_->clear();
    const auto models = scanModelLibraries(defaultBundledModelsDir());
    int chosen = -1, first = -1;
    for (const auto &m : models) {
        if (m.family != eng) continue;                    // 按引擎过滤：whisper.cpp / sherpa-onnx / faster-whisper
        if (tierFilter != QLatin1String("all") && tierFilter != QString::fromStdString(m.tier)) continue;  // 按分级过滤
        const QString path = QString::fromStdString(m.path);
        const QString label = QString::fromStdString(m.fileName + "  ·  " + (ui::english() ? tierLabelEn(m.tier) : tierLabel(m.tier)) + "  ·  " +
                                                       QString::number(m.bytes / 1024.0 / 1024.0, 'f', 0).toStdString() + " MB");
        modelCombo_->addItem(label, path);
        const int row = modelCombo_->count() - 1;
        modelCombo_->setItemData(row, QString::fromStdString(m.note), Qt::ToolTipRole);
        if (first < 0) first = row;
        if (!prev.empty() && m.path == prev) chosen = row;
        const std::string low = [&] { std::string x = m.fileName; std::transform(x.begin(), x.end(), x.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); }); return x; }();
        if (chosen < 0) {
            if (eng == "whisper.cpp" && low.find("tiny") != std::string::npos) chosen = row;
            else if (eng == "sherpa-onnx" && (low.find("sense") != std::string::npos || low.find("paraformer") != std::string::npos)) chosen = row;
            else if (eng == "faster-whisper" && low.find("base") != std::string::npos) chosen = row;
            else if (eng == "qwen3-asr" && low.find("q8_0") != std::string::npos) chosen = row;
        }
    }
    if (modelCombo_->count() == 0) {
        QString msg;
        if (eng == "sherpa-onnx")
            msg = ui::tr("（没有适用于 sherpa-onnx 的模型：请导入 SenseVoiceSmall / Paraformer-zh，需含 model.onnx 或 model.int8.onnx + tokens.txt）");
        else if (eng == "faster-whisper")
            msg = ui::tr("（没有适用于 faster-whisper 的模型：请导入含 model.bin 的 CTranslate2 模型目录）");
        else if (eng == "qwen3-asr")
            msg = ui::tr("（没有 Qwen3-ASR 模型：需要 Qwen3-ASR-0.6B-*.gguf（transcribe.cpp 格式）与同目录的 silero-vad-v6.2-F32.gguf）");
        else
            msg = ui::tr("（没有适用于 whisper.cpp 的模型：请点击“导入模型…”选择 ggml-*.bin 或模型包 ZIP）");
        modelCombo_->addItem(msg, QString());
    } else {
        modelCombo_->setCurrentIndex(chosen >= 0 ? chosen : first);
    }
    modelCombo_->blockSignals(false);
}

bool MainWindow::selectedModelCompatible() const {
    const std::string p = defaultModelPath();
    if (p.empty()) return false;
    return classifyModel(p).family == engineId(selectedEngine());
}

// 根据当前引擎与分级列表选择默认模型：whisper → tiny 优先；sherpa → SenseVoice/Paraformer；faster-whisper → base 优先
QString MainWindow::defaultModelForEngine(Engine eng) const {
    QString first;
    for (int i = 0; i < modelCombo_->count(); ++i) {
        const std::string p = modelCombo_->itemData(i).toString().toStdString();
        if (p.empty()) continue;
        if (first.isEmpty()) first = QString::fromStdString(p);
        std::string low = p;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (eng == Engine::WhisperCpp && low.find("tiny") != std::string::npos) return QString::fromStdString(p);
        if (eng == Engine::SherpaOnnx && (low.find("sense") != std::string::npos || low.find("paraformer") != std::string::npos)) return QString::fromStdString(p);
        if (eng == Engine::FasterWhisper && low.find("base") != std::string::npos) return QString::fromStdString(p);
        if (eng == Engine::Qwen3Asr && low.find("q8_0") != std::string::npos) return QString::fromStdString(p);
    }
    return first;
}

void MainWindow::onTierChanged() {
    rebuildModelCombo(true);
    // 若当前引擎没有符合所选分级的模型，给出提示
    onEngineChanged();
}

void MainWindow::onEngineChanged() {
    rebuildModelCombo(false);  // 切换引擎：模型下拉框仅保留该引擎兼容模型，并自动选择默认模型
    Engine eng = selectedEngine();
    QString hint;
    for (const auto &e : listEngines()) {
        if (e.id == engineId(eng)) {
            hint = ui::english() ? engineDescriptionEn(e.id) : QString::fromStdString(e.description);
            if (!e.available && !e.unavailableReason.empty()) hint += "\n⚠ " + (ui::english() ? unavailableReasonEn(e.id) : QString::fromStdString(e.unavailableReason));
        }
    }
    if (defaultModelPath().empty()) {
        if (eng == Engine::SherpaOnnx)
            hint += ui::tr("\n⚠ 未找到 sherpa-onnx 模型：请用「文件 → 导入解压后的模型文件夹…」导入 SenseVoiceSmall / Paraformer-zh（需包含 model.onnx 或 model.int8.onnx 与 tokens.txt）。");
        else if (eng == Engine::FasterWhisper)
            hint += ui::tr("\n⚠ 未找到 faster-whisper 模型：请导入包含 model.bin 的 CTranslate2 模型目录。");
        else if (eng == Engine::Qwen3Asr)
            hint += ui::tr("\n⚠ 未找到 Qwen3-ASR 模型：需要 Qwen3-ASR-0.6B-Q8_0.gguf（桌面）/ Q4_K_M（移动）以及 silero-vad-v6.2-F32.gguf。");
        else
            hint += ui::tr("\n⚠ 尚未有可用的 whisper.cpp 模型：请点击“导入模型…”选择本地 ggml-*.bin 模型。");
    }
    engineHint_->setText(hint);
    auto rec = recommendForDevice();
    recommendLabel_->setText(ui::english() ? recommendationEn() : QString::fromStdString(rec.tierHint));
    syncOptionsToQueue();
}

void MainWindow::syncOptionsToQueue() {
    QueueOptions o;
    o.engine = engineCombo_->currentData().toString().toStdString();
    o.modelPath = defaultModelPath();
    o.language = languageCombo_->currentText().trimmed().toStdString();
    if (o.language.empty()) o.language = "auto";
    o.threads = threadsSpin_->value();
    o.embedSylt = embedSyltCheck_->isChecked();
    o.embedUslt = embedUsltCheck_->isChecked();
    o.embedMp3 = o.embedSylt || o.embedUslt;
    o.backup = backupCheck_->isChecked();
    // v0.5.0：降噪 / 响度归一化已从桌面界面移除，对转文字无益，固定关闭
    o.denoise = false;
    o.normalizeLoudness = false;
    o.useGpu = gpuCheck_->isChecked();
    o.translate = translateCheck_->isChecked();
    o.formats.clear();
    if (fmtLrc_->isChecked()) o.formats.push_back("lrc");
    if (fmtSrt_->isChecked()) o.formats.push_back("srt");
    if (fmtVtt_->isChecked()) o.formats.push_back("vtt");
    if (fmtTxt_->isChecked()) o.formats.push_back("txt");
    if (o.formats.empty()) {
        o.formats = {"lrc"};
    }
    o.ffmpegPath = findFfmpeg();
    queue_.setOptions(o);
}

void MainWindow::saveCurrentConfig() {
    Config cfg = loadConfig(defaultConfigPath());
    cfg.engine = engineCombo_ ? engineCombo_->currentData().toString().toStdString() : cfg.engine;
    cfg.language = languageCombo_ ? languageCombo_->currentText().trimmed().toStdString() : cfg.language;
    cfg.threads = threadsSpin_ ? threadsSpin_->value() : cfg.threads;
    cfg.embedSylt = embedSyltCheck_ && embedSyltCheck_->isChecked();
    cfg.embedUslt = embedUsltCheck_ && embedUsltCheck_->isChecked();
    cfg.embedMp3 = cfg.embedSylt || cfg.embedUslt;
    cfg.backup = backupCheck_ && backupCheck_->isChecked();
    cfg.denoise = false;
    cfg.normalizeLoudness = false;
    cfg.useGpu = gpuCheck_ && gpuCheck_->isChecked();
    cfg.translate = translateCheck_ && translateCheck_->isChecked();
    if (seekStepSpin_) cfg.seekStepSeconds = seekStepSpin_->value();
    if (longPressSpeedCheck_) cfg.longPressSpeed = longPressSpeedCheck_->isChecked();
    if (longPressSpeedSpin_) cfg.longPressSpeedFactor = longPressSpeedSpin_->value();
    if (logCheck_) cfg.logging = logCheck_->isChecked();
    cfg.formats.clear();
    if (fmtLrc_ && fmtLrc_->isChecked()) cfg.formats.push_back("lrc");
    if (fmtSrt_ && fmtSrt_->isChecked()) cfg.formats.push_back("srt");
    if (fmtVtt_ && fmtVtt_->isChecked()) cfg.formats.push_back("vtt");
    if (fmtTxt_ && fmtTxt_->isChecked()) cfg.formats.push_back("txt");
    saveConfig(defaultConfigPath(), cfg);
    const std::unique_ptr<QSettings> _settings(ui::appSettings());
    QSettings &settings = *_settings;
    settings.setValue(QStringLiteral("ui/language"), ui::english() ? QStringLiteral("en") : QStringLiteral("zh"));
    settings.setValue(QStringLiteral("ui/theme"), uiTheme_);
}

void MainWindow::applyTheme(const QString &theme) {
    uiTheme_ = theme;
    if (theme == QLatin1String("auto")) {
        const QColor w = QApplication::palette().color(QPalette::Window);
        ui::setDark(w.lightness() < 128);
    } else {
        ui::setDark(theme != QLatin1String("light"));
    }
    QApplication::setPalette(ui::palette());
    qApp->setStyleSheet(ui::styleSheet());
    const std::unique_ptr<QSettings> _settings(ui::appSettings());
    QSettings &settings = *_settings;
    settings.setValue(QStringLiteral("ui/theme"), uiTheme_);
    if (timeline_) timeline_->update();
    for (QWidget *w : QApplication::allWidgets()) {
        if (w->objectName() == QLatin1String("playButton")) w->update();
    }
}

void MainWindow::onToggleLogging(bool enabled) {
    Config cfg = loadConfig(defaultConfigPath());
    cfg.logging = enabled;
    std::string err;
    if (!saveConfig(defaultConfigPath(), cfg, &err)) {
        QMessageBox::warning(this, ui::english() ? QStringLiteral("Settings") : QStringLiteral("设置"), QString::fromStdString(err));
        if (logCheck_) { const QSignalBlocker b(logCheck_); logCheck_->setChecked(!enabled); }
        return;
    }
    if (enabled) {
        if (openDefaultLog("gui").empty()) {
            statusBar()->showMessage(ui::english() ? QStringLiteral("Could not open the log folder: ") + QString::fromStdString(Logger::instance().lastError())
                                                    : QStringLiteral("无法打开日志目录：") + QString::fromStdString(Logger::instance().lastError()), 6000);
            cfg.logging = false;
            saveConfig(defaultConfigPath(), cfg);
            if (logCheck_) { const QSignalBlocker b(logCheck_); logCheck_->setChecked(false); }
            return;
        }
        if (qEnvironmentVariableIsEmpty("ECHOLRC_LOG_LEVEL")) Logger::instance().setLevel(echolrc::LogLevel::Debug);
        logInfo("gui", "本地详细日志已由用户在「首选项 → 日志」开启；level=" + std::string(logLevelName(Logger::instance().level())) + " file=" + Logger::instance().filePath());
        logRuntimeSummary(QStringLiteral("logging-enabled"));
        statusBar()->showMessage(ui::english() ? QStringLiteral("Local logging enabled: ") + QString::fromStdString(Logger::instance().filePath())
                                                : QStringLiteral("已开启本地日志：") + QString::fromStdString(Logger::instance().filePath()), 6000);
    } else {
        logInfo("gui", "本地日志已由用户在「首选项 → 日志」关闭；file=" + Logger::instance().filePath());
        Logger::instance().close();
        statusBar()->showMessage(ui::english() ? QStringLiteral("Local logging disabled") : QStringLiteral("已关闭本地日志"), 4000);
    }
}

void MainWindow::logRuntimeSummary(const QString &trigger) {
    if (!Logger::instance().isOpen()) return;
    logInfo("gui", "===== EchoLRC 运行环境 [" + trigger.toStdString() + "] =====");
    const QString head = QStringLiteral("version=%1 qt=%2 os=%3 kernel=%4 arch=%5 pid=%6")
                             .arg(QString::fromLatin1(kVersion), QString::fromLatin1(qVersion()), QSysInfo::prettyProductName(),
                                  QSysInfo::kernelVersion(), QSysInfo::currentCpuArchitecture())
                             .arg(QCoreApplication::applicationPid());
    logInfo("gui", head.toStdString());
    logInfo("gui", "exe=" + QCoreApplication::applicationFilePath().toStdString() + " cwd=" + QDir::currentPath().toStdString() +
                       " config=" + defaultConfigPath() + " log=" + Logger::instance().filePath());
    logInfo("gui", "modelsDir=" + modelsDir() + " bundledModelsDir=" + defaultBundledModelsDir() + " userModelsDir=" + defaultUserModelsDir());
    QStringList formats;
    for (AppCheckBox *c : {fmtLrc_, fmtSrt_, fmtVtt_, fmtTxt_}) if (c && c->isChecked()) {
        if (c == fmtLrc_) formats << QStringLiteral("lrc"); else if (c == fmtSrt_) formats << QStringLiteral("srt");
        else if (c == fmtVtt_) formats << QStringLiteral("vtt"); else formats << QStringLiteral("txt");
    }
    const QString eng = engineCombo_ ? engineCombo_->currentData().toString() : QString();
    const QString lang = languageCombo_ ? languageCombo_->currentText() : QString();
    const QString cfgline = QStringLiteral("engine=%1 model=%2 language=%3 threads=%4 gpu=%5 translate=%6 formats=%7 formatsCount=%8 logLevel=%9")
                                .arg(eng, QString::fromStdString(defaultModelPath()), lang)
                                .arg(threadsSpin_ ? threadsSpin_->value() : 0)
                                .arg(gpuCheck_ && gpuCheck_->isChecked() ? 1 : 0)
                                .arg(translateCheck_ && translateCheck_->isChecked() ? 1 : 0)
                                .arg(formats.join(QLatin1Char(',')), QString::number(formats.size()))
                                .arg(QString::fromLatin1(logLevelName(Logger::instance().level())));
    logInfo("gui", cfgline.toStdString());
    logInfo("gui", QStringLiteral("player: seekStep=%1s longPressSpeed=%2 factor=%3")
                       .arg(seekStepSpin_ ? seekStepSpin_->value() : 5)
                       .arg(longPressSpeedCheck_ && longPressSpeedCheck_->isChecked() ? 1 : 0)
                       .arg(QString::number(longPressSpeedSpin_ ? longPressSpeedSpin_->value() : 2.0, 'f', 2)).toStdString());
    logInfo("gui", QStringLiteral("queue: total=%1 pending=%2 active=%3 done=%4 failed=%5")
                       .arg(lastSnapshot_.total).arg(lastSnapshot_.pending).arg(lastSnapshot_.active)
                       .arg(lastSnapshot_.completed).arg(lastSnapshot_.failed).toStdString());
}

void MainWindow::setUiLanguage(const QString &lang) {
    const bool en = (lang == QLatin1String("en"));
    if (en == ui::english()) return;
    // 保存当前识别参数（语言切换会重建界面控件）
    saveCurrentConfig();
    ui::setEnglish(en);
    const std::unique_ptr<QSettings> _settings(ui::appSettings());
    QSettings &settings = *_settings;
    settings.setValue(QStringLiteral("ui/language"), en ? QStringLiteral("en") : QStringLiteral("zh"));
    rebuildUiForLanguage();
    statusBar()->showMessage(ui::english() ? QStringLiteral("Interface language switched to English")
                                           : QStringLiteral("界面语言已切换为简体中文"), 3000);
}

void MainWindow::rebuildUiForLanguage() {
    // 停掉播放（控件将被重建）
    if (player_) player_->stop();
    playingPath_.clear();
    // 保存旧界面用户选择的状态
    const std::string oldModel = modelCombo_ ? modelCombo_->currentData().toString().toStdString() : std::string();
    const int oldThreads = threadsSpin_ ? threadsSpin_->value() : 0;
    const int oldLangIdx = languageCombo_ ? languageCombo_->currentIndex() : 0;
    const int oldEngineIdx = engineCombo_ ? engineCombo_->currentIndex() : 0;
    const int oldTaskRow = taskList_ ? taskList_->currentRow() : -1;
    // 保存布局与面板显隐到 QSettings，重建后恢复
    saveLayoutState();
    const QByteArray oldGeometry = saveGeometry();
    // v0.6.2：销毁旧的首选项对话框（其内部持有原设置控件），随后重建
    if (prefsDialog_) { prefsDialog_->hide(); prefsDialog_->deleteLater(); prefsDialog_ = nullptr; prefsPages_ = nullptr; prefsCategoryList_ = nullptr; }
    // 拆除旧的停靠工具窗口（此时菜单尚在，先清空菜单中引用旧 dock 的动作）
    menuBar()->clear();
    for (QDockWidget *d : docks_) {
        if (!d) continue;
        removeDockWidget(d);
        d->setParent(nullptr);
        d->deleteLater();
    }
    docks_.clear();
    dockProject_ = dockQueue_ = dockTransport_ = dockTimeline_ = dockEditor_ = nullptr; dockSettings_ = nullptr;
    stopButton_ = nullptr; selectAllCheck_ = nullptr;
    projectPanel_ = nullptr;  // widget 随 dock 一并销毁
    settingsBody_ = nullptr; queueContent_ = nullptr; editorBody_ = nullptr;
    settingsGrid_ = nullptr; engineLabel_ = modelLabel_ = tierLabel_ = languageLabel_ = threadsLabel_ = recommendRow_ = nullptr;
    settingsFormCols_ = 0; dockSizesPending_ = true;
    panelActionProject_ = panelActionQueue_ = panelActionSettings_ = panelActionTransport_ = panelActionTimeline_ = panelActionEditor_ = nullptr;
    panelActionResetLayout_ = nullptr;
    taskList_ = nullptr; queueSummary_ = nullptr; nowPlayingLabel_ = nullptr; playButton_ = nullptr;
    startButton_ = nullptr; pauseButton_ = nullptr; currentProgress_ = nullptr; positionSlider_ = nullptr;
    engineCombo_ = nullptr; modelCombo_ = nullptr; tierCombo_ = nullptr; languageCombo_ = nullptr; threadsSpin_ = nullptr;
    offsetSpin_ = nullptr; fmtLrc_ = nullptr; fmtSrt_ = nullptr; fmtVtt_ = nullptr; fmtTxt_ = nullptr;
    embedSyltCheck_ = nullptr; embedUsltCheck_ = nullptr; backupCheck_ = nullptr;
    gpuCheck_ = nullptr; translateCheck_ = nullptr;
    seekStepSpin_ = nullptr; longPressSpeedCheck_ = nullptr; longPressSpeedSpin_ = nullptr; logCheck_ = nullptr;
    timeline_ = nullptr; segmentTable_ = nullptr; editorTitle_ = nullptr; editorMeta_ = nullptr;
    detailLabel_ = nullptr; engineHint_ = nullptr; recommendLabel_ = nullptr; queueSummary_ = nullptr;
    currentTaskId_ = 0; lastSnapshot_ = QueueSnapshot{};
    buildUi();
    buildMenu();
    // 恢复识别参数与模型
    {
        Config cfg = loadConfig(defaultConfigPath());
        const int idx = engineCombo_->findData(QString::fromStdString(cfg.engine));
        if (idx >= 0) engineCombo_->setCurrentIndex(idx);
        languageCombo_->setCurrentText(QString::fromStdString(cfg.language.empty() ? "auto" : cfg.language));
        threadsSpin_->setValue(cfg.threads);
    if (seekStepSpin_) seekStepSpin_->setValue(cfg.seekStepSeconds);
    if (longPressSpeedCheck_) longPressSpeedCheck_->setChecked(cfg.longPressSpeed);
    if (longPressSpeedSpin_) longPressSpeedSpin_->setValue(cfg.longPressSpeedFactor);
    if (logCheck_) { const QSignalBlocker lb(logCheck_); logCheck_->setChecked(cfg.logging); }
        fmtLrc_->setChecked(std::find(cfg.formats.begin(), cfg.formats.end(), "lrc") != cfg.formats.end());
        fmtSrt_->setChecked(std::find(cfg.formats.begin(), cfg.formats.end(), "srt") != cfg.formats.end());
        fmtVtt_->setChecked(std::find(cfg.formats.begin(), cfg.formats.end(), "vtt") != cfg.formats.end());
        fmtTxt_->setChecked(std::find(cfg.formats.begin(), cfg.formats.end(), "txt") != cfg.formats.end());
        embedSyltCheck_->setChecked(cfg.embedSylt); embedUsltCheck_->setChecked(cfg.embedUslt);
        backupCheck_->setChecked(cfg.backup);
        gpuCheck_->setChecked(cfg.useGpu); translateCheck_->setChecked(cfg.translate);
        refreshModels();
        if (!oldModel.empty()) { const int mi = modelCombo_->findData(QString::fromStdString(oldModel)); if (mi >= 0) modelCombo_->setCurrentIndex(mi); }
        if (oldThreads >= 0) threadsSpin_->setValue(oldThreads);
        if (oldLangIdx >= 0 && oldLangIdx < languageCombo_->count() && cfg.language.empty()) languageCombo_->setCurrentIndex(oldLangIdx);
        if (oldEngineIdx >= 0 && oldEngineIdx < engineCombo_->count()) engineCombo_->setCurrentIndex(oldEngineIdx);
        onEngineChanged();
    }
    (void)oldTaskRow;
    if (!oldGeometry.isEmpty()) restoreGeometry(oldGeometry);
    restoreLayoutState();
    applySnapshot(queue_.snapshot());
    if (taskList_->count() > 0) taskList_->setCurrentRow(0);
    detailLabel_->setText(ui::tr("暂无结果"));
    syncOptionsToQueue();
    if (timeline_) timeline_->update();
}

void MainWindow::onAddFiles() {
    const QStringList files = QFileDialog::getOpenFileNames(this, ui::tr("选择音频文件"), QDir::homePath(),
                                                             ui::tr("音频文件 (*.mp3 *.wav *.flac *.m4a)"));
    if (files.isEmpty()) return;
    addAudioPaths(files);
}

void MainWindow::onAddFolder() {
    const QString dir = QFileDialog::getExistingDirectory(this, ui::tr("选择音频文件夹"), QDir::homePath());
    if (dir.isEmpty()) return;
    addFolderPath(dir);
}

void MainWindow::onStart() {
    syncOptionsToQueue();
    {
        const auto s0 = queue_.snapshot();
        logInfo("gui", "用户点击「开始识别」: total=" + std::to_string(s0.total) + " pending=" + std::to_string(s0.pending) +
                           " active=" + std::to_string(s0.active) + " running=" + (s0.running ? "1" : "0") + " paused=" + (s0.paused ? "1" : "0") +
                           " engine=" + engineCombo_->currentData().toString().toStdString() + " model=" + defaultModelPath());
    }
    if (defaultModelPath().empty() || !selectedModelCompatible()) {
        logWarn("gui", "开始识别被拒绝：没有与所选引擎匹配的模型");
        const Engine eng = selectedEngine();
        QString detail;
        if (eng == Engine::SherpaOnnx)
            detail = ui::tr("当前引擎 sherpa-onnx 没有可用模型。\n请通过「文件 → 导入解压后的模型文件夹…」导入 SenseVoiceSmall / Paraformer-zh（需含 model.onnx 或 model.int8.onnx + tokens.txt）；whisper.cpp 的 ggml 模型不能用于该引擎。");
        else if (eng == Engine::FasterWhisper)
            detail = ui::tr("当前引擎 faster-whisper 没有可用模型。\n请导入含 model.bin 的 CTranslate2 模型目录；whisper.cpp 的 ggml 模型不能用于该引擎。");
        else
            detail = ui::tr("还没有可用模型。\n请点击“导入模型…”选择本地 whisper.cpp ggml-*.bin 模型（程序不会联网下载）。");
        QMessageBox::information(this, ui::tr("需要与引擎匹配的本地模型"), detail);
        return;
    }
    // v0.6.2：只处理已勾选的任务；已勾选的失败/取消任务自动重新排队
    for (const auto &t : queue_.snapshot().tasks) {
        if (!t.checked) continue;
        if (t.state == TaskState::Failed || t.state == TaskState::Cancelled) queue_.retryTask(t.id);
    }
    const auto snap2 = queue_.snapshot();
    int checkedReady = 0;
    for (const auto &t : snap2.tasks)
        if (t.checked && t.state == TaskState::Pending) ++checkedReady;
    if (checkedReady == 0 && snap2.active == 0) {
        statusBar()->showMessage(ui::tr("没有勾选的待处理或失败任务：请先勾选任务，再点击「开始识别」"), 4000);
        applySnapshot(snap2);
        return;
    }
    queue_.setOptions([&]() {
        QueueOptions o = queue_.options();
        o.force = true;
        return o;
    }());
    queue_.resume();
    queue_.start();
    logInfo("gui", "队列 start/resume 已调用: 待处理已勾选=" + std::to_string(checkedReady));
    applySnapshot(queue_.snapshot());
}

void MainWindow::autoStartAfterAdd() {
    // v0.5.0：导入/拖入/项目树加入音频后自动开始识别（不再需要手动点“开始识别”）
    syncOptionsToQueue();
    const auto snap = queue_.snapshot();
    if (snap.pending == 0 || snap.paused) return;
    if (defaultModelPath().empty() || !selectedModelCompatible()) {
        statusBar()->showMessage(ui::tr("已加入队列。当前没有与所选引擎匹配的模型，请先导入模型，再点击“开始识别”"), 6000);
        return;
    }
    queue_.setOptions([&]() {
        QueueOptions o = queue_.options();
        o.force = true;
        return o;
    }());
    queue_.start();
    statusBar()->showMessage(ui::tr("已加入队列并自动开始识别…"), 3000);
}

void MainWindow::onPauseResume() {
    auto snap = queue_.snapshot();
    logInfo("gui", std::string("用户点击「") + (snap.paused ? "继续" : "暂停") + "」: active=" + std::to_string(snap.active) + " pending=" + std::to_string(snap.pending) + " paused=" + (snap.paused ? "1" : "0"));
    if (snap.paused) queue_.resume();
    else queue_.pause();
    applySnapshot(queue_.snapshot());
}


void MainWindow::onStop() {
    // v0.6.2：「停止」= 挂起队列并取消当前正在进行的识别；其余勾选的待处理任务保持待处理。
    const auto snap = queue_.snapshot();
    if (snap.active <= 0) return;
    logInfo("gui", "用户点击「停止」: active=" + std::to_string(snap.active) + " pending=" + std::to_string(snap.pending));
    queue_.pause();
    queue_.cancelActive();
    applySnapshot(queue_.snapshot());
    statusBar()->showMessage(ui::tr("已停止当前识别；可重新勾选任务后点击「开始识别」"), 5000);
}

void MainWindow::onSelectAllToggled(bool all) {
    const auto snap = queue_.snapshot();
    logInfo("gui", std::string("全选复选框触发: ") + (all ? "全选" : "取消全选") + " active=" + std::to_string(snap.active));
    if (snap.active > 0) {
        statusBar()->showMessage(ui::tr("识别进行中，不能修改任务勾选；可先暂停或停止"), 4000);
        applySnapshot(snap);
        return;
    }
    queue_.setAllChecked(all);
    applySnapshot(queue_.snapshot());
}

void MainWindow::onTaskItemChanged(QListWidgetItem *item) {
    if (!item) return;
    const auto snap = queue_.snapshot();
    if (snap.active > 0) {
        statusBar()->showMessage(ui::tr("识别进行中，不能修改任务勾选；可先暂停或停止"), 4000);
        QTimer::singleShot(0, this, [this]() { applySnapshot(queue_.snapshot()); });
        return;
    }
    const uint64_t id = item->data(Qt::UserRole).toULongLong();
    const bool checked = item->checkState() == Qt::Checked;
    logInfo("gui", "任务勾选变更: task=" + std::to_string(id) + " checked=" + (checked ? "1" : "0"));
    if (!queue_.setTaskChecked(id, checked)) {
        QTimer::singleShot(0, this, [this]() { applySnapshot(queue_.snapshot()); });
        return;
    }
    // 不要在 itemChanged 信号里同步 clear() 列表；推迟到事件循环下一拍刷新。
    QTimer::singleShot(0, this, [this]() { applySnapshot(queue_.snapshot()); });
}

void MainWindow::onPreferences() {
    if (!prefsDialog_) return;
    logInfo("gui", "用户打开「首选项」对话框");
    const auto snap = queue_.snapshot();
    if (prefsPages_) prefsPages_->setEnabled(snap.active <= 0);
    prefsDialog_->show();
    prefsDialog_->raise();
    prefsDialog_->activateWindow();
}

void MainWindow::onModelDownloads() {
    QDialog dlg(this);
    dlg.setWindowTitle(ui::tr("模型下载与说明"));
    dlg.resize(820, 620);
    auto *lay = new QVBoxLayout(&dlg);
    auto *browser = new QTextBrowser(&dlg);
    browser->setOpenExternalLinks(true);
    browser->setHtml(QStringLiteral(R"HTML(
<h2>EchoLRC 本地模型下载</h2>
<p>EchoLRC 完全离线，本身不联网下载模型；以下为官方/推荐的本地模型来源。点击链接会用系统浏览器打开，下载后请通过「设置 → 导入模型…」或直接把文件放到模型目录。</p>
<h3>1. 内置首选：Qwen3-ASR-0.6B（transcribe.cpp GGUF）</h3>
<p>简体中文+标点、30 语种自动检测；<b>没有原生时间戳</b>，EchoLRC 用 Silero VAD 做句级分段估算时间。<b>必须同时下载 silero-vad-v6.2-F32.gguf 并放在同一目录。</b></p>
<ul>
<li><a href="https://huggingface.co/handy-computer/Qwen3-ASR-0.6B-gguf/resolve/main/Qwen3-ASR-0.6B-Q8_0.gguf">Qwen3-ASR-0.6B-Q8_0.gguf — 桌面端内置推荐（约 850 MB，精度最高）</a></li>
<li><a href="https://huggingface.co/handy-computer/Qwen3-ASR-0.6B-gguf/resolve/main/Qwen3-ASR-0.6B-Q4_K_M.gguf">Qwen3-ASR-0.6B-Q4_K_M.gguf — 移动端/低配推荐（约 590 MB，体积更小）</a></li>
<li><a href="https://huggingface.co/handy-computer/Qwen3-ASR-0.6B-gguf">模型仓库页面（含 Q6_K / Q5_K_M / Q8_0 / F16 等全部量化版本）</a></li>
<li><a href="https://huggingface.co/handy-computer/silero-vad-v6.2-gguf/resolve/main/silero-vad-v6.2-F32.gguf">silero-vad-v6.2-F32.gguf — Qwen3-ASR 必需的 VAD 分段模型（约 1.2 MB）</a></li>
<li><a href="https://huggingface.co/Qwen/Qwen3-ASR-0.6B">Qwen3-ASR-0.6B 上游原始模型（Alibaba Qwen，Apache-2.0；原始权重需另行转换，不是 transcribe.cpp GGUF）</a></li>
</ul>
<p>模型目录示例：<code>%LOCALAPPDATA%\EchoLRC\models\</code> 或安装目录下的 <code>models\</code>（Windows）；Android 会从 APK 内置自动复制 Q4_K_M 到应用私有 models 目录，也可在「导入模型」中手动导入。</p>
<h3>2. whisper.cpp GGUF（可选回退，自带逐句/词时间戳）</h3>
<ul>
<li><a href="https://huggingface.co/ggerganov/whisper.cpp">ggerganov/whisper.cpp — ggml-*.bin 模型仓库（tiny / base / small / medium / large-v3-turbo 等）</a></li>
<li>推荐：<code>ggml-tiny-q5_1.bin</code>（约 31 MB，随安装包内置作为回退）；<code>ggml-small</code>/<code>medium</code> 精度更高但更慢更大。Windows 0.5.2+ whisper.cpp 支持 Vulkan GPU（需勾选 GPU 加速）。</li>
</ul>
<h3>3. sherpa-onnx（可选）</h3>
<ul>
<li><a href="https://github.com/k2-fsa/sherpa-onnx/releases">k2-fsa/sherpa-onnx Releases — SenseVoiceSmall / Paraformer / Whisper ONNX 等离线模型与说明</a></li>
<li>需导入完整模型目录（含 model.onnx 或 model.int8.onnx + tokens.txt 等）。</li>
</ul>
<h3>4. faster-whisper / CTranslate2（桌面可选）</h3>
<ul>
<li><a href="https://huggingface.co/Systran">Systran Hugging Face 模型库 — faster-whisper 的 CTranslate2 模型目录（含 model.bin、config.json 等）</a></li>
<li>在「文件 → 导入解压后的模型文件夹…」导入整个目录；需要安装包内嵌的 faster-whisper 运行环境（Windows 正式安装包已内置）。</li>
</ul>
<h3>模型选择建议</h3>
<ul>
<li>中文高精度首选 Qwen3-ASR-0.6B Q8_0（桌面）/ Q4_K_M（移动）；时间轴为 VAD 句级估算，可在时间轴/校对表调整。</li>
<li>需要逐词级时间戳或翻译，选 whisper.cpp 系列。</li>
<li>所有模型均只保存在本机；应用不上传音频/文本，也不含任何自动下载逻辑。</li>
</ul>
)HTML"));
    lay->addWidget(browser, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    lay->addWidget(buttons);
    dlg.exec();
}

void MainWindow::onClear() {
    queue_.clear(true);
    currentTaskId_ = 0;
    lastSnapshot_ = {};
    refreshTaskList(lastSnapshot_);
    refreshEditor();
    currentProgress_->setValue(0);
    detailLabel_->setText(ui::tr("暂无结果"));
    statusBar()->showMessage(ui::tr("任务队列已清空"), 3000);
}

void MainWindow::onRemoveTask() {
    // v0.6.2：移除对所有已勾选任务生效（多选）；不再需要单独的「清空」按钮。
    const auto before = queue_.snapshot();
    logInfo("gui", "用户点击「移除勾选」");
    int removed = 0, blocked = 0;
    for (const auto &t : before.tasks) {
        if (!t.checked) continue;
        if (t.exporting) { ++blocked; continue; }
        if (queue_.removeTask(t.id)) ++removed;
    }
    const auto after = queue_.snapshot();
    bool currentStillThere = false;
    for (const auto &t : after.tasks) if (t.id == currentTaskId_) currentStillThere = true;
    if (!currentStillThere) currentTaskId_ = 0;
    applySnapshot(after);
    if (!currentStillThere) refreshEditor();
    logInfo("gui", "移除勾选完成: removed=" + std::to_string(removed) + " blocked=" + std::to_string(blocked));
    if (removed == 0)
        statusBar()->showMessage(blocked ? ui::tr("勾选的任务正在提交产物，暂时不能移除") : ui::tr("没有勾选可移除的任务"), 4000);
    else
        statusBar()->showMessage(ui::tr("已移除勾选的 %1 个任务").arg(removed), 4000);
}

void MainWindow::onImportModel() {
    QFileDialog dlg(this, ui::tr("选择本地模型 / Release 模型包"), QDir::homePath(),
                    ui::tr("模型 / 模型包 (*.zip *.bin *.onnx *.gguf);;模型包 ZIP (*.zip);;模型文件 (*.bin *.onnx *.gguf);;所有文件 (*)"));
    dlg.setFileMode(QFileDialog::ExistingFiles);
    if (dlg.exec() != QDialog::Accepted) return;
    const QStringList files = dlg.selectedFiles();
    logInfo("gui", "用户选择导入模型文件: count=" + std::to_string(files.size()) + " first=" + (files.isEmpty() ? std::string() : files.first().toStdString()));
    const QString targetDir = QString::fromStdString(echolrc::defaultUserModelsDir());
    QApplication::setOverrideCursor(Qt::WaitCursor);
    auto progress = new QProgressDialog(ui::tr("正在导入模型，请稍候…"), QString(), 0, 0, this);
    progress->setWindowModality(Qt::WindowModal);
    progress->setCancelButton(nullptr);
    progress->setMinimumDuration(0);
    progress->show();
    QApplication::processEvents();
    auto finishProgress = [&]() {
        progress->close();
        progress->deleteLater();
        QApplication::restoreOverrideCursor();
    };
    int importedCount = 0;
    QString lastZip;
    ModelInfo last;
    for (const QString &f : files) {
        std::string err;
        const QString lower = f.toLower();
        if (lower.endsWith(QStringLiteral(".zip"))) {
            // Release 模型包：一键解压到用户可写模型库（%LOCALAPPDATA%\EchoLRC\models 等），不覆盖已有模型
            std::vector<ModelInfo> imported;
            const bool ok = importModelPack(f.toUtf8().toStdString(), targetDir.toStdString(), &imported, &err);
            finishProgress();
            if (!ok) {
                QMessageBox::warning(this, ui::tr("导入模型包失败"), QString::fromStdString(err));
                return;
            }
            importedCount += static_cast<int>(imported.size());
            lastZip = f;
        } else if (!importModel(f.toUtf8().toStdString(), targetDir.toStdString(), &last, &err)) {
            finishProgress();
            QMessageBox::warning(this, ui::tr("导入模型失败"), QString::fromStdString(err));
            return;
        }
    }
    if (importedCount == 0 && lastZip.isEmpty()) finishProgress();
    refreshModels();
    // 导入后自动选中最匹配的模型
    if (!lastZip.isEmpty()) {
        const QString autoPath = defaultModelForEngine(selectedEngine());
        const int idx = autoPath.isEmpty() ? -1 : modelCombo_->findData(autoPath);
        if (idx >= 0) modelCombo_->setCurrentIndex(idx);
        onEngineChanged();
        QMessageBox::information(this, ui::tr("模型包已导入"),
                                 ui::english()
                                     ? QString::fromStdString("Extracted to the local model library:\n" + targetDir.toStdString() +
                                                              "\n\n" + std::to_string(importedCount) + " model entries found; a model suitable for the current engine was selected automatically.\nReady for fully offline use — no further import needed.")
                                     : QString::fromStdString("已解压到本地模型库：\n" + targetDir.toStdString() +
                                                              "\n\n共识别到 " + std::to_string(importedCount) +
                                                              " 个模型条目，已自动选择适合当前引擎的模型。\n之后可完全离线使用，无需再导入。"));
    } else if (last.fileName.size() > 0) {
        QMessageBox::information(this, ui::tr("模型已导入"),
                                 ui::english()
                                     ? QString::fromStdString("Imported " + last.fileName + "\nTier: " + tierLabelEn(last.tier) +
                                                              "\n\nThe model is stored locally only; the program never goes online.")
                                     : QString::fromStdString("已导入 " + last.fileName + "\n分级：" + tierLabel(last.tier) + "（" +
                                                              tierLabelEn(last.tier) + "）\n" + last.note +
                                                              "\n\n模型仅保存在本地目录，程序不会联网。"));
    }
}

// 直接下载的上游原始格式（faster-whisper 多文件目录、sherpa-onnx 解压后的模型目录）一键导入。
// 按目录内容放置到用户模型库（faster-whisper/<名> 或 sherpa/<名>），已有同名目录则跳过，不覆盖。
void MainWindow::onImportModelFolder() {
    const QString dir = QFileDialog::getExistingDirectory(this, ui::tr("选择解压/下载后的模型文件夹（含 model.bin 或 tokens.txt / *-encoder.onnx）"), QDir::homePath());
    if (dir.isEmpty()) return;
    const QFileInfo fi(dir);
    logInfo("gui", "用户选择导入模型文件夹: " + dir.toStdString());
    const QString srcName = fi.fileName();
    const QString targetRoot = QString::fromStdString(echolrc::defaultUserModelsDir());
    std::error_code ec;
    const fs::path src = fs::u8path(dir.toUtf8().toStdString());
    const bool isFaster = fs::is_regular_file(src / "model.bin", ec);
    const bool isSherpa = fs::is_regular_file(src / "tokens.txt", ec) || fs::exists(src / "base-encoder.onnx", ec) ||
                          fs::exists(src / "base-encoder.int8.onnx", ec);
    const bool isWhisperDir = fs::exists(src / "ggml-tiny-q5_1.bin", ec) || fs::exists(src / "ggml-tiny.bin", ec) || fs::exists(src / "ggml-base.bin", ec);
    fs::path base = fs::u8path(targetRoot.toUtf8().toStdString());
    fs::path target;
    if (isFaster) target = base / "faster-whisper" / fs::u8path(srcName.toStdString());
    else if (isSherpa) target = base / "sherpa" / fs::u8path(srcName.toStdString());
    else if (isWhisperDir) target = base;  // 散落的 ggml 文件直接落入模型库根
    else {
        QMessageBox::warning(this, ui::tr("无法识别的模型文件夹"),
                             ui::tr("该文件夹既不含 faster-whisper 的 model.bin，也不含 sherpa-onnx 的 tokens.txt / *-encoder.onnx 或 ggml-*.bin。\n请选择正确的模型目录。"));
        return;
    }
    if (isWhisperDir) {
        // 该目录可能包含多个 ggml-*.bin，逐个导入（同名不覆盖）
        QApplication::setOverrideCursor(Qt::WaitCursor);
        for (const auto &p : {"ggml-tiny-q5_1.bin", "ggml-tiny.bin", "ggml-base.bin", "ggml-small.bin", "ggml-medium.bin", "ggml-large-v3-turbo-q5_0.bin", "ggml-large-v2.bin", "ggml-large-v3.bin"}) {
            std::error_code e2;
            fs::path f = src / p;
            if (!fs::is_regular_file(f, e2)) continue;
            fs::path dst = base / f.filename();
            if (!fs::exists(dst, e2)) fs::copy_file(f, dst, e2);
        }
        QApplication::restoreOverrideCursor();
    } else {
        if (fs::exists(target, ec)) {
            QMessageBox::information(this, ui::tr("模型已存在"),
                                     (ui::english()
                                          ? QString::fromStdString("The destination already exists — no need to import again:\n" + target.u8string() +
                                                                   "\n\nTo update it, delete that folder in your file manager and try again.")
                                          : QString::fromStdString("目标目录已存在，无需重复导入：\n" + target.u8string() +
                                                                   "\n\n若需更新，请先在资源管理器中删除该目录后重试。")));
            return;
        }
        QApplication::setOverrideCursor(Qt::WaitCursor);
        fs::create_directories(target.parent_path(), ec);
        fs::copy(src, target, fs::copy_options::recursive, ec);
        QApplication::restoreOverrideCursor();
        if (ec) {
            QMessageBox::warning(this, ui::tr("导入模型文件夹失败"), QString::fromStdString(ec.message()));
            return;
        }
    }
    refreshModels();
    if (!isWhisperDir) {
        const QString autoPath = defaultModelForEngine(selectedEngine());
        const int idx = autoPath.isEmpty() ? -1 : modelCombo_->findData(autoPath);
        if (idx >= 0) modelCombo_->setCurrentIndex(idx);
        onEngineChanged();
    }
    QMessageBox::information(this, ui::tr("模型文件夹已导入"),
                             ui::english()
                                 ? QString::fromStdString("Imported into the user model library:\n" + targetRoot.toStdString() + "\n\nYou can select it in the model drop-down now.")
                                 : QString::fromStdString("已导入到用户模型库：\n" + targetRoot.toStdString() + "\n\n可立即在本地模型下拉框中选择使用。"));
}

uint64_t MainWindow::selectedTaskId() const {
    auto *item = taskList_->currentItem();
    if (!item) return 0;
    return item->data(Qt::UserRole).toULongLong();
}

void MainWindow::refreshTaskList(const QueueSnapshot &snap) {
    const uint64_t selected = selectedTaskId();
    taskList_->blockSignals(true);
    taskList_->clear();
    for (const auto &t : snap.tasks) {
        const QString name = QString::fromStdString(fs::u8path(t.inputPath).filename().u8string());
        QString line1 = name;
        QString line2 = statusText(t.state) + QStringLiteral(" · ") + QString::fromStdString(t.message);
        if (t.state == TaskState::Running) line2 += QStringLiteral("  %1%").arg(t.progress);
        if (t.state == TaskState::Done) line2 = ui::tr("已完成 · %1 句 · 点击校对").arg(t.segments.size());
        auto *item = new QListWidgetItem(QStringLiteral("%1\n%2").arg(line1, line2));
        item->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(t.id));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(t.checked ? Qt::Checked : Qt::Unchecked);
        item->setSizeHint(QSize(10, 58));
        if (!t.warning.empty()) item->setToolTip(QString::fromStdString(t.warning));
        if (t.state == TaskState::Done) item->setForeground(ui::color(ui::Tone::SuccessText));
        else if (t.state == TaskState::Failed) item->setForeground(ui::color(ui::Tone::Danger));
        else if (t.state == TaskState::Running) item->setForeground(ui::color(ui::Tone::PillText));
        taskList_->addItem(item);
        if (t.id == selected) taskList_->setCurrentItem(item);
    }
    taskList_->blockSignals(false);
    int checkedAll = 0, checkedReady = 0;
    for (const auto &t : snap.tasks) {
        if (!t.checked) continue;
        ++checkedAll;
        if (t.state == TaskState::Pending || t.state == TaskState::Failed || t.state == TaskState::Cancelled) ++checkedReady;
    }
    // v0.6.3：以真实任务状态为准——active>0 表示存在 TaskState::Running 任务。
    // QueueSnapshot.running 已同步修正为同一含义；worker 线程空闲存活不再算忙碌。
    const bool busy = snap.active > 0;
    if (selectAllCheck_) {
        const QSignalBlocker b(selectAllCheck_);
        selectAllCheck_->setTristate(true);
        selectAllCheck_->setCheckState(snap.total == 0 || checkedAll == 0 ? Qt::Unchecked
                                      : (checkedAll == snap.total ? Qt::Checked : Qt::PartiallyChecked));
        selectAllCheck_->setEnabled(!busy && snap.total > 0);
    }
    if (stopButton_) stopButton_->setEnabled(busy);
    if (prefsPages_) prefsPages_->setEnabled(!busy);
    queueSummary_->setText(ui::tr("%1 个任务 · 已勾选 %2 · 完成 %3 · 失败 %4").arg(snap.total).arg(checkedAll).arg(snap.completed).arg(snap.failed));
    startButton_->setEnabled(snap.active > 0 || checkedReady > 0);
    startButton_->setText(snap.failed > 0 ? ui::tr("▶ 开始识别 / 重试失败") : ui::tr("▶ 开始识别"));
    startButton_->setToolTip(ui::tr("只识别/重试已勾选的任务"));
    pauseButton_->setText(snap.paused ? ui::tr("继续") : ui::tr("暂停"));
    pauseButton_->setEnabled(snap.paused || snap.active > 0);
}

void MainWindow::applySnapshot(const QueueSnapshot &snap) {
    const QueueSnapshot prev = lastSnapshot_;
    lastSnapshot_ = snap;
    if (Logger::instance().isOpen()) {
        // 记录队列状态迁移与进度，配合 TaskQueue 日志可还原整个识别过程。
        for (const auto &t : snap.tasks) {
            const TaskItem *p = nullptr;
            for (const auto &q : prev.tasks) if (q.id == t.id) { p = &q; break; }
            if (!p || p->state != t.state || p->progress != t.progress || p->checked != t.checked || p->message != t.message) {
                logDebug("queue.ui", "task=" + std::to_string(t.id) + " state=" + std::to_string(int(t.state)) + " progress=" + std::to_string(t.progress) +
                                      " checked=" + (t.checked ? "1" : "0") + " msg=" + t.message + (t.error.empty() ? "" : " err=" + t.error));
            }
        }
        if (prev.active != snap.active || prev.pending != snap.pending || prev.completed != snap.completed || prev.failed != snap.failed || prev.paused != snap.paused || prev.running != snap.running)
            logDebug("queue.ui", "snapshot: total=" + std::to_string(snap.total) + " pending=" + std::to_string(snap.pending) + " active=" + std::to_string(snap.active) +
                                  " done=" + std::to_string(snap.completed) + " failed=" + std::to_string(snap.failed) + " paused=" + (snap.paused ? "1" : "0") + " running=" + (snap.running ? "1" : "0"));
    }
    refreshTaskList(snap);
    if (snap.active > 0) {
        int progress = 0;
        QString msg;
        for (const auto &t : snap.tasks) {
            if (t.state == TaskState::Running) {
                progress = t.progress;
                msg = QString::fromStdString(t.message);
                break;
            }
        }
        currentProgress_->setValue(progress);
    } else if (snap.total > 0 && snap.pending == 0) {
        currentProgress_->setValue(100);
    }
    // v0.5.0 性能优化：仅当当前任务状态/句数/时长/错误信息发生实质变化时才重建编辑器。
    // 此前每个进度 tick 都会调用 loadTaskIntoEditor → 重建整张歌词表格（数百上千行），导致明显卡顿。
    if (currentTaskId_ != 0) {
        auto findTask = [](const QueueSnapshot &s, uint64_t id) -> const TaskItem * {
            for (const auto &t : s.tasks) if (t.id == id) return &t;
            return nullptr;
        };
        const TaskItem *now = findTask(snap, currentTaskId_);
        const TaskItem *before = findTask(prev, currentTaskId_);
        if (now) {
            bool reload = (before == nullptr) || before->state != now->state ||
                          before->segments.size() != now->segments.size() ||
                          std::fabs(before->duration - now->duration) > 1e-9 || before->error != now->error;
            if (reload) loadTaskIntoEditor(currentTaskId_);
        }
    }
}

void MainWindow::loadTaskIntoEditor(uint64_t id) {
    TaskItem item;
    bool found = false;
    for (const auto &t : lastSnapshot_.tasks) {
        if (t.id == id) {
            item = t;
            found = true;
            break;
        }
    }
    if (!found) {
        const auto snap = queue_.snapshot();
        lastSnapshot_ = snap;
        for (const auto &t : snap.tasks) {
            if (t.id == id) {
                item = t;
                found = true;
                break;
            }
        }
    }
    if (!found) return;
    currentTaskId_ = id;
    loadingEditor_ = true;
    editorTitle_->setText(QString::fromStdString(fs::u8path(item.inputPath).filename().u8string()));
    if (item.state == TaskState::Done) {
        editorMeta_->setText(ui::tr("%1 句 · 时长 %2 · 双击单元格可校对").arg(item.segments.size()).arg(formatTime(item.duration)));
    } else {
        editorMeta_->setText(QStringLiteral("%1 · %2").arg(statusText(item.state), QString::fromStdString(item.message)));
    }
    nowPlayingLabel_->setText(QString::fromStdString(fs::u8path(item.inputPath).filename().u8string()));
    timeline_->setDuration(item.duration);
    timeline_->setSegments(item.segments);
    refreshEditorTable(item.segments);
    detailLabel_->setText(item.state == TaskState::Done
                              ? ui::tr("输出：%1").arg(QString::fromStdString([&]() {
                                    QStringList list;
                                    for (const auto &f : item.outputFiles) list << QString::fromStdString(f);
                                    return list.join("\n").toStdString();
                                }()))
                              : QString::fromStdString(item.error.empty() ? item.message : item.error));
    loadingEditor_ = false;
    // 若正在播放另一个文件，切换时停止
    if (playingPath_ != QString::fromStdString(item.inputPath)) {
        player_->stop();
        playingPath_.clear();
    }
}

void MainWindow::refreshEditor() {
    if (currentTaskId_ == 0) {
        loadingEditor_ = true;
        segmentTable_->setRowCount(0);
        loadingEditor_ = false;
        timeline_->setSegments({});
        timeline_->setDuration(0);
        editorTitle_->setText(ui::tr("歌词与时间轴校对"));
        editorMeta_->setText(ui::tr("添加音频并识别后在此校对"));
        nowPlayingLabel_->setText(ui::tr("未加载音频"));
        nowPlayingLabel_->setToolTip(QString());
        positionSlider_->setValue(0);
        return;
    }
    // 从当前快照取出最新内容
    for (const auto &t : lastSnapshot_.tasks) {
        if (t.id == currentTaskId_) {
            loadTaskIntoEditor(currentTaskId_);
            break;
        }
    }
}

void MainWindow::refreshEditorTable(const std::vector<Segment> &segments) {
    const bool wasLoading = loadingEditor_;
    loadingEditor_ = true;
    {
        const QSignalBlocker blocker(segmentTable_);
        segmentTable_->setUpdatesEnabled(false);
        segmentTable_->setRowCount(static_cast<int>(segments.size()));
        for (int i = 0; i < static_cast<int>(segments.size()); ++i) {
            const auto &s = segments[static_cast<std::size_t>(i)];
            auto *startItem = new QTableWidgetItem(formatTime(s.start));
            auto *endItem = new QTableWidgetItem(formatTime(s.end));
            auto *durItem = new QTableWidgetItem(formatTime(std::max(0.0, s.end - s.start)));
            durItem->setFlags(durItem->flags() & ~Qt::ItemIsEditable);
            auto *textItem = new QTableWidgetItem(QString::fromStdString(s.text));
            startItem->setData(Qt::UserRole, s.start);
            endItem->setData(Qt::UserRole, s.end);
            segmentTable_->setItem(i, 0, startItem);
            segmentTable_->setItem(i, 1, endItem);
            segmentTable_->setItem(i, 2, durItem);
            segmentTable_->setItem(i, 3, textItem);
        }
        segmentTable_->setUpdatesEnabled(true);
    }
    loadingEditor_ = wasLoading;
}

void MainWindow::onSegmentCellChanged(int row, int column) {
    if (loadingEditor_ || currentTaskId_ == 0) return;
    if (row < 0 || row >= segmentTable_->rowCount()) return;
    auto segs = segmentsFromTable();
    if (segs.empty()) return;
    auto normalizeTimeText = [](const QString &text, bool *ok) -> double {
        // 支持 mm:ss.xxx、hh:mm:ss.xxx 或纯秒数
        static const QRegularExpression re(QStringLiteral("^(?:(\\d+):)?(\\d{1,2}):(\\d{1,2}(?:\\.\\d+)?)$"));
        auto m = re.match(text.trimmed());
        if (m.hasMatch()) {
            double v = m.captured(1).isEmpty() ? 0.0 : m.captured(1).toDouble() * 3600.0;
            v += m.captured(2).toDouble() * 60.0 + m.captured(3).toDouble();
            *ok = true;
            return v;
        }
        bool num = false;
        double v = text.trimmed().toDouble(&num);
        *ok = num;
        return v;
    };
    if (column == 0 || column == 1) {
        bool ok = false;
        double value = normalizeTimeText(segmentTable_->item(row, column)->text(), &ok);
        if (ok) {
            if (column == 0) {
                if (value > segs[row].end) value = std::max(0.0, segs[row].end - 0.05);
                segs[row].start = value;
            } else {
                if (value < segs[row].start) value = segs[row].start + 0.05;
                segs[row].end = value;
            }
        }
    }
    double taskDuration = 0.0;
    for (const auto &t : lastSnapshot_.tasks) if (t.id == currentTaskId_) { taskDuration = t.duration; break; }
    TimelineEditor::normalize(segs, taskDuration);
    queue_.setTaskSegments(currentTaskId_, segs);
    for (auto &t : lastSnapshot_.tasks) if (t.id == currentTaskId_) { t.segments = segs; break; }
    timeline_->setSegments(segs);
    // 只更新发生变化的单元格（避免重建整表导致卡顿）；并阻止 setText 再次触发 cellChanged
    const bool wasLoading = loadingEditor_;
    loadingEditor_ = true;
    {
        const QSignalBlocker blocker(segmentTable_);
        if (segmentTable_->rowCount() != static_cast<int>(segs.size())) {
            refreshEditorTable(segs);
        } else {
            for (int i = 0; i < static_cast<int>(segs.size()); ++i) {
                const auto &sg = segs[static_cast<std::size_t>(i)];
                const QString st = formatTime(sg.start), et = formatTime(sg.end), dt = formatTime(std::max(0.0, sg.end - sg.start));
                QTableWidgetItem *items[4] = {segmentTable_->item(i, 0), segmentTable_->item(i, 1), segmentTable_->item(i, 2), segmentTable_->item(i, 3)};
                if (!items[0] || !items[1] || !items[2] || !items[3]) continue;
                if (items[0]->text() != st) items[0]->setText(st);
                if (items[1]->text() != et) items[1]->setText(et);
                if (items[2]->text() != dt) items[2]->setText(dt);
                const QString txt = QString::fromStdString(sg.text);
                if (items[3]->text() != txt) items[3]->setText(txt);
                items[0]->setData(Qt::UserRole, sg.start);
                items[1]->setData(Qt::UserRole, sg.end);
            }
        }
    }
    loadingEditor_ = wasLoading;
}

std::vector<Segment> MainWindow::segmentsFromTable() const {
    std::vector<Segment> segs;
    auto parseTime = [](const QString &text) -> double {
        static const QRegularExpression re(QStringLiteral("^(?:(\\d+):)?(\\d{1,2}):(\\d{1,2}(?:\\.\\d+)?)$"));
        auto m = re.match(text.trimmed());
        if (m.hasMatch()) {
            double v = m.captured(1).isEmpty() ? 0.0 : m.captured(1).toDouble() * 3600.0;
            return v + m.captured(2).toDouble() * 60.0 + m.captured(3).toDouble();
        }
        return text.trimmed().toDouble();
    };
    // v0.6.5：校对表回写不再重建空壳 Segment——从当前任务已有 segments 取回 token/texts/confidence，
    // 文本未改时完整保留 Native Token；改文本时保留原始 Token/原始文本但把 token 来源降为 Unknown。
    std::vector<Segment> previous;
    if (currentTaskId_ != 0) {
        const auto snap = queue_.snapshot();
        for (const auto &t : snap.tasks) if (t.id == currentTaskId_) { previous = t.segments; break; }
    }
    for (int i = 0; i < segmentTable_->rowCount(); ++i) {
        Segment s;
        if (!segmentTable_->item(i, 0) || !segmentTable_->item(i, 1) || !segmentTable_->item(i, 3)) continue;
        s.start = parseTime(segmentTable_->item(i, 0)->text());
        s.end = parseTime(segmentTable_->item(i, 1)->text());
        s.text = segmentTable_->item(i, 3)->text().toStdString();
        const bool hasPrev = i < static_cast<int>(previous.size());
        const Segment *prev = hasPrev ? &previous[static_cast<std::size_t>(i)] : nullptr;
        if (prev) {
            s.tokens = prev->tokens;
            s.texts = prev->texts;
            s.confidence = prev->confidence;
            const bool textSame = prev->text == s.text;
            if (textSame) {
                s.timestampSource = TimestampSource::Manual;  // 用户回写/校时
                // 只改时间：保持 token 采样位置（Native 数据不丢）；改文本：旧 token 不再声明与编辑文本精确对应。
            } else {
                if (s.texts.rawText.empty()) s.texts.rawText = prev->text;
                if (s.texts.normalizedText.empty()) s.texts.normalizedText = prev->text;
                s.texts.editedText = s.text;
                for (auto &tok : s.tokens) tok.timestampSource = TimestampSource::Unknown;
            }
        } else {
            s.texts.rawText = s.text;
            s.texts.normalizedText = s.text;
            s.texts.editedText = s.text;
        }
        s.timestampSource = TimestampSource::Manual;  // 经校对表回写的 Segment 一律是人工确认过的数据
        segs.push_back(std::move(s));
    }
    return segs;
}

void MainWindow::onSegmentSelectionChanged() {
    if (loadingEditor_) return;
    const int row = segmentTable_->currentRow();
    timeline_->setSelected(row);
}

void MainWindow::onTimelineClicked(int index) {
    if (index >= 0 && index < segmentTable_->rowCount()) {
        segmentTable_->selectRow(index);
        segmentTable_->scrollToItem(segmentTable_->item(index, 0));
    }
}

void MainWindow::onMerge() {
    if (currentTaskId_ == 0) return;
    int row = segmentTable_->currentRow();
    if (row < 0) row = 0;
    if (!queue_.mergeTask(currentTaskId_, static_cast<std::size_t>(row))) {
        statusBar()->showMessage(ui::tr("当前句已是最后一句，无法合并"), 3000);
        return;
    }
    lastSnapshot_ = queue_.snapshot();
    refreshEditor();
}

void MainWindow::onSplit() {
    if (currentTaskId_ == 0) return;
    int row = segmentTable_->currentRow();
    if (row < 0) row = 0;
    auto segs = segmentsFromTable();
    if (row >= static_cast<int>(segs.size())) return;
    double mid = (segs[row].start + segs[row].end) / 2.0;
    if (!queue_.splitTask(currentTaskId_, static_cast<std::size_t>(row), mid)) {
        statusBar()->showMessage(ui::tr("该句文本过短或时间无效，无法拆分"), 3000);
        return;
    }
    lastSnapshot_ = queue_.snapshot();
    refreshEditor();
}

void MainWindow::onShift(double seconds) {
    if (currentTaskId_ == 0 || std::fabs(seconds) < 1e-9) return;
    if (!queue_.shiftTask(currentTaskId_, seconds)) return;
    lastSnapshot_ = queue_.snapshot();
    refreshEditor();
    statusBar()->showMessage(ui::tr("时间轴已整体偏移 %1 秒（记得重新导出）").arg(seconds), 4000);
}

void MainWindow::onExportFile() {
    if (currentTaskId_ == 0) return;
    std::string err;
    if (!queue_.reexportTask(currentTaskId_, &err)) {
        QMessageBox::warning(this, ui::tr("导出失败"), QString::fromStdString(err));
        return;
    }
    lastSnapshot_ = queue_.snapshot();
    refreshEditor();
    statusBar()->showMessage(ui::tr("已按修改后的歌词重新导出"), 4000);
}

void MainWindow::onExportToDir() {
    if (currentTaskId_ == 0) {
        QMessageBox::information(this, ui::tr("导出"), ui::tr("请先选择一个已识别的任务"));
        return;
    }
    const QString dir = QFileDialog::getExistingDirectory(this, ui::tr("选择导出目录"), QDir::homePath());
    if (dir.isEmpty()) return;
    TaskItem item;
    for (const auto &t : lastSnapshot_.tasks)
        if (t.id == currentTaskId_) item = t;
    if (item.segments.empty()) {
        QMessageBox::information(this, ui::tr("导出"), ui::tr("当前任务尚未识别完成"));
        return;
    }
    ExportOptions eo;
    eo.outputDir = dir.toUtf8().toStdString();
    eo.formats = item.formats;
    eo.embedMp3 = false;  // 导出到其他目录时不修改原音频标签
    eo.backup = false;
    eo.metadata.title = QString::fromStdString(fs::u8path(item.inputPath).stem().u8string()).toStdString();
    ExportResult r = exportOutputs(item.inputPath, item.segments, eo);
    if (!r.ok) {
        QMessageBox::warning(this, ui::tr("导出失败"), QString::fromStdString(r.error));
        return;
    }
    statusBar()->showMessage(ui::tr("已导出 %1 个文件到 %2").arg(r.files.size()).arg(dir), 5000);
}

void MainWindow::onLoadLrc() {
    const QString file = QFileDialog::getOpenFileName(this, ui::tr("导入 LRC 歌词"), QDir::homePath(),
                                                      ui::tr("LRC 歌词 (*.lrc);;所有文件 (*)"));
    if (file.isEmpty()) return;
    bool ok = false;
    const std::string text = readTextFile(file.toUtf8().toStdString(), &ok);
    if (!ok) {
        QMessageBox::warning(this, ui::tr("导入失败"), ui::tr("无法读取该 LRC 文件"));
        return;
    }
    auto segs = parseLrc(text);
    if (segs.empty()) {
        QMessageBox::information(this, ui::tr("导入 LRC"), ui::tr("文件中没有可解析的时间轴歌词（[mm:ss.xx] 行）"));
        return;
    }
    uint64_t id = queue_.addSegments(file.toUtf8().toStdString(), segs);
    auto snap = queue_.snapshot();
    lastSnapshot_ = snap;
    refreshTaskList(snap);
    for (int i = 0; i < taskList_->count(); ++i) {
        if (taskList_->item(i)->data(Qt::UserRole).toULongLong() == id) {
            taskList_->setCurrentRow(i);
            break;
        }
    }
    statusBar()->showMessage(ui::tr("已载入 LRC：%1 句，可继续校对并重新导出").arg(segs.size()), 4000);
}

void MainWindow::importEmbeddedLyrics() {
    if (currentTaskId_ == 0) {
        statusBar()->showMessage(ui::tr("请先选择一个任务，再导入该 MP3 的内嵌歌词"), 4000);
        return;
    }
    TaskItem item;
    for (const auto &t : lastSnapshot_.tasks) if (t.id == currentTaskId_) { item = t; break; }
    const QString path = QString::fromStdString(item.inputPath);
    if (!path.toLower().endsWith(QStringLiteral(".mp3"))) {
        QMessageBox::information(this, ui::tr("导入 MP3 内嵌歌词"), ui::tr("当前任务不是 MP3 文件；仅 MP3 支持 ID3v2 USLT / SYLT 内嵌歌词。"));
        return;
    }
    std::string err;
    EmbeddedLyrics lyr = readMp3Lyrics(item.inputPath, &err);
    if (!lyr.hasUslt && !lyr.hasSylt) {
        QMessageBox::information(this, ui::tr("导入 MP3 内嵌歌词"),
                                 ui::tr("该 MP3 中没有可读取的内嵌歌词（USLT / SYLT）。") + (err.empty() ? QString() : QStringLiteral("\n") + QString::fromStdString(err)));
        return;
    }
    std::vector<Segment> segs;
    QString source;
    if (lyr.hasSylt && !lyr.syltSegments.empty()) {
        segs = lyr.syltSegments;                 // 带绝对毫秒时间轴
        TimelineEditor::normalize(segs, item.duration);  // 补全每句 end 并规范顺序（readMp3Lyrics 保留原始 start）
        source = QStringLiteral("SYLT");
    } else if (lyr.hasUslt && !trim(lyr.usltText).empty()) {
        segs = parseLrc(lyr.usltText);
        if (segs.empty()) {
            // 某些软件写入的 USLT 是不带时间标签的纯文本：按行平均分配到音频时长
            std::vector<std::string> lines;
            for (const auto &line : [&] { std::vector<std::string> out; std::string cur; for (char c : lyr.usltText) { if (c == '\n') { out.push_back(cur); cur.clear(); } else if (c != '\r') cur.push_back(c); } out.push_back(cur); return out; }()) {
                std::string t = trim(line);
                if (!t.empty()) lines.push_back(t);
            }
            if (!lines.empty()) {
                const double total = item.duration > 0 ? item.duration : std::max(3.0, static_cast<double>(lines.size()) * 3.0);
                const double step = total / static_cast<double>(lines.size());
                for (std::size_t i = 0; i < lines.size(); ++i)
                    segs.push_back({i * step, std::min(total, (i + 1) * step), lines[i]});
            }
        }
        TimelineEditor::normalize(segs, item.duration);
        source = QStringLiteral("USLT");
    }
    if (segs.empty()) {
        QMessageBox::information(this, ui::tr("导入 MP3 内嵌歌词"), ui::tr("读取到的内嵌歌词为空或无法解析。"));
        return;
    }
    if (!queue_.setTaskSegments(currentTaskId_, segs)) {
        QMessageBox::warning(this, ui::tr("导入 MP3 内嵌歌词"), ui::tr("无法更新当前任务的歌词（任务可能正在运行）。"));
        return;
    }
    lastSnapshot_ = queue_.snapshot();
    loadTaskIntoEditor(currentTaskId_);
    statusBar()->showMessage(ui::tr("已从 MP3 内嵌 %1 读取 %2 句歌词并载入校对（记得重新导出）").arg(source).arg(segs.size()), 5000);
}

void MainWindow::onPlayPause() {
    logInfo("gui", "播放按钮: currentTask=" + std::to_string(currentTaskId_) + " state=" + std::to_string(int(player_ ? player_->playbackState() : 0)));
    if (currentTaskId_ == 0) return;
    std::string path;
    for (const auto &t : lastSnapshot_.tasks)
        if (t.id == currentTaskId_) path = t.inputPath;
    if (path.empty()) return;
    const QString qpath = QString::fromStdString(path);
    if (player_->playbackState() == QMediaPlayer::PlayingState) {
        player_->pause();
        playButton_->setText(QStringLiteral("▶"));
        return;
    }
    if (playingPath_ != qpath) {
        player_->setSource(QUrl::fromLocalFile(qpath));
        playingPath_ = qpath;
    }
    player_->play();
    playButton_->setText(QStringLiteral("❚❚"));
    logInfo("gui", "开始播放: " + qpath.toStdString());
}

void MainWindow::onPlayerPosition(qint64 position) {
    if (positionSlider_->isSliderDown()) return;
    const qint64 dur = player_->duration();
    if (dur > 0) positionSlider_->setValue(static_cast<int>(position * 1000 / dur));
    // v0.6.1：本窗口没有 setCentralWidget（centralWidget() 恒为 nullptr），原先在这里解引用空指针，
    // 播放一开始触发 positionChanged 就在 qt_qFindChild_helper 崩溃（Qt6Core.dll 偏移 0xc5404）。
    if (auto *clock = findChild<QLabel *>("clockLabel")) {
        clock->setText(QString("%1 / %2").arg(formatTime(position / 1000.0).left(5), formatTime(dur / 1000.0).left(5)));
    }
    // 更新播放头在时间轴的反向联动（仅选中，不改变用户编辑）
    const double t = position / 1000.0;
    const auto segs = timeline_->segments();
    for (std::size_t i = 0; i < segs.size(); ++i) {
        if (t >= segs[i].start && t <= segs[i].end) {
            if (timeline_->selected() != static_cast<int>(i)) timeline_->setSelected(static_cast<int>(i));
            break;
        }
    }
}

void MainWindow::onPlayerDuration(qint64 duration) {
    if (duration <= 0) return;
    if (timeline_->segments().empty()) timeline_->setDuration(duration / 1000.0);
}

void MainWindow::onDiagnostics() {
    auto d = diagnostics();
    QString text = QStringLiteral(
                       "版本：%1\n平台：%2\nCPU 逻辑线程：%3\nwhisper.cpp 推理：%4\nTagLib：%5\nFFmpeg：%6\n模型目录：%7\n"
                       "\n设备建议：%8\n%9\n\n隐私：本软件不发起任何网络请求，识别、导出与标签写入全部在本机完成。")
                       .arg(QString::fromStdString(d.version), QString::fromStdString(d.platform))
                       .arg(d.cpuThreads)
                       .arg(d.whisperEnabled ? ui::tr("已启用") : ui::tr("未启用"))
                       .arg(d.taglibEnabled ? ui::tr("已启用") : ui::tr("未启用"))
                       .arg(QString::fromStdString(d.ffmpegPath.empty() ? "未找到" : d.ffmpegPath))
                       .arg(QString::fromStdString(modelsDir()))
                       .arg(QString::fromStdString(recommendForDevice().deviceSummary),
                            QString::fromStdString(recommendForDevice().tierHint));
    if (ui::english()) text = diagnosticsTextEn();
    QMessageBox::information(this, ui::tr("环境诊断"), text);
}

void MainWindow::onAbout() {
    QMessageBox::about(this, ui::tr("关于 EchoLRC"),
                       ui::english()
                           ? QString::fromStdString("<h3>EchoLRC " + std::string(kVersion) +
                                                    "</h3><p>Offline cross-platform audio transcription &amp; lyrics tool.</p>"
                                                    "<p>Fully local: no cloud API, no account, no telemetry; audio, text and models stay on this machine.</p>"
                                                    "<p>Released under GPL-3.0; bundles whisper.cpp (MIT), TagLib (MPL-2.0 / LGPL-2.1), "
                                                    "utfcpp (Boost), nlohmann/json (MIT), sherpa-onnx (Apache-2.0), ONNX Runtime (MIT), "
                                                    "faster-whisper/CTranslate2 (MIT), miniz (MIT). FFmpeg follows its own licence.</p>")
                           : QString::fromStdString("<h3>EchoLRC " + std::string(kVersion) +
                                                    "</h3><p>离线跨平台音频转文字 &amp; 歌词生成工具。</p>"
                                                    "<p>纯本地运行：无云端接口、无账号、无数据埋点；音频、文本、模型均只保存在本机。</p>"
                                                    "<p>本程序以 GPL-3.0 发布；内置 whisper.cpp（MIT）、TagLib（MPL-2.0 / LGPL-2.1）、"
                                                    "utfcpp（Boost）、nlohmann/json（MIT）、sherpa-onnx（Apache-2.0）、ONNX Runtime（MIT）、"
                                                    "faster-whisper/CTranslate2（MIT）、miniz（MIT）。FFmpeg 遵循其各自许可。</p>"));
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *event) {
    int added = 0;
    int folders = 0;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (!url.isLocalFile()) continue;
        const QString p = url.toLocalFile();
        QFileInfo info(p);
        if (info.isDir()) {
            auto files = queue_.addFolder(p.toUtf8().toStdString(), true);
            added += static_cast<int>(files.size());
            ++folders;
        } else {
            std::string err;
            if (queue_.addFile(p.toUtf8().toStdString(), &err)) ++added;
        }
    }
    logInfo("gui", "用户拖入: 音频数=" + std::to_string(added) + " 文件夹数=" + std::to_string(folders));
    statusBar()->showMessage(ui::tr("拖入添加：%1 个音频文件%2（未自动开始，点击「开始识别」后再执行）").arg(added).arg(folders ? ui::tr("（来自 %1 个文件夹）").arg(folders) : QString()), 5000);
    applySnapshot(queue_.snapshot());
    // v0.6.1：拖入只加入队列，不自动开始识别（用户要求）；其它添加路径保持原行为。
    event->acceptProposedAction();
}

void MainWindow::loadAudioForTest(const QString &audioPath) {
    std::string err;
    if (!queue_.addFile(audioPath.toStdString(), &err)) {
        statusBar()->showMessage(QString::fromStdString(err), 5000);
        return;
    }
    lastSnapshot_ = queue_.snapshot();
    refreshTaskList(lastSnapshot_);
    if (taskList_->count() > 0) taskList_->setCurrentRow(taskList_->count() - 1);
}

void MainWindow::prepareScreenshotForTest() {
    // 允许截图测试传入窗口尺寸（ECHOLRC_UI_WINDOW=WxH），检验窗口化/窄宽度下文字不被遮挡
    {
        const QString spec = qEnvironmentVariable("ECHOLRC_UI_WINDOW");
        const QStringList wh = spec.split('x');
        if (wh.size() == 2) {
            bool ok1 = false, ok2 = false;
            const int w = wh[0].toInt(&ok1), h = wh[1].toInt(&ok2);
            if (ok1 && ok2 && w >= 860 && h >= 560) resize(w, h);
        }
    }
    {
        // 测试钩子：ECHOLRC_UI_ENGINE=sherpa-onnx / faster-whisper；ECHOLRC_UI_TIER=light|balanced|high|chinese
        const QString eng = qEnvironmentVariable("ECHOLRC_UI_ENGINE");
        if (!eng.isEmpty() && engineCombo_) { const int i = engineCombo_->findData(eng); if (i >= 0) engineCombo_->setCurrentIndex(i); }
        const QString tier = qEnvironmentVariable("ECHOLRC_UI_TIER");
        if (!tier.isEmpty() && tierCombo_) { const int i = tierCombo_->findData(tier); if (i >= 0) tierCombo_->setCurrentIndex(i); }
    }
    {
        const QString proj = qEnvironmentVariable("ECHOLRC_UI_PROJECT");
        if (!proj.isEmpty() && projectPanel_) {
            projectPanel_->setRootPath(proj, true);
            projectPanel_->expandForTest(1);
        }
    }
    // ---- 布局/停靠自动化验证钩子（仅测试/离屏截图使用，不影响正常启动） ----
    // ECHOLRC_UI_TABIFY=dockA,dockB[,dockC,dockD] 将指定工具窗口合并为标签页（后者激活）
    {
        const QStringList spec = qEnvironmentVariable("ECHOLRC_UI_TABIFY").split(',', Qt::SkipEmptyParts);
        for (int i = 0; i + 1 < spec.size(); i += 2) {
            auto *a = findChild<QDockWidget *>(spec[i]);
            auto *b = findChild<QDockWidget *>(spec[i + 1]);
            if (a && b) { tabifyDockWidget(a, b); b->show(); b->raise(); }
        }
    }
    // ECHOLRC_UI_FLOAT=dockName 让指定工具窗口浮动为独立窗口（便于截图/测试）
    {
        const QStringList spec = qEnvironmentVariable("ECHOLRC_UI_FLOAT").split(',', Qt::SkipEmptyParts);
        for (const QString &name : spec) {
            if (auto *d = findChild<QDockWidget *>(name)) {
                d->setFloating(true);
                d->resize(460, 300);
                d->show();
                d->raise();
            }
        }
    }
    if (!qEnvironmentVariableIsEmpty("ECHOLRC_UI_DEBUG_DOCKS")) {
        QTimer::singleShot(650, this, [this]() {
            QStringList out;
            for (QDockWidget *d : docks_) {
                out << QStringLiteral("%1[area=%2 float=%3 hidden=%4 geom=%5,%6 %7x%8]")
                    .arg(d->objectName()).arg(int(dockWidgetArea(d))).arg(d->isFloating()).arg(d->isHidden())
                    .arg(d->geometry().x()).arg(d->geometry().y()).arg(d->width()).arg(d->height());
            }
            QFile f(QStringLiteral("echolrc-dock-debug.txt"));
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
                QTextStream ts(&f);
                ts << QStringLiteral("MainWindow %1x%2\n").arg(width()).arg(height()) << out.join("\n") << QStringLiteral("\n");
                for (QDockWidget *dw : docks_) {
                    QWidget *w = dw ? dw->widget() : nullptr;
                    ts << dw->objectName() << " widget=" << (w ? w->metaObject()->className() : "null") << "\n";
                }
                if (engineCombo_ && modelCombo_ && tierCombo_) {
                    ts << "MODELS engine=" << engineCombo_->currentData().toString()
                       << " tier=" << tierCombo_->currentData().toString()
                       << " current=" << defaultModelPath().c_str()
                       << " compatible=" << (selectedModelCompatible() ? 1 : 0) << " count=" << modelCombo_->count() << "\n";
                    for (int i = 0; i < modelCombo_->count(); ++i)
                        ts << "  item[" << i << "] " << modelCombo_->itemText(i) << " data=" << modelCombo_->itemData(i).toString() << "\n";
                    ts << "CHECK embedSylt=" << (embedSyltCheck_ ? embedSyltCheck_->isChecked() : false)
                       << " embedUslt=" << (embedUsltCheck_ ? embedUsltCheck_->isChecked() : false)
                       << " gpu=" << (gpuCheck_ ? gpuCheck_->isChecked() : false)
                       << " language=" << languageCombo_->currentText() << " formats=";
                    for (QCheckBox *c : {static_cast<QCheckBox *>(fmtLrc_), static_cast<QCheckBox *>(fmtSrt_), static_cast<QCheckBox *>(fmtVtt_), static_cast<QCheckBox *>(fmtTxt_)})
                        ts << (c->isChecked() ? "1" : "0");
                    ts << "\n";
                }
            }
        });
    }
    // ---- v0.5.0 自动化：自动识别 / 多任务 / 重试 / 内嵌导入的端到端验证钩子（仅环境变量开启时生效）----
    if (!qEnvironmentVariableIsEmpty("ECHOLRC_UI_ADD")) {
        const QStringList files = qEnvironmentVariable("ECHOLRC_UI_ADD").split(';', Qt::SkipEmptyParts);
        QTimer::singleShot(150, this, [this, files]() { addAudioPaths(files); });
    }
    if (!qEnvironmentVariableIsEmpty("ECHOLRC_UI_QUEUE_DUMP")) {
        const QString dumpPath = qEnvironmentVariable("ECHOLRC_UI_QUEUE_DUMP");
        auto *qt = new QTimer(this);
        qt->setInterval(700);
        connect(qt, &QTimer::timeout, this, [this, dumpPath]() {
            const auto s = queue_.snapshot();
            QFile f(dumpPath);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
                QTextStream ts(&f);
                ts << "running=" << s.running << " active=" << s.active << " pending=" << s.pending << " done=" << s.completed << " failed=" << s.failed << "\n";
                for (const auto &t : s.tasks)
                    ts << "state=" << int(t.state) << " progress=" << t.progress << " segs=" << t.segments.size()
                       << " msg=" << QString::fromStdString(t.message) << " err=" << QString::fromStdString(t.error) << "\n";
            }
        });
        qt->start();
    }
    if (const int restart = qEnvironmentVariableIntValue("ECHOLRC_UI_TEST_RESTART_MS"); restart > 0) {
        QTimer::singleShot(restart, this, [this]() { onStart(); });
    }
    // v0.6.1 自动化回归钩子：点击底部播放（验证不再因 centralWidget()==nullptr 崩溃）、点击暂停（验证当前任务被挂起为 Pending）
    if (const int playMs = qEnvironmentVariableIntValue("ECHOLRC_UI_TEST_PLAY_MS"); playMs > 0) {
        QTimer::singleShot(playMs, this, [this]() { if (currentTaskId_ != 0) onPlayPause(); });
    }
    if (const int pauseMs = qEnvironmentVariableIntValue("ECHOLRC_UI_TEST_PAUSE_MS"); pauseMs > 0) {
        QTimer::singleShot(pauseMs, this, [this]() { onPauseResume(); });
    }
    if (const int selTestMs = qEnvironmentVariableIntValue("ECHOLRC_UI_TEST_SELECTALL_MS"); selTestMs > 0) {
        QTimer::singleShot(selTestMs, this, [this]() { if (selectAllCheck_) selectAllCheck_->click(); });
    }
    if (const int sel2TestMs = qEnvironmentVariableIntValue("ECHOLRC_UI_TEST_SELECTALL2_MS"); sel2TestMs > 0) {
        QTimer::singleShot(sel2TestMs, this, [this]() { if (selectAllCheck_) selectAllCheck_->click(); });
    }
    // v0.6.3 回归：每 500ms 记录队列 active/running 与首选项/开始/暂停按钮可用状态
    if (const QString prefsStateOut = qEnvironmentVariable("ECHOLRC_UI_TEST_PREFS_STATE_OUT"); !prefsStateOut.isEmpty()) {
        auto *stateTimer = new QTimer(this);
        stateTimer->setInterval(500);
        connect(stateTimer, &QTimer::timeout, this, [this, prefsStateOut]() {
            const auto s = queue_.snapshot();
            QFile f(prefsStateOut);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
            QTextStream ts(&f);
            int checkedCount = 0;
            for (const auto &t : s.tasks) if (t.checked) ++checkedCount;
            ts << "active=" << s.active << " running=" << s.running << " paused=" << s.paused
               << " total=" << s.total << " checked=" << checkedCount
               << " allState=" << (selectAllCheck_ ? int(selectAllCheck_->checkState()) : -1)
               << " prefsEnabled=" << (prefsPages_ && prefsPages_->isEnabled())
               << " startEnabled=" << (startButton_ && startButton_->isEnabled())
               << " pauseEnabled=" << (pauseButton_ && pauseButton_->isEnabled())
               << " stopEnabled=" << (stopButton_ && stopButton_->isEnabled()) << "\n";
        });
        stateTimer->start();
    }
    if (const int prefsTestMs = qEnvironmentVariableIntValue("ECHOLRC_UI_TEST_PREFS_MS"); prefsTestMs > 0) {
        QTimer::singleShot(prefsTestMs, this, [this]() {
            onPreferences();
            if (prefsCategoryList_) prefsCategoryList_->setCurrentRow(2);
            const QString shot = qEnvironmentVariable("ECHOLRC_UI_TEST_PREFS_SHOT");
            if (!shot.isEmpty() && prefsDialog_) prefsDialog_->grab().save(shot);
        });
    }
    // v0.6.2 自动化回归：选中匹配的音频→播放→暂停后测试进度条点击、→/← 步长、长按倍速连续定位（仅环境变量开启）
    if (const int seekTestMs = qEnvironmentVariableIntValue("ECHOLRC_UI_TEST_SEEK_MS"); seekTestMs > 0) {
        const QString seekOut = qEnvironmentVariable("ECHOLRC_UI_TEST_SEEK_OUT");
        auto dumpSeek = [this, seekOut](const QString &tag) {
            if (seekOut.isEmpty() || !player_ || !positionSlider_) return;
            QFile f(seekOut);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
            QTextStream ts(&f);
            ts << tag << " pos=" << player_->position() << " dur=" << player_->duration()
               << " slider=" << positionSlider_->value() << " rate=" << player_->playbackRate()
               << " state=" << int(player_->playbackState()) << " err=" << player_->errorString() << "\n";
        };
        QTimer::singleShot(seekTestMs, this, [this, dumpSeek]() {
            const QString match = qEnvironmentVariable("ECHOLRC_UI_TEST_SEEK_MATCH", "long.mp3");
            const auto snap = queue_.snapshot();
            for (const auto &t : snap.tasks) {
                const QString fn = QString::fromStdString(fs::u8path(t.inputPath).filename().u8string());
                if (fn.contains(match)) { currentTaskId_ = t.id; loadTaskIntoEditor(t.id); break; }
            }
            if (currentTaskId_ == 0) { dumpSeek(QStringLiteral("no_task")); return; }
            onPlayPause();
            QTimer::singleShot(1200, this, [this, dumpSeek]() {
                if (!player_ || player_->duration() <= 0 || !positionSlider_) { dumpSeek(QStringLiteral("no_duration")); return; }
                player_->pause();
                dumpSeek(QStringLiteral("initial"));
                const QPointF c(positionSlider_->width() / 2.0, positionSlider_->height() / 2.0);
                QMouseEvent press(QEvent::MouseButtonPress, c, positionSlider_->mapToGlobal(c.toPoint()), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(positionSlider_, &press);
                QMouseEvent release(QEvent::MouseButtonRelease, c, positionSlider_->mapToGlobal(c.toPoint()), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(positionSlider_, &release);
                QTimer::singleShot(500, this, [this, dumpSeek]() {
                    dumpSeek(QStringLiteral("after_click_center"));
                    QKeyEvent rp(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier); QApplication::sendEvent(this, &rp);
                    QKeyEvent rr(QEvent::KeyRelease, Qt::Key_Right, Qt::NoModifier); QApplication::sendEvent(this, &rr);
                    QTimer::singleShot(400, this, [this, dumpSeek]() {
                        dumpSeek(QStringLiteral("after_right"));
                        QKeyEvent lp(QEvent::KeyPress, Qt::Key_Left, Qt::NoModifier); QApplication::sendEvent(this, &lp);
                        QKeyEvent lr(QEvent::KeyRelease, Qt::Key_Left, Qt::NoModifier); QApplication::sendEvent(this, &lr);
                        QTimer::singleShot(400, this, [this, dumpSeek]() {
                            dumpSeek(QStringLiteral("after_left"));
                            QKeyEvent hp(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier); QApplication::sendEvent(this, &hp);
                            QTimer::singleShot(1300, this, [this, dumpSeek]() {
                                dumpSeek(QStringLiteral("holding_right_1300ms"));
                                QKeyEvent hr(QEvent::KeyRelease, Qt::Key_Right, Qt::NoModifier); QApplication::sendEvent(this, &hr);
                                QTimer::singleShot(300, this, [this, dumpSeek]() {
                                    dumpSeek(QStringLiteral("released"));
                                    // 拖动进度条：从 25% 拖到 75%，松开后位置应约为 75%
                                    const qreal w = positionSlider_->width(), h = positionSlider_->height();
                                    const QPointF p1(w * 0.25, h / 2.0), p2(w * 0.75, h / 2.0);
                                    QMouseEvent dp(QEvent::MouseButtonPress, p1, positionSlider_->mapToGlobal(p1.toPoint()), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                                    QApplication::sendEvent(positionSlider_, &dp);
                                    QMouseEvent dm(QEvent::MouseMove, p2, positionSlider_->mapToGlobal(p2.toPoint()), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                                    QApplication::sendEvent(positionSlider_, &dm);
                                    QMouseEvent dr(QEvent::MouseButtonRelease, p2, positionSlider_->mapToGlobal(p2.toPoint()), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                                    QApplication::sendEvent(positionSlider_, &dr);
                                    QTimer::singleShot(500, this, [this, dumpSeek]() { dumpSeek(QStringLiteral("after_drag_25_to_75")); });
                                });
                            });
                        });
                    });
                });
            });
        });
    }
    // 使用内置示例分段展示时间轴与编辑表的版式（不写任何文件）
    std::vector<Segment> demo = {
        {0.0, 2.6, "晚风轻轻吹过安静的街道"},
        {2.8, 5.9, "路灯把影子拉得很长很长"},
        {6.2, 9.4, "我把今天写成一首歌"},
        {9.8, 13.5, "唱给每一个晚归的人听"},
    };
    uint64_t id = queue_.addSegments("demo-lyrics.lrc", demo);
    lastSnapshot_ = queue_.snapshot();
    refreshTaskList(lastSnapshot_);
    for (int i = 0; i < taskList_->count(); ++i) {
        if (taskList_->item(i)->data(Qt::UserRole).toULongLong() == id) {
            taskList_->setCurrentRow(i);
            break;
        }
    }
    timeline_->setSelected(1);
    if (segmentTable_->rowCount() > 1) segmentTable_->selectRow(1);
}

void MainWindow::updateTransport() {
    playButton_->setText(player_->playbackState() == QMediaPlayer::PlayingState ? QStringLiteral("❚❚") : QStringLiteral("▶"));
    if (currentTaskId_ == 0) {
        nowPlayingLabel_->setText(ui::tr("未加载音频"));
        positionSlider_->setValue(0);
    }
}

void MainWindow::closeEvent(QCloseEvent *event) {
    if (queue_.snapshot().active > 0) {
        auto ret = QMessageBox::question(this, ui::tr("正在识别"),
                                         ui::tr("还有任务正在识别。退出将取消当前任务，确定退出吗？"));
        if (ret != QMessageBox::Yes) {
            event->ignore();
            return;
        }
    }
    logInfo("gui", "窗口 closeEvent: 保存配置并退出");
    if (layoutSaveTimer_) layoutSaveTimer_->stop();
    saveCurrentConfig();
    saveLayoutState();
    if (player_) player_->stop();
    queue_.clear(true);
    event->accept();
}

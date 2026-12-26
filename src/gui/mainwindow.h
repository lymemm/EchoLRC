// EchoLRC 桌面端主窗口（Qt6 Widgets）：导入、任务队列、引擎/模型选择、时间轴可视化与校对
#pragma once

#include "echolrc/echolrc.h"
#include "task_queue.h"

#include <QMainWindow>
#include <QMediaPlayer>
#include <QVector>
#include <memory>

class QAction;
class QDockWidget;
class QDialog;
class QListWidgetItem;
class QStackedWidget;
class QShowEvent;
class QCloseEvent;
class QEvent;
class QKeyEvent;
class QGridLayout;
class ProjectPanel;
class AppComboBox;
class AppCheckBox;
class QAudioOutput;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QSlider;
class QSpinBox;
class QTableWidget;
class QTimer;
class TimelineView;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;
    // 自动化测试与文档截图使用
    void loadAudioForTest(const QString &audioPath);
    void prepareScreenshotForTest();

protected:
    void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void onAddFiles();
    void onAddFolder();
    void onStart();
    void onPauseResume();
    void onStop();
    void onSelectAllToggled(bool all);
    void onTaskItemChanged(QListWidgetItem *item);
    void onPreferences();
    void onModelDownloads();
    void onClear();
    void onImportModel();
    void onImportModelFolder();
    void onRemoveTask();
    void onSegmentCellChanged(int row, int column);
    void onSegmentSelectionChanged();
    void onTimelineClicked(int index);
    void onMerge();
    void onSplit();
    void onShift(double seconds);
    void onExportToDir();
    void onExportFile();
    void onLoadLrc();
    void onPlayPause();
    void onPlayerPosition(qint64 position);
    void onPlayerDuration(qint64 duration);
    void onDiagnostics();
    void onAbout();
    void onEngineChanged();
    void onToggleLogging(bool enabled);
    void onPanelToggle(int index, bool visible);
    void resetLayout();
    void refreshModels();
    void onTierChanged();

private:
    void buildUi();
    void relayoutSettingsForm();
    void applyDefaultDockLayout();
    void applyDefaultLayoutSizes();
    void applyDefaultLayoutSizesPending();
    void onDocksChanged();
    void scheduleSaveLayout();
    void addAudioPaths(const QStringList &files);
    void addFolderPath(const QString &dir);
    void buildMenu();
    void applyConfigToUi();
    void syncOptionsToQueue();
    void applySnapshot(const echolrc::QueueSnapshot &snap);
    void refreshTaskList(const echolrc::QueueSnapshot &snap);
    void loadTaskIntoEditor(uint64_t id);
    void refreshEditor();
    void refreshEditorTable(const std::vector<echolrc::Segment> &segments);
    void refreshTimeline();
    void updateTransport();
    std::vector<echolrc::Segment> segmentsFromTable() const;
    uint64_t selectedTaskId() const;
    std::string modelsDir() const;
    std::string defaultModelPath() const;
    QString defaultModelForEngine(echolrc::Engine eng) const;
    echolrc::Engine selectedEngine() const;
    void rebuildModelCombo(bool keepSelection);
    bool selectedModelCompatible() const;
    void importEmbeddedLyrics();
    void autoStartAfterAdd();
    void updateOffsetRowHeights();
    // v0.6.2 播放器：键盘快进/快退与长按倍速（连续定位）
    bool handlePlayerSeekKey(QKeyEvent *event);
    void seekByDirection(int direction, bool accelerated);
    void stopSeekKeyHold();
    void savePlayerSettings();
    void logRuntimeSummary(const QString &trigger);

    void applyTheme(const QString &theme);
    void setUiLanguage(const QString &lang);
    void saveCurrentConfig();
    void rebuildUiForLanguage();
    bool panelVisible(int index) const;
    int visibleMask() const;
    void syncPanelActions();
    void saveLayoutState();
    void restoreLayoutState();

    echolrc::TaskQueue queue_;
    echolrc::QueueSnapshot lastSnapshot_;
    uint64_t currentTaskId_ = 0;
    bool loadingEditor_ = false;

    QListWidget *taskList_ = nullptr;
    class ElidedLabel *queueSummary_ = nullptr;
    QLabel *emptyHint_ = nullptr;
    class ElidedLabel *nowPlayingLabel_ = nullptr;
    QPushButton *playButton_ = nullptr;
    QPushButton *startButton_ = nullptr;
    QPushButton *pauseButton_ = nullptr;
    QPushButton *stopButton_ = nullptr;
    QCheckBox *selectAllCheck_ = nullptr;
    QDialog *prefsDialog_ = nullptr;
    QStackedWidget *prefsPages_ = nullptr;
    QListWidget *prefsCategoryList_ = nullptr;
    QProgressBar *currentProgress_ = nullptr;
    QSlider *positionSlider_ = nullptr;
    AppComboBox *engineCombo_ = nullptr;
    AppComboBox *modelCombo_ = nullptr;
    AppComboBox *tierCombo_ = nullptr;
    AppComboBox *languageCombo_ = nullptr;
    QLabel *engineHint_ = nullptr;
    QLabel *recommendLabel_ = nullptr;
    QSpinBox *threadsSpin_ = nullptr;
    QSpinBox *maxCharsSpin_ = nullptr;
    QDoubleSpinBox *offsetSpin_ = nullptr;
    QAction *logAction_ = nullptr;

    // 可停靠/浮动/标签化的工具窗口：项目目录、任务队列、识别参数、播放器、时间轴、歌词校对
    QVector<QDockWidget *> docks_;
    QDockWidget *dockProject_ = nullptr;
    QDockWidget *dockQueue_ = nullptr;
    QDockWidget *dockSettings_ = nullptr;
    QDockWidget *dockTransport_ = nullptr;
    QDockWidget *dockTimeline_ = nullptr;
    QDockWidget *dockEditor_ = nullptr;
    ProjectPanel *projectPanel_ = nullptr;
    QWidget *settingsBody_ = nullptr;
    QWidget *queueContent_ = nullptr;
    QWidget *editorBody_ = nullptr;
    QGridLayout *settingsGrid_ = nullptr;
    QWidget *engineLabel_ = nullptr;
    QWidget *modelLabel_ = nullptr;
    QWidget *tierLabel_ = nullptr;
    QWidget *languageLabel_ = nullptr;
    QWidget *threadsLabel_ = nullptr;
    QWidget *recommendRow_ = nullptr;
    int settingsFormCols_ = 0;
    bool restoringLayout_ = false;
    bool dockSizesPending_ = true;

    QAction *panelActionProject_ = nullptr;
    QAction *panelActionQueue_ = nullptr;
    QAction *panelActionSettings_ = nullptr;
    QAction *panelActionTransport_ = nullptr;
    QAction *panelActionTimeline_ = nullptr;
    QAction *panelActionEditor_ = nullptr;
    QAction *panelActionResetLayout_ = nullptr;

    QString uiTheme_ = QStringLiteral("dark");
    bool pendingStartupTheme_ = false;
    AppCheckBox *fmtLrc_ = nullptr;
    AppCheckBox *fmtSrt_ = nullptr;
    AppCheckBox *fmtVtt_ = nullptr;
    AppCheckBox *fmtTxt_ = nullptr;
    AppCheckBox *embedSyltCheck_ = nullptr;
    AppCheckBox *embedUsltCheck_ = nullptr;
    AppCheckBox *backupCheck_ = nullptr;
    AppCheckBox *gpuCheck_ = nullptr;
    AppCheckBox *translateCheck_ = nullptr;
    AppCheckBox *logCheck_ = nullptr;
    QSpinBox *seekStepSpin_ = nullptr;
    AppCheckBox *longPressSpeedCheck_ = nullptr;
    QDoubleSpinBox *longPressSpeedSpin_ = nullptr;
    int seekKeyDirection_ = 0;
    bool seekKeyAccelerating_ = false;
    QTimer *seekHoldTimer_ = nullptr;
    QTimer *seekRepeatTimer_ = nullptr;

    TimelineView *timeline_ = nullptr;
    QTableWidget *segmentTable_ = nullptr;
    class ElidedLabel *editorTitle_ = nullptr;
    class ElidedLabel *editorMeta_ = nullptr;
    QLabel *detailLabel_ = nullptr;

    std::unique_ptr<QMediaPlayer> player_;
    std::unique_ptr<QAudioOutput> audioOutput_;
    QTimer *layoutSaveTimer_ = nullptr;
    QString playingPath_;
    // 编辑器刷新签名：仅在任务状态/句数/时长/错误信息变化时重建表格，避免进度刷新导致大量 UI 重建
    uint64_t editorSnapshotTaskId_ = 0;
    int editorSnapshotState_ = -1;
    int editorSnapshotSegments_ = -1;
    double editorSnapshotDuration_ = -1.0;
    QString editorSnapshotError_;
};

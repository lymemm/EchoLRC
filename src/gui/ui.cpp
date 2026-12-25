// EchoLRC 桌面端统一界面设置：中/英文翻译表、深/浅主题调色板与 JetBrains 风格 QSS
#include <QSettings>
#include "ui.h"

#include <QHash>
#include <QStringList>
#include <unordered_map>

namespace ui {

QSettings *appSettings() {
    // 隔离设置：ECHOLRC_UI_SETTINGS_INI 指定目录时用该目录下的 EchoLRC.ini（避免离屏测试写入真实用户注册表）
    if (const QString dir = qEnvironmentVariable("ECHOLRC_UI_SETTINGS_INI"); !dir.isEmpty()) {
        return new QSettings(dir + QStringLiteral("/EchoLRC.ini"), QSettings::IniFormat);
    }
    return new QSettings(QStringLiteral("lymemm"), QStringLiteral("EchoLRC"));
}

namespace {

struct LangState {
    bool english = false;
    bool darkMode = true;
};

LangState &state() {
    static LangState s;
    return s;
}

const std::unordered_map<std::string, const char *> &trTable() {
    static const std::unordered_map<std::string, const char *> table = {
#include "ui_strings.inc"
    };
    return table;
}

// 主题色值（顺序与 ui.h 的 Tone 枚举一致）
struct PaletteDef {
    const char *window, *panel, *panelAlt, *border, *borderStrong, *text, *textMuted, *textFaint;
    const char *accent, *accentHover, *accentPressed, *hover, *selection, *inputBg, *inputBorder, *itemHover;
    const char *statusBg, *tooltipBg, *successBg, *successText, *pillBg, *pillText, *pillBorder;
    const char *danger, *disabledBg, *disabledText, *disabledBorder, *scrollHandle, *white;
    const char *timelineTop, *timelineBottom, *timelineBorder, *timelineRuler, *timelineEmptyText;
    const char *segNormalA, *segNormalB, *segHoverA, *segHoverB, *segSelectedA, *segSelectedB, *segText, *segSelectedText, *segBorder;
    const char *primaryDisabledBg, *primaryDisabledText, *checkIndicatorBg, *checkIndicatorBorder;
};

// JetBrains New UI 风格：深色 #1E1F22 工作区 + #2B2D30 面板 + #3574F0 强调色；顶栏与工作区同色，仅用细分割线区分
constexpr PaletteDef kDark = {
    "#1E1F22", "#2B2D30", "#26282B", "#393B40", "#4E5157", "#DFE1E5", "#A8ADBD", "#7A7E85",
    "#3574F0", "#4682FA", "#2F65D9", "#393B40", "#2E436E", "#1E1F22", "#393B40", "#323438",
    "#1E1F22", "#303236", "#253627", "#6CCB7E", "#2E436E", "#8FB8FF", "#3D5A8F",
    "#F75464", "#2B2D30", "#6F737A", "#393B40", "#4B4D52", "#FFFFFF",
    "#2B2D30", "#2B2D30", "#393B40", "#8C8F94", "#868A91",
    "#3D5A8F", "#35528A", "#3F6FCB", "#3A63B0", "#3574F0", "#2F65D9", "#DCE6F8", "#FFFFFF", "#4A6AA0",
    "#3A3D41", "#7B7F86", "#1E1F22", "#4E5157"};

// 浅色：白/浅灰面板 + 同一强调色，保证文字对比度
constexpr PaletteDef kLight = {
    "#F7F8FA", "#FFFFFF", "#F2F3F5", "#D1D4DB", "#BFC3CC", "#1E1F22", "#6C707E", "#868A91",
    "#3574F0", "#2F65D9", "#2860CC", "#E8ECF2", "#D4E0F5", "#FFFFFF", "#C9CDD5", "#EEF0F4",
    "#F7F8FA", "#FFFFFF", "#E8F5E9", "#1F7A3D", "#E8F0FE", "#1B5AC4", "#B8CFF5",
    "#C7222D", "#ECEDEF", "#A0A4AB", "#D9DCE1", "#C1C4CA", "#FFFFFF",
    "#FFFFFF", "#FAFBFD", "#D1D4DB", "#6C707E", "#868A91",
    "#DCE6F7", "#C9DAF2", "#B8CEF0", "#A6C2EB", "#3574F0", "#2F65D9", "#1E2A3D", "#FFFFFF", "#A9BFDD",
    "#C5D3EA", "#F4F7FC", "#FFFFFF", "#BFC3CC"};

const PaletteDef &def() { return state().darkMode ? kDark : kLight; }

const char *kQss = R"QSS(
* { outline: 0; }
QWidget { font-family: 'Microsoft YaHei UI', 'Noto Sans CJK SC', 'Noto Sans SC', 'PingFang SC', 'Segoe UI', sans-serif; font-size: 13px; color: $Text; }
QMainWindow, QDialog { background: $Window; }
QWidget#centralWidget { background: $Window; }
QMenuBar { background: $Window; color: $TextMuted; padding: 4px 8px; border-bottom: 1px solid $Border; }
QMenuBar::item { padding: 4px 10px; border-radius: 5px; background: transparent; }
QMenuBar::item:selected { background: $Hover; color: $Text; }
QMenu { background: $Panel; border: 1px solid $Border; border-radius: 8px; padding: 6px; }
QMenu::item { padding: 7px 26px 7px 14px; border-radius: 5px; }
QMenu::item:selected { background: $Selection; color: $Text; }
QMenu::separator { height: 1px; background: $Border; margin: 5px 8px; }
QToolTip { background: $TooltipBg; color: $Text; border: 1px solid $BorderStrong; padding: 5px 8px; border-radius: 5px; }
QGroupBox { border: none; border-radius: 8px; margin-top: 0px; padding: 0px; background: $Panel; }
QPushButton { background: $PanelAlt; color: $Text; border: 1px solid $Border; border-radius: 6px; padding: 6px 14px; min-height: 22px; font-weight: 500; }
QPushButton:hover { background: $Hover; border-color: $BorderStrong; }
QPushButton:pressed { background: $Selection; }
QPushButton:focus { border: 1px solid $Accent; }
QPushButton:disabled { color: $DisabledText; background: $DisabledBg; border-color: $DisabledBorder; }
QPushButton#primaryButton { background: $Accent; border: 1px solid $Accent; color: $White; font-weight: 600; padding: 7px 18px; }
QPushButton#primaryButton:hover { background: $AccentHover; border-color: $AccentHover; }
QPushButton#primaryButton:pressed { background: $AccentPressed; }
QPushButton#primaryButton:disabled { background: $PrimaryDisabledBg; color: $PrimaryDisabledText; border-color: $PrimaryDisabledBg; }
QPushButton#ghostButton { background: transparent; border: 1px solid transparent; color: $TextMuted; }
QPushButton#ghostButton:hover { background: $Hover; color: $Text; border-color: $Border; }
QPushButton#playButton { background: $Accent; border: 1px solid $Accent; border-radius: 16px; min-width: 32px; max-width: 32px; min-height: 32px; max-height: 32px; padding: 0; color: $White; font-size: 12px; }
QPushButton#playButton:hover { background: $AccentHover; }
QComboBox, QSpinBox, QDoubleSpinBox, QLineEdit { background: $InputBg; border: 1px solid $InputBorder; border-radius: 6px; padding: 5px 9px; min-height: 22px; color: $Text; selection-background-color: $Accent; selection-color: $White; }
QComboBox:hover, QSpinBox:hover, QDoubleSpinBox:hover, QLineEdit:hover { border-color: $BorderStrong; }
QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus, QLineEdit:focus { border-color: $Accent; }
QComboBox::drop-down { subcontrol-origin: padding; subcontrol-position: right center; width: 24px; border: none; background: transparent; }
QComboBox::down-arrow { image: none; width: 0px; height: 0px; border-left: 4px solid transparent; border-right: 4px solid transparent; border-top: 5px solid $TextMuted; margin-right: 6px; }
QComboBox QAbstractItemView { background: $Panel; border: 1px solid $BorderStrong; selection-background-color: $Selection; selection-color: $Text; outline: 0; padding: 4px; show-decoration-selected: 0; }
QComboBox QAbstractItemView::item { min-height: 28px; padding: 2px 8px; border-radius: 4px; color: $Text; }
QComboBox QAbstractItemView::item:hover { background: $Hover; }
QComboBox QAbstractItemView::item:selected { background: $Selection; color: $Text; }
QSpinBox::up-button, QSpinBox::down-button, QDoubleSpinBox::up-button, QDoubleSpinBox::down-button { width: 20px; background: transparent; border: none; margin-right: 2px; }
QSpinBox::up-button:hover, QSpinBox::down-button:hover, QDoubleSpinBox::up-button:hover, QDoubleSpinBox::down-button:hover { background: $Hover; border-radius: 3px; }
QCheckBox { spacing: 6px; color: $Text; padding: 2px 0; }
QCheckBox::indicator { width: 16px; height: 16px; border-radius: 4px; border: 1px solid $CheckIndicatorBorder; background: $CheckIndicatorBg; }
QCheckBox::indicator:hover { border-color: $Accent; }
QCheckBox::indicator:checked { background: $Accent; border-color: $Accent; }
QRadioButton { color: $Text; spacing: 6px; }
QRadioButton::indicator { width: 15px; height: 15px; border-radius: 8px; border: 1px solid $CheckIndicatorBorder; background: $CheckIndicatorBg; }
QRadioButton::indicator:checked { border: 4px solid $Accent; background: $CheckIndicatorBg; }
QListWidget { background: $Panel; border: 1px solid $Border; border-radius: 8px; outline: 0; padding: 5px; }
QListWidget::item { padding: 9px 11px; border-radius: 6px; margin: 2px; color: $Text; }
QListWidget::item:selected { background: $Selection; color: $Text; border: 1px solid $Accent; }
QListWidget::item:hover:!selected { background: $ItemHover; }
QTableWidget { background: $Panel; alternate-background-color: $PanelAlt; border: 1px solid $Border; border-radius: 8px; gridline-color: transparent; color: $Text; outline: 0; }
QTableWidget::item { padding: 5px 8px; border: none; }
QTableWidget::item:selected { background: $Selection; color: $Text; }
QTableView QTableCornerButton::section { background: $PanelAlt; border: none; }
QHeaderView { background: $PanelAlt; }
QHeaderView::section { background: $PanelAlt; color: $TextMuted; border: none; border-bottom: 1px solid $Border; padding: 7px 8px; font-weight: 600; font-size: 12px; }
QProgressBar { background: $PanelAlt; border: 1px solid $Border; border-radius: 6px; text-align: center; color: $TextMuted; min-height: 16px; max-height: 16px; font-size: 11px; }
QProgressBar::chunk { border-radius: 5px; background: $Accent; }
/* v0.6.2 播放器进度条：加粗轨道/加大滑块，命中更舒适；宽度由工具条布局自适应 */
QSlider::groove:horizontal { height: 6px; background: $Border; border-radius: 3px; }
QSlider::handle:horizontal { background: $Accent; width: 14px; margin: -4px 0; border-radius: 7px; }
QSlider::handle:horizontal:hover { background: $AccentHover; }
QSlider::handle:horizontal:pressed { background: $AccentHover; }
QSlider::sub-page:horizontal { background: $Accent; border-radius: 3px; }
QScrollArea { border: none; background: transparent; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar::handle:vertical { background: $ScrollHandle; border-radius: 4px; min-height: 28px; margin: 2px; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QStatusBar { background: $StatusBg; color: $TextFaint; border-top: 1px solid $Border; font-size: 12px; }
QStatusBar::item { border: none; }
QLabel#brandTitle { font-size: 18px; font-weight: 700; color: $Text; }
QLabel#brandSub { color: $TextMuted; font-size: 12px; }
QLabel#featurePill { background: $PillBg; color: $PillText; border: 1px solid $PillBorder; border-radius: 8px; padding: 2px 9px; font-size: 11px; }
QLabel#muted { color: $TextMuted; }
QLabel#clockLabel { color: $TextMuted; font-family: 'JetBrains Mono', 'Cascadia Mono', 'Consolas', monospace; font-size: 12px; }
QLabel#editorTitle { font-size: 15px; font-weight: 600; color: $Text; }
QLabel#sectionTitle { font-size: 13px; font-weight: 600; color: $Text; }
QLabel#recommendPill { background: $SuccessBg; color: $SuccessText; border-radius: 6px; padding: 3px 8px; font-size: 12px; }
QLabel#dangerText { color: $Danger; }
QFrame#card { background: $Panel; border: 1px solid $Border; border-radius: 8px; }
QFrame#headerBar { background: $Window; border: none; border-bottom: 1px solid $Border; }
QFrame#divider { background: $Border; max-height: 1px; min-height: 1px; border: none; }
QFrame#toolBarArea { background: $Panel; border: 1px solid $Border; border-radius: 8px; }
QFrame#playerCard { background: $Panel; border: 1px solid $Border; border-radius: 8px; }
QFrame#emptyState { background: transparent; }
QPushButton#linkButton { background: transparent; border: none; color: $Accent; padding: 4px 6px; }
QPushButton#linkButton:hover { color: $AccentHover; text-decoration: underline; }
/* ---- JetBrains 工具窗口风格：面板标题栏、折叠按钮、分割手柄 ---- */
QFrame#panelHeader { background: transparent; border: none; }
QFrame#panelHeader:hover { background: $ItemHover; border-radius: 6px; }
QLabel#collapseChevron { color: $TextMuted; font-size: 12px; }
QToolButton#headerButton { background: transparent; border: none; border-radius: 4px; color: $TextMuted; padding: 0; min-width: 24px; min-height: 24px; font-size: 13px; }
QToolButton#headerButton:hover { background: $Hover; color: $Text; }
QToolButton#headerButton:pressed { background: $Selection; }
QToolButton#headerButton:checked { background: $Selection; color: $Text; }
QToolButton#headerButton:disabled { color: $TextFaint; }
QToolButton#windowButton { background: transparent; border: none; border-radius: 4px; color: $TextMuted; min-width: 28px; min-height: 28px; font-size: 15px; }
QToolButton#windowButton:hover { background: $Hover; color: $Text; }
QToolButton#windowButton#windowClose:hover { background: #E5484D; color: #FFFFFF; }
QFrame#thinToolbar { background: transparent; border: none; }
QSplitter::handle { background: transparent; }
QSplitter::handle:hover { background: $Accent; border-radius: 3px; }
QSplitter::handle:vertical { height: 8px; margin: 2px 22px; }
QSplitter::handle:horizontal { width: 8px; margin: 22px 2px; }
QSplitter::handle:pressed { background: $AccentHover; }
QFrame#workspace { background: transparent; border: none; }
QFrame#statusStrip { background: transparent; border: none; }
QLabel#fieldLabel { color: $TextMuted; font-size: 12px; }
QLabel#editorMetaLabel { color: $TextMuted; font-size: 12px; }
QFrame#editorToolbar { background: transparent; border: none; }
QPushButton#toolButton { background: transparent; border: 1px solid transparent; color: $TextMuted; border-radius: 5px; padding: 4px 9px; min-height: 20px; }
QPushButton#toolButton:hover { background: $Hover; color: $Text; border-color: $Border; }
QPushButton#toolButton:checked { background: $Selection; color: $Text; border-color: $Accent; }
QPushButton#primaryCompact { background: $Accent; border: 1px solid $Accent; color: $White; font-weight: 600; border-radius: 5px; padding: 5px 14px; min-height: 20px; }
QPushButton#primaryCompact:hover { background: $AccentHover; border-color: $AccentHover; }
QPushButton#primaryCompact:disabled { background: $PrimaryDisabledBg; color: $PrimaryDisabledText; border-color: $PrimaryDisabledBg; }
QPushButton#smallButton { padding: 4px 10px; min-height: 20px; border-radius: 5px; }
QLabel#queueEmptyHint { color: $TextFaint; padding: 12px; }
QFrame#queueFooter { background: transparent; border: none; }

/* ---- 可停靠工具窗口（QDockWidget）与项目目录树：JetBrains Tool Window 风格 ---- */
QDockWidget { color: $Text; font-size: 13px; }
QWidget#dockContent, QWidget#transportBody, QWidget#timelineBody, QWidget#editorBody, QWidget#settingsBody, QWidget#projectPanel { background: $Panel; border: none; }
QDockWidget > QWidget { background: $Panel; }
QDockWidget::title { background: $Panel; color: $Text; text-align: left; padding: 0px; border: none; }
QMainWindow::separator { background: transparent; width: 5px; height: 5px; }
QMainWindow::separator:hover { background: $Accent; border-radius: 2px; }
QMainWindow::separator:vertical { width: 5px; image: none; margin: 0; }
QMainWindow::separator:horizontal { height: 5px; image: none; margin: 0; }
QTabBar { background: $Panel; qproperty-drawBase: 0; }
QTabBar::tab { background: $Panel; color: $TextMuted; padding: 5px 12px; margin-right: 1px; border: none; border-bottom: 2px solid transparent; font-size: 12px; font-weight: 500; min-height: 22px; }
QTabBar::tab:hover { color: $Text; background: $ItemHover; }
QTabBar::tab:selected { color: $Text; background: $Panel; border-bottom: 2px solid $Accent; font-weight: 600; }
QAbstractScrollArea { background: $Panel; }
QScrollArea#settingsScroll { background: $Panel; border: none; }
QScrollArea#settingsScroll > QWidget > QWidget { background: $Panel; }
QTreeWidget#projectTree { background: $Panel; alternate-background-color: $Panel; border: none; outline: 0; padding: 2px 4px 8px 4px; color: $Text; font-size: 13px; }
QTreeWidget#projectTree::item { min-height: 26px; padding: 1px 3px; border-radius: 4px; border: none; color: $Text; }
QTreeWidget#projectTree::item:hover { background: $ItemHover; }
QTreeWidget#projectTree::item:selected { background: $Selection; color: $Text; }
QTreeWidget#projectTree::branch { background: transparent; }
QTreeWidget#projectTree::branch:has-children:!has-siblings:closed, QTreeWidget#projectTree::branch:closed:has-children:has-siblings { image: none; border-image: none; }
QLabel#projectPathLabel { color: $Text; font-weight: 600; font-size: 12px; padding-left: 2px; }
QLabel#projectEmptyTitle { color: $Text; font-weight: 600; font-size: 13px; }
)QSS";

QString expandQss() {
    const PaletteDef &d = def();
    QString s = QString::fromUtf8(kQss);
    struct Tok { const char *name; const char *value; };
    const Tok toks[] = {
        {"$AccentHover", d.accentHover}, {"$AccentPressed", d.accentPressed}, {"$Accent", d.accent},
        {"$Window", d.window}, {"$PanelAlt", d.panelAlt}, {"$Panel", d.panel},
        {"$BorderStrong", d.borderStrong}, {"$Border", d.border}, {"$TextMuted", d.textMuted}, {"$TextFaint", d.textFaint}, {"$Text", d.text},
        {"$Selection", d.selection}, {"$Hover", d.hover}, {"$InputBg", d.inputBg}, {"$InputBorder", d.inputBorder},
        {"$ItemHover", d.itemHover}, {"$StatusBg", d.statusBg}, {"$TooltipBg", d.tooltipBg},
        {"$SuccessBg", d.successBg}, {"$SuccessText", d.successText}, {"$Danger", d.danger},
        {"$DisabledBg", d.disabledBg}, {"$DisabledText", d.disabledText}, {"$DisabledBorder", d.disabledBorder},
        {"$ScrollHandle", d.scrollHandle}, {"$White", d.white},
        {"$PillBg", d.pillBg}, {"$PillText", d.pillText}, {"$PillBorder", d.pillBorder},
        {"$PrimaryDisabledBg", d.primaryDisabledBg}, {"$PrimaryDisabledText", d.primaryDisabledText},
        {"$CheckIndicatorBg", d.checkIndicatorBg}, {"$CheckIndicatorBorder", d.checkIndicatorBorder},
    };
    for (const Tok &t : toks) s.replace(QString::fromLatin1(t.name), QString::fromLatin1(t.value));
    return s;
}

}  // namespace

bool english() { return state().english; }
void setEnglish(bool english) { state().english = english; }
bool dark() { return state().darkMode; }
void setDark(bool dark) { state().darkMode = dark; }

QString tr(const char *zhSource) {
    if (!zhSource) return {};
    if (!state().english) return QString::fromUtf8(zhSource);
    const auto &table = trTable();
    const auto it = table.find(std::string(zhSource));
    if (it != table.end()) return QString::fromUtf8(it->second);
    return QString::fromUtf8(zhSource);
}

QColor color(Tone tone) {
    const PaletteDef &d = def();
    const char *v = d.window;
    switch (tone) {
        case Tone::Window: v = d.window; break;
        case Tone::Panel: v = d.panel; break;
        case Tone::PanelAlt: v = d.panelAlt; break;
        case Tone::Border: v = d.border; break;
        case Tone::BorderStrong: v = d.borderStrong; break;
        case Tone::Text: v = d.text; break;
        case Tone::TextMuted: v = d.textMuted; break;
        case Tone::TextFaint: v = d.textFaint; break;
        case Tone::Accent: v = d.accent; break;
        case Tone::AccentHover: v = d.accentHover; break;
        case Tone::AccentPressed: v = d.accentPressed; break;
        case Tone::Hover: v = d.hover; break;
        case Tone::Selection: v = d.selection; break;
        case Tone::InputBg: v = d.inputBg; break;
        case Tone::InputBorder: v = d.inputBorder; break;
        case Tone::ItemHover: v = d.itemHover; break;
        case Tone::StatusBg: v = d.statusBg; break;
        case Tone::TooltipBg: v = d.tooltipBg; break;
        case Tone::SuccessBg: v = d.successBg; break;
        case Tone::SuccessText: v = d.successText; break;
        case Tone::PillBg: v = d.pillBg; break;
        case Tone::PillText: v = d.pillText; break;
        case Tone::PillBorder: v = d.pillBorder; break;
        case Tone::Danger: v = d.danger; break;
        case Tone::DisabledBg: v = d.disabledBg; break;
        case Tone::DisabledText: v = d.disabledText; break;
        case Tone::DisabledBorder: v = d.disabledBorder; break;
        case Tone::ScrollHandle: v = d.scrollHandle; break;
        case Tone::White: v = d.white; break;
        case Tone::TimelineTop: v = d.timelineTop; break;
        case Tone::TimelineBottom: v = d.timelineBottom; break;
        case Tone::TimelineBorder: v = d.timelineBorder; break;
        case Tone::TimelineRuler: v = d.timelineRuler; break;
        case Tone::TimelineEmptyText: v = d.timelineEmptyText; break;
        case Tone::SegNormalA: v = d.segNormalA; break;
        case Tone::SegNormalB: v = d.segNormalB; break;
        case Tone::SegHoverA: v = d.segHoverA; break;
        case Tone::SegHoverB: v = d.segHoverB; break;
        case Tone::SegSelectedA: v = d.segSelectedA; break;
        case Tone::SegSelectedB: v = d.segSelectedB; break;
        case Tone::SegText: v = d.segText; break;
        case Tone::SegSelectedText: v = d.segSelectedText; break;
        case Tone::SegBorder: v = d.segBorder; break;
        case Tone::PrimaryDisabledBg: v = d.primaryDisabledBg; break;
        case Tone::PrimaryDisabledText: v = d.primaryDisabledText; break;
        case Tone::CheckIndicatorBg: v = d.checkIndicatorBg; break;
        case Tone::CheckIndicatorBorder: v = d.checkIndicatorBorder; break;
    }
    return QColor(QString::fromLatin1(v));
}

QPalette palette() {
    QPalette p;
    p.setColor(QPalette::Window, color(Tone::Window));
    p.setColor(QPalette::WindowText, color(Tone::Text));
    p.setColor(QPalette::Base, color(Tone::Panel));
    p.setColor(QPalette::AlternateBase, color(Tone::PanelAlt));
    p.setColor(QPalette::Text, color(Tone::Text));
    p.setColor(QPalette::Button, color(Tone::PanelAlt));
    p.setColor(QPalette::ButtonText, color(Tone::Text));
    p.setColor(QPalette::Highlight, color(Tone::Accent));
    p.setColor(QPalette::HighlightedText, color(Tone::White));
    p.setColor(QPalette::ToolTipBase, color(Tone::TooltipBg));
    p.setColor(QPalette::ToolTipText, color(Tone::Text));
    p.setColor(QPalette::PlaceholderText, color(Tone::TextFaint));
    p.setColor(QPalette::Disabled, QPalette::Text, color(Tone::DisabledText));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, color(Tone::DisabledText));
    p.setColor(QPalette::Disabled, QPalette::WindowText, color(Tone::DisabledText));
    return p;
}

QString styleSheet() { return expandQss(); }

}  // namespace ui

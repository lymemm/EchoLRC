// EchoLRC 桌面端入口（Qt6 Widgets）
#include "mainwindow.h"
#include "ui.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFile>
#include <QPalette>
#include <QStyle>
#include <QFont>
#include <QMessageBox>
#include <QSettings>
#include <memory>
#include <QStyleHints>
#include <QGuiApplication>
#include <QWindow>
#include <QSessionManager>
#include <QStyleFactory>
#include <QTextStream>
#include <QTimer>
#include <QProcessEnvironment>

#include <cstdio>
#include <exception>

#include "echolrc/log.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

// v0.6.3：把 Qt 自身的 debug/warning/critical/fatal 消息写入同一份本地日志，便于还原运行过程；
// 仍保留 stderr 输出，不改变正常运行行为。
static void echolrcQtMessageHandler(QtMsgType type, const QMessageLogContext &ctx, const QString &msg) {
    const QByteArray utf8 = msg.toUtf8();
    const QByteArray cat = ctx.category ? QByteArray(ctx.category) : QByteArray("general");
    const QByteArray where = (ctx.file && *ctx.file) ? QByteArray(" (") + QByteArray(ctx.file) + ":" + QByteArray::number(ctx.line) + ")" : QByteArray();
    switch (type) {
    case QtDebugMsg: echolrc::logDebug("qt." + cat.toStdString(), utf8.toStdString() + where.toStdString()); break;
    case QtInfoMsg: echolrc::logInfo("qt." + cat.toStdString(), utf8.toStdString() + where.toStdString()); break;
    case QtWarningMsg: echolrc::logWarn("qt." + cat.toStdString(), utf8.toStdString() + where.toStdString()); break;
    case QtCriticalMsg: echolrc::logError("qt." + cat.toStdString(), utf8.toStdString() + where.toStdString()); break;
    case QtFatalMsg: echolrc::logError("qt.fatal", utf8.toStdString() + where.toStdString()); break;
    }
    std::fprintf(stderr, "[qt] %s%s\n", utf8.constData(), where.constData());
    if (type == QtFatalMsg) { echolrc::Logger::instance().flush(); std::abort(); }
}

#ifdef _WIN32
static LONG WINAPI echolrcUnhandledExceptionFilter(EXCEPTION_POINTERS *info) {
    char buf[512];
    HMODULE mod = GetModuleHandleW(nullptr);
    const unsigned long long base = reinterpret_cast<unsigned long long>(mod);
    const unsigned long long addr = info && info->ExceptionRecord ? reinterpret_cast<unsigned long long>(info->ExceptionRecord->ExceptionAddress) : 0;
    std::snprintf(buf, sizeof(buf), "UNHANDLED EXCEPTION code=0x%08lX address=0x%llX moduleBase=0x%llX rva=0x%llX\n",
                  info && info->ExceptionRecord ? static_cast<unsigned long>(info->ExceptionRecord->ExceptionCode) : 0UL, addr, base, addr - base);
    echolrc::logError("crash", std::string(buf) + "进程即将由系统崩溃处理结束；以上 rva 为相对 EchoLRC.exe 基址的偏移。");
    if (info && info->ExceptionRecord && info->ExceptionRecord->ExceptionCode == 0xC0000005 && info->ExceptionRecord->NumberParameters >= 2) {
        const auto kind = info->ExceptionRecord->ExceptionInformation[0];
        std::snprintf(buf, sizeof(buf), "ACCESS_VIOLATION kind=%s targetAddress=0x%llX",
                      kind == 0 ? "READ" : (kind == 1 ? "WRITE" : (kind == 8 ? "EXECUTE(DEP)" : "OTHER")),
                      static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[1]));
        echolrc::logError("crash", buf);
    }
    void *frames[64];
    const USHORT n = CaptureStackBackTrace(0, 64, frames, nullptr);
    std::string stack = "STACK_TRACE (raw return addresses; map modules with the WER dump or Windows Event Viewer):";
    for (USHORT i = 0; i < n; ++i) {
        const unsigned long long a = reinterpret_cast<unsigned long long>(frames[i]);
        std::snprintf(buf, sizeof(buf), "\n  #%02u 0x%016llX", static_cast<unsigned>(i), a);
        stack += buf;
    }
    echolrc::logError("crash", stack);
    echolrc::logInfo("crash", "提示：Windows 事件查看器 Application Error 记录包含出错模块名；本日志给出异常码、地址与原始栈回溯。");
    echolrc::Logger::instance().flush();
    return EXCEPTION_CONTINUE_SEARCH;  // 继续交给 WER，保留系统崩溃转储/事件日志
}
#endif

int main(int argc, char **argv) {
#ifdef _WIN32
    SetUnhandledExceptionFilter(echolrcUnhandledExceptionFilter);
#endif
    std::set_terminate([]() {
        echolrc::logError("crash", "std::terminate called (uncaught C++ exception or std::terminate requested)");
        echolrc::Logger::instance().flush();
        std::abort();
    });
    qInstallMessageHandler(echolrcQtMessageHandler);
    QApplication app(argc, argv);
    // ---------- Linux Wayland 适配 ----------
    // 1) 桌面文件基名（Wayland app_id 需与 echoLRC.desktop 的 StartupWMClass / 文件名一致，任务栏/多显示器才能正确归组）
    QGuiApplication::setDesktopFileName(QStringLiteral("echolrc"));
    // 2) Wayland 会话下客户端窗口装饰由 xdg-decoration 协议协商，Qt 6 默认启用；不强制设置
    //    QT_QPA_PLATFORM。若用户在原生 Wayland 下遇到输入法/组合键问题可设置 ECHOLRC_QT_PLATFORM=xcb
    //    回退到 XWayland（xcb）；我们只读取一次并给出提示，不改写用户已经显式设置的 QT_QPA_PLATFORM。
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        const QString fallback = qEnvironmentVariable("ECHOLRC_QT_PLATFORM");
        if (fallback == QLatin1String("xcb") || fallback == QLatin1String("wayland")) qputenv("QT_QPA_PLATFORM", fallback.toUtf8());
    }
    // 3) 分数缩放（Wayland 常见 125%/150%）：要读清进程启动时环境变量，若未设置则 Qt 默认按整数/小数取整；
    //    这里仅设置取整策略为 PassThrough，让 Qt 使用 Wayland compositor 提供的逻辑 DPI。
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    // 4) 窗口类名（x11/xcb 与部分 Wayland compositor 通过 WM_CLASS 归组）
    QApplication::setApplicationName(QStringLiteral("EchoLRC"));
    QApplication::setApplicationDisplayName(QStringLiteral("EchoLRC"));
    QApplication::setApplicationVersion(QString::fromLatin1(echolrc::kVersion));
    QApplication::setOrganizationName(QStringLiteral("lymemm"));
    QApplication::setOrganizationDomain(QStringLiteral("github.com"));
    // Fusion 风格：不随各发行版桌面主题变形；配色/语言完全由应用内设置决定（保存于 QSettings: ui/language, ui/theme）
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    {
        // 启动时按已保存偏好初始化调色板与 QSS（MainWindow 构造时会再次同步主题）
        const std::unique_ptr<QSettings> _settings(ui::appSettings());
        const QSettings &settings = *_settings;
        const QString envTheme = qEnvironmentVariable("ECHOLRC_UI_THEME");
        const QString theme = envTheme.isEmpty() ? settings.value(QStringLiteral("ui/theme"), QStringLiteral("dark")).toString() : envTheme;
        bool darkMode = true;
        if (theme == QLatin1String("light")) darkMode = false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        else if (theme == QLatin1String("auto")) darkMode = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#else
        else if (theme == QLatin1String("auto")) darkMode = QApplication::palette().color(QPalette::Window).lightness() < 128;
#endif
        ui::setDark(darkMode);
        const QString envLang = qEnvironmentVariable("ECHOLRC_UI_LANG");
        ui::setEnglish(envLang.isEmpty() ? settings.value(QStringLiteral("ui/language"), QStringLiteral("zh")).toString() == QLatin1String("en") : envLang == QLatin1String("en"));
        QApplication::setPalette(ui::palette());
        app.setStyleSheet(ui::styleSheet());
    }
#ifndef Q_OS_LINUX
    {
        QFont font(QStringLiteral("Microsoft YaHei UI"));
        font.setPointSize(9);
        QApplication::setFont(font);
    }
#else
    // Linux 发行版字体各异：交给 fontconfig / Qt 选择可用中文字体，避免强制指定不存在的字体
    {
        QFont font = QApplication::font();
        font.setPointSize(10);
        QApplication::setFont(font);
    }
#endif

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("EchoLRC — offline audio transcription & lyrics generator"));
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption screenshotOption(QStringList() << "screenshot", QStringLiteral("Render the main window to a PNG and exit (for tests)"), QStringLiteral("png"));
    parser.addOption(screenshotOption);
    QCommandLineOption audioOption(QStringList() << "audio", QStringLiteral("Load an audio file at startup (for tests)"), QStringLiteral("file"));
    parser.addOption(audioOption);
    QCommandLineOption themeOption(QStringLiteral("ui-theme"), QStringLiteral("界面主题：dark | light（仅本次运行覆盖）"), QStringLiteral("theme"));
    parser.addOption(themeOption);
    QCommandLineOption langOption(QStringLiteral("ui-lang"), QStringLiteral("界面语言：zh | en（仅本次运行覆盖）"), QStringLiteral("lang"));
    parser.addOption(langOption);
    parser.process(app);
    const QString cliTheme = parser.value(themeOption);
    const QString cliLang = parser.value(langOption);
    if (cliLang == QLatin1String("en") || cliLang == QLatin1String("zh")) qputenv("ECHOLRC_UI_LANG", cliLang.toUtf8());
    if (cliTheme == QLatin1String("light")) qputenv("ECHOLRC_UI_THEME", "light");
    else if (cliTheme == QLatin1String("dark")) qputenv("ECHOLRC_UI_THEME", "dark");

    if (!qEnvironmentVariableIsEmpty("ECHOLRC_DEBUG_UI")) {
        std::fprintf(stderr, "[EchoLRC] Qt platform=%s desktop=%s\n", QGuiApplication::platformName().toUtf8().constData(), QGuiApplication::desktopFileName().toUtf8().constData());
    }
    MainWindow window;
    window.show();
#ifdef _WIN32
    // 仅测试崩溃日志使用的隐藏钩子：触发空指针写入(0xC0000005)，验证未处理异常日志/栈写入。
    if (qEnvironmentVariableIsSet("ECHOLRC_TEST_CRASH_ACCESS_VIOLATION")) {
        QTimer::singleShot(1500, &app, []() { volatile int *bad = nullptr; *bad = 42; });
    }
#endif

    const QString audio = parser.value(audioOption);
    if (!audio.isEmpty()) {
        window.loadAudioForTest(audio);
    }

    const QString shot = parser.value(screenshotOption);
    if (!shot.isEmpty()) {
        window.prepareScreenshotForTest();
        // 等待事件循环完成布局与渲染
        const int shotDelay = qEnvironmentVariableIntValue("ECHOLRC_UI_SHOT_DELAY");
        QTimer::singleShot(shotDelay > 0 ? shotDelay : 900, &app, [&]() {
            window.grab().save(shot);
            window.close();  // 触发 closeEvent：保存停靠布局与窗口几何（测试恢复用）
            app.quit();
        });
    }
    return app.exec();
}

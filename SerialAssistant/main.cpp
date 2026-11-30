/**
 * @file main.cpp
 * @brief 三轴波形应用入口。
 */

#include "backend/io/serial_port_controller.h"
#include "backend/protocol/vibration_session.h"
#include "backend/protocol/inclinometer_session.h"
#include "backend/settings/settings_manager.h"
#include "backend/plot/accel_controller.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QFontDatabase>
#include <QFont>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlError>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTextStream>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <memory>

namespace {
void messageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg)
{
    static QFile file(QStandardPaths::writableLocation(QStandardPaths::TempLocation)
                      + QStringLiteral("/SerialAssistant.log"));
    static bool opened = false;
    if (!opened) {
        (void)file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
        opened = true;
    }
    QTextStream ts(&file);
    const char* level = "INFO";
    switch (type) {
    case QtDebugMsg:    level = "DEBUG"; break;
    case QtInfoMsg:     level = "INFO";  break;
    case QtWarningMsg:  level = "WARN";  break;
    case QtCriticalMsg: level = "CRIT";  break;
    case QtFatalMsg:    level = "FATAL"; break;
    }
    ts << QDateTime::currentDateTime().toString(Qt::ISODateWithMs)
       << " [" << level << "] " << msg;
    if (ctx.file) ts << "  (" << ctx.file << ":" << ctx.line << ")";
    ts << "\n";
    ts.flush();
    fprintf(stderr, "%s\n", msg.toLocal8Bit().constData());
    fflush(stderr);
}
}  // namespace

int main(int argc, char* argv[])
{
    qInstallMessageHandler(messageHandler);
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QGuiApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("XYKJ"));
#ifdef SERIAL_ASSISTANT_INCLINOMETER
    constexpr bool inclinometerBuild = true;
    QCoreApplication::setApplicationName(QStringLiteral("InclinometerAssistant"));
#else
    constexpr bool inclinometerBuild = false;
    QCoreApplication::setApplicationName(QStringLiteral("SerialAssistant"));
#endif
    // 启动验证和日志回放使用临时配置，避免打开用户的串口。
    const auto args = app.arguments();
    const bool smokeTest = args.contains(QStringLiteral("--smoke-test")) ||
                           args.contains(QStringLiteral("--plot-smoke"));
    const int logArg = args.indexOf(QStringLiteral("--plot-log"));
    std::unique_ptr<QTemporaryDir> smokeSettings;
    if (smokeTest || logArg >= 0) {
        smokeSettings = std::make_unique<QTemporaryDir>();
        if (!smokeSettings->isValid()) return 2;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, smokeSettings->path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, smokeSettings->path());
    }
    app.setWindowIcon(QIcon(QStringLiteral(":/qt/qml/SerialAssistant/qml/assets/icons/app_icon.png")));
    // 离屏验证使用系统中文字体，避免仅找到图标字体而使预览乱码。
    if (QGuiApplication::platformName()==QStringLiteral("offscreen")) {
        QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/msyh.ttc"));
        app.setFont(QFont(QStringLiteral("Microsoft YaHei")));
    }

    SettingsManager settingsManager;
    SerialPortController serialPortController(&settingsManager);
    AccelController accelController;
#ifdef SERIAL_ASSISTANT_INCLINOMETER
    InclinometerSession deviceSession(&serialPortController, &accelController);
#else
    VibrationSession deviceSession(&serialPortController, &accelController);
    QObject::connect(&serialPortController,&SerialPortController::dataReceived,&accelController,&AccelController::ingest);
#endif
    QObject::connect(&serialPortController,&SerialPortController::isOpenChanged,&accelController,[&]{
        accelController.setLiveConnected(serialPortController.isOpen());
    });
    QObject::connect(&serialPortController,&SerialPortController::transferActiveChanged,&accelController,&AccelController::resetInput);
    accelController.setLiveConnected(serialPortController.isOpen());

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("settingsManager"), &settingsManager);
    engine.rootContext()->setContextProperty(QStringLiteral("serialController"), &serialPortController);
    engine.rootContext()->setContextProperty(QStringLiteral("accelController"), &accelController);
    engine.rootContext()->setContextProperty(QStringLiteral("inclinometerBuild"), inclinometerBuild);
    engine.rootContext()->setContextProperty(QStringLiteral("deviceSession"), &deviceSession);
    const QFileInfo manual(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("user-manual.docx")));
    engine.rootContext()->setContextProperty(QStringLiteral("userManualUrl"),
        manual.isFile() ? QUrl::fromLocalFile(manual.absoluteFilePath()) : QUrl{});

    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreationFailed,
        &app,
        [](const QUrl& url) {
            qCritical() << "QML object creation failed for" << url.toString();
            QCoreApplication::exit(-1);
        },
        Qt::QueuedConnection);

    QObject::connect(
        &engine,
        &QQmlApplicationEngine::warnings,
        &app,
        [](const QList<QQmlError>& warnings) {
            for (const QQmlError& warning : warnings)
                qWarning().noquote() << warning.toString();
        });

    engine.loadFromModule(QStringLiteral("SerialAssistant"), QStringLiteral("Main"));
    if (engine.rootObjects().isEmpty()) {
        qCritical() << "No QML root objects were created.";
        return -1;
    }
    if (!inclinometerBuild && logArg>=0 && logArg+1<args.size()) {
        accelController.loadLog(QUrl::fromLocalFile(args.at(logArg+1)));
    }
    if (smokeTest) {
        const int picture=args.indexOf(QStringLiteral("--plot-image"));
        if (picture>=0 && picture+1<args.size()) {
            const QString path=args.at(picture+1);
            QTimer::singleShot(1400,&app,[&engine,path]{
                auto *window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
                if (!window || !window->grabWindow().save(path)) QCoreApplication::exit(3);
            });
        }
        QTimer::singleShot(2000,&app,&QCoreApplication::quit);
    }
    return app.exec();
}


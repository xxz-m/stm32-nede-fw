/**
 * @file ymodem_ui_tests.cpp
 * @brief 表现层测试：用模拟后端验证真实 QML 卡片的选择、发送、取消和进度绑定。
 * @note Qt Quick 离屏事件循环，不连接串口或云端，不读取用户配置。
 */
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QtTest>
#include <memory>

class YmodemUiTests : public QObject
{
    Q_OBJECT
private slots:
    void controlsAndProgress()
    {
        const QString base = QStringLiteral(SERIAL_ASSISTANT_SOURCE_DIR) + "/qml/";
        const QList<QPair<QString, QString>> types = {
            {"EPaneCard", "components/EPaneCard.qml"}, {"EButton", "components/EButton.qml"},
            {"ETheme", "components/ETheme.qml"}, {"MaterialIcon", "components/MaterialIcon.qml"},
            {"YmodemSendCard", "components/cards/YmodemSendCard.qml"},
            {"FirmwareUpgradeDialog", "components/cards/FirmwareUpgradeDialog.qml"}};
        for (const auto& [name, path] : types)
            qmlRegisterType(QUrl::fromLocalFile(base + path), "SerialAssistant", 1, 0, name.toLatin1().constData());
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
import QtQuick
import SerialAssistant 1.0
Item {
    width: 1000; height: 160
    ETheme { id: palette }
    QtObject {
        id: backend; objectName: "backend"
        property bool active: false
        property string fileName: ""
        property string wireFileName: "firmware.bin"
        property double totalBytes: 1537
        property double sentBytes: 0
        property double progress: 0
        property string statusText: "Ready"
        property string errorText: ""
        property int retryCount: 0
        property int blockSize: 1024
        property bool firmwareMode: false
        function start() { active = true }
        function cancel() { active = false }
    }
    YmodemSendCard {
        objectName: "card"
        width: parent.width; height: 104
        theme: palette; transfer: backend; portOpen: false
    }
    QtObject {
        id: serial; objectName: "serial"
        property bool isOpen: false
        property string portName: "TEST"
        property int baudRate: 115200
        function openPort() { isOpen = true }
    }
    FirmwareUpgradeDialog {
        objectName: "upgradeDialog"
        theme: palette; transfer: backend; serialBackend: serial
    }
})", QUrl());
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root != nullptr, qPrintable(component.errorString()));
        auto* card = root->findChild<QQuickItem*>("card");
        auto* backend = root->findChild<QObject*>("backend");
        auto* start = root->findChild<QQuickItem*>("ymodemStartButton");
        auto* choose = root->findChild<QQuickItem*>("ymodemChooseButton");
        auto* block = root->findChild<QQuickItem*>("ymodemBlockSize");
        auto* progress = root->findChild<QObject*>("ymodemProgress");
        auto* mode = root->findChild<QQuickItem*>("firmwareModeCheck");
        QVERIFY(card && backend && start && choose && block && progress);
        QQuickWindow window;
        window.resize(1000, 160);
        auto* item = qobject_cast<QQuickItem*>(root.get());
        item->setParentItem(window.contentItem());
        window.show(); QTest::qWait(50);
        QVERIFY(mode);
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                          mode->mapToScene(QPointF(mode->width()/2, mode->height()/2)).toPoint());
        QTRY_VERIFY(backend->property("firmwareMode").toBool());
        QVERIFY(!start->isEnabled());
        backend->setProperty("fileName", "firmware.bin");
        QVERIFY(!start->isEnabled());
        card->setProperty("portOpen", true);
        QTRY_VERIFY(start->isEnabled());
        QSignalSpy chooseSignal(card, SIGNAL(chooseFile()));
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                          choose->mapToScene(QPointF(choose->width()/2, choose->height()/2)).toPoint());
        QCOMPARE(chooseSignal.size(), 1);
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                          start->mapToScene(QPointF(start->width()/2, start->height()/2)).toPoint());
        QTRY_VERIFY(backend->property("active").toBool());
        QVERIFY(!choose->isEnabled()); QVERIFY(!block->isEnabled());
        QVERIFY(!mode->isEnabled());
        backend->setProperty("progress", 0.5);
        backend->setProperty("sentBytes", 768);
        QTRY_COMPARE(progress->property("value").toDouble(), 0.5);
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                          start->mapToScene(QPointF(start->width()/2, start->height()/2)).toPoint());
        QTRY_VERIFY(!backend->property("active").toBool());
        QVERIFY(choose->isEnabled()); QVERIFY(block->isEnabled());
        QVERIFY(start->mapToScene(QPointF(start->width(), 0)).x() <= window.width());
        // 独立升级窗口无需滚动控制台即可进入，并默认选择项目升级模式。
        window.resize(1000, 600);
        item->setHeight(600);
        auto* upgrade = root->findChild<QObject*>("upgradeDialog");
        QVERIFY(upgrade);
        QVERIFY(QMetaObject::invokeMethod(upgrade, "open"));
        QTRY_VERIFY(upgrade->property("visible").toBool());
        QTRY_VERIFY(backend->property("firmwareMode").toBool());
        auto* portButton = upgrade->findChild<QQuickItem*>("upgradeOpenPortButton");
        QVERIFY(portButton && portButton->isEnabled());
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                          portButton->mapToScene(QPointF(portButton->width()/2, portButton->height()/2)).toPoint());
        QTRY_VERIFY(root->findChild<QObject*>("serial")->property("isOpen").toBool());
        QVERIFY(QMetaObject::invokeMethod(upgrade, "close"));
        QTRY_VERIFY(!upgrade->property("visible").toBool());
    }
};

int main(int argc, char** argv)
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QGuiApplication app(argc, argv);
    YmodemUiTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "ymodem_ui_tests.moc"

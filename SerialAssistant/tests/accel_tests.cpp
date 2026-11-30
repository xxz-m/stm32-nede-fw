/** @file accel_tests.cpp
 * @brief 真实解析/缓存/CSV/QML曲线交互验证，不自动打开物理串口。
 */
#include "../backend/protocol/adxl355_parser.h"
#include "../backend/plot/accel_controller.h"
#include "../backend/plot/accel_plot.h"
#include <QGuiApplication>
#include <QQuickStyle>
#include <QQmlEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QPainter>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QFile>
#include <QtTest>
#include <QtTest/qtestwheel.h>
#include <memory>

static QByteArray sample(quint32 seq=1,quint32 ms=100)
{
    return "ADXL355 seq="+QByteArray::number(seq)+" ms="+QByteArray::number(ms)+
        " raw=-1,0,256000 mg=-0.004,0.000,1000.000\r\n";
}
class AccelTests : public QObject {
    Q_OBJECT
private slots:
    void arbitrarySplitsAndCoalescedFrames()
    {
        const auto bytes=sample(1,100)+sample(2,200);
        for (int cut=0;cut<=bytes.size();++cut) {
            Adxl355Parser parser; auto frames=parser.feed(bytes.left(cut)); frames+=parser.feed(bytes.mid(cut));
            QCOMPARE(frames.size(),2); QCOMPARE(frames[0].kind,AccelFrame::Sample);
            QCOMPARE(frames[0].sample.raw[0],-1); QCOMPARE(frames[1].sample.mg[2],1000.0);
        }
        Adxl355Parser parser; QList<AccelFrame> frames;
        for (char byte:bytes) frames+=parser.feed(QByteArray(1,byte));
        QCOMPARE(frames.size(),2);
    }
    void rejectsMalformedAndRecoversAfterOverlongLine()
    {
        Adxl355Parser parser;
        QVERIFY(parser.feed("heartbeat\n").empty());
        auto malformed=sample(); malformed.replace("256000","999999");
        QCOMPARE(parser.feed(malformed).first().kind,AccelFrame::Invalid);
        malformed=sample(); malformed.replace("1000.000","nan");
        QCOMPARE(parser.feed(malformed).first().kind,AccelFrame::Invalid);
        auto frames=parser.feed(QByteArray(3000,'x')+'\n'+sample());
        QCOMPARE(frames.size(),2); QCOMPARE(frames[0].kind,AccelFrame::Invalid); QCOMPARE(frames[1].kind,AccelFrame::Sample);
    }
    void lossDuplicatesResetAndWrap()
    {
        AccelController c; c.ingest(sample(1,100)+sample(3,300)+sample(3,300));
        QCOMPARE(c.received(),qulonglong(2)); QCOMPARE(c.missing(),qulonglong(1)); QCOMPARE(c.duplicates(),qulonglong(1));
        QVERIFY(c.samples().back().gap);
        c.ingest(sample(1,100)); QCOMPARE(c.resets(),1); QCOMPARE(c.pointCount(),1);
        c.clear(); c.ingest(sample(0xFFFFFFFEU,0xFFFFFFF0U)+sample(0xFFFFFFFFU,16));
        QCOMPARE(c.pointCount(),2); QCOMPARE(c.samples().back().seconds,0.032); QCOMPARE(c.resets(),0);
        c.ingest(sample(0,48)); QCOMPARE(c.pointCount(),3); QCOMPARE(c.missing(),qulonglong(0));
    }
    void boundedCacheAndBatchedNotifications()
    {
        AccelController c; QSignalSpy updates(&c,&AccelController::changed);
        QByteArray data; for (int i=0;i<6500;++i) data+=sample(i+1,i*100);
        c.ingest(data); QCOMPARE(c.pointCount(),6000); QCOMPARE(c.received(),qulonglong(6500));
        QCOMPARE(updates.size(),0); QTRY_COMPARE(updates.size(),1);
        c.setPaused(true); c.ingest(sample(6501,650000)); QCOMPARE(c.received(),qulonglong(6501));
        c.clear(); QCOMPARE(c.pointCount(),0); QCOMPARE(c.missing(),qulonglong(0));
    }
    void binaryCacheKeepsDisplayWindowAndRendersShortPeaks()
    {
        AccelController controller;
        const auto ingest = [&](int first, int count, int periodUs = 500) {
            QList<VibrationProtocol::Sample> samples;
            samples.reserve(count);
            for (int i=first;i<first+count;++i) {
                VibrationProtocol::Sample sample;
                sample.us=quint32(i*periodUs);
                if (i==120020) {
                    sample.g[0]=1.0f;
                } else if (i==120021) {
                    sample.g[0]=-1.0f;
                }
                samples.append(sample);
            }
            controller.ingestBinary(samples,4,first==0);
        };

        ingest(0,12328);
        QCOMPARE(controller.pointCount(),12328);
        QCOMPARE(controller.samples().front().seconds,0.0);
        QCOMPARE(controller.bufferSeconds(),6.1635);
        ingest(12328,20001-12328);
        QCOMPARE(controller.pointCount(),20001);
        QCOMPARE(controller.bufferSeconds(),10.0);

        constexpr int total=240005;
        ingest(20001,total-20001);
        QCOMPARE(controller.received(),qulonglong(total));
        QCOMPARE(controller.pointCount(),240001);
        QCOMPARE(controller.samples().front().sequence,quint32(5));
        QCOMPARE(controller.bufferSeconds(),120.0);

        AccelPlot chart;
        chart.setWidth(900);
        chart.setHeight(300);
        chart.setAxisMask(1);
        chart.setTimeWindow(120);
        chart.setController(&controller);
        QImage image(900,300,QImage::Format_ARGB32_Premultiplied);
        const auto render = [&] {
            image.fill(Qt::white);
            QPainter painter(&image);
            chart.paint(&painter);
        };
        render();

        // 两个相邻峰值落在同一像素列，放大到 120 秒时仍应看到正负峰。
        const auto hasBlue = [&](int firstY,int lastY) {
            for (int y=firstY;y<lastY;++y) {
                for (int x=481;x<=487;++x) {
                    const QColor pixel=image.pixelColor(x,y);
                    if (pixel.blue()>pixel.red()+80 && pixel.blue()>pixel.green()+35) {
                        return true;
                    }
                }
            }
            return false;
        };
        QVERIFY(hasBlue(45,80));
        QVERIFY(hasBlue(220,257));

        controller.setPaused(true);
        chart.setTimeWindow(10);
        chart.setHistoryPosition(0);
        QCOMPARE(chart.windowStart(),0.002);
        render();
        QVERIFY(!hasBlue(45,80));
        QVERIFY(!hasBlue(220,257));
        controller.setPaused(false);

        // 500 Hz 达到时间上限时，点数仍远低于 2 kHz 对应的保护上限。
        ingest(0,61001,2000);
        QCOMPARE(controller.pointCount(),60001);
        QCOMPARE(controller.samples().front().sequence,quint32(1001));
        QCOMPARE(controller.bufferSeconds(),120.0);
    }
    void readLogWithTimestampInsideNumberAndExportCsv()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QFile file(dir.filePath(QStringLiteral("测试 日志.txt"))); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("[20:17:04.857] Rx: ADXL355 READY id=AD,1D,ED rev=1 range=2g odr_code=7\r\n");
        file.write("ADXL355 seq=1 ms=100 raw=-1,0,2560\r\n[20:17:04.957] Rx: 00 mg=-0.004,0.000,1000.0\r\n[20:17:05.057] Rx: 00\r\n");
        file.write(sample(2,200)); file.close();
        AccelController c; QVERIFY(c.loadLog(QUrl::fromLocalFile(file.fileName())));
        QCOMPARE(c.pointCount(),2); QCOMPARE(c.z(),1000.0); QCOMPARE(c.invalid(),qulonglong(0));
        const QString csv=dir.filePath(QStringLiteral("三轴.csv")); QVERIFY(c.exportCsv(QUrl::fromLocalFile(csv)));
        QFile saved(csv); QVERIFY(saved.open(QIODevice::ReadOnly)); auto content=saved.readAll();
        QVERIFY(content.contains("1,100,0.000,-1,0,256000,-0.004,0.000,1000.000,0"));
        QCOMPARE(content.count('\n'),3);
        c.setLiveConnected(true); QVERIFY(!c.loadLog(QUrl::fromLocalFile(file.fileName()))); QCOMPARE(c.pointCount(),2);
    }
    void readyErrorsAndReconnectDiscardPartial()
    {
        AccelController c; c.ingest("ADXL355 ERROR code=2 id=FF,FF,FF\n"); QVERIFY(c.deviceError());
        c.ingest(sample()); QVERIFY(!c.deviceError());
        c.ingest(sample(2,200).left(15)); c.resetInput(); c.ingest(sample(5,500));
        QCOMPARE(c.pointCount(),1); QCOMPARE(c.samples().back().sequence,quint32(5));
    }
    void hoverReadsNearestAxisAndSkipsEmptyTime()
    {
        AccelController controller;
        QList<VibrationProtocol::Sample> samples;
        for (quint32 time : {0U,1000000U,2000000U}) {
            samples.append({{0.1f,0.2f,0.3f},280,time});
        }
        controller.ingestBinary(samples,4,true);
        controller.setPaused(true);

        QQuickWindow window;
        window.resize(930,470);
        AccelPlot chart(window.contentItem());
        chart.setWidth(900);
        chart.setHeight(450);
        chart.setController(&controller);
        window.show();
        QTest::qWait(30);

        const auto render = [&] {
            QImage image(900,450,QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::white);
            QPainter painter(&image);
            chart.paint(&painter);
            painter.end();
            return image;
        };
        for (bool stacked : {false,true}) {
            chart.setStacked(stacked);
            QTest::mouseMove(&window,QPoint(915,420));
            const auto baseline=render();
            QTest::mouseMove(&window,QPoint(165,226));
            const auto hovered=render();
            QCOMPARE(hovered.pixelColor(165,228),QColor("#16A085"));
            QVERIFY(hovered.pixelColor(165,228)!=baseline.pixelColor(165,228));

            QTest::mouseMove(&window,QPoint(500,226)); // 采样只到 2 秒。
            QCOMPARE(render(),baseline);
            QTest::mouseMove(&window,QPoint(165,226));
            QTest::mouseMove(&window,QPoint(915,420));
            QCOMPARE(render(),baseline);
        }
    }
    void wheelZoomKeepsTimeUnderCursorAndRestoresLiveWindow()
    {
        AccelController controller;
        controller.ingest(sample(1,100)+sample(2,15100)+sample(3,30100)+
                          sample(4,35100)+sample(5,40100));
        QQuickWindow window;
        window.resize(930,470);
        AccelPlot chart(window.contentItem());
        chart.setWidth(900);
        chart.setHeight(450);
        chart.setController(&controller);
        window.show();
        QTest::qWait(30);

        QCOMPARE(chart.timeWindow(),10.0);
        QCOMPARE(chart.windowStart(),30.0);
        QTest::wheelEvent(&window,QPointF(50,220),QPoint(0,120));
        QVERIFY(!controller.paused());

        // 图的横向中央对应 35 秒。放大和缩小时该时刻应留在鼠标下。
        const QPointF cursor(484,220);
        QTest::wheelEvent(&window,cursor,QPoint(0,120));
        QVERIFY(controller.paused());
        QCOMPARE(chart.timeWindow(),8.0);
        QCOMPARE(chart.windowStart(),31.0);
        QTest::wheelEvent(&window,cursor,QPoint(0,-120));
        QCOMPARE(chart.timeWindow(),10.0);
        QCOMPARE(chart.windowStart(),30.0);

        QTest::wheelEvent(&window,cursor,QPoint(0,12000));
        QCOMPARE(chart.timeWindow(),0.05);
        QCOMPARE(chart.windowStart()+chart.timeWindow()/2,35.0);
        controller.ingest(sample(6,50100));
        QCOMPARE(controller.received(),qulonglong(6));
        QCOMPARE(chart.windowStart()+chart.timeWindow()/2,35.0);
        controller.setPaused(false);
        QCOMPARE(chart.timeWindow(),10.0);
        QCOMPARE(chart.windowStart(),40.0);
    }
    void realQmlControlsAndPainter()
    {
        const QString base=QStringLiteral(SERIAL_ASSISTANT_SOURCE_DIR)+"/qml/";
        for (const auto &[name,path]:QList<QPair<QString,QString>>{{"ETheme","components/ETheme.qml"},
            {"EButton","components/EButton.qml"},{"EDropdown","components/EDropdown.qml"},{"EInput","components/EInput.qml"},
            {"MaterialIcon","components/MaterialIcon.qml"},{"WaveformPanel","components/cards/WaveformPanel.qml"},
            {"SerialSettingsDialog","components/cards/SerialSettingsDialog.qml"},
            {"DeviceControlPanel","components/cards/DeviceControlPanel.qml"}})
            qmlRegisterType(QUrl::fromLocalFile(base+path),"SerialAssistant",1,0,name.toLatin1());
        qmlRegisterType<AccelPlot>("SerialAssistant",1,0,"AccelPlot");
        qmlRegisterUncreatableType<AccelController>("SerialAssistant",1,0,"AccelController",QStringLiteral("测试后端"));
        AccelController controller;
        controller.ingest(sample(1,100)+sample(2,15100)+sample(3,30100)+sample(4,40100));
        QTemporaryDir csvDirectory;
        QVERIFY(csvDirectory.isValid());
        const QUrl csvUrl=QUrl::fromLocalFile(csvDirectory.path());
        QQmlEngine engine; QQmlComponent component(&engine);
        engine.rootContext()->setContextProperty("testCsvDirectory",csvUrl);
        component.setData(R"(
import QtQuick
import QtQuick.Controls.Basic
import SerialAssistant 1.0
ApplicationWindow {
 visible: true; width: 1000; height: 700
 property string started: ""
 property bool resetRequested: false
 property int manualOpens: 0
 property int reconnectedAddress: 0
 function completeQuery(){ testDevice.capturing=false; testDevice.ready=true }
 function setProtocolBusy(busy){ testDevice.capturing=busy; testDevice.ready=!busy }
 ETheme { id: palette }
 QtObject { id: serial; objectName: "testSerial"; property var ports: ["COM_TEST"]; property string portName: "COM_TEST"
  property int baudRate: 115200; property int dataBits: 8; property int parity: 0; property int stopBits: 1
  property int flowControl: 0; property bool transferActive: false; property bool isOpen: false
  property int opens: 0
  property string errorText: ""
  onBaudRateChanged: if (isOpen) closePort()
  function openPort(){ ++opens; isOpen=true }
  function closePort(){ isOpen=false; transferActive=false; testDevice.active=false; resetRequested=false } }
 QtObject { id: testDevice; property bool active: false; property bool ready: false; property bool canRead: !capturing
  property bool capturing: false; property bool canReset: (ready || capturing) && !resetRequested
  property int address: ready || capturing ? 255 : 0; property int baudCode: 1; property int range: 2; property int hpf: 2
  property string status: "Test"; property var rates: [2000, 500]; property var baudChoices: [1, 3]
  function enable(address){ active=true; serial.transferActive=true; reconnectedAddress=address || 0 }
  function readConfig(){ ready=true }
  function limit(code, groups){ return 500 }
  function startCapture(hz, total, groups){ started = hz + "/" + total + "/" + groups; capturing=true; ready=false }
  function startListening(hz, groups, axes, threshold, hits, duration){
   started = hz + "/" + groups + "/" + axes + "/" + threshold + "/" + hits + "/" + duration
   capturing=true; ready=false
  }
  function resetDevice(){ active=true; serial.transferActive=true; resetRequested=true } }
 QtObject { id: preferences; property url csvDirectory: testCsvDirectory; property string csvDirectoryPath: String(csvDirectory) }
 WaveformPanel {
  anchors.fill: parent; theme: palette; backend: modelBackend
  serialBackend: serial; settings: preferences; device: testDevice
  openUserManual: function() { ++manualOpens; return true }
 }
})",QUrl());
        engine.rootContext()->setContextProperty("modelBackend",&controller);
        std::unique_ptr<QObject> root(component.create()); QVERIFY2(root,qPrintable(component.errorString()));
        auto *panel=root->findChild<QQuickItem*>("waveformPanel"); QVERIFY(panel);
        auto *window=qobject_cast<QQuickWindow*>(root.get()); QTest::qWait(80);
        auto *pause=root->findChild<QQuickItem*>("plotPause"); auto *chart=root->findChild<AccelPlot*>("accelPlot");
        QVERIFY(pause && chart); QVERIFY(chart->width()>500); QVERIFY(chart->height()>200);
        auto *slider=root->findChild<QQuickItem*>("plotHistorySlider");
        QVERIFY(slider && !slider->isVisible());
        QCOMPARE(chart->windowStart(),30.0);
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,pause->mapToScene(QPointF(pause->width()/2,pause->height()/2)).toPoint());
        QTRY_VERIFY(controller.paused());
        QTRY_VERIFY(slider->isVisible() && slider->isEnabled());
        const QPoint sliderRight=slider->mapToScene(QPointF(slider->width()-14,slider->height()/2)).toPoint();
        const QPoint sliderLeft=slider->mapToScene(QPointF(10,slider->height()/2)).toPoint();
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,sliderRight);
        QTest::mouseMove(window,sliderLeft,20);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,sliderLeft);
        QTRY_VERIFY(chart->windowStart()<2.0);
        const double selected=chart->windowStart();
        controller.ingest(sample(5,50100));
        QTest::qWait(50);
        QCOMPARE(controller.received(),qulonglong(5));
        QCOMPARE(chart->windowStart(),selected);
        panel->setVisible(false);
        panel->setVisible(true);
        QTRY_VERIFY(slider->isVisible());
        QCOMPARE(chart->windowStart(),selected);
        const auto click = [&](const char *name) {
            auto *item = root->findChild<QQuickItem*>(name);
            QVERIFY(item && item->isEnabled());
            const QPoint point = item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point);
            QTest::qWait(20);
        };
        click("plotPause");
        QVERIFY(!controller.paused());
        QVERIFY(!slider->isVisible());
        QCOMPARE(chart->historyPosition(),1.0);
        QCOMPARE(slider->property("value").toDouble(),1.0);
        QCOMPARE(chart->windowStart(),40.0);
        click("plotY");
        QCOMPARE(chart->axisMask(),5);
        click("plotY");
        QCOMPARE(chart->axisMask(),7);

        auto *deviceControl=root->findChild<QQuickItem*>("deviceControlPanel");
        QVERIFY(deviceControl && !deviceControl->isVisible());
        click("plotProtocol");
        QCOMPARE(root->property("manualOpens").toInt(),1);
        QVERIFY(!deviceControl->isVisible());
        click("plotSerialSettings");
        auto *baud=root->findChild<QQuickItem*>("serialSettingsBaud");
        QVERIFY(baud && baud->isVisible() && baud->isEnabled());
        auto *serial=root->findChild<QObject*>("testSerial");
        QVERIFY(serial);
        auto *baudPopup=baud->property("popup").value<QObject*>();
        QVERIFY(baudPopup);
        auto *baudList=baudPopup->property("contentItem").value<QQuickItem*>();
        QVERIFY(baudList);
        auto *rows=baudList->property("contentItem").value<QQuickItem*>();
        QVERIFY(rows);
        const auto selectBaud = [&](int value) {
            click("serialSettingsBaud");
            QTRY_VERIFY(baudPopup->property("visible").toBool());
            const auto baudRow = [rows, value] {
                for (auto *row : rows->childItems()) {
                    if (row->property("modelData").toInt() == value) return row;
                }
                return static_cast<QQuickItem*>(nullptr);
            };
            QTRY_VERIFY(baudRow());
            auto *row=baudRow();
            const auto center=row->mapToScene(QPointF(row->width()/2,row->height()/2)).toPoint();
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,center);
            QTRY_COMPARE(serial->property("baudRate").toInt(),value);
            QTRY_VERIFY(!baudPopup->property("visible").toBool());
        };
        selectBaud(256000);
        QVERIFY(!serial->property("isOpen").toBool());
        click("serialSettingsClose");
        click("plotExport");
        auto *csvDialog=root->findChild<QObject*>("plotCsvDialog");
        QVERIFY(csvDialog);
        QCOMPARE(csvDialog->property("currentFolder").toUrl(),csvUrl);
        QVERIFY(QMetaObject::invokeMethod(csvDialog,"close"));

        click("plotOpenPort");
        QVERIFY(deviceControl->isVisible());
        click("vibrationEnable");
        click("vibrationRead");
        click("vibrationCapture");
        QCOMPARE(root->property("started").toString(), QStringLiteral("500/2000/4"));
        QVERIFY(deviceControl->isVisible() && chart->isVisible());
        auto *mode = root->findChild<QQuickItem*>("vibrationMode");
        QVERIFY(mode && !mode->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(root.get(), "completeQuery"));
        QVERIFY(mode->isEnabled());
        QVERIFY(mode->setProperty("selectedValue", 2));
        click("vibrationCapture");
        QCOMPARE(root->property("started").toString(), QStringLiteral("500/4/7/100/0/0"));
        QVERIFY(!mode->isEnabled());
        QVERIFY(deviceControl->isVisible() && chart->height()>200);
        click("vibrationReset");
        QVERIFY(root->property("resetRequested").toBool());
        QVERIFY(!root->findChild<QQuickItem*>("vibrationReset")->isEnabled());
        click("plotOpenPort");
        QVERIFY(!deviceControl->isVisible());
        QVERIFY(!root->findChild<QQuickItem*>("vibrationReset")->isEnabled());
        click("plotOpenPort");
        QVERIFY(deviceControl->isVisible());
        click("vibrationReset");
        QVERIFY(root->property("resetRequested").toBool());
        // 复用已打开的测试串口验证倾角仪待命重连和采集期间的保护。
        QVERIFY(panel->setProperty("inclinometerMode", true));
        click("plotSerialSettings");
        QVERIFY(QMetaObject::invokeMethod(root.get(), "setProtocolBusy", Q_ARG(QVariant,QVariant(true))));
        QTRY_VERIFY(!baud->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(root.get(), "setProtocolBusy", Q_ARG(QVariant,QVariant(false))));
        QTRY_VERIFY(baud->isEnabled());
        const int priorOpens=serial->property("opens").toInt();
        selectBaud(460800);
        QCOMPARE(serial->property("opens").toInt(), priorOpens + 1);
        QVERIFY(serial->property("isOpen").toBool());
        QVERIFY(serial->property("transferActive").toBool());
        QCOMPARE(root->property("reconnectedAddress").toInt(), 255);
        click("serialSettingsClose");
        chart->setStacked(false); chart->setAxisMask(5); chart->setRawValues(true);
        QImage image(900,450,QImage::Format_ARGB32_Premultiplied); image.fill(Qt::white);
        QPainter painter(&image); chart->setWidth(900); chart->setHeight(450); chart->paint(&painter); painter.end();
        QVERIFY(!image.isNull());
        controller.clear(); QCoreApplication::processEvents();
    }
};
int main(int argc,char **argv)
{
    QQuickStyle::setStyle("Basic"); QGuiApplication app(argc,argv); AccelTests tests; return QTest::qExec(&tests,argc,argv);
}
#include "accel_tests.moc"

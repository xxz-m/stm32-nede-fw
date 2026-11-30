/** @file inclinometer_tests.cpp
 * @brief 手册报文字节、重组、会话及可选实板串口回归。
 */
#include "../backend/protocol/inclinometer_session.h"
#include "../backend/protocol/vibration_protocol.h"
#include "../backend/plot/accel_controller.h"
#include "../backend/io/serial_port_controller.h"
#include "../backend/settings/settings_manager.h"

#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>
#include <functional>

namespace Wire = InclinometerProtocol;
using VibrationProtocol::withCrc;

namespace {
template<class T>
void appendLe(QByteArray &bytes, T value)
{
    char storage[sizeof(T)];
    qToLittleEndian(value, storage);
    bytes.append(storage, sizeof(storage));
}

QByteArray wave(int groups, quint32 start, int valid, quint8 address = 255)
{
    QByteArray bytes = QByteArray::fromHex("ff03110f");
    bytes[0] = char(address);
    bytes.append(char(groups));
    for (int i = 0; i < groups; ++i) {
        if (i >= valid) {
            bytes.append(QByteArray(18, 0));
            continue;
        }
        for (qint16 v : {qint16(-78), qint16(-96), qint16(8882), qint16(-110),
                         qint16(-170), qint16(9930), qint16(3271)}) {
            appendLe(bytes, v);
        }
        appendLe(bytes, quint32(start + i * 500));
    }
    return withCrc(bytes);
}

QByteArray info(int baud, int mode = 0, int lowPass = 2, int address = 255)
{
    const char bytes[] = {char(address), char(0x43), char(baud), char(mode), char(lowPass)};
    return withCrc(QByteArray(bytes, sizeof(bytes)));
}

QByteArray state(int code, quint8 address = 255)
{
    const char bytes[] = {char(address), char(3), char(0x13), char(code)};
    return withCrc(QByteArray(bytes, sizeof(bytes)));
}

struct SimulatedPort {
    bool owned = false;
    int baud = 460800;
    QList<QByteArray> sent;
    InclinometerSession::Port api() {
        return {
            [this] { if (owned) return false; owned = true; return true; },
            [this] { owned = false; },
            [this](const QByteArray &bytes) { sent.append(bytes); return true; },
            [this] { return baud; },
            [this](int value) { baud = value; return true; }
        };
    }
};

bool waitFor(const std::function<bool()> &predicate, int timeout)
{
    QElapsedTimer elapsed;
    elapsed.start();
    while (!predicate() && elapsed.elapsed() < timeout) QTest::qWait(5);
    return predicate();
}

int bench(QString portName)
{
    QTemporaryDir storage;
    if (!storage.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, storage.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, storage.path());
    SettingsManager settings;
    SerialPortController serial(&settings);
    AccelController plot;
    InclinometerSession session(&serial, &plot);
    serial.setAutoOpen(false);
    serial.setPortName(portName);
    serial.setBaudRate(460800);
    serial.setDataBits(8);
    serial.setParity(0);
    serial.setStopBits(1);
    serial.setFlowControl(0);
    serial.openPort();
    if (!serial.isOpen()) { qCritical() << serial.errorText(); return 3; }
    session.enable(255);
    if (!waitFor([&] { return session.ready(); }, 5000)) { qCritical() << session.status(); return 4; }
    qInfo() << "Qt real serial: startup stop acknowledged, configuration read";
    session.start(0, 2000, "8010", 8, 15, 0, 0, 0, 0);
    if (!waitFor([&] { return session.ready(); }, 5800) || plot.received() != 8010 || plot.invalid()) {
        qCritical() << session.status() << plot.received() << plot.invalid();
        return 5;
    }
    const auto &samples = plot.samples();
    const double rate = double(samples.size() - 1) / samples.back().seconds;
    if (rate < 1995 || rate > 2005) { qCritical() << rate; return 6; }
    qInfo() << "Qt real serial: finite 8010, tail trimmed, CRC valid, device rate" << rate;

    session.start(1, 2000, "0", 8, 15, 0, 0, 0, 0);
    if (!waitFor([&] { return plot.received() >= 2000 && plot.received() < 8010; }, 2500)) return 7;
    session.stopCapture();
    if (!waitFor([&] { return session.ready(); }, 4500)) { qCritical() << session.status(); return 8; }
    qInfo() << "Qt real serial: continuous 2 kHz stopped with status 02";

    session.start(2, 200, "3", 2, 15, 1, 1, 60000, 3);
    if (!waitFor([&] { return session.status().contains(QStringLiteral("已布防")); }, 1800)) return 9;
    serial.closePort();
    serial.openPort();
    session.enable(255);
    if (!waitFor([&] { return session.ready(); }, 5000)) { qCritical() << session.status(); return 10; }
    qInfo() << "Qt real serial: re-enabled protocol, stopped armed monitor and read configuration";
    return 0;
}
}

class InclinometerTests : public QObject
{
    Q_OBJECT
private slots:
    void manualVectors() {
        QCOMPARE(Wire::start(255, {0,2000,8000,8,15}).toHex(), QByteArray("ff031000d007401f0000080f0000000000764c"));
        QCOMPARE(Wire::start(255, {1,1000,0,8,1}).toHex(), QByteArray("ff031001e8030000000008010000000000bcb0"));
        QCOMPARE(Wire::start(255, {2,500,1000,8,15,1,1,200,3}).toHex(), QByteArray("ff031002f401e8030000080f0101c800031869"));
        QCOMPARE(Wire::stop(255).toHex(), QByteArray("ff0314410f"));
        QCOMPARE(Wire::rateLimit(1,8,15), 518);
        QCOMPARE(Wire::rateLimit(3,8,15), 2000);
        QCOMPARE(Wire::sampleBytes(0x0D), 12);
        QVERIFY(!Wire::validLowPass(4,3));
    }
    void framing() {
        const QByteArray actual = wave(8, 1000000, 8);
        QByteArray data = QByteArray::fromHex("9976") + actual.left(73);
        QCOMPARE(Wire::take(data,255,false,{},15,8).kind, Wire::Kind::None);
        QCOMPARE(data.size(), 73);
        QByteArray bad = actual;
        bad[8] = char(quint8(bad.at(8)) ^ 1);
        data.append(actual.mid(73) + bad + state(2));
        QCOMPARE(Wire::take(data,255,false,{},15,8).bytes, actual);
        int crcErrors = 0;
        QCOMPARE(Wire::take(data,255,false,{},15,8,&crcErrors).bytes, state(2));
        QVERIFY(crcErrors > 0);
        QVERIFY(data.isEmpty());
        const auto decoded = Wire::decodeSamples(actual,1);
        QCOMPARE(decoded.size(), 1);
        QCOMPARE(decoded.front().angleCdeg[0], -78);
        QCOMPARE(decoded.front().accelerationDeciMg[0], -110);
        QCOMPARE(decoded.front().temperatureCenti, 3271);
        QCOMPARE(decoded.front().timestampUs, 1000000U);
    }
    void finiteTrimAndCsv() {
        SimulatedPort port;
        AccelController plot;
        InclinometerSession session(port.api(), &plot);
        session.enable();
        QCOMPARE(port.sent.last().toHex(), QByteArray("ff0314410f"));
        session.ingest(state(2));
        QCOMPARE(port.sent.last(), VibrationProtocol::query(255));
        session.ingest(info(3));
        session.start(0,2000,"10",8,15,0,0,0,0);
        const auto first = wave(8,0xfffff400U,8);
        const auto last = wave(8,0xfffff400U+4000U,2);
        session.ingest(first.left(5));
        session.ingest(first.mid(5)+last);
        QVERIFY(session.ready());
        QCOMPARE(plot.received(), 10U);
        QCOMPARE(plot.pointCount(), 10);
        QVERIFY(qAbs(plot.bufferSeconds()-0.0045) < 0.000001);
        QTemporaryDir dir;
        const auto path = dir.filePath("values.csv");
        QVERIFY(plot.exportCsv(QUrl::fromLocalFile(path)));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto csv = file.readAll();
        QVERIFY(csv.contains("angle_x_deg") && csv.contains("-0.78") && csv.contains("32.71"));
        QCOMPARE(csv.count('\n'), 11);
    }
    void configAndMonitor() {
        SimulatedPort port;
        AccelController plot;
        InclinometerSession session(port.api(), &plot);
        session.enable();
        session.ingest(state(2));
        session.ingest(info(3));
        session.readConfig(0);
        QCOMPARE(port.sent.last().toHex(), QByteArray("02020000005c78"));
        session.ingest(withCrc(QByteArray::fromHex("02020000ff")));
        QCOMPARE(port.sent.last(), VibrationProtocol::query(255));
        session.ingest(info(3));
        session.writeConfig(1,1);
        QCOMPARE(port.baud, 460800);
        const auto echo = port.sent.last();
        session.ingest(echo);
        QCOMPARE(port.baud, 115200);
        session.ingest(info(1));
        QVERIFY(session.ready());
        session.start(2,200,"3",2,15,1,1,200,3);
        session.ingest(state(0));
        QVERIFY(!session.ready() && session.canStop());
        session.ingest(wave(2,1000,2) + wave(2,2000,1) + state(1));
        QCOMPARE(plot.received(), 3U);
        QVERIFY(session.canStop());
        session.ingest(wave(2,20000,2) + wave(2,21000,1) + state(1));
        QCOMPARE(plot.received(), 6U);
        session.stopCapture();
        QCOMPARE(port.sent.last(), Wire::stop(255));
        session.ingest(state(2));
        QVERIFY(session.ready());
    }
    void startsOnlyAfterStopAcknowledgement() {
        SimulatedPort port;
        AccelController plot;
        InclinometerSession session(port.api(), &plot);
        session.enable(17);
        QCOMPARE(port.sent, QList<QByteArray>{Wire::stop(17)});
        session.ingest(info(3, 0, 2, 17) + state(2) + state(0, 17));
        QVERIFY(!session.ready() && !session.canRead());
        QTRY_VERIFY_WITH_TIMEOUT(port.sent.size() >= 2, 500);
        QCOMPARE(port.sent.last(), Wire::stop(17));
        const auto ack = state(2, 17);
        session.ingest(ack.left(3));
        QCOMPARE(port.sent.last(), Wire::stop(17));
        session.ingest(ack.mid(3));
        QCOMPARE(port.sent.last(), VibrationProtocol::query(17));
        QVERIFY(!session.ready());
        session.ingest(info(3, 0, 2, 17));
        QVERIFY(session.ready());
    }
    void usesSingleDeviceStreamAddressWhenBlank() {
        SimulatedPort port;
        AccelController plot;
        InclinometerSession session(port.api(), &plot);
        session.enable();
        QCOMPARE(port.sent.last(), Wire::stop(255));
        session.ingest(wave(2, 1000, 2, 33));
        QTRY_COMPARE_WITH_TIMEOUT(port.sent.last(), Wire::stop(33), 500);
        QCOMPARE(plot.received(), 0U);
        session.ingest(state(2, 33) + info(3, 0, 2, 33));
        QCOMPARE(port.sent.last(), VibrationProtocol::query(33));
        QVERIFY(session.ready());
    }
    void discoversIdleRenumberedDeviceAfterDefaultTimeout() {
        SimulatedPort port;
        AccelController plot;
        InclinometerSession session(port.api(), &plot);
        session.enable();
        QTRY_COMPARE_WITH_TIMEOUT(port.sent.last(), VibrationProtocol::query(0), 4500);
        QVERIFY(!session.ready());
        session.ingest(withCrc(QByteArray::fromHex("0202000021")));
        QCOMPARE(port.sent.last(), VibrationProtocol::query(33));
        session.ingest(info(3, 0, 2, 33));
        QVERIFY(session.ready());
    }
    void portCanBeClaimedAfterDisconnect() {
        SimulatedPort port;
        AccelController plot;
        InclinometerSession session(port.api(), &plot);
        session.enable();
        QVERIFY(port.owned);
        QVERIFY(!session.canRead());
        session.disconnected();
        QVERIFY(!port.owned);
        QVERIFY(!session.active());
        session.enable();
        QVERIFY(port.owned);
        session.ingest(state(2) + info(3));
        QVERIFY(session.ready());
        session.disable();
        QVERIFY(!port.owned);
    }
};

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName("SerialAssistantTests");
    QCoreApplication::setApplicationName("InclinometerTests");
    auto args = app.arguments();
    if (args.size() == 3 && args[1] == "--bench") return bench(args[2]);
    InclinometerTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "inclinometer_tests.moc"

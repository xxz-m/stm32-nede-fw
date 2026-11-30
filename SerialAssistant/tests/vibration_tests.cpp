/** @file vibration_tests.cpp
 * @brief 使用模拟串口验证 V0.4 状态和既有曲线接线。
 */
#include "../backend/plot/accel_controller.h"
#include "../backend/protocol/vibration_session.h"
#include "../backend/settings/settings_manager.h"

#include <QDir>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>
#include <bit>

namespace Wire = VibrationProtocol;

namespace {
QByteArray report(int address = 255, int baud = 1, int range = 2, int hpf = 2)
{
    const char data[]{char(address), '\x43', char(baud), char(range), char(hpf)};
    return Wire::withCrc(QByteArray(data, sizeof(data)));
}

QByteArray wave(quint32 us, int validGroups, int groups = 4, int address = 255, int periodUs = 500)
{
    QByteArray data = QByteArray::fromHex("ff0301");
    data[0] = char(address);
    for (int i = 0; i < groups; ++i) {
        char bytes[18]{};
        if (i < validGroups) {
            qToLittleEndian(std::bit_cast<quint32>(0.5f), bytes);
            qToLittleEndian(std::bit_cast<quint32>(-0.25f), bytes + 4);
            qToLittleEndian(std::bit_cast<quint32>(1.0f), bytes + 8);
            qToLittleEndian(qint16(286), bytes + 12);
            qToLittleEndian(quint32(us + i * periodUs), bytes + 14);
        }
        data.append(bytes, sizeof(bytes));
    }
    return Wire::withCrc(data);
}

struct Fixture {
    AccelController plot;
    QList<QByteArray> sent;
    QList<int> speeds;
    int baud = 115200;
    QString portName = QStringLiteral("COM30");
    bool owned = false;
    VibrationSession session{
        VibrationSession::Port{
            [this] { owned = true; return true; },
            [this] { owned = false; },
            [this](const QByteArray &data) { sent.append(data); return owned; },
            [this] { return baud; },
            [this](int next) { speeds.append(next); baud = next; return true; },
            [this] { return portName; }},
        &plot};

    void advance()
    {
        QMetaObject::invokeMethod(&session, "onTimeout", Qt::DirectConnection);
    }

    void connectAt(int code)
    {
        baud = Wire::baudRates[code];
        session.enable();
        session.ingest(report(255, code));
    }
};
}

class VibrationTests final : public QObject
{
    Q_OBJECT

private slots:
    void remembersCsvFolderAndDeviceBaudPreset()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        QDir directory(temporary.path());
        const QString name=QStringLiteral("振动 数据");
        QVERIFY(directory.mkdir(name));
        const auto output=QUrl::fromLocalFile(directory.filePath(name));
        const auto oldFormat=QSettings::defaultFormat();
        const auto oldOrganization=QCoreApplication::organizationName();
        const auto restore=qScopeGuard([&] {
            QSettings::setDefaultFormat(oldFormat);
            QCoreApplication::setOrganizationName(oldOrganization);
        });
        QCoreApplication::setOrganizationName(QStringLiteral("SerialAssistantTests"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temporary.path());
        QSettings::setPath(QSettings::IniFormat,QSettings::SystemScope,temporary.path());

        SettingsManager settings;
        const auto fallback=settings.csvDirectory();
        settings.setBaudRate(256000);
        settings.setCsvDirectory(output);
        SettingsManager reloaded;
        QCOMPARE(reloaded.baudRate(),256000);
        QCOMPARE(reloaded.csvDirectory(),output);
        QCOMPARE(reloaded.csvDirectoryPath(),QDir::toNativeSeparators(output.toLocalFile()));
        QVERIFY(directory.rmdir(name));
        QCOMPARE(reloaded.csvDirectory(),fallback);
    }

    void knownCommandsAndLimits()
    {
        QCOMPARE(Wire::query(), QByteArray::fromHex("02020000005c78"));
        QCOMPARE(Wire::query(1), QByteArray::fromHex("02020000019db8"));
        QCOMPARE(Wire::setAddress(2), QByteArray::fromHex("010200000299b9"));
        QCOMPARE(Wire::arm(255, 500, 4, 7, 100, 0, 60),
                 QByteArray::fromHex("ff0304f40104076400003c00ae31"));
        QCOMPARE(Wire::start(255, 2000, 65535, 4).first(10), QByteArray::fromHex("ff0300d007ffff000004"));
        QCOMPARE(Wire::rateLimit(0, 4), 40);
        QCOMPARE(Wire::rateLimit(1, 4), 500);
        QCOMPARE(Wire::rateLimit(2, 4), 1000);
        QCOMPARE(Wire::rateLimit(3, 4), 2000);
        QVERIFY(Wire::rateLimit(3, 3) < 2000);
        QCOMPARE(Wire::periodUs(31), 32000);
    }

    void discoverySplitAndReadback()
    {
        Fixture f;
        f.session.enable();
        QVERIFY(f.owned);
        QVERIFY(f.sent.isEmpty());
        f.session.readConfig();
        QCOMPARE(f.sent.last(), Wire::query());
        auto response = Wire::query(17);
        f.session.ingest(response.first(2));
        QCOMPARE(f.sent.size(), 1);
        f.session.ingest(response.sliced(2));
        QCOMPARE(f.sent.last(), Wire::query(17));
        f.session.ingest(report(18) + report(17));
        QVERIFY(f.session.ready());
        QCOMPARE(f.session.address(), 17);
        f.session.disable();
        QVERIFY(!f.owned);
    }

    void echoThenTargetBaudAndReadback()
    {
        Fixture f;
        f.connectAt(1);
        f.session.writeConfig(1, 3);
        const auto echo = Wire::write(255, Wire::Register::Baud, 3);
        QCOMPARE(f.sent.last(), echo);
        f.session.ingest(echo);
        QVERIFY(!f.session.ready());
        QCOMPARE(f.baud, 115200);
        f.advance();
        QCOMPARE(f.baud, 460800);
        QCOMPARE(f.sent.last(), Wire::query(255));
        f.session.ingest(report(255, 3));
        QVERIFY(f.session.ready());
        QCOMPARE(f.session.baudCode(), 3);
    }

    void lostEchoFallsBackToOldBaud()
    {
        Fixture f;
        f.connectAt(1);
        f.session.writeConfig(1, 3);
        f.advance(); // 回填超时进入探测。
        f.advance();
        f.advance();
        f.advance();
        QCOMPARE(f.speeds, QList<int>({460800, 115200}));
        f.session.ingest(report());
        QVERIFY(f.session.ready());
        QCOMPARE(f.session.baudCode(), 1);
    }

    void onlineWriteVerifiesActualValue()
    {
        Fixture f;
        f.connectAt(1);
        f.session.writeConfig(2, 8);
        f.session.ingest(Wire::write(255, Wire::Register::Range, 8));
        f.session.ingest(report()); // 探测开始前，旧报告不能提前结束会话。
        QVERIFY(!f.session.ready());
        f.advance();
        f.session.ingest(report(255, 1, 8));
        QVERIFY(f.session.ready());
        QCOMPARE(f.session.range(), 8);
        QVERIFY(f.speeds.isEmpty());
    }

    void finiteCaptureResyncPaddingAndTimeWrap()
    {
        Fixture f;
        f.connectAt(3);
        f.session.startCapture(2000, QStringLiteral("7"), 4);
        QCOMPARE(f.sent.last(), Wire::start(255, 2000, 7, 4));
        auto corrupted = wave(100, 4);
        corrupted[9] = char(corrupted[9] ^ 1);
        const auto first = wave(0xfffffc18, 4);
        const auto last = wave(1000, 3);
        f.session.ingest(corrupted + first.first(30));
        QCOMPARE(f.plot.pointCount(), 0);
        f.session.ingest(first.sliced(30) + last);
        QVERIFY(f.session.ready());
        QCOMPARE(f.plot.pointCount(), 7);
        QCOMPARE(f.plot.samples().back().seconds, 0.003);
        QCOMPARE(f.plot.samples().back().tenthsC, 286);
        QCOMPARE(f.plot.x(), 500.0);
        QCOMPARE(f.plot.y(), -250.0);
    }

    void continuousResetAndTimeoutKeepSamples()
    {
        Fixture f;
        f.connectAt(3);
        f.session.startCapture(2000, QStringLiteral("0"), 4);
        f.session.ingest(wave(500, 4));
        const auto count = f.sent.size();
        f.session.writeConfig(3, 1);
        f.session.readConfig();
        f.session.disable();
        QCOMPARE(f.sent.size(), count);
        QVERIFY(f.owned);
        f.advance();
        QVERIFY(!f.session.ready());
        QCOMPARE(f.plot.pointCount(), 4);
        f.session.ingest(report(255, 3));
        QVERIFY(f.session.ready());
        QCOMPARE(f.plot.pointCount(), 4);
    }

    void modesStayExclusiveUntilFiniteCompletionOrReset()
    {
        Fixture f;
        f.connectAt(3);
        f.session.startCapture(2000, QStringLiteral("4"), 4);
        f.session.startListening(500, 4, 7, 100, 0, 60);
        f.session.startCapture(2000, QStringLiteral("0"), 4);
        QCOMPARE(f.sent.size(), 1);
        f.session.ingest(wave(500, 4));
        QVERIFY(f.session.ready());

        f.session.startListening(2000, 4, 7, 100, 0, 0);
        QCOMPARE(f.sent.last(), Wire::arm(255, 2000, 4, 7, 100, 0, 0));
        const auto ack = QByteArray::fromHex("ff030500c360");
        f.session.ingest(ack.first(3));
        QVERIFY(!f.session.ready());
        f.session.ingest(ack.sliced(3));
        f.advance();
        QVERIFY(f.session.canReset());
        f.session.startCapture(2000, QStringLiteral("4"), 4);
        QCOMPARE(f.sent.size(), 2);
        f.session.ingest(wave(500, 4));
        QCOMPARE(f.plot.pointCount(), 4);
        QVERIFY(!f.session.ready());
        f.session.disconnected();
        f.session.enable();
        QVERIFY(!f.session.canRead());
        f.session.ingest(report(255, 3));
        QVERIFY(f.session.ready());

        f.session.startListening(31, 13, 7, 100, 0, 1);
        f.session.ingest(ack);
        f.advance();
        QVERIFY(f.session.status().contains(QStringLiteral("监听中")));
        f.session.ingest(wave(100, 13, 13, 255, 32000));
        f.session.ingest(wave(416100, 13, 13, 255, 32000));
        f.session.ingest(wave(832100, 6, 13, 255, 32000) + QByteArray::fromHex("ff03050102a0"));
        QCOMPARE(f.plot.pointCount(), 32);
        QVERIFY(f.session.status().contains(QStringLiteral("等待下次触发")));
        f.advance();
        QVERIFY(f.session.status().contains(QStringLiteral("等待下次触发")));
        f.session.ingest(wave(2000100, 13, 13, 255, 32000));
        QCOMPARE(f.plot.pointCount(), 13);
        f.session.ingest(wave(2416100, 13, 13, 255, 32000) + wave(2832100, 6, 13, 255, 32000));
        QCOMPARE(f.plot.pointCount(), 32);
        // 即使第二轮的完成状态丢失，第三轮仍能从首帧重新计数。
        f.session.ingest(wave(5000100, 13, 13, 255, 32000));
        QCOMPARE(f.plot.pointCount(), 13);
        QVERIFY(!f.session.ready());
        QVERIFY(f.session.canReset());
        f.session.startCapture(2000, QStringLiteral("4"), 4);
        f.session.startCapture(2000, QStringLiteral("0"), 4);
        f.session.startListening(500, 4, 7, 100, 0, 60);
        QCOMPARE(f.sent.size(), 3);
        f.session.resetDevice();
        QTRY_COMPARE(f.sent.size(), 4);
        QCOMPARE(f.sent.last(), Wire::write(255, Wire::Register::Reset, 1));
        f.session.ingest(f.sent.last());
        QVERIFY(!f.session.ready());
        f.session.ingest(report(255, 3));
        QVERIFY(f.session.ready());
    }

    void resetButtonDuringCaptureWaitsForStartupReport()
    {
        Fixture f;
        f.connectAt(3);
        f.session.startCapture(2000, QStringLiteral("0"), 4);
        f.session.ingest(wave(500, 4));
        QVERIFY(f.session.canReset());
        f.session.resetDevice();
        QCOMPARE(f.sent.size(), 1);
        QVERIFY(!f.session.canReset());
        QVERIFY(!f.session.canRead());
        f.session.resetDevice();
        f.session.readConfig();
        QTRY_COMPARE(f.sent.size(), 2);
        const auto command = QByteArray::fromHex("ff041001003171");
        QCOMPARE(f.sent.last(), command);
        f.session.ingest(wave(2500, 4) + command.first(4));
        f.session.ingest(command.sliced(4));
        QVERIFY(!f.session.ready());
        QCOMPARE(f.plot.pointCount(), 8);
        f.session.ingest(report(255, 3));
        QVERIFY(f.session.ready());
        QCOMPARE(f.plot.pointCount(), 8);
        QCOMPARE(f.sent.size(), 2);
    }

    void reopenOriginalPortCanResetWithoutReadingConfig()
    {
        Fixture f;
        f.connectAt(3);
        f.session.startCapture(2000, QStringLiteral("0"), 4);
        f.session.ingest(wave(500, 4));
        f.session.disconnected();
        QVERIFY(!f.owned);
        QVERIFY(!f.session.active());
        QVERIFY(!f.session.ready());

        f.portName = QStringLiteral("COM31");
        QVERIFY(!f.session.canReset());
        f.session.resetDevice();
        QCOMPARE(f.sent.size(), 1);
        f.portName = QStringLiteral("COM30");
        f.baud = 115200;
        QVERIFY(!f.session.canReset());

        f.baud = 460800;
        QVERIFY(f.session.canReset());
        f.session.resetDevice();
        QVERIFY(f.owned);
        QVERIFY(!f.session.ready());
        QVERIFY(!f.session.canRead());
        QTRY_COMPARE(f.sent.size(), 2);
        const auto command = Wire::write(255, Wire::Register::Reset, 1);
        QCOMPARE(f.sent.last(), command);
        f.session.ingest(wave(2500, 4) + command + report(255, 3));
        QVERIFY(f.session.ready());
        QCOMPARE(f.plot.pointCount(), 4);
    }

    void listeningLearnsResetTargetFromTwoValidWaveformFrames()
    {
        Fixture f;
        f.session.enable();
        auto corrupt = wave(500, 5, 5, 17);
        corrupt[10] = char(corrupt[10] ^ 1);
        const auto first = wave(3000, 5, 5, 17);
        const auto second = wave(5500, 5, 5, 17);
        f.session.ingest(corrupt + first + second.first(21));
        QVERIFY(!f.session.canReset());
        f.session.ingest(second.sliced(21));
        QVERIFY(f.session.canReset());
        QVERIFY(!f.session.ready());
        QCOMPARE(f.session.address(), 0);
        QVERIFY(f.sent.isEmpty());

        f.session.resetDevice();
        QTRY_COMPARE(f.sent.size(), 1);
        QCOMPARE(f.sent.last(), Wire::write(17, Wire::Register::Reset, 1));
        f.session.ingest(report(18));
        QVERIFY(!f.session.ready());
        f.session.ingest(report(17));
        QVERIFY(f.session.ready());
        QCOMPARE(f.session.address(), 17);
        QCOMPARE(f.plot.pointCount(), 0);
    }

    void resetRetryStopsAfterEchoAndDoesNotAssumeSuccess()
    {
        Fixture f;
        f.session.enable();
        QVERIFY(!f.session.canReset());
        f.session.resetDevice();
        QVERIFY(f.sent.isEmpty());
        f.session.ingest(report(17));
        f.session.resetDevice();
        const auto command = Wire::write(17, Wire::Register::Reset, 1);
        QCOMPARE(f.sent, QList<QByteArray>{command});
        f.advance();
        QTRY_COMPARE(f.sent, (QList<QByteArray>{command, command}));
        f.session.ingest(command);
        f.advance();
        QVERIFY(!f.session.ready());
        QVERIFY(!f.session.canReset());
        QCOMPARE(f.sent, (QList<QByteArray>{command, command, Wire::query(17)}));
        f.advance();
        QVERIFY(f.session.canReset());
        QVERIFY(f.owned);
        QCOMPARE(f.sent.size(), 3);
        f.session.ingest(report(17));
        QVERIFY(f.session.ready());
    }

    void monitoringResetConfirmsReadyWhenStartupReportWasLost()
    {
        Fixture f;
        f.connectAt(1);
        f.session.startListening(125, 4, 7, 100, 0, 1);
        f.session.ingest(QByteArray::fromHex("ff030500c360"));
        f.session.resetDevice();
        QTRY_COMPARE(f.sent.size(), 2);
        QCOMPARE(f.sent.last(), Wire::write(255, Wire::Register::Reset, 1));
        f.session.ingest(f.sent.last());
        f.advance();
        QCOMPARE(f.sent.last(), Wire::query(255));
        QVERIFY(!f.session.ready());
        f.session.ingest(report(255, 1));
        QVERIFY(f.session.ready());
        QCOMPARE(f.sent.size(), 3);
    }

    void resetAcceptsStartupWithLostEchoAfterTruncatedWaveform()
    {
        Fixture f;
        f.connectAt(3);
        f.session.startCapture(2000, QStringLiteral("16"), 4);
        f.session.ingest(wave(500, 4));
        f.session.resetDevice();
        QTRY_COMPARE(f.sent.size(), 2);
        f.session.ingest(wave(2500, 4).first(20) + report(255, 3));
        f.advance();
        QVERIFY(f.session.ready());
        QCOMPARE(f.plot.pointCount(), 4);
        QCOMPARE(f.sent.size(), 2);
    }

    void admissionAndDeviceError()
    {
        Fixture f;
        f.connectAt(1);
        f.session.startCapture(2000, QStringLiteral("7"), 4);
        QVERIFY(f.sent.isEmpty());
        f.session.startCapture(500, QStringLiteral("4294967296"), 4);
        QVERIFY(f.sent.isEmpty());
        f.session.startCapture(500, QStringLiteral("7"), 4);
        f.session.ingest(Wire::withCrc(QByteArray::fromHex("ff030201fa00")));
        QVERIFY(f.session.ready());
        QVERIFY(f.session.status().contains(QStringLiteral("250")));
    }

    void resetReportAfterTruncatedWaveform()
    {
        Fixture f;
        f.connectAt(3);
        f.session.startCapture(2000, QStringLiteral("16"), 4);
        f.session.ingest(wave(500, 4));
        f.session.ingest(wave(2500, 4).first(20) + report(255, 3));
        QVERIFY(!f.session.ready());
        f.advance();
        QVERIFY(f.session.ready());
        QCOMPARE(f.plot.pointCount(), 4);
    }
};

QTEST_GUILESS_MAIN(VibrationTests)
#include "vibration_tests.moc"

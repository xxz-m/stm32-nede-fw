/**
 * @file ymodem_tests.cpp
 * @brief 桌面协议测试：模拟接收端握手、丢确认、重传与取消，不连接硬件。
 * @note 使用 Qt Test 事件循环验证真实状态机；CRC 使用独立算法核验。
 */
#include "../backend/protocol/ymodem_sender.h"
#include "../backend/protocol/ymodem_controller.h"
#include "../backend/io/serial_port_controller.h"
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

class YmodemTests : public QObject
{
    Q_OBJECT
    QTemporaryDir directory;
    QString fixture(const QByteArray& data, const QString& name = QStringLiteral("image.bin")) {
        const QString path = directory.filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) return {};
        return path;
    }
    static QByteArray last(const QSignalSpy& spy) { return spy.last().at(0).toByteArray(); }
    static bool valid(const QByteArray& frame) {
        if (frame.size() != 133 && frame.size() != 1029) return false;
        if ((quint8(frame[1]) ^ quint8(frame[2])) != 0xff) return false;
        quint32 crc = 0;
        // 独立的逐位输入算法，避免测试只是重复调用实现。
        for (int i = 3; i < frame.size(); ++i) {
            for (int bit = 7; bit >= 0; --bit) {
                crc = (crc << 1) | ((quint8(frame[i]) >> bit) & 1);
                if (crc & 0x10000) crc ^= 0x11021;
            }
        }
        return crc == 0;
    }
private slots:
    void knownCrc() { QCOMPARE(YmodemSender::crc16("123456789"), quint16(0x31c3)); }
    void transfer_data() {
        QTest::addColumn<int>("length"); QTest::addColumn<int>("block");
        for (const int block : {128, 1024})
            for (const int length : {0, 1, 127, 128, 129, 1024, 1025, 128 * 257 + 1})
                QTest::newRow(qPrintable(QString("%1-%2").arg(block).arg(length))) << length << block;
    }
    void transfer() {
        QFETCH(int, length); QFETCH(int, block);
        QByteArray input(length, '\0');
        for (int i = 0; i < length; ++i) input[i] = char(i & 255);
        YmodemSender sender; QSignalSpy frames(&sender, &YmodemSender::frameReady);
        QSignalSpy done(&sender, &YmodemSender::finished);
        QVERIFY(sender.prepareFile(fixture(input))); QVERIFY(sender.start(block));
        QCOMPARE(frames.size(), 0);
        sender.receive("CCC"); QCOMPARE(frames.size(), 1);
        QVERIFY(valid(last(frames))); QCOMPARE(quint8(last(frames)[1]), quint8(0));
        QVERIFY(last(frames).mid(3).startsWith(QByteArray("image.bin\0", 10) + QByteArray::number(length) + '\0'));
        sender.receive(QByteArray(1, '\x06')); QCOMPARE(frames.size(), 1);
        sender.receive("C");
        QByteArray output; quint8 number = 1;
        while (output.size() < length) {
            const QByteArray frame = last(frames); QVERIFY(valid(frame));
            QCOMPARE(quint8(frame[1]), number++);
            const int count = qMin(length - output.size(), frame.size() - 5);
            output += frame.mid(3, count);
            QCOMPARE(frame.mid(3 + count, frame.size() - 5 - count), QByteArray(frame.size() - 5 - count, '\x1a'));
            // 同一读批次中的多余 ACK 不得推进两块。
            sender.receive(QByteArray(2, '\x06'));
            QCOMPARE(sender.sentBytes(), qint64(output.size()));
        }
        QCOMPARE(output, input); QCOMPARE(last(frames), QByteArray(1, '\x04'));
        sender.receive(QByteArray(1, '\x15')); QCOMPARE(last(frames), QByteArray(1, '\x04'));
        sender.receive(QByteArray("\x06" "C", 2));
        QVERIFY(valid(last(frames))); QCOMPARE(last(frames).mid(3, 128), QByteArray(128, '\0'));
        QVERIFY(sender.active()); QCOMPARE(done.size(), 0);
        sender.receive(QByteArray(1, '\x06'));
        QVERIFY(!sender.active()); QCOMPARE(done.size(), 1); QVERIFY(done[0][0].toBool());
        QCOMPARE(sender.progress(), 1.0);
    }
    void retriesPreservePayloadAndProgress() {
        YmodemSender sender; QSignalSpy frames(&sender, &YmodemSender::frameReady);
        QVERIFY(sender.prepareFile(fixture(QByteArray(1100, 'x')))); QVERIFY(sender.start());
        sender.receive("C"); const QByteArray header = last(frames);
        sender.receive("C"); QCOMPARE(last(frames), header);
        sender.receive(QByteArray("\x06" "C", 2)); const QByteArray data = last(frames);
        sender.receive(QByteArray(1, '\x15')); QCOMPARE(last(frames), data);
        QCOMPARE(sender.sentBytes(), qint64(0)); QCOMPARE(sender.retryCount(), 2);
        sender.receive(QByteArray(1, '\x06')); QCOMPARE(sender.sentBytes(), qint64(1024));
        QCOMPARE(last(frames).size(), 133);
        sender.cancel();
    }
    void singleEotAckAndFinalHeaderRetry() {
        YmodemSender sender; QSignalSpy frames(&sender, &YmodemSender::frameReady);
        QVERIFY(sender.prepareFile(fixture("x"))); QVERIFY(sender.start());
        sender.receive("C"); sender.receive(QByteArray("\x06" "C", 2));
        sender.receive(QByteArray(1, '\x06')); // 接收端直接确认第一次 EOT。
        sender.receive(QByteArray("\x06" "C", 2));
        const QByteArray final = last(frames);
        sender.receive(QByteArray(1, '\x15')); QCOMPARE(last(frames), final);
        sender.receive(QByteArray(1, '\x06')); QVERIFY(!sender.active());
        QVERIFY(sender.errorText().isEmpty());
    }
    void cancelAndRestart() {
        YmodemSender sender; QSignalSpy frames(&sender, &YmodemSender::frameReady);
        QSignalSpy done(&sender, &YmodemSender::finished);
        QSignalSpy discard(&sender, &YmodemSender::outputDiscardRequested);
        QVERIFY(sender.prepareFile(fixture("abc"))); QVERIFY(sender.start());
        QVERIFY(!sender.prepareFile(fixture("different", "other.bin")));
        sender.receive(QByteArray(1, '\x18')); QVERIFY(sender.active());
        sender.receive(QByteArray(1, '\x18')); QVERIFY(!sender.active());
        QCOMPARE(frames.size(), 0); QVERIFY(!done[0][0].toBool());
        QCOMPARE(discard.size(), 1);
        QVERIFY(sender.start()); sender.cancel();
        QCOMPARE(last(frames), QByteArray(8, '\x18')); QVERIFY(!sender.active());
        QCOMPARE(discard.size(), 2);
        QVERIFY(sender.start()); sender.cancel();
    }
    void finiteTimeouts() {
        YmodemSender sender; QSignalSpy frames(&sender, &YmodemSender::frameReady);
        QSignalSpy done(&sender, &YmodemSender::finished);
        QVERIFY(sender.prepareFile(fixture("x"))); QVERIFY(sender.start(128, 8, 12));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 1000);
        QCOMPARE(sender.retryCount(), 0); QVERIFY(!sender.active());
        QVERIFY(sender.start(128, 8, 1000)); sender.receive("C");
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 2, 2000);
        QCOMPARE(sender.retryCount(), 10); QVERIFY(!sender.active());
        QCOMPARE(last(frames), QByteArray(8, '\x18'));
        const auto count = frames.size(); QTest::qWait(30); QCOMPARE(frames.size(), count);
    }
    void fileValidationAndReadFailure() {
        YmodemSender sender;
        QVERIFY(!sender.prepareFile(directory.path()));
        QVERIFY(!sender.prepareFile(directory.filePath("missing.bin")));
        const QString path = fixture(QByteArray(2048, 'x'), QStringLiteral("中文 空格.bin"));
        QVERIFY(sender.prepareFile(path)); QCOMPARE(sender.wireFileName(), QStringLiteral("firmware.bin"));
        QVERIFY(!sender.start(64)); QVERIFY(sender.start());
        sender.receive("C"); sender.receive(QByteArray("\x06" "C", 2));
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); QVERIFY(file.resize(10)); file.close();
        sender.receive(QByteArray(1, '\x06')); QVERIFY(!sender.active());
        QVERIFY(!sender.errorText().isEmpty());
        QVERIFY(sender.prepareFile(fixture("x", QString(126, 'a')))); QVERIFY(!sender.start());
    }
    void synchronousWriteFailure() {
        YmodemSender sender; QSignalSpy done(&sender, &YmodemSender::finished);
        connect(&sender, &YmodemSender::frameReady, &sender, [&sender](const QByteArray&) {
            if (sender.active()) sender.fail(QStringLiteral("模拟写入失败"));
        });
        QVERIFY(sender.prepareFile(fixture("x"))); QVERIFY(sender.start());
        sender.receive("C"); QVERIFY(!sender.active()); QCOMPARE(done.size(), 1);
    }
    void controllerRequiresOpenSerialAndLocalFile() {
        SerialPortController serial(nullptr); YmodemController controller(&serial);
        QVERIFY(!controller.selectFile(QUrl("https://example.com/test.bin")));
        controller.start(); QVERIFY(!controller.active());
        QVERIFY(controller.selectFile(QUrl::fromLocalFile(fixture("data"))));
        controller.start(); QVERIFY(!controller.active()); QVERIFY(!serial.transferActive());
        QVERIFY(!controller.errorText().isEmpty());
        controller.setBlockSize(128); QCOMPARE(controller.blockSize(), 128);
        controller.setBlockSize(64); QCOMPARE(controller.blockSize(), 128);
    }
};
QTEST_GUILESS_MAIN(YmodemTests)
#include "ymodem_tests.moc"

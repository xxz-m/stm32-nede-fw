/** @file firmware_upgrade_tests.cpp
 * @brief Qt 升级端对真实 C 接收端的联调；模拟 Flash/HAL，不连接真实硬件。
 */
#include "../backend/protocol/firmware_upgrade.h"
#include <QLibrary>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>
class FirmwareUpgradeTests : public QObject {
    Q_OBJECT
    QLibrary library;
    QTemporaryDir directory;
    void (*reset)(int, int) = nullptr;
    void (*feed)(const char*, quint32) = nullptr;
    quint32 (*output)(char*) = nullptr;
    void (*fault)(int, int) = nullptr;
    int (*valid)() = nullptr;
    int (*jumps)() = nullptr;
    int (*writes)() = nullptr;
    static void word(QByteArray& bytes, int offset, quint32 value) {
        qToLittleEndian(value, bytes.data() + offset);
    }
    QString fixture(int size = 513) {
        QByteArray image(size, 'x'); word(image, 0, 0x20005000); word(image, 4, 0x08004009);
        QByteArray header(32, '\0');
        word(header, 0, 0x31504149); word(header, 4, 1); word(header, 8, 0x0103c808);
        word(header, 12, 0x08004000); word(header, 16, size);
        word(header, 20, FirmwarePackage::crc32(image)); word(header, 24, 42);
        word(header, 28, FirmwarePackage::crc32(header.first(28)));
        QFile file(directory.filePath("firmware.iap"));
        if (!file.open(QIODevice::WriteOnly) || file.write(header + image) != size + 32) return {};
        return file.fileName();
    }
    QByteArray take() { QByteArray buffer(65536, '\0'); const auto size = output(buffer.data()); buffer.resize(size); return buffer; }
private slots:
    void initTestCase() {
        library.setFileName(QStringLiteral(IAP_HOST_LIBRARY));
        QVERIFY2(library.load(), qPrintable(library.errorString()));
        reset = reinterpret_cast<decltype(reset)>(library.resolve("host_reset"));
        feed = reinterpret_cast<decltype(feed)>(library.resolve("host_feed"));
        output = reinterpret_cast<decltype(output)>(library.resolve("host_output"));
        fault = reinterpret_cast<decltype(fault)>(library.resolve("host_fail"));
        valid = reinterpret_cast<decltype(valid)>(library.resolve("host_valid"));
        jumps = reinterpret_cast<decltype(jumps)>(library.resolve("host_jumps"));
        writes = reinterpret_cast<decltype(writes)>(library.resolve("host_writes"));
        QVERIFY(reset && feed && output && fault && valid && jumps && writes);
    }
    void init() { reset(1, 0); take(); }
    void packageValidation() {
        QCOMPARE(FirmwarePackage::crc32("123456789"), quint32(0xcbf43926));
        FirmwarePackage package; QString error;
        const QString path = fixture(); QVERIFY(package.load(path, &error));
        QCOMPARE(package.version, quint32(42));
        QFile file(path); QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.seek(40)); QCOMPARE(file.write("broken"), qint64(6)); file.close();
        QVERIFY(!package.load(path, &error)); QVERIFY(!error.isEmpty());
        FirmwareUpgrade upgrade; QSignalSpy frames(&upgrade, &FirmwareUpgrade::frameReady);
        QVERIFY(!upgrade.start(path, 1024)); QCOMPARE(frames.size(), 0);
    }
    void complete_data() {
        QTest::addColumn<int>("block"); QTest::addColumn<int>("size"); QTest::addColumn<int>("loss");
        QTest::newRow("128-rollover") << 128 << 128 * 257 + 1 << 0;
        QTest::newRow("1024-max") << 1024 << 0xbc00 << 0;
        QTest::newRow("lost-header-ack") << 1024 << 513 << 1;
        QTest::newRow("lost-header-C") << 1024 << 513 << 2;
        QTest::newRow("lost-data-ack") << 1024 << 513 << 3;
        QTest::newRow("lost-final-ack") << 1024 << 513 << 4;
    }
    void complete() {
        QFETCH(int, block); QFETCH(int, size); QFETCH(int, loss);
        FirmwareUpgrade upgrade; QSignalSpy done(&upgrade, &FirmwareUpgrade::finished);
        bool dropped = false; int dataFrames = 0, finalWrites = -1;
        connect(&upgrade, &FirmwareUpgrade::frameReady, this, [&](const QByteArray& bytes) {
            if (bytes == "IAP VERSION\n") {
                // 仅此处模拟未来 App 的业务回复；Bootloader/C Flash 使用真实源码。
                upgrade.receive("APP VERSION 42\r\n"); return;
            }
            feed(bytes.constData(), bytes.size()); QByteArray response = take();
            if (bytes.size() > 5 && (bytes[0] == 1 || bytes[0] == 2)) {
                const bool final = bytes[1] == 0 && bytes.mid(3, 128) == QByteArray(128, '\0');
                const bool header = bytes[1] == 0 && dataFrames == 0 && !final;
                if (!header && !final) ++dataFrames;
                if (final) { if (finalWrites < 0) finalWrites = writes(); else QCOMPARE(writes(), finalWrites); }
                if (!dropped && ((loss == 1 && header) || (loss == 2 && header) ||
                                 (loss == 3 && !header && !final) || (loss == 4 && final))) {
                    dropped = true;
                    if (loss == 1) response.remove(0, 1);
                    else if (loss == 2) response = response.first(1);
                    else response.clear();
                }
            }
            if (!response.isEmpty()) upgrade.receive(response);
        }, Qt::QueuedConnection);
        QVERIFY(upgrade.start(fixture(size), block, 20, 30, 80));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 5000);
        QVERIFY2(done[0][0].toBool(), qPrintable(upgrade.statusText()));
        QVERIFY(valid()); QCOMPARE(jumps(), 1); QVERIFY(!upgrade.active());
        if (loss) QVERIFY(dropped);
    }
    void flashFailureNeverRuns() {
        fault(0, 2);
        FirmwareUpgrade upgrade; QSignalSpy done(&upgrade, &FirmwareUpgrade::finished);
        connect(&upgrade, &FirmwareUpgrade::frameReady, this, [&](const QByteArray& bytes) {
            feed(bytes.constData(), bytes.size()); const auto response = take();
            if (!response.isEmpty()) upgrade.receive(response);
        }, Qt::QueuedConnection);
        QVERIFY(upgrade.start(fixture(), 1024, 20, 20, 80));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 2000);
        QVERIFY(!done[0][0].toBool()); QVERIFY(!valid()); QCOMPARE(jumps(), 0);
    }
    void missingAppReplyIsPending() {
        FirmwareUpgrade upgrade; QSignalSpy done(&upgrade, &FirmwareUpgrade::finished);
        connect(&upgrade, &FirmwareUpgrade::frameReady, this, [&](const QByteArray& bytes) {
            feed(bytes.constData(), bytes.size()); const auto response = take();
            if (!response.isEmpty()) upgrade.receive(response);
        }, Qt::QueuedConnection);
        QVERIFY(upgrade.start(fixture(), 1024, 10, 10, 80));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 2000);
        QVERIFY(!done[0][0].toBool()); QVERIFY(upgrade.statusText().contains(QStringLiteral("启动待确认")));
        QVERIFY(valid()); QCOMPARE(jumps(), 1);
    }
    void cancellationAndWrongBoot() {
        FirmwareUpgrade upgrade; QSignalSpy done(&upgrade, &FirmwareUpgrade::finished);
        QVERIFY(upgrade.start(fixture(), 128, 10, 10, 80)); upgrade.cancel();
        QCOMPARE(done.size(), 1); QVERIFY(!upgrade.active()); QCOMPARE(jumps(), 0);
        QVERIFY(upgrade.start(fixture(), 128, 10, 10, 80));
        upgrade.receive("IAP READY 1 0 0 999 1\n");
        QCOMPARE(done.size(), 2); QVERIFY(!done.last()[0].toBool());
    }
    void finalConfirmation_data() {
        QTest::addColumn<int>("mode");
        QTest::newRow("wrong-install-crc") << 0;
        QTest::newRow("wrong-app-version") << 1;
        QTest::newRow("lost-run-ack") << 2;
    }
    void finalConfirmation() {
        QFETCH(int, mode);
        FirmwareUpgrade upgrade; QSignalSpy done(&upgrade, &FirmwareUpgrade::finished);
        connect(&upgrade, &FirmwareUpgrade::frameReady, this, [&](const QByteArray& bytes) {
            if (bytes == "IAP VERSION\n") {
                upgrade.receive(mode == 1 ? "APP VERSION 43\n" : "APP VERSION 42\n"); return;
            }
            feed(bytes.constData(), bytes.size()); auto response = take();
            if (mode == 0 && bytes == "IAP STATUS\n") response = "IAP STATUS 0 1 42 0\n";
            if (mode == 2 && bytes == "IAP RUN\n") response.clear();
            if (!response.isEmpty()) upgrade.receive(response);
        }, Qt::QueuedConnection);
        QVERIFY(upgrade.start(fixture(), 1024, 10, 20, 80));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 2000);
        QCOMPARE(done[0][0].toBool(), mode == 2);
        QCOMPARE(jumps(), mode == 0 ? 0 : 1);
    }
};
QTEST_GUILESS_MAIN(FirmwareUpgradeTests)
#include "firmware_upgrade_tests.moc"

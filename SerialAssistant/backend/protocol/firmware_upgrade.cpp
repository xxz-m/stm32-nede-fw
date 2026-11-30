/** @file firmware_upgrade.cpp
 * @brief 升级阶段和控制回复；Qt 后端，非阻塞，项目独立实现。
 */
#include "firmware_upgrade.h"
FirmwareUpgrade::FirmwareUpgrade(QObject* parent) : QObject(parent)
{
    connect(&m_sender, &YmodemSender::frameReady, this, &FirmwareUpgrade::frameReady);
    connect(&m_sender, &YmodemSender::outputDiscardRequested, this, &FirmwareUpgrade::discardOutput);
    connect(&m_sender, &YmodemSender::changed, this, [this]() {
        if (m_stage == Stage::Transfer) m_status = m_sender.statusText();
        Q_EMIT changed();
    });
    connect(&m_sender, &YmodemSender::finished, this, [this](bool success, const QString& message) {
        if (m_stage != Stage::Transfer) return;
        if (!success) { finish(false, message); return; }
        m_stage = Stage::Checking; m_attempts = 0;
        m_status = QStringLiteral("传输完成，正在确认 Flash 校验与有效标志");
        m_timer.start(); command("STATUS"); Q_EMIT changed();
    });
    connect(&m_timer, &QTimer::timeout, this, &FirmwareUpgrade::timeout);
}
bool FirmwareUpgrade::start(const QString& path, int blockSize, int intervalMs, int attempts, int packetTimeoutMs)
{
    if (active()) return false;
    if (intervalMs <= 0 || attempts <= 0 || packetTimeoutMs <= 0 || (blockSize != 128 && blockSize != 1024) ||
        !m_package.load(path, &m_error) || !m_sender.prepareFile(path)) {
        if (m_error.isEmpty()) m_error = QStringLiteral("无法准备升级文件");
        m_status = m_error; Q_EMIT changed(); return false;
    }
    m_error.clear(); m_line.clear(); m_blockSize = blockSize; m_limit = attempts; m_attempts = 0;
    m_packetTimeout = packetTimeoutMs;
    m_stage = Stage::Connecting;
    m_status = QStringLiteral("请求进入 Bootloader；无响应时请按 RESET");
    m_timer.setInterval(intervalMs); m_timer.start(); Q_EMIT changed();
    command("BOOT");
    if (m_stage == Stage::Connecting) command("INFO");
    return true;
}
void FirmwareUpgrade::command(const QByteArray& bytes) { Q_EMIT frameReady("IAP " + bytes + '\n'); }
void FirmwareUpgrade::receive(const QByteArray& bytes)
{
    if (m_stage == Stage::Transfer) { m_sender.receive(bytes); return; }
    for (const unsigned char byte : bytes) {
        if (!active()) return;
        if (byte == '\n') {
            const QByteArray complete = m_line.trimmed(); m_line.clear(); line(complete);
            // 同一次读取中的旧字节不能进入刚启动的 YMODEM 阶段。
            if (m_stage == Stage::Transfer) return;
        } else if (byte == '\r' || (byte >= 32 && byte <= 126)) {
            if (m_line.size() < 160) m_line.append(char(byte)); else m_line.clear();
        }
    }
}
void FirmwareUpgrade::line(const QByteArray& bytes)
{
    const QList<QByteArray> parts = bytes.simplified().split(' ');
    const auto value = [&parts](int index, quint32 expected) {
        bool ok = false;
        return index < parts.size() && parts[index].toUInt(&ok) == expected && ok;
    };
    if (bytes.startsWith("IAP ERROR ")) { finish(false, QStringLiteral("设备拒绝操作：%1").arg(QString::fromLatin1(bytes))); return; }
    if (m_stage == Stage::Connecting && bytes.startsWith("IAP READY ")) {
        if (parts.size() != 7 || !value(2, 1) || !value(5, 0xbc00) || !value(6, 0x0103c808)) {
            finish(false, QStringLiteral("Bootloader 协议、板型或分区不匹配")); return;
        }
        m_timer.stop(); m_stage = Stage::Transfer;
        if (!m_sender.start(m_blockSize, m_packetTimeout)) { finish(false, m_sender.errorText()); return; }
        command("RECEIVE");
    } else if (m_stage == Stage::Checking && bytes.startsWith("IAP STATUS ")) {
        if (parts.size() != 6 || !value(2, 0) || !value(3, 1) ||
            !value(4, m_package.version) || !value(5, m_package.imageCrc)) {
            finish(false, QStringLiteral("安装校验失败，或设备固件与本次升级包不一致")); return;
        }
        m_stage = Stage::Starting; m_attempts = 0;
        m_status = QStringLiteral("固件校验通过，正在请求启动 App"); command("RUN");
    } else if (m_stage == Stage::Starting && bytes.startsWith("IAP RUNNING ")) {
        if (parts.size() != 3 || !value(2, m_package.version)) {
            finish(false, QStringLiteral("启动版本不匹配")); return;
        }
        m_stage = Stage::AppVersion; m_attempts = 0;
        m_status = QStringLiteral("固件已安装，等待 App 启动及版本确认"); command("VERSION");
    } else if ((m_stage == Stage::AppVersion || m_stage == Stage::Starting) && bytes.startsWith("APP VERSION ")) {
        if (parts.size() != 3 || !value(2, m_package.version)) {
            finish(false, QStringLiteral("App 回复的版本与升级包不一致")); return;
        }
        finish(true, QStringLiteral("升级成功，App 版本 %1 已运行").arg(m_package.version));
    }
    Q_EMIT changed();
}
void FirmwareUpgrade::timeout()
{
    if (++m_attempts >= m_limit) {
        if (m_stage == Stage::Starting || m_stage == Stage::AppVersion)
            finish(false, QStringLiteral("固件已安装并请求启动，未收到正确 App 版本，启动待确认"));
        else finish(false, QStringLiteral("设备回复超时；可复位后重新进入升级"));
        return;
    }
    if (m_stage == Stage::Connecting) command("INFO");
    else if (m_stage == Stage::Checking) command("STATUS");
    else if (m_stage == Stage::Starting || m_stage == Stage::AppVersion) command("VERSION");
}
void FirmwareUpgrade::finish(bool success, const QString& message)
{
    const bool wasActive = active();
    m_timer.stop(); m_stage = Stage::Idle;
    if (m_sender.active()) m_sender.cancel();
    m_status = message; m_error = success ? QString() : message;
    Q_EMIT changed();
    if (wasActive) Q_EMIT finished(success, message);
}
void FirmwareUpgrade::cancel() { if (active()) finish(false, QStringLiteral("已取消升级；若 App 已被覆盖，需要重新完整下载")); }
void FirmwareUpgrade::fail(const QString& error) { if (active()) finish(false, error); }

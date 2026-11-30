/**
 * @file ymodem_controller.cpp
 * @brief 应用后端：串口占用生命周期、错误收尾与协议状态转发。
 * @note 面向 Qt 桌面程序；所有收发通过现有串口服务异步完成。
 */
#include "ymodem_controller.h"
#include "../io/serial_port_controller.h"

YmodemController::YmodemController(SerialPortController* serial, QObject* parent)
    : QObject(parent), m_serial(serial)
{
    connect(&m_sender, &YmodemSender::changed, this, &YmodemController::changed);
    connect(&m_upgrade, &FirmwareUpgrade::changed, this, &YmodemController::changed);
    connect(&m_upgrade, &FirmwareUpgrade::discardOutput, this, [this]() {
        m_serial->clearTransferOutput(this);
    });
    connect(&m_upgrade, &FirmwareUpgrade::frameReady, this, [this](const QByteArray& frame) {
        if (!m_serial->writeTransferBytes(this, frame) && m_upgrade.active())
            m_upgrade.fail(QStringLiteral("固件升级串口写入失败"));
    });
    connect(&m_upgrade, &FirmwareUpgrade::finished, this, [this](bool success, const QString& message) {
        m_serial->endTransfer(this);
        Q_EMIT completed(success, message);
    });
    connect(&m_sender, &YmodemSender::outputDiscardRequested, this, [this]() {
        m_serial->clearTransferOutput(this);
    });
    connect(&m_sender, &YmodemSender::frameReady, this, [this](const QByteArray& frame) {
        if (!m_serial->writeTransferBytes(this, frame) && m_sender.active()) {
            m_sender.fail(QStringLiteral("YMODEM 串口写入失败"));
        }
    });
    connect(&m_sender, &YmodemSender::finished, this, [this](bool success, const QString& message) {
        m_serial->endTransfer(this);
        Q_EMIT completed(success, message);
    });
    connect(m_serial, &SerialPortController::transferDataReceived, this, [this](const QByteArray& data) {
        if (m_upgrade.active()) m_upgrade.receive(data); else m_sender.receive(data);
    });
    connect(m_serial, &SerialPortController::isOpenChanged, this, [this]() {
        if (active() && !m_serial->isOpen()) {
            if (m_upgrade.active()) m_upgrade.fail(QStringLiteral("串口已关闭，升级中止"));
            else m_sender.fail(QStringLiteral("串口已关闭，传输中止"));
        }
    });
    connect(m_serial, &SerialPortController::errorOccurred, this, [this](const QString& error) {
        if (active()) {
            if (m_upgrade.active()) m_upgrade.fail(error); else m_sender.fail(error);
        }
    });
}

YmodemController::~YmodemController()
{
    cancel();
    m_serial->endTransfer(this);
}

void YmodemController::setBlockSize(int size)
{
    if (active() || (size != 128 && size != 1024) || size == m_blockSize) return;
    m_blockSize = size;
    Q_EMIT changed();
}

bool YmodemController::selectFile(const QUrl& url)
{
    if (active()) return false;
    m_firmwareResult = false;
    if (!url.isLocalFile()) { m_sender.fail(QStringLiteral("请选择本地文件")); return false; }
    const QString path = url.toLocalFile();
    if (!m_sender.prepareFile(path)) return false;
    m_path = path;
    return true;
}

void YmodemController::setFirmwareMode(bool enabled)
{
    if (active() || enabled == m_firmwareMode) return;
    m_firmwareMode = enabled;
    Q_EMIT changed();
}

void YmodemController::start()
{
    if (active()) return;
    m_firmwareResult = false;
    if (fileName().isEmpty()) { m_sender.fail(QStringLiteral("请先选择文件")); return; }
    if (m_firmwareMode) {
        FirmwarePackage package; QString error;
        if (!package.load(m_path, &error)) { m_sender.fail(error); return; }
        if (m_serial->baudRate() != 115200 || m_serial->flowControl() != QSerialPort::NoFlowControl) {
            m_sender.fail(QStringLiteral("本项目固件升级要求 115200、8N1、无流控")); return;
        }
    }
    if (!m_serial->beginTransfer(this)) { m_sender.fail(m_serial->errorText()); return; }
    if (m_firmwareMode) {
        m_firmwareResult = true;
        if (!m_upgrade.start(m_path, m_blockSize)) m_serial->endTransfer(this);
        return;
    }
    // NOTE：包含实际线上发送时间，低波特率也不会在数据尚未发完时提前重传。
    const int timeout = 10000 + (m_blockSize + 5) * 10000 / qMax(1, m_serial->baudRate());
    if (!m_sender.start(m_blockSize, timeout)) m_serial->endTransfer(this);
}

void YmodemController::cancel()
{
    if (!active()) return;
    if (m_upgrade.active()) m_upgrade.cancel(); else m_sender.cancel();
}

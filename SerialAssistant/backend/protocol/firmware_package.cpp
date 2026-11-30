/** @file firmware_package.cpp
 * @brief 固件头、镜像及向量校验；Qt 后端，项目独立实现。
 */
#include "firmware_package.h"
#include <QFile>
#include <QtEndian>
quint32 FirmwarePackage::crc32(const QByteArray& bytes)
{
    quint32 crc = 0xffffffff;
    for (const unsigned char byte : bytes) {
        crc ^= byte;
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
    }
    return crc ^ 0xffffffff;
}
bool FirmwarePackage::load(const QString& path, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() < 40 || file.size() > 0xbc00 + 32) {
        *error = QStringLiteral("请选择有效的项目 .iap 升级包（App 最大 47 KiB）"); return false;
    }
    const QByteArray data = file.readAll();
    if (data.size() != file.size()) { *error = QStringLiteral("读取固件包失败"); return false; }
    const auto word = [&data](int offset) { return qFromLittleEndian<quint32>(data.constData() + offset); };
    const quint32 size = word(16), sp = word(32), reset = word(36);
    if (word(0) != 0x31504149 || word(4) != 1 || word(8) != 0x0103c808 ||
        word(12) != 0x08004000 || size < 8 || size > 0xbc00 || size + 32 != quint32(data.size()) ||
        word(28) != crc32(data.first(28)) || word(20) != crc32(data.mid(32)) ||
        sp <= 0x20000000 || sp > 0x20005000 || (sp & 7) || !(reset & 1) ||
        (reset & ~1U) < 0x08004008 || (reset & ~1U) >= 0x08004000 + size) {
        *error = QStringLiteral("固件包型号、地址、长度、CRC 或启动向量不正确"); return false;
    }
    version = word(24); imageCrc = word(20);
    error->clear(); return true;
}

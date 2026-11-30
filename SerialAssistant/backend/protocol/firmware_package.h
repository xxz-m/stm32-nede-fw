/** @file firmware_package.h
 * @brief 项目固件包校验；Qt 后端，不接触串口；独立实现。
 */
#ifndef FIRMWARE_PACKAGE_H
#define FIRMWARE_PACKAGE_H
#include <QByteArray>
#include <QString>
/** @brief 校验结果只携带用于安装确认的版本及 CRC。 */
struct FirmwarePackage {
    quint32 version = 0, imageCrc = 0;
    /** @brief 在任何串口操作之前验证完整固件包。 */
    bool load(const QString& path, QString* error);
    /** @brief CRC32/ISO-HDLC，与固件和 Python 打包器一致。 */
    static quint32 crc32(const QByteArray& bytes);
};
#endif

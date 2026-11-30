/**
 * @file cloud_payload.h
 * @brief 云端 MQTT 报文的解析与拼装；不依赖串口，也不依赖 Qt MQTT 模块。
 * @note 报文格式与固件 Drivers/Cloud 保持一致：上行 cmd=data，下行 cmd=get/set，
 *       状态检查用 cmd=ping，应答为 cmd=pong。
 */
#ifndef SERIAL_ASSISTANT_CLOUD_PAYLOAD_H
#define SERIAL_ASSISTANT_CLOUD_PAYLOAD_H

#include <QByteArray>
#include <QString>
#include <QStringList>

/**
 * 把设备上报的 JSON 转成一行可读摘要，并生成下行控制指令文本。
 */
class CloudPayload final
{
public:
    /** 报文类型；决定摘要里显示哪种措辞。 */
    enum class Kind {
        Report,   /**< 设备周期上报，cmd=data。 */
        Reply,    /**< 设备应答，cmd=get/set/pong。 */
        Unknown   /**< 无法识别，按原始文本显示。 */
    };

    /** 取报文类型；解析失败时返回 Unknown。 */
    [[nodiscard]] static Kind kindOf(const QByteArray& payload);

    /**
     * @brief 生成一行可读摘要。
     * @param payload [in] 原始负载文本。
     * @return 可直接上屏的摘要；无法解析时返回原始文本。
     */
    [[nodiscard]] static QString formatSummary(const QByteArray& payload);

    /** 生成状态检查指令：{"cmd":"ping"}。 */
    [[nodiscard]] static QString buildStateCheck();

    /** 生成读属性指令：{"cmd":"get","param":"<parameter>"}。 */
    [[nodiscard]] static QString buildRead(const QString& parameter);

    /** 生成写配置指令：{"cmd":"set","param":"<parameter>","v":<value>}。 */
    [[nodiscard]] static QString buildWrite(const QString& parameter, const QString& value);

    /** 可读/可写参数名列表，供界面下拉使用。 */
    [[nodiscard]] static QStringList parameterNames();

    /**
     * @brief 从上报报文里取出 WGS-84 坐标。
     * @param payload [in] 原始负载文本。
     * @param lon [out] 经度，单位度；取到才写入。
     * @param lat [out] 纬度，单位度；取到才写入。
     * @return 报文里同时带有 lon 和 lat 时返回 true。
     * @note 固件在基站定位取到坐标前不下发这两个字段，所以缺失属正常情况。
     */
    [[nodiscard]] static bool extractPosition(const QByteArray& payload, double* lon, double* lat);

    /** 只读测量参数名列表。 */
    [[nodiscard]] static QStringList readableParameterNames();

    /** 可写配置参数名列表。 */
    [[nodiscard]] static QStringList writableParameterNames();
};

#endif // SERIAL_ASSISTANT_CLOUD_PAYLOAD_H

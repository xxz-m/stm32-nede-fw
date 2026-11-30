/**
 * @file cloud_payload.cpp
 * @brief CloudPayload 实现。
 */
#include "cloud_payload.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QMap>

namespace {
/** 上报字段的显示名与小数位；顺序即摘要里的字段顺序。 */
struct FieldLabel
{
    const char* key;
    const char* label;
    int decimals;   /**< -1 表示按整数原样显示。 */
};

const FieldLabel kReportFields[] = {
    {"frequency", "频率", 2},
    {"temperature", "温度", 2},
    {"voltage", "电压", 2},
    {"signal_quality", "信号", -1},
    {"cell_tac", "TAC", -1},
    {"cell_id", "小区", -1},
};

const char* const kParameterNames[] = {
    "frequency", "temperature", "voltage", "signal_quality",
    "cell_tac", "cell_id", "lon", "lat",
    "sample_interval", "report_enabled",
};

const char* const kWritableParameterNames[] = {
    "sample_interval", "report_enabled",
};

/** 把任意 JSON 值渲染成简短文本。 */
QString renderValue(const QJsonValue& value, int decimals)
{
    if (value.isBool())
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (value.isString())
        return value.toString();
    if (value.isDouble()) {
        if (decimals < 0)
            return QString::number(value.toDouble(), 'f', 0);
        return QString::number(value.toDouble(), 'f', decimals);
    }
    if (value.isNull() || value.isUndefined())
        return QStringLiteral("-");
    return QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact));
}

/** 去掉控制字符并把多行压成一行，避免终端区出现换行错位。 */
QString flattenText(const QByteArray& payload)
{
    QString text = QString::fromUtf8(payload);
    text.replace(QLatin1Char('\r'), QLatin1Char(' '));
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    text.replace(QLatin1Char('\t'), QLatin1Char(' '));
    return text.trimmed();
}
}  // namespace

CloudPayload::Kind CloudPayload::kindOf(const QByteArray& payload)
{
    const QJsonDocument document = QJsonDocument::fromJson(payload);
    if (!document.isObject())
        return Kind::Unknown;

    const QString command = document.object().value(QStringLiteral("cmd")).toString();
    if (command == QLatin1String("data"))
        return Kind::Report;
    if (command == QLatin1String("get") || command == QLatin1String("set") || command == QLatin1String("pong"))
        return Kind::Reply;
    return Kind::Unknown;
}

QString CloudPayload::formatSummary(const QByteArray& payload)
{
    const QJsonDocument document = QJsonDocument::fromJson(payload);
    if (!document.isObject())
        return flattenText(payload);

    const QJsonObject object = document.object();
    const QString command = object.value(QStringLiteral("cmd")).toString();

    if (command == QLatin1String("data")) {
        QStringList parts;
        const QJsonValue sequence = object.value(QStringLiteral("seq"));
        if (sequence.isDouble())
            parts.append(QStringLiteral("序号 %1").arg(renderValue(sequence, -1)));

        for (const FieldLabel& field : kReportFields) {
            const QJsonValue value = object.value(QLatin1String(field.key));
            if (value.isUndefined() || value.isNull())
                continue;
            const QString rendered = renderValue(value, field.decimals);
            if (rendered.isEmpty())
                continue;
            /* 标签是 UTF-8 的中文，必须按 UTF-8 解释；QLatin1String 会把字节当成 Latin-1 而乱码。 */
            parts.append(QStringLiteral("%1 %2").arg(QString::fromUtf8(field.label), rendered));
        }

        /* 经纬度合并成一项；固件在取不到坐标时整条不下发，所以这里也只在存在时显示。 */
        const QJsonValue lon = object.value(QStringLiteral("lon"));
        const QJsonValue lat = object.value(QStringLiteral("lat"));
        if (lon.isDouble() && lat.isDouble()) {
            parts.append(QStringLiteral("坐标 %1, %2")
                             .arg(QString::number(lon.toDouble(), 'f', 6),
                                  QString::number(lat.toDouble(), 'f', 6)));
        }

        /* 未知字段兜底：固件新增字段时不至于看不见。 */
        QMap<QString, QString> extras;
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if (it.key() == QLatin1String("cmd") || it.key() == QLatin1String("seq"))
                continue;
            bool known = false;
            for (const FieldLabel& field : kReportFields) {
                if (it.key() == QLatin1String(field.key)) {
                    known = true;
                    break;
                }
            }
            if (known || it.key() == QLatin1String("lon") || it.key() == QLatin1String("lat"))
                continue;
            extras.insert(it.key(), renderValue(it.value(), -1));
        }
        for (auto it = extras.constBegin(); it != extras.constEnd(); ++it)
            parts.append(QStringLiteral("%1=%2").arg(it.key(), it.value()));

        if (parts.isEmpty())
            return QStringLiteral("数据上报（无字段）");
        return QStringLiteral("数据上报 | ") + parts.join(QStringLiteral(" | "));
    }

    if (command == QLatin1String("pong"))
        return QStringLiteral("状态应答 | pong");

    if (command == QLatin1String("get") || command == QLatin1String("set")) {
        const QString parameter = object.value(QStringLiteral("param")).toString();
        const bool ok = object.value(QStringLiteral("ok")).toBool();
        QString text = (command == QLatin1String("get")) ? QStringLiteral("读属性应答 | ")
                                                         : QStringLiteral("写配置应答 | ");
        text += QStringLiteral("param=%1").arg(parameter.isEmpty() ? QStringLiteral("-") : parameter);
        if (ok) {
            const QJsonValue value = object.value(QStringLiteral("v"));
            text += QStringLiteral(" | ok | v=%1").arg(renderValue(value, -1));
        } else {
            const QJsonValue error = object.value(QStringLiteral("err"));
            text += QStringLiteral(" | 失败 | err=%1").arg(renderValue(error, -1));
        }
        return text;
    }

    return flattenText(payload);
}

QString CloudPayload::buildStateCheck()
{
    return QStringLiteral("{\"cmd\":\"ping\"}");
}

QString CloudPayload::buildRead(const QString& parameter)
{
    return QStringLiteral("{\"cmd\":\"get\",\"param\":\"%1\"}").arg(parameter);
}

QString CloudPayload::buildWrite(const QString& parameter, const QString& value)
{
    return QStringLiteral("{\"cmd\":\"set\",\"param\":\"%1\",\"v\":%2}").arg(parameter, value);
}

bool CloudPayload::extractPosition(const QByteArray& payload, double* lon, double* lat)
{
    if (lon == nullptr || lat == nullptr)
        return false;

    const QJsonDocument document = QJsonDocument::fromJson(payload);
    if (!document.isObject())
        return false;

    const QJsonObject object = document.object();
    const QJsonValue lonValue = object.value(QStringLiteral("lon"));
    const QJsonValue latValue = object.value(QStringLiteral("lat"));
    if (!lonValue.isDouble() || !latValue.isDouble())
        return false;

    const double lonNumber = lonValue.toDouble();
    const double latNumber = latValue.toDouble();
    /* 固件在没有有效定位时整条字段都不下发，这里再挡一次全零，避免画到几内亚湾。 */
    if (lonNumber == 0.0 && latNumber == 0.0)
        return false;

    *lon = lonNumber;
    *lat = latNumber;
    return true;
}

QStringList CloudPayload::parameterNames()
{
    QStringList names;
    for (const char* name : kParameterNames)
        names.append(QString::fromLatin1(name));
    return names;
}

QStringList CloudPayload::readableParameterNames()
{
    QStringList names;
    for (const char* name : kParameterNames) {
        const QString candidate = QString::fromLatin1(name);
        if (!writableParameterNames().contains(candidate))
            names.append(candidate);
    }
    return names;
}

QStringList CloudPayload::writableParameterNames()
{
    QStringList names;
    for (const char* name : kWritableParameterNames)
        names.append(QString::fromLatin1(name));
    return names;
}

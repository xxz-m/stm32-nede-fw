/**
 * @file console_record_model.cpp
 * @brief ConsoleRecordModel implementation.
 */

#include "console_record_model.h"

#include <QColor>
#include <QRegularExpression>
#include <QStringList>
#include <QtGlobal>
#include <algorithm>

namespace {
QString directionColor(const QString& direction, bool isError)
{
    if (isError)
        return QStringLiteral("#ef4444");
    if (direction == QLatin1String("tx"))
        return QStringLiteral("#22c55e");
    if (direction == QLatin1String("rx"))
        return QStringLiteral("#818cf8");
    if (direction == QLatin1String("cloud-rx"))
        return QStringLiteral("#00afa0");
    if (direction == QLatin1String("cloud-tx"))
        return QStringLiteral("#f59e0b");
    return QStringLiteral("#94a3b8");
}

QString directionIcon(const QString& direction)
{
    if (direction == QLatin1String("rx"))
        return QStringLiteral("←");
    if (direction == QLatin1String("tx"))
        return QStringLiteral("→");
    if (direction == QLatin1String("cloud-rx"))
        return QStringLiteral("◀");
    if (direction == QLatin1String("cloud-tx"))
        return QStringLiteral("▶");
    return QStringLiteral("•");
}

QString escapeHtml(QString text)
{
    return text.replace(QLatin1Char('&'), QStringLiteral("&amp;"))
               .replace(QLatin1Char('<'), QStringLiteral("&lt;"))
               .replace(QLatin1Char('>'), QStringLiteral("&gt;"))
               .replace(QLatin1Char('"'), QStringLiteral("&quot;"))
               .replace(QLatin1Char('\''), QStringLiteral("&#39;"));
}

QString highlightNumbers(const QString& escapedText)
{
    QString result;
    result.reserve(escapedText.size() + 64);
    bool inNumber = false;

    for (const QChar ch : escapedText) {
        const bool isDigit = ch.isDigit();
        if (isDigit && !inNumber) {
            result += QStringLiteral("<span class=\"num\">");
            inNumber = true;
        } else if (!isDigit && inNumber) {
            result += QStringLiteral("</span>");
            inNumber = false;
        }
        result += ch;
    }

    if (inNumber)
        result += QStringLiteral("</span>");
    return result;
}

QStringList splitKeywords(const QString& keywordText)
{
    QStringList result;
    const QStringList parts = keywordText.split(QLatin1Char(','));
    for (const QString& part : parts) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty())
            result.append(trimmed);
    }
    return result;
}
}

ConsoleRecordModel::ConsoleRecordModel(QObject* parent)
    : QAbstractListModel(parent)
{
    m_flushTimer.setSingleShot(true);
    m_flushTimer.setInterval(60);
    connect(&m_flushTimer, &QTimer::timeout, this, &ConsoleRecordModel::flushPending);
}

int ConsoleRecordModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid())
        return 0;
    return m_records.size();
}

QVariant ConsoleRecordModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_records.size())
        return QVariant();

    const ConsoleRecord& record = m_records.at(index.row());
    switch (role) {
    case IdRole:
        return QVariant::fromValue(record.id);
    case RecordTimeRole:
        return record.timestamp.toString(m_timeFormat);
    case DirectionRole:
        return record.direction;
    case ContentRole:
    case TextRole:
        return record.text;
    case HexTextRole:
        return record.hexText;
    case ByteCountRole:
        return record.rawData.size();
    case IsErrorRole:
        return record.isError;
    case DirectionColorRole:
        return directionColor(record.direction, record.isError);
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> ConsoleRecordModel::roleNames() const
{
    return {
        {IdRole, "recordId"},
        {RecordTimeRole, "recordTime"},
        {DirectionRole, "direction"},
        {ContentRole, "content"},
        {TextRole, "text"},
        {HexTextRole, "hexText"},
        {ByteCountRole, "byteCount"},
        {IsErrorRole, "isError"},
        {DirectionColorRole, "directionColor"},
    };
}

QString ConsoleRecordModel::displayText() const
{
    rebuildDisplayText();
    return m_displayText;
}

QString ConsoleRecordModel::displayRichText() const
{
    rebuildDisplayText();
    return m_displayRichText;
}

QString ConsoleRecordModel::pendingRichText() const
{
    return m_pendingRichText;
}

QString ConsoleRecordModel::exportText(bool hexDisplay) const
{
    QStringList lines;
    lines.reserve(m_records.size());
    for (const ConsoleRecord& record : m_records) {
        QString body;
        if (record.direction.startsWith(QLatin1String("cloud-"))) {
            // 摘要显示可能省略属性，导出必须使用原始云端报文。
            body = QString::fromUtf8(record.rawData);
            if (!record.topic.isEmpty())
                body.prepend(record.topic + QStringLiteral(" | "));
        } else {
            body = hexDisplay && !record.rawData.isEmpty() ? record.hexText : record.text;
        }
        lines.append(QStringLiteral("[%1] %2 %3")
                         .arg(record.timestamp.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")),
                              record.direction.toUpper(), body));
    }
    return lines.isEmpty() ? QString() : lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

void ConsoleRecordModel::appendReceive(const QDateTime& timestamp,
                                       const QByteArray& data,
                                       const QString& text,
                                       const QString& hexText)
{
    appendRecord(ConsoleRecord{0, timestamp, data, QStringLiteral("rx"), text, hexText, false});
}

void ConsoleRecordModel::appendTransmit(const QDateTime& timestamp,
                                        const QByteArray& data,
                                        const QString& text,
                                        const QString& hexText)
{
    appendRecord(ConsoleRecord{0, timestamp, data, QStringLiteral("tx"), text, hexText, false});
}

void ConsoleRecordModel::appendSystem(const QString& message, bool isError)
{
    appendRecord(ConsoleRecord{0, QDateTime::currentDateTime(), QByteArray(), QStringLiteral("system"), message, QString(), isError});
}

void ConsoleRecordModel::appendCloud(const QDateTime& timestamp, const QString& direction,
                                     const QByteArray& data, const QString& text, const QString& hexText,
                                     const QString& topic)
{
    appendRecord(ConsoleRecord{0, timestamp, data, direction, text, hexText, false, topic});
}

void ConsoleRecordModel::setTimeFormat(const QString& timeFormat)
{
    // 兼容旧设置中的 SSS：Qt 用 zzz 表示毫秒，否则会原样显示 SSS。
    const QString nextFormat = timeFormat.isEmpty() ? QStringLiteral("HH:mm:ss.zzz")
                                                   : QString(timeFormat).replace(QStringLiteral("SSS"), QStringLiteral("zzz"));
    if (m_timeFormat == nextFormat)
        return;
    m_timeFormat = nextFormat;
    if (!m_records.isEmpty()) {
        Q_EMIT dataChanged(index(0, 0), index(m_records.size() - 1, 0), {RecordTimeRole});
        m_flushTimer.stop();
        m_pendingRichText.clear();
        m_displayDirty = true;
        m_lastFlushedId = m_nextId - 1;
        if (m_displayActive) Q_EMIT displayRichTextChanged();
        Q_EMIT displayTextChanged();
    }
}

void ConsoleRecordModel::setDisplayFilter(bool enabled,
                                          const QString& keywordText,
                                          bool caseSensitive,
                                          bool regexEnabled)
{
    const QStringList nextKeywords = splitKeywords(keywordText);
    if (m_filterEnabled == enabled &&
        m_filterKeywords == nextKeywords &&
        m_filterCaseSensitive == caseSensitive &&
        m_filterRegexEnabled == regexEnabled) {
        return;
    }

    m_filterEnabled = enabled;
    m_filterKeywords = nextKeywords;
    m_filterCaseSensitive = caseSensitive;
    m_filterRegexEnabled = regexEnabled;
    m_flushTimer.stop();
    m_pendingRichText.clear();
    m_displayDirty = true;
    m_lastFlushedId = m_nextId - 1;
    if (m_displayActive) Q_EMIT displayRichTextChanged();
    Q_EMIT displayTextChanged();
}

void ConsoleRecordModel::clear()
{
    if (m_records.isEmpty())
        return;
    m_flushTimer.stop();
    beginResetModel();
    m_records.clear();
    m_displayText.clear();
    m_displayRichText.clear();
    m_pendingRichText.clear();
    m_displayDirty = true;
    m_lastFlushedId = m_nextId - 1;
    m_trimmed = false;
    endResetModel();
    Q_EMIT displayTextChanged();
    Q_EMIT displayRichTextChanged();
    Q_EMIT pendingRichTextChanged();
}

void ConsoleRecordModel::appendRecord(ConsoleRecord record)
{
    record.id = m_nextId++;
    if (!record.timestamp.isValid())
        record.timestamp = QDateTime::currentDateTime();
    const int row = m_records.size();
    beginInsertRows(QModelIndex(), row, row);
    m_records.append(std::move(record));
    m_displayDirty = true;
    endInsertRows();
    enforceLimit();
    scheduleFlush();
}

void ConsoleRecordModel::enforceLimit()
{
    if (m_records.size() <= m_maxRecords)
        return;

    const int removeCount = m_records.size() - m_maxRecords;
    beginRemoveRows(QModelIndex(), 0, removeCount - 1);
    m_records.erase(m_records.begin(), m_records.begin() + removeCount);
    m_trimmed = true;
    endRemoveRows();
}

void ConsoleRecordModel::rebuildDisplayText() const
{
    if (!m_displayDirty) return;
    QStringList plainLines;
    QStringList richLines;
    plainLines.reserve(m_records.size());
    richLines.reserve(m_records.size());

    for (const ConsoleRecord& record : std::as_const(m_records)) {
        const QString direction = record.direction.toUpper();
        const QString time = record.timestamp.toString(m_timeFormat);
        const QString payload = record.text.isEmpty() ? record.hexText : record.text;

        if (!matchesFilter(payload))
            continue;

        plainLines.append(QStringLiteral("[%1] %2 %3").arg(time, direction, payload));
        richLines.append(formatRichLine(record));
    }

    m_displayText = plainLines.join(QLatin1Char('\n'));
    m_displayRichText = richLines.join(QString());
    m_displayDirty = false;
}

QString ConsoleRecordModel::formatRichLine(const ConsoleRecord& record) const
{
    const QString direction = record.direction.toUpper();
    const QString time = record.timestamp.toString(m_timeFormat);
    const QString payload = record.text.isEmpty() ? record.hexText : record.text;
    const QString color = directionColor(record.direction, record.isError);
    const QString icon = directionIcon(record.direction);

    return QStringLiteral("<p style=\"margin:0\"><span class=\"time\">[%1]</span> "
                          "<span style=\"color:%2; font-weight:700;\">%3 %4</span> "
                          "<span>%5</span></p>")
        .arg(escapeHtml(time),
             color,
             escapeHtml(icon),
             escapeHtml(direction),
             highlightNumbers(escapeHtml(payload)));
}

bool ConsoleRecordModel::matchesFilter(const QString& payload) const
{
    if (!m_filterEnabled || m_filterKeywords.isEmpty())
        return true;
    for (const QString& keyword : m_filterKeywords) {
        if (m_filterRegexEnabled) {
            QRegularExpression::PatternOptions options = QRegularExpression::NoPatternOption;
            if (!m_filterCaseSensitive)
                options |= QRegularExpression::CaseInsensitiveOption;
            const QRegularExpression regex(keyword, options);
            if (regex.isValid() && regex.match(payload).hasMatch())
                return true;
        } else if (payload.contains(keyword, m_filterCaseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive)) {
            return true;
        }
    }
    return false;
}

void ConsoleRecordModel::scheduleFlush()
{
    if (m_displayActive && !m_flushTimer.isActive())
        m_flushTimer.start();
}

void ConsoleRecordModel::flushPending()
{
    m_flushTimer.stop();
    if (!m_displayActive) return;
    if (m_records.isEmpty()) {
        m_pendingRichText.clear();
        Q_EMIT pendingRichTextChanged();
        return;
    }

    // 过滤时淘汰的旧记录可能没有对应的新可见行，改用快照保持显示与缓存一致。
    if (m_trimmed && m_filterEnabled) {
        m_trimmed = false; m_lastFlushedId = m_nextId - 1;
        m_pendingRichText.clear();
        Q_EMIT displayRichTextChanged(); Q_EMIT displayTextChanged(); return;
    }
    const auto first = std::upper_bound(m_records.cbegin(),m_records.cend(),m_lastFlushedId,
        [](quint64 id,const ConsoleRecord &record) { return id < record.id; });
    QStringList pending;
    pending.reserve(int(m_records.cend() - first));
    for (auto it = first; it != m_records.cend(); ++it) {
        const ConsoleRecord& record = *it;
        const QString payload = record.text.isEmpty() ? record.hexText : record.text;
        if (!matchesFilter(payload))
            continue;
        pending.append(formatRichLine(record));
    }

    m_lastFlushedId = m_nextId - 1; m_trimmed = false;
    m_pendingRichText = pending.join(QString());
    if (!m_pendingRichText.isEmpty()) Q_EMIT pendingRichTextChanged();
    Q_EMIT displayTextChanged();
}

void ConsoleRecordModel::setDisplayActive(bool active)
{
    if (m_displayActive == active) return;
    m_displayActive = active;
    m_flushTimer.stop(); m_pendingRichText.clear();
    if (active) {
        m_lastFlushedId = m_nextId - 1; m_trimmed = false;
        Q_EMIT displayRichTextChanged();
        Q_EMIT displayTextChanged();
    }
}

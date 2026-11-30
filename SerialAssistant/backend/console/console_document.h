/** @file console_document.h
 * @brief 直接增量编辑Qt文档并限制显示容量，避免JS复制整个终端HTML。
 */
#pragma once
#include <QObject>
#include <QPointer>
#include <QQuickTextDocument>
#include <QtQml/qqmlregistration.h>

class ConsoleDocument : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QQuickTextDocument* textDocument READ textDocument WRITE setTextDocument NOTIFY textDocumentChanged)
public:
    explicit ConsoleDocument(QObject *parent=nullptr):QObject(parent) {}
    QQuickTextDocument *textDocument() const { return m_document; }
    void setTextDocument(QQuickTextDocument *document);
    /** @brief 每条记录一个段落；追加后自动淘汰最早显示内容，不改原始记录。 */
    Q_INVOKABLE void appendHtml(const QString &html);
    /** @brief 过滤、主题或可见性切换后，用最新模型快照替换显示。 */
    Q_INVOKABLE void replaceHtml(const QString &html);
signals:
    void textDocumentChanged();
private:
    void trimCharacters();
    QPointer<QQuickTextDocument> m_document;
};

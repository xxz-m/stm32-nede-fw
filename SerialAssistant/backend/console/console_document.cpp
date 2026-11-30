/** @file console_document.cpp
 * @brief 终端显示最多5000段/1Mi字符，关闭撤销栈以防只读终端积累编辑历史。
 */
#include "console_document.h"
#include <QTextCursor>
#include <QTextBlock>
#include <QTextDocument>

void ConsoleDocument::setTextDocument(QQuickTextDocument *document)
{
    if (m_document==document) return;
    m_document=document;
    if (document) {
        document->textDocument()->setMaximumBlockCount(5000);
        document->textDocument()->setUndoRedoEnabled(false);
    }
    emit textDocumentChanged();
}
void ConsoleDocument::appendHtml(const QString &html)
{
    if (!m_document || html.isEmpty()) return;
    auto *doc=m_document->textDocument();
    QTextCursor cursor(doc); cursor.movePosition(QTextCursor::End);
    cursor.beginEditBlock();
    if (!doc->isEmpty()) cursor.insertBlock();
    cursor.insertHtml(html);
    cursor.endEditBlock();
    trimCharacters();
}
void ConsoleDocument::replaceHtml(const QString &html)
{
    if (!m_document) return;
    m_document->textDocument()->setHtml(html);
    trimCharacters();
}
void ConsoleDocument::trimCharacters()
{
    auto *doc=m_document->textDocument();
    constexpr int limit=1024*1024;
    if (doc->characterCount()<=limit) return;
    // 按完整段落裁剪，避免切断UTF-16代理对或破坏HTML；最后一段最多保留末尾容量。
    QTextCursor cursor(doc);
    int remove=doc->characterCount()-limit;
    auto block=doc->findBlock(remove);
    if (block.next().isValid()) remove=block.next().position();
    if (doc->characterAt(remove).isLowSurrogate() && doc->characterAt(remove-1).isHighSurrogate()) ++remove;
    cursor.setPosition(0); cursor.setPosition(remove,QTextCursor::KeepAnchor); cursor.removeSelectedText();
}

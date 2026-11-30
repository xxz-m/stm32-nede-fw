/** @file console_tests.cpp
 * @brief 验证终端增量、缓存淘汰和真实富文本文档的有界增长。
 */
#include "../models/console_record_model.h"
#include "../backend/console/console_document.h"
#include <QGuiApplication>
#include <QTextDocument>
#include <QTimer>
#include <QQuickStyle>
#include <QQmlEngine>
#include <QQmlContext>
#include <QQmlComponent>
#include <QElapsedTimer>
#include <memory>
#include <QtTest>

static void append(ConsoleRecordModel &model, int count, int first=0)
{
    for (int i=first;i<first+count;++i) {
        const auto text=QStringLiteral("entry_%1_end").arg(i);
        model.appendReceive(QDateTime::currentDateTime(),text.toUtf8(),text,{});
    }
}
static void flush(ConsoleRecordModel &model)
{
    QVERIFY(QMetaObject::invokeMethod(&model,"flushPending",Qt::DirectConnection));
}
static QString plain(const QString &html) { QTextDocument d; d.setHtml(html); return d.toPlainText(); }

class ConsoleTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        const QString base=QStringLiteral(SERIAL_ASSISTANT_SOURCE_DIR)+"/qml/";
        for (const auto &[name,path]:QList<QPair<QString,QString>>{{"ETheme","components/ETheme.qml"},
            {"EButton","components/EButton.qml"},{"EPaneCard","components/EPaneCard.qml"},
            {"MaterialIcon","components/MaterialIcon.qml"},{"ReceivePaneCard","components/cards/ReceivePaneCard.qml"}})
            qmlRegisterType(QUrl::fromLocalFile(base+path),"SerialAssistant",1,0,name.toLatin1().constData());
        qmlRegisterType<ConsoleDocument>("SerialAssistant",1,0,"ConsoleDocument");
    }
    void deltaContainsOnlyNewRecords()
    {
        ConsoleRecordModel model; append(model,3); flush(model);
        QCOMPARE(plain(model.pendingRichText()).count("entry_"),3);
        append(model,1,3); flush(model);
        QCOMPARE(plain(model.pendingRichText()).count("entry_"),1);
        QVERIFY(plain(model.pendingRichText()).contains("entry_3_end"));
    }
    void burstsOver64AreNotTruncated()
    {
        ConsoleRecordModel model; append(model,150); flush(model);
        QCOMPARE(plain(model.pendingRichText()).count("entry_"),150);
        QCOMPARE(plain(model.displayRichText()).count("entry_"),150);
    }
    void actualQmlDocumentIsBoundedAndStopsWhileObscured()
    {
        ConsoleRecordModel model;
        QQmlEngine engine; engine.rootContext()->setContextProperty("recordsBackend",&model);
        QQmlComponent component(&engine);
        component.setData(R"(
import QtQuick
import SerialAssistant 1.0
Item {
 width: 1000; height: 700
 ETheme { id: palette }
 ReceivePaneCard { objectName: "card"; anchors.fill: parent; theme: palette; recordModel: recordsBackend }
})",QUrl());
        std::unique_ptr<QObject> root(component.create()); QVERIFY2(root,qPrintable(component.errorString()));
        auto *card=root->findChild<QObject*>("card"); auto *edit=root->findChild<QObject*>("receiveTextEdit");
        QVERIFY(card && edit);
        auto *wrapper=edit->property("textDocument").value<QQuickTextDocument*>(); QVERIFY(wrapper);
        auto *doc=wrapper->textDocument(); QVERIFY(doc);
        append(model,5); flush(model); QCOMPARE(doc->toPlainText().count("entry_"),5);
        QVERIFY(QMetaObject::invokeMethod(edit,"select",Q_ARG(int,5),Q_ARG(int,10)));
        const auto selection=edit->property("selectedText").toString(); QVERIFY(!selection.isEmpty());
        append(model,1,5); flush(model);
        QCOMPARE(edit->property("selectedText").toString(),selection);
        QCOMPARE(doc->toPlainText().count("entry_"),6);
        card->setProperty("displayActive",false);
        QSignalSpy notifications(&model,&ConsoleRecordModel::pendingRichTextChanged);
        QElapsedTimer timer; timer.start();
        append(model,10000,6); QTest::qWait(75);
        const auto hiddenMs=timer.elapsed();
        QCOMPARE(notifications.size(),0); QCOMPARE(doc->toPlainText().count("entry_"),6);
        QCOMPARE(model.rowCount(),5000);
        timer.restart(); card->setProperty("displayActive",true);
        const auto resumeMs=timer.elapsed();
        QCOMPARE(doc->blockCount(),5000); QCOMPARE(doc->toPlainText().count("entry_"),5000);
        QVERIFY(doc->toPlainText().contains("entry_10005_end"));
        QVERIFY(!doc->isUndoRedoEnabled());
        timer.restart();
        append(model,100,10006); flush(model);
        const auto appendMs=timer.elapsed();
        QCOMPARE(doc->blockCount(),5000); QCOMPARE(doc->toPlainText().count("entry_"),5000);
        QVERIFY(!doc->toPlainText().contains("entry_5006_end"));
        qInfo("PERF hidden 10000 records incl 75ms wait: %lldms; restore 5000 rows: %lldms; append100: %lldms",
            qlonglong(hiddenMs),qlonglong(resumeMs),qlonglong(appendMs));
        model.clear(); QCOMPARE(doc->toPlainText(),QString());
    }
    void timerBatchesUpdates()
    {
        ConsoleRecordModel model; QSignalSpy spy(&model,&ConsoleRecordModel::pendingRichTextChanged);
        append(model,100); QCOMPARE(spy.size(),0);
        QTRY_COMPARE(spy.size(),1);
        QCOMPARE(plain(model.pendingRichText()).count("entry_"),100);
        QTest::qWait(80); QCOMPARE(spy.size(),1);
    }
    void filtersAndSnapshotsStayConsistentAfterEviction()
    {
        ConsoleRecordModel model; model.setDisplayActive(false); append(model,5100);
        model.setDisplayFilter(true,"entry_5099_end",true,false); model.setDisplayActive(true);
        QCOMPARE(plain(model.displayRichText()).count("entry_"),1);
        QCOMPARE(model.exportText().count("entry_"),5000);
        model.setDisplayFilter(false,{},false,false);
        append(model,1,5100); flush(model);
        QCOMPARE(plain(model.pendingRichText()).count("entry_"),1);
        QCOMPARE(plain(model.displayRichText()).count("entry_"),5000);
    }
};
int main(int argc,char **argv) { QQuickStyle::setStyle("Basic"); QGuiApplication app(argc,argv); ConsoleTests tests; return QTest::qExec(&tests,argc,argv); }
#include "console_tests.moc"

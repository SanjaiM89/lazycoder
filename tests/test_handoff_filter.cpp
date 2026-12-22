#include <QTemporaryDir>
#include <QTest>
#include "team/Memory.h"
using namespace lazycoder::team;
class HandoffFilterTest : public QObject {
  Q_OBJECT
private slots:
  void filterAndDedupe() {
    Note n; n.kind=QStringLiteral("result"); n.summary=QStringLiteral("Found accuracy 0.95 in file a.py");
    QVERIFY(isValidHandoff(n));
    Note bad; bad.kind=QStringLiteral("foo"); bad.summary=QStringLiteral("short");
    QVERIFY(!isValidHandoff(bad));
    QVector<Note> existing; existing.append(n);
    Note dup; dup.kind=QStringLiteral("result"); dup.summary=QStringLiteral("Found accuracy 0.95 in file a.py");
    QVERIFY(isDuplicateNote(dup, existing));
  }
  void contextPack() {
    QVector<Note> notes;
    Note n; n.taskId=QStringLiteral("T1"); n.kind=QStringLiteral("result"); n.summary=QStringLiteral("x"); notes.append(n);
    QString p = buildContextPack(notes, 6000);
    QVERIFY(p.contains(QStringLiteral("T1")));
  }
};
QTEST_MAIN(HandoffFilterTest)
#include "test_handoff_filter.moc"

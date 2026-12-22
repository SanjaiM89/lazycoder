#include <QTest>
#include "team/PromptLoader.h"
using namespace lazycoder::team;
class PromptLoaderTest : public QObject {
  Q_OBJECT
private slots:
  void loadsAndReplaces() {
    QHash<QString,QString> vars;
    vars.insert(QStringLiteral("max_roles"), QStringLiteral("6"));
    QString p = loadPrompt(QStringLiteral("P1.md"), vars);
    QVERIFY(!p.isEmpty());
    QVERIFY(p.contains(QStringLiteral("6")));
    QVERIFY(!p.contains(QStringLiteral("{{max_roles}}")));
  }
};
QTEST_MAIN(PromptLoaderTest)
#include "test_prompt_loader.moc"

#include "ui/glassbutton.h"
#include "ui/glassdialog.h"

#include <QSignalSpy>
#include <QtTest>

using namespace lazycoder;

class TestGlassDialog : public QObject {
  Q_OBJECT
private slots:
  void confirmAndCancel()
  {
    QWidget host;
    host.resize(800, 600);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    auto *dialog = new GlassDialog(&host);
    dialog->setTitle(QStringLiteral("Delete task"));
    dialog->setDescription(QStringLiteral("Delete this task and its history?"));
    auto *cancel = new GlassButton(QStringLiteral("Cancel"), dialog);
    auto *del = new GlassButton(QStringLiteral("Delete"), dialog);
    del->setDestructive(true);
    dialog->setActions({cancel, del});
    dialog->setControlled(true);
    connect(dialog, &GlassDialog::openChangeRequested, dialog, &GlassDialog::setOpen);

    bool confirmed = false;
    connect(cancel, &QAbstractButton::clicked, dialog, [dialog] { dialog->setOpen(false); });
    connect(del, &QAbstractButton::clicked, dialog, [dialog, &confirmed] {
      confirmed = true;
      dialog->setOpen(false);
    });

    QSignalSpy spy(dialog, &GlassDialog::openChanged);
    dialog->setOpen(true);
    QTest::qWait(400); // 240ms spring open animation settles, focus lands
    QVERIFY(dialog->isOpen());
    QVERIFY(dialog->isVisible());
    QVERIFY(cancel->hasFocus()); // safe default for a destructive ask

    QTest::mouseClick(del, Qt::LeftButton, Qt::NoModifier, del->rect().center());
    QTest::qWait(300); // close animation
    QVERIFY(confirmed);
    QVERIFY(!dialog->isOpen());

    // Reopen and dismiss via Escape (focus is back inside the dialog).
    confirmed = false;
    dialog->setOpen(true);
    QTest::qWait(400);
    QVERIFY(dialog->isOpen());
    QTest::keyClick(cancel, Qt::Key_Escape);
    QTest::qWait(300);
    QVERIFY(!confirmed);
    QVERIFY(!dialog->isOpen());
    QVERIFY(spy.count() >= 4);
  }
};

QTEST_MAIN(TestGlassDialog)
#include "test_glassdialog.moc"

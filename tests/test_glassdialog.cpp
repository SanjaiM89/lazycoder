#include "ui/glassbutton.h"
#include "ui/glassdialog.h"

#include <QLineEdit>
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

  // Content widget (password fields in the master-password prompt) sits
  // between description and actions and gets laid out inside the card.
  void contentWidgetShown()
  {
    QWidget host;
    host.resize(800, 600);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    auto *dialog = new GlassDialog(&host);
    dialog->setTitle(QStringLiteral("Create app keychain"));
    dialog->setDescription(QStringLiteral("Choose a master password."));
    auto *content = new QWidget(dialog);
    auto *field = new QLineEdit(content);
    field->setObjectName(QStringLiteral("passwordField"));
    dialog->setContentWidget(content);
    auto *ok = new GlassButton(QStringLiteral("Create keychain"), dialog);
    dialog->setActions({ok});
    dialog->setOpen(true);
    QTest::qWait(400);

    QVERIFY(dialog->isOpen());
    QVERIFY(field->isVisible());
    QVERIFY(field->height() > 0);
    // Field is inside the dialog's card area (not at the window origin).
    const QPoint fieldCenter = field->mapTo(&host, field->rect().center());
    QVERIFY(fieldCenter.x() > 0 && fieldCenter.y() > 0);
    QVERIFY(fieldCenter.x() < host.width() && fieldCenter.y() < host.height());

    dialog->setOpen(false);
    QTest::qWait(300);
    QVERIFY(!dialog->isOpen());
  }
};

QTEST_MAIN(TestGlassDialog)
#include "test_glassdialog.moc"

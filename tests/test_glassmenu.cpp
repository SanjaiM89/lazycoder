#include "ui/glasscontextmenu.h"

#include <QPixmap>
#include <QSignalSpy>
#include <QtTest>

using namespace lazycoder;

namespace {

QWidget *findPopup(ContextMenu &menu)
{
  QWidget *popup = nullptr;
  for (QObject *child : menu.children()) {
    auto *widget = qobject_cast<QWidget *>(child);
    if (widget && widget->isWindow()) popup = widget;
  }
  return popup;
}

} // namespace

class TestGlassMenu : public QObject {
  Q_OBJECT
private slots:
  void openSelectAndEscape()
  {
    ContextMenu menu;
    bool selected = false;

    GlassMenuItem first;
    first.label = QStringLiteral("Open");
    first.onSelect = [&selected] { selected = true; };
    GlassMenuItem second;
    second.label = QStringLiteral("Delete");
    second.destructive = true;
    menu.setItems({first, GlassMenuItem::separator(), second});
    menu.setMenuLabel(QStringLiteral("Test"));

    QSignalSpy spy(&menu, &ContextMenu::openChanged);
    menu.openAt(QPoint(100, 100));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.first().at(0).toBool(), true);

    QWidget *popup = findPopup(menu);
    QVERIFY(popup != nullptr);
    QVERIFY(popup->isVisible());

    QTest::qWait(300); // let the 220ms spring open animation settle

    // First item centre in popup coords: shadow margin 32 + pad 6 + half
    // item height 14.
    const QPoint itemPos(60, 32 + 6 + 14);
    QTest::mouseMove(popup, itemPos);
    QTest::mousePress(popup, Qt::LeftButton, Qt::NoModifier, itemPos);
    QTest::mouseRelease(popup, Qt::LeftButton, Qt::NoModifier, itemPos);
    QTest::qWait(400); // close animation + deferred selection callback

    QVERIFY(selected);
    QVERIFY(spy.count() >= 2);
    QCOMPARE(spy.at(1).at(0).toBool(), false);
    QVERIFY(findPopup(menu) == nullptr);

    // Reopen and dismiss with Escape.
    menu.openAt(QPoint(100, 100));
    QTest::qWait(300);
    QWidget *popup2 = findPopup(menu);
    QVERIFY(popup2 != nullptr);
    QTest::keyClick(popup2, Qt::Key_Escape);
    QTest::qWait(400);
    QVERIFY(findPopup(menu) == nullptr);
  }

  // Menu-bar style items with right-aligned shortcut labels stay selectable
  // by keyboard (stepping skips separators).
  void shortcutItemViaKeyboard()
  {
    ContextMenu menu;
    bool secondSelected = false;
    GlassMenuItem one;
    one.label = QStringLiteral("New task");
    one.shortcut = QStringLiteral("Ctrl+N");
    GlassMenuItem two;
    two.label = QStringLiteral("Settings…");
    two.shortcut = QStringLiteral("Ctrl+,");
    two.onSelect = [&secondSelected] { secondSelected = true; };
    menu.setItems({one, GlassMenuItem::separator(), two});
    menu.openAt(QPoint(80, 80));

    QWidget *popup = findPopup(menu);
    QVERIFY(popup != nullptr);
    QTest::qWait(300); // open animation settles
    QTest::keyClick(popup, Qt::Key_Down); // first item
    QTest::keyClick(popup, Qt::Key_Down); // skips separator -> second item
    QTest::keyClick(popup, Qt::Key_Return);
    QTest::qWait(300);

    QVERIFY(secondSelected);
    QVERIFY(findPopup(menu) == nullptr);
  }

  // Header rows (account/project popovers): not selectable, trailing
  // header button fires, keyboard stepping skips the header.
  void headerAndTrailingButton()
  {
    ContextMenu menu;
    bool trailing = false;
    bool itemSelected = false;

    GlassMenuItem head;
    head.isHeader = true;
    head.label = QStringLiteral("Astro Ethirkalam");
    head.sublabel = QStringLiteral("astro@example.com");
    QPixmap avatar(28, 28);
    avatar.fill(Qt::darkGray);
    head.icon = QIcon(avatar);
    QPixmap folder(16, 16);
    folder.fill(Qt::gray);
    head.trailingIcon = QIcon(folder);
    head.onTrailingSelect = [&trailing] { trailing = true; };

    GlassMenuItem item;
    item.label = QStringLiteral("Settings…");
    item.onSelect = [&itemSelected] { itemSelected = true; };
    menu.setItems({head, GlassMenuItem::separator(), item});
    menu.openAt(QPoint(80, 80));

    QWidget *popup = findPopup(menu);
    QVERIFY(popup != nullptr);
    QTest::qWait(300);

    // Header trailing zone: right edge minus shadow margin/padding, header centre.
    const QPoint trailPos(popup->width() - 32 - 10 - 14, 32 + 6 + 24);
    QTest::mousePress(popup, Qt::LeftButton, Qt::NoModifier, trailPos);
    QTest::mouseRelease(popup, Qt::LeftButton, Qt::NoModifier, trailPos);
    QTest::qWait(300);
    QVERIFY(trailing);
    QVERIFY(findPopup(menu) == nullptr);

    menu.openAt(QPoint(80, 80));
    QTest::qWait(300);
    QWidget *popup2 = findPopup(menu);
    QVERIFY(popup2 != nullptr);
    QTest::keyClick(popup2, Qt::Key_Down); // skips header + separator
    QTest::keyClick(popup2, Qt::Key_Return);
    QTest::qWait(300);
    QVERIFY(itemSelected);
  }
};

QTEST_MAIN(TestGlassMenu)
#include "test_glassmenu.moc"

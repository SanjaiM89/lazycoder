#include "ui/dockerpanel.h"

#include <QSignalSpy>
#include <QtTest>

using namespace lazycoder;

class TestDockerPanel : public QObject {
  Q_OBJECT
private slots:
  // Regression: hovering the panel's top edge must show the vertical
  // resize cursor. The strip is a dedicated handle widget because the
  // header child covers that area — a panel-level hit test never saw the
  // hover moves, so the cursor never changed (dragging still worked).
  void resizeHandleCursorAndDrag()
  {
    DockerPanel panel;
    panel.resize(700, 280);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    QWidget *handle = nullptr;
    for (QObject *child : panel.children()) {
      auto *widget = qobject_cast<QWidget *>(child);
      if (widget && widget->y() == 0 && widget->height() == 8) handle = widget;
    }
    QVERIFY(handle != nullptr);
    QCOMPARE(handle->cursor().shape(), Qt::SizeVerCursor);

    QSignalSpy heightSpy(&panel, &DockerPanel::heightChanged);
    const int before = panel.height();
    QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, QPoint(120, 4));
    QTest::mouseMove(handle, QPoint(120, -60));
    QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, QPoint(120, -60));

    QVERIFY(panel.height() > before);
    QCOMPARE(heightSpy.count(), 1);
    QCOMPARE(heightSpy.first().at(0).toInt(), panel.height());
  }
};

QTEST_MAIN(TestDockerPanel)
#include "test_dockerpanel.moc"

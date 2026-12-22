#pragma once
#include <QPoint>
#include <QRect>
#include <QScreen>
#include <QWidget>

namespace lazycoder {

// Place a popover below the anchor when there is room, otherwise above, capped
// to the available screen space. Call after adjustSize() and before show().
inline void placePopup(QWidget *popup, QWidget *button, int wanted = 440)
{
  if (!popup || !button) return;
  const QRect area = button->screen()->availableGeometry();
  const QRect b(button->mapToGlobal(QPoint(0, 0)), button->size());
  const int below = area.bottom() - b.bottom() - 8;
  const int above = b.top() - area.top() - 8;
  const bool down = below >= wanted || below >= above;
  const int h = qMin(wanted, down ? below : above);
  const int x = qMax(area.left(), qMin(b.left(), area.right() - popup->width()));
  QPoint pos(x, down ? b.bottom() + 6 : b.top() - h - 6);
  if (!popup->isWindow() && popup->parentWidget())
    pos = popup->parentWidget()->mapFromGlobal(pos);
  popup->setFixedHeight(h);
  popup->move(pos);
}

} // namespace lazycoder
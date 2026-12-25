// Shared custom-appearance surface helper. Every frosted panel, popup, card
// and control routes through here so glass strength and control styling stay
// consistent across the whole UI. All calls are no-ops unless a custom
// wallpaper is active (charcoal themes without an image stay untouched).
#pragma once

#include "ui/backdrop.h"

#include <QColor>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QRectF>
#include <QString>
#include <QWidget>

namespace lazycoder::backdrop {

enum class Level { Panel, Popup, Card, Control };

// Paints the custom surface at `r` in widget coordinates. Panel paints
// nothing (content floats directly on the single window wallpaper, whose
// brightness backdrop caps); Popup and Card get a frosted glass box over
// the dimmed wallpaper; Control gets a dark glass wash with a faint rim.
// Returns false when custom mode is inactive so callers fall back to their
// normal theme painting.
inline bool surface(QWidget *w, QPainter &p, const QRectF &r, qreal radius, Level level)
{
  if (!active()) return false;
  if (level == Level::Panel) return true;                       // paint nothing
  if (level == Level::Popup) return paintGlass(w, p, r, radius, TintPopup);
  // Cards, user bubbles, code blocks, and tool cards always get a 100%
  // blurred frosted glass box in custom appearance mode so text stays crisp
  // and readable at every blur percentage.
  if (level == Level::Card) return paintGlass(w, p, r, radius, TintCard);

  // Dark wash, not a white one: over a bright patch of wallpaper a white
  // wash only lowered the contrast of the label on it. Where the wallpaper
  // is already dark the wash vanishes and the rim alone outlines the control.
  QPainterPath path;
  path.addRoundedRect(r, radius, radius);
  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  p.fillPath(path, QColor(18, 16, 18, 64));
  p.setPen(QPen(QColor(255, 255, 255, 22), 1));
  p.setBrush(Qt::NoBrush);
  p.drawRoundedRect(r.adjusted(.5, .5, -.5, -.5), radius, radius);
  p.restore();
  return true;
}

// Application-wide control styling for custom appearance mode: transparent
// list/scroll/tab surfaces, faint ink-wash fields (no borders except focus),
// accent-driven focus, sliders, progress and scrollbars.
inline QString controlsQss()
{
  const QString ink = QStringLiteral("255,255,255");
  const QColor a = accent();
  const QString accentName = a.name();
  const QString accentRgb =
      QStringLiteral("%1,%2,%3").arg(a.red()).arg(a.green()).arg(a.blue());

  QString q = QStringLiteral(
      "QLineEdit,QSpinBox,QDoubleSpinBox,QComboBox,"
      "QTextEdit[readOnly=\"false\"],QPlainTextEdit[readOnly=\"false\"]{"
      "background-color:rgba(%1,18);color:rgba(%1,235);border:none;border-radius:6px;"
      "padding:4px 8px;}"
      "QTextEdit[readOnly=\"true\"],QPlainTextEdit[readOnly=\"true\"]{"
      "background:transparent;border:none;padding:0;}"
      "QLineEdit:focus,QSpinBox:focus,QDoubleSpinBox:focus,QComboBox:focus,"
      "QTextEdit[readOnly=\"false\"]:focus,QPlainTextEdit[readOnly=\"false\"]:focus{"
      "border:1px solid %2;}"
      "QComboBox::drop-down{border:0;width:20px;}"
      "QComboBox QAbstractItemView{background:rgba(18,16,18,225);color:rgba(%1,235);"
      "border:1px solid rgba(%1,26);border-radius:8px;"
      "selection-background-color:rgba(%3,80);selection-color:rgba(%1,235);}"
      "QListWidget,QTreeWidget,QTableWidget,QScrollArea,QStackedWidget,QTabWidget::pane{"
      "background:transparent;border:none;}"
      "QHeaderView::section{background:rgba(%1,14);border:none;}"
      "QSplitter::handle{background:transparent;}"
      "QSlider::groove:horizontal{height:4px;background:rgba(%1,30);border-radius:2px;}"
      "QSlider::sub-page:horizontal{background:%2;border-radius:2px;}"
      "QSlider::handle:horizontal{background:%2;width:14px;margin:-5px 0;"
      "border-radius:7px;}"
      "QSlider::groove:vertical{width:4px;background:rgba(%1,30);border-radius:2px;}"
      "QSlider::add-page:vertical{background:%2;border-radius:2px;}"
      "QSlider::handle:vertical{background:%2;height:14px;margin:0 -5px;"
      "border-radius:7px;}"
      "QProgressBar{background:rgba(%1,22);border:none;border-radius:4px;}"
      "QProgressBar::chunk{background:%2;border-radius:4px;}"
      "QScrollBar:vertical{width:8px;background:transparent;margin:0;}"
      "QScrollBar::handle:vertical{background:rgba(%3,110);border-radius:4px;"
      "min-height:30px;}"
      "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}"
      "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:transparent;}"
      "QScrollBar:horizontal{height:8px;background:transparent;margin:0;}"
      "QScrollBar::handle:horizontal{background:rgba(%3,110);border-radius:4px;"
      "min-width:30px;}"
      "QScrollBar::add-line:horizontal,QScrollBar::sub-line:horizontal{width:0;}"
      "QScrollBar::add-page:horizontal,QScrollBar::sub-page:horizontal{background:transparent;}"
      "QToolTip{background-color:rgba(18,16,18,220);color:rgba(%1,235);"
      "border:1px solid rgba(%1,26);border-radius:6px;}");
  q.replace(QStringLiteral("%3"), accentRgb);
  q.replace(QStringLiteral("%2"), accentName);
  q.replace(QStringLiteral("%1"), ink);
  return q;
}

} // namespace lazycoder::backdrop

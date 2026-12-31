#include "ui/icons.h"

#include "core/memory.h"

#include <QApplication>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>

#include <cmath>

namespace lazycoder {

namespace {

void drawGlyph(QPainter &p, const QString &name)
{
  const auto line = [&](qreal x1, qreal y1, qreal x2, qreal y2) {
    p.drawLine(QPointF(x1, y1), QPointF(x2, y2));
  };
  const auto rect = [&](qreal x, qreal y, qreal w, qreal h, qreal r = 2) {
    p.drawRoundedRect(QRectF(x, y, w, h), r, r);
  };
  const auto circle = [&](qreal cx, qreal cy, qreal r) {
    p.drawEllipse(QPointF(cx, cy), r, r);
  };
  const auto dot = [&](qreal cx, qreal cy, qreal r) {
    p.save();
    p.setBrush(p.pen().color());
    p.setPen(Qt::NoPen);
    p.drawEllipse(QPointF(cx, cy), r, r);
    p.restore();
  };

  if (name == QStringLiteral("arrow-left")) {
    line(19, 12, 5, 12);
    p.drawPolyline(QPolygonF{QPointF(11, 18), QPointF(5, 12), QPointF(11, 6)});
  } else if (name == QStringLiteral("arrow-right")) {
    line(5, 12, 19, 12);
    p.drawPolyline(QPolygonF{QPointF(13, 6), QPointF(19, 12), QPointF(13, 18)});
  } else if (name == QStringLiteral("arrow-up")) {
    line(12, 19, 12, 5);
    p.drawPolyline(QPolygonF{QPointF(6, 11), QPointF(12, 5), QPointF(18, 11)});
  } else if (name == QStringLiteral("chevron-down")) {
    p.drawPolyline(QPolygonF{QPointF(6, 9), QPointF(12, 15), QPointF(18, 9)});
  } else if (name == QStringLiteral("chevron-up")) {
    p.drawPolyline(QPolygonF{QPointF(6, 15), QPointF(12, 9), QPointF(18, 15)});
  } else if (name == QStringLiteral("chevron-right")) {
    p.drawPolyline(QPolygonF{QPointF(9, 6), QPointF(15, 12), QPointF(9, 18)});
  } else if (name == QStringLiteral("close")) {
    line(6, 6, 18, 18);
    line(18, 6, 6, 18);
  } else if (name == QStringLiteral("plus")) {
    line(12, 5, 12, 19);
    line(5, 12, 19, 12);
  } else if (name == QStringLiteral("minus")) {
    line(5, 12, 19, 12);
  } else if (name == QStringLiteral("search")) {
    circle(11, 11, 6);
    line(15.4, 15.4, 20, 20);
  } else if (name == QStringLiteral("more")) {
    dot(5, 12, 1.5);
    dot(12, 12, 1.5);
    dot(19, 12, 1.5);
  } else if (name == QStringLiteral("chat") || name == QStringLiteral("message")) {
    rect(4, 5, 16, 12, 3.2);
    p.drawPolyline(QPolygonF{QPointF(8.5, 17), QPointF(8.5, 21), QPointF(12.5, 17)});
  } else if (name == QStringLiteral("inbox")) {
    rect(4, 5, 16, 14, 3);
    p.drawPolyline(QPolygonF{QPointF(4, 13), QPointF(9, 13), QPointF(10.5, 15.5),
                             QPointF(13.5, 15.5), QPointF(15, 13), QPointF(20, 13)});
  } else if (name == QStringLiteral("sliders")) {
    line(4, 7, 11, 7);
    line(17, 7, 20, 7);
    line(4, 12, 7, 12);
    line(13, 12, 20, 12);
    line(4, 17, 13, 17);
    line(19, 17, 20, 17);
    circle(14, 7, 2);
    circle(10, 12, 2);
    circle(16, 17, 2);
  } else if (name == QStringLiteral("key")) {
    circle(8, 15, 4);
    line(11, 12, 20, 3);
    line(16, 7, 19, 10);
    line(13, 10, 16, 13);
  } else if (name == QStringLiteral("grid")) {
    rect(3, 3, 7, 7, 1.2);
    rect(14, 3, 7, 7, 1.2);
    rect(3, 14, 7, 7, 1.2);
    rect(14, 14, 7, 7, 1.2);
  } else if (name == QStringLiteral("save")) {
    rect(4, 3, 16, 18, 2);
    p.drawPolyline(QPolygonF{QPointF(7, 3), QPointF(7, 9), QPointF(16, 9), QPointF(16, 3)});
    rect(8, 13, 8, 8, 1);
  } else if (name == QStringLiteral("list")) {
    line(9, 6, 20, 6);
    line(9, 12, 20, 12);
    line(9, 18, 20, 18);
    dot(4.5, 6, 1.2);
    dot(4.5, 12, 1.2);
    dot(4.5, 18, 1.2);
  } else if (name == QStringLiteral("files")) {
    rect(8, 3, 12, 14, 2);
    p.drawPath(QPainterPath(QPointF(4, 7)));
    line(4, 7, 4, 19);
    p.drawArc(QRectF(2, 17, 4, 4), 180 * 16, 90 * 16);
    line(4, 21, 16, 21);
  } else if (name == QStringLiteral("bolt") || name == QStringLiteral("zap")) {
    QPainterPath bolt;
    bolt.moveTo(13, 2);
    bolt.lineTo(4, 14);
    bolt.lineTo(11, 14);
    bolt.lineTo(10, 22);
    bolt.lineTo(20, 9);
    bolt.lineTo(13, 9);
    bolt.closeSubpath();
    p.drawPath(bolt);
  } else if (name == QStringLiteral("command")) {
    rect(9, 9, 6, 6, 1.2);
    circle(6.2, 6.2, 2.2);
    circle(17.8, 6.2, 2.2);
    circle(6.2, 17.8, 2.2);
    circle(17.8, 17.8, 2.2);
    line(8.4, 8.4, 9, 9);
    line(15.6, 8.4, 15, 9);
    line(8.4, 15.6, 9, 15);
    line(15.6, 15.6, 15, 15);
  } else if (name == QStringLiteral("sidebar")) {
    rect(3, 4, 18, 16, 2.5);
    line(9, 4, 9, 20);
  } else if (name == QStringLiteral("folder")) {
    QPainterPath folder;
    folder.moveTo(3, 7.5);
    folder.quadTo(3, 5.5, 5, 5.5);
    folder.lineTo(9, 5.5);
    folder.lineTo(11, 8);
    folder.lineTo(19, 8);
    folder.quadTo(21, 8, 21, 10);
    folder.lineTo(21, 17.5);
    folder.quadTo(21, 19.5, 19, 19.5);
    folder.lineTo(5, 19.5);
    folder.quadTo(3, 19.5, 3, 17.5);
    folder.closeSubpath();
    p.drawPath(folder);
  } else if (name == QStringLiteral("cpu")) {
    rect(6, 6, 12, 12, 2);
    rect(9.5, 9.5, 5, 5, 1);
    for (const qreal x : {9.0, 15.0}) {
      line(x, 3, x, 6);
      line(x, 18, x, 21);
    }
    for (const qreal y : {9.0, 15.0}) {
      line(3, y, 6, y);
      line(18, y, 21, y);
    }
  } else if (name == QStringLiteral("pin")) {
    QPainterPath pin;
    pin.moveTo(9, 3);
    pin.lineTo(15, 3);
    pin.lineTo(14, 9);
    pin.lineTo(17, 12);
    pin.lineTo(17, 14);
    pin.lineTo(7, 14);
    pin.lineTo(7, 12);
    pin.lineTo(10, 9);
    pin.closeSubpath();
    p.drawPath(pin);
    line(12, 14, 12, 21);
  } else if (name == QStringLiteral("target")) {
    circle(12, 12, 8);
    circle(12, 12, 4.2);
    dot(12, 12, 1.3);
  } else if (name == QStringLiteral("docker")) {
    rect(4, 10, 3.4, 3);
    rect(8.2, 10, 3.4, 3);
    rect(12.4, 10, 3.4, 3);
    rect(8.2, 6.4, 3.4, 3);
    QPainterPath hull;
    hull.moveTo(2.5, 14.5);
    hull.lineTo(21, 14.5);
    hull.quadTo(19.6, 20.5, 12.6, 20.5);
    hull.quadTo(6.4, 20.5, 2.5, 14.5);
    p.drawPath(hull);
    line(17.5, 11.5, 21.5, 11.5);
  } else if (name == QStringLiteral("monitor")) {
    rect(2.5, 4, 19, 12.5, 2);
    line(9, 20.5, 15, 20.5);
    line(12, 16.5, 12, 20.5);
  } else if (name == QStringLiteral("paperclip")) {
    QPainterPath clip;
    clip.moveTo(20.5, 11.5);
    clip.lineTo(12, 20);
    clip.arcTo(QRectF(5, 15, 10, 10), 180, 220);
    clip.lineTo(19, 7);
    clip.arcTo(QRectF(14.6, 2.6, 9, 9), 270, -270);
    clip.lineTo(9.5, 16.5);
    clip.arcTo(QRectF(7.5, 14.5, 4, 4), 180, 270);
    clip.lineTo(17, 9);
    p.drawPath(clip);
  } else if (name == QStringLiteral("bell")) {
    QPainterPath bell;
    bell.moveTo(5, 17);
    bell.lineTo(19, 17);
    bell.lineTo(17.5, 15);
    bell.lineTo(17.5, 10);
    bell.arcTo(QRectF(6.5, 3, 11, 11), 0, 180);
    bell.lineTo(6.5, 15);
    bell.closeSubpath();
    p.drawPath(bell);
    p.drawArc(QRectF(10, 17, 4, 4), 180 * 16, 180 * 16);
  } else if (name == QStringLiteral("diff")) {
    rect(4, 4, 16, 16, 3);
    line(8, 12, 16, 12);
    line(12, 8, 12, 16);
  } else if (name == QStringLiteral("git-branch")) {
    circle(6, 6, 2.4);
    circle(6, 18, 2.4);
    circle(18, 8, 2.4);
    line(6, 8.4, 6, 15.6);
    QPainterPath branch;
    branch.moveTo(18, 10.4);
    branch.lineTo(18, 11);
    branch.arcTo(QRectF(11, 6, 14, 10), 90, -90);
    branch.lineTo(8.4, 16);
    p.drawPath(branch);
  } else if (name == QStringLiteral("terminal")) {
    rect(3, 4, 18, 16, 2.5);
    p.drawPolyline(QPolygonF{QPointF(7, 9), QPointF(10, 12), QPointF(7, 15)});
    line(12.5, 15.5, 17, 15.5);
  } else if (name == QStringLiteral("refresh")) {
    p.drawArc(QRectF(5, 5, 14, 14), 60 * 16, 280 * 16);
    p.drawPolyline(QPolygonF{QPointF(20, 4.5), QPointF(20, 9), QPointF(15.5, 9)});
  } else if (name == QStringLiteral("send")) {
    line(12, 19, 12, 5);
    p.drawPolyline(QPolygonF{QPointF(6, 11), QPointF(12, 5), QPointF(18, 11)});
  } else if (name == QStringLiteral("microphone") || name == QStringLiteral("mic")) {
    p.drawRoundedRect(QRectF(9, 3, 6, 11), 3, 3);
    p.drawArc(QRectF(5.5, 7.5, 13, 13), 180 * 16, 180 * 16);
    line(12, 20.5, 12, 22);
    line(8.5, 22, 15.5, 22);
  } else if (name == QStringLiteral("stop")) {
    p.save();
    p.setBrush(p.pen().color());
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(QRectF(7, 7, 10, 10), 2, 2);
    p.restore();
  } else if (name == QStringLiteral("check")) {
    p.drawPolyline(QPolygonF{QPointF(5, 12.5), QPointF(10, 17.5), QPointF(19, 7)});
  } else if (name == QStringLiteral("alert")) {
    QPainterPath triangle;
    triangle.moveTo(12, 3.5);
    triangle.lineTo(21.5, 20.5);
    triangle.lineTo(2.5, 20.5);
    triangle.closeSubpath();
    p.drawPath(triangle);
    line(12, 9, 12, 14);
    dot(12, 17.3, 1.15);
  } else if (name == QStringLiteral("info")) {
    circle(12, 12, 9);
    line(12, 11, 12, 16.5);
    dot(12, 7.8, 1.15);
  } else if (name == QStringLiteral("play")) {
    p.save();
    p.setBrush(p.pen().color());
    QPainterPath triangle;
    triangle.moveTo(8, 5);
    triangle.lineTo(19.5, 12);
    triangle.lineTo(8, 19);
    triangle.closeSubpath();
    p.drawPath(triangle);
    p.restore();
  } else if (name == QStringLiteral("pause")) {
    p.save();
    p.setBrush(p.pen().color());
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(QRectF(8, 5, 3, 14), 1, 1);
    p.drawRoundedRect(QRectF(13.5, 5, 3, 14), 1, 1);
    p.restore();
  } else if (name == QStringLiteral("trash")) {
    line(4, 7, 20, 7);
    p.drawPolyline(QPolygonF{QPointF(9, 7), QPointF(9, 4), QPointF(15, 4), QPointF(15, 7)});
    QPainterPath can;
    can.moveTo(6, 7);
    can.lineTo(7, 19.5);
    can.quadTo(7.2, 21, 9, 21);
    can.lineTo(15, 21);
    can.quadTo(16.8, 21, 17, 19.5);
    can.lineTo(18, 7);
    p.drawPath(can);
    line(10, 11, 10, 17.5);
    line(14, 11, 14, 17.5);
  } else if (name == QStringLiteral("edit") || name == QStringLiteral("square-pen")) {
    QPainterPath pencil;
    pencil.moveTo(4, 20);
    pencil.lineTo(8.5, 20);
    pencil.lineTo(20.3, 8.2);
    pencil.arcTo(QRectF(16.3, 4.2, 5.6, 5.6), 45, 180);
    pencil.lineTo(4, 15.5);
    pencil.closeSubpath();
    p.drawPath(pencil);
    line(14.5, 6, 18.5, 10);
  } else if (name == QStringLiteral("download")) {
    line(12, 3, 12, 15);
    p.drawPolyline(QPolygonF{QPointF(7, 10), QPointF(12, 15), QPointF(17, 10)});
    line(4, 20.5, 20, 20.5);
  } else if (name == QStringLiteral("external")) {
    line(15, 3, 21, 3);
    line(21, 3, 21, 9);
    line(10.5, 13.5, 21, 3);
    QPainterPath frame;
    frame.moveTo(18, 13.5);
    frame.lineTo(18, 19);
    frame.quadTo(18, 21, 16, 21);
    frame.lineTo(5, 21);
    frame.quadTo(3, 21, 3, 19);
    frame.lineTo(3, 8);
    frame.quadTo(3, 6, 5, 6);
    frame.lineTo(10.5, 6);
    p.drawPath(frame);
  } else if (name == QStringLiteral("split")) {
    rect(3, 4, 18, 16, 2.5);
    line(12, 4, 12, 20);
  } else if (name == QStringLiteral("sparkles")) {
    QPainterPath star;
    star.moveTo(11, 3);
    star.lineTo(12.8, 8.2);
    star.lineTo(18, 10);
    star.lineTo(12.8, 11.8);
    star.lineTo(11, 17);
    star.lineTo(9.2, 11.8);
    star.lineTo(4, 10);
    star.lineTo(9.2, 8.2);
    star.closeSubpath();
    p.drawPath(star);
    QPainterPath small;
    small.moveTo(18.5, 14.5);
    small.lineTo(19.3, 16.7);
    small.lineTo(21.5, 17.5);
    small.lineTo(19.3, 18.3);
    small.lineTo(18.5, 20.5);
    small.lineTo(17.7, 18.3);
    small.lineTo(15.5, 17.5);
    small.lineTo(17.7, 16.7);
    small.closeSubpath();
    p.drawPath(small);
  } else if (name == QStringLiteral("file")) {
    QPainterPath file;
    file.moveTo(6, 3);
    file.lineTo(14, 3);
    file.lineTo(19, 8);
    file.lineTo(19, 21);
    file.lineTo(6, 21);
    file.closeSubpath();
    p.drawPath(file);
    p.drawPolyline(QPolygonF{QPointF(14, 3), QPointF(14, 8), QPointF(19, 8)});
  } else if (name == QStringLiteral("code")) {
    p.drawPolyline(QPolygonF{QPointF(8, 7), QPointF(3, 12), QPointF(8, 17)});
    p.drawPolyline(QPolygonF{QPointF(16, 7), QPointF(21, 12), QPointF(16, 17)});
  } else if (name == QStringLiteral("globe")) {
    circle(12, 12, 9);
    line(3, 12, 21, 12);
    QPainterPath meridian;
    meridian.moveTo(12, 3);
    meridian.quadTo(18, 8, 18, 12);
    meridian.quadTo(18, 16, 12, 21);
    meridian.quadTo(6, 16, 6, 12);
    meridian.quadTo(6, 8, 12, 3);
    p.drawPath(meridian);
  } else if (name == QStringLiteral("settings")) {
    circle(12, 12, 3.2);
    for (int i = 0; i < 8; ++i) {
      const qreal angle = i * M_PI / 4;
      line(12 + std::cos(angle) * 6.4, 12 + std::sin(angle) * 6.4,
           12 + std::cos(angle) * 9, 12 + std::sin(angle) * 9);
    }
  } else if (name == QStringLiteral("log-out")) {
    p.drawPolyline(QPolygonF{QPointF(9, 6), QPointF(3, 12), QPointF(9, 18)});
    line(3, 12, 15, 12);
    line(15, 12, 15, 5);
    line(15, 12, 15, 19);
  } else if (name == QStringLiteral("user")) {
    circle(12, 8, 4);
    p.drawArc(QRectF(4, 13, 16, 14), 0, 180 * 16);
  } else if (name == QStringLiteral("sun")) {
    circle(12, 12, 4.5);
    for (int i = 0; i < 8; ++i) {
      const qreal angle = i * M_PI / 4;
      line(12 + std::cos(angle) * 7, 12 + std::sin(angle) * 7,
           12 + std::cos(angle) * 9.2, 12 + std::sin(angle) * 9.2);
    }
  } else if (name == QStringLiteral("moon")) {
    QPainterPath moon;
    moon.moveTo(20, 14.5);
    moon.arcTo(QRectF(3.5, 3.5, 17, 17), 60, -250);
    moon.arcTo(QRectF(8, 2, 15, 15), 210, 120);
    moon.closeSubpath();
    p.drawPath(moon);
  } else if (name == QStringLiteral("home")) {
    p.drawPolyline(QPolygonF{QPointF(4, 11), QPointF(12, 4), QPointF(20, 11)});
    p.drawPolyline(QPolygonF{QPointF(6, 9.5), QPointF(6, 20), QPointF(18, 20), QPointF(18, 9.5)});
    rect(10, 14, 4, 6, 0.5);
  } else if (name == QStringLiteral("lock")) {
    rect(5, 10, 14, 11, 2.2);
    QPainterPath shackle;
    shackle.moveTo(8, 10);
    shackle.lineTo(8, 7);
    shackle.arcTo(QRectF(8, 3, 8, 8), 180, -180);
    shackle.lineTo(16, 10);
    p.drawPath(shackle);
  } else if (name == QStringLiteral("eye")) {
    QPainterPath eye;
    eye.moveTo(2, 12);
    eye.quadTo(7, 5, 12, 5);
    eye.quadTo(17, 5, 22, 12);
    eye.quadTo(17, 19, 12, 19);
    eye.quadTo(7, 19, 2, 12);
    p.drawPath(eye);
    circle(12, 12, 3);
  } else if (name == QStringLiteral("copy")) {
    rect(8, 8, 12, 12, 2);
    QPainterPath back;
    back.moveTo(16, 8);
    back.lineTo(16, 6);
    back.quadTo(16, 4, 14, 4);
    back.lineTo(6, 4);
    back.quadTo(4, 4, 4, 6);
    back.lineTo(4, 14);
    back.quadTo(4, 16, 6, 16);
    back.lineTo(8, 16);
    p.drawPath(back);
  } else if (name == QStringLiteral("thumbs-up")) {
    line(7, 10.5, 7, 20);
    QPainterPath hand;
    hand.moveTo(7, 10.5);
    hand.lineTo(11, 4.5);
    hand.quadTo(12.2, 3.2, 13.4, 4.2);
    hand.quadTo(14.1, 4.9, 13.8, 6.2);
    hand.lineTo(13, 10);
    hand.lineTo(18.2, 10);
    hand.quadTo(20, 10, 19.8, 11.9);
    hand.lineTo(18.6, 18.2);
    hand.quadTo(18.2, 20, 16.4, 20);
    hand.lineTo(4.6, 20);
    hand.quadTo(3.5, 20, 3.5, 18.8);
    hand.lineTo(3.5, 11.8);
    hand.quadTo(3.5, 10.5, 4.8, 10.5);
    hand.closeSubpath();
    p.drawPath(hand);
  } else if (name == QStringLiteral("thumbs-down")) {
    line(17, 13.5, 17, 4);
    QPainterPath hand;
    hand.moveTo(17, 13.5);
    hand.lineTo(13, 19.5);
    hand.quadTo(11.8, 20.8, 10.6, 19.8);
    hand.quadTo(9.9, 19.1, 10.2, 17.8);
    hand.lineTo(11, 14);
    hand.lineTo(5.8, 14);
    hand.quadTo(4, 14, 4.2, 12.1);
    hand.lineTo(5.4, 5.8);
    hand.quadTo(5.8, 4, 7.6, 4);
    hand.lineTo(19.4, 4);
    hand.quadTo(20.5, 4, 20.5, 5.2);
    hand.lineTo(20.5, 12.2);
    hand.quadTo(20.5, 13.5, 19.2, 13.5);
    hand.closeSubpath();
    p.drawPath(hand);
  } else if (name == QStringLiteral("git-fork")) {
    // Antigravity-style split/retry icon.
    line(12, 20, 12, 12);
    QPainterPath left;
    left.moveTo(12, 12);
    left.quadTo(12, 8.5, 7, 6);
    p.drawPath(left);
    p.drawPolyline(QPolygonF{QPointF(10, 5.5), QPointF(6.5, 5.8), QPointF(7.4, 9.2)});
    QPainterPath right;
    right.moveTo(12, 12);
    right.quadTo(12, 8.5, 17, 6);
    p.drawPath(right);
    p.drawPolyline(QPolygonF{QPointF(14, 5.5), QPointF(17.5, 5.8), QPointF(16.6, 9.2)});
  } else if (name == QStringLiteral("file-diff")) {
    QPainterPath doc;
    doc.moveTo(14, 3);
    doc.lineTo(7, 3);
    doc.quadTo(5, 3, 5, 5);
    doc.lineTo(5, 19);
    doc.quadTo(5, 21, 7, 21);
    doc.lineTo(17, 21);
    doc.quadTo(19, 21, 19, 19);
    doc.lineTo(19, 8);
    doc.closeSubpath();
    p.drawPath(doc);
    p.drawPolyline(QPolygonF{QPointF(14, 3), QPointF(14, 8), QPointF(19, 8)});
    line(9.5, 12.5, 14.5, 12.5);
    line(12, 10, 12, 15);
    line(9.5, 17.5, 14.5, 17.5);
  } else if (name == QStringLiteral("undo")) {
    p.drawPolyline(QPolygonF{QPointF(9, 14), QPointF(4, 9), QPointF(9, 4)});
    line(4, 9, 13, 9);
    QPainterPath arc;
    arc.moveTo(13, 9);
    arc.arcTo(QRectF(7, 9, 12, 12), 90, -180);
    p.drawPath(arc);
  } else if (name == QStringLiteral("shield")) {
    QPainterPath shield;
    shield.moveTo(12, 3);
    shield.lineTo(20, 6);
    shield.lineTo(20, 12);
    shield.quadTo(20, 17.5, 12, 21);
    shield.quadTo(4, 17.5, 4, 12);
    shield.lineTo(4, 6);
    shield.closeSubpath();
    p.drawPath(shield);
  } else if (name == QStringLiteral("window-minimize")) {
    // Shipped glyph: filled bar, path M5 11V13H19V11H5Z.
    const QColor colour = p.pen().color();
    p.save();
    p.setPen(Qt::NoPen);
    p.setBrush(colour);
    p.drawRect(QRectF(5, 11, 14, 2));
    p.restore();
  } else if (name == QStringLiteral("window-restore")) {
    // Shipped glyph: four corner brackets, 24x24 design space.
    line(6, 3, 9, 3);
    line(3, 6, 3, 9);
    line(15, 3, 18, 3);
    line(21, 6, 21, 9);
    line(3, 15, 3, 18);
    line(6, 21, 9, 21);
    line(21, 15, 21, 18);
    line(15, 21, 18, 21);
  } else if (name == QStringLiteral("window-close")) {
    const QColor colour = p.pen().color();
    p.save();
    QPen pen(colour, 1.7);
    pen.setCapStyle(Qt::RoundCap);
    p.setPen(pen);
    p.drawLine(QPointF(6.4, 6.4), QPointF(17.6, 17.6));
    p.drawLine(QPointF(17.6, 6.4), QPointF(6.4, 17.6));
    p.restore();
  } else if (name == QStringLiteral("claude")) {
    // Brand asterisk: eight rays from the centre.
    for (int i = 0; i < 8; ++i) {
      const double a = i * 3.14159265 / 4.0;
      line(12 + 8.5 * std::cos(a), 12 + 8.5 * std::sin(a), 12 + 3.2 * std::cos(a), 12 + 3.2 * std::sin(a));
    }
  } else if (name == QStringLiteral("opencode")) {
    rect(4, 4, 16, 16, 3.5);
    p.save();
    p.setBrush(p.pen().color());
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(QRectF(9.5, 9.5, 5, 5), 1.2, 1.2);
    p.restore();
  } else if (name == QStringLiteral("antigravity")) {
    p.drawPolyline(QPolygonF{QPointF(12, 3.5), QPointF(20, 19), QPointF(12, 15.2), QPointF(4, 19), QPointF(12, 3.5)});
  } else if (name == QStringLiteral("openai")) {
    QPolygonF hex;
    for (int i = 0; i < 6; ++i) {
      const double a = i * 3.14159265 / 3.0 - 3.14159265 / 2.0;
      hex << QPointF(12 + 8.5 * std::cos(a), 12 + 8.5 * std::sin(a));
    }
    hex << hex.first();
    p.drawPolyline(hex);
    circle(12, 12, 3.2);
  } else if (name == QStringLiteral("file-plus")) {
    rect(6, 3, 12, 18, 2);
    line(12, 9, 12, 15);
    line(9, 12, 15, 12);
  } else if (name == QStringLiteral("folder-open")) {
    p.drawPolyline(QPolygonF{QPointF(3, 8), QPointF(9, 8), QPointF(11, 11), QPointF(21, 11)});
    p.drawPolyline(QPolygonF{QPointF(3, 8), QPointF(4.5, 19), QPointF(20, 19), QPointF(21, 11)});
  } else if (name == QStringLiteral("folder-plus")) {
    p.drawPolyline(QPolygonF{QPointF(3, 7), QPointF(9.5, 7), QPointF(11.5, 10), QPointF(21, 10), QPointF(21, 19), QPointF(3, 19), QPointF(3, 7)});
    line(8, 13.5, 8, 18.5);
    line(5.5, 16, 10.5, 16);
  } else if (name == QStringLiteral("check-circle")) {
    circle(12, 12, 8.5);
    p.drawPolyline(QPolygonF{QPointF(8.5, 12.2), QPointF(11, 14.8), QPointF(15.8, 9.4)});
  } else if (name == QStringLiteral("chevron-left")) {
    p.drawPolyline(QPolygonF{QPointF(15, 6), QPointF(9, 12), QPointF(15, 18)});
  } else if (name == QStringLiteral("arrow-down")) {
    line(12, 5, 12, 19);
    p.drawPolyline(QPolygonF{QPointF(6, 13), QPointF(12, 19), QPointF(18, 13)});
  } else if (name == QStringLiteral("arrow-up-right")) {
    line(6, 18, 18, 6);
    p.drawPolyline(QPolygonF{QPointF(9, 5), QPointF(19, 5), QPointF(19, 15)});
  } else if (name == QStringLiteral("plug")) {
    line(9, 3, 9, 8);
    line(15, 3, 15, 8);
    rect(6, 8, 12, 8, 2);
    line(12, 16, 12, 21);
  } else if (name == QStringLiteral("history")) {
    p.drawArc(QRectF(4, 4, 16, 16), 40 * 16, 300 * 16);
    p.drawPolyline(QPolygonF{QPointF(4, 3.5), QPointF(4, 8.5), QPointF(9, 8.5)});
    line(12, 8, 12, 12);
    line(12, 12, 15.5, 13.5);
  } else if (name == QStringLiteral("gift")) {
    rect(4, 10, 16, 10, 1.5);
    line(3, 6, 21, 6);
    line(12, 6, 12, 20);
    p.drawArc(QRectF(6, 2.5, 6, 6), 0, 180 * 16);
    p.drawArc(QRectF(12, 2.5, 6, 6), 0, 180 * 16);
  } else if (name == QStringLiteral("image")) {
    rect(3, 5, 18, 14, 2);
    circle(8.5, 9.5, 1.8);
    p.drawPolyline(QPolygonF{QPointF(4, 18), QPointF(9, 12.5), QPointF(13, 16), QPointF(16, 13), QPointF(20, 18)});
  } else if (name == QStringLiteral("panel-left")) {
    rect(3, 4, 18, 16, 2.5);
    line(9, 4, 9, 20);
  } else if (name == QStringLiteral("layout-left") || name == QStringLiteral("layout-left-filled")) {
    rect(3, 4, 18, 16, 2.5);
    line(9, 4, 9, 20);
    if (name.endsWith(QStringLiteral("-filled"))) {
      const QColor fill = p.pen().color();
      p.save();
      p.setPen(Qt::NoPen);
      p.setBrush(fill);
      p.drawRoundedRect(QRectF(4.2, 5.2, 4.1, 13.6), 1.0, 1.0);
      p.restore();
    }
  } else if (name == QStringLiteral("layout-bottom") || name == QStringLiteral("layout-bottom-filled")) {
    rect(3, 4, 18, 16, 2.5);
    line(3, 14, 21, 14);
    if (name.endsWith(QStringLiteral("-filled"))) {
      const QColor fill = p.pen().color();
      p.save();
      p.setPen(Qt::NoPen);
      p.setBrush(fill);
      p.drawRoundedRect(QRectF(4.2, 14.8, 15.6, 4.0), 1.0, 1.0);
      p.restore();
    }
  } else if (name == QStringLiteral("layout-right") || name == QStringLiteral("layout-right-filled")) {
    rect(3, 4, 18, 16, 2.5);
    line(15, 4, 15, 20);
    if (name.endsWith(QStringLiteral("-filled"))) {
      const QColor fill = p.pen().color();
      p.save();
      p.setPen(Qt::NoPen);
      p.setBrush(fill);
      p.drawRoundedRect(QRectF(15.7, 5.2, 4.1, 13.6), 1.0, 1.0);
      p.restore();
    }
  } else if (name == QStringLiteral("filter")) {
    p.drawPolyline(QPolygonF{QPointF(4, 5), QPointF(20, 5), QPointF(13.5, 13), QPointF(13.5, 20), QPointF(10.5, 20), QPointF(10.5, 13), QPointF(4, 5)});
  } else if (name == QStringLiteral("inbox")) {
    p.drawPolyline(QPolygonF{QPointF(3, 13), QPointF(7, 5), QPointF(17, 5), QPointF(21, 13), QPointF(18, 13), QPointF(16.5, 10.5), QPointF(7.5, 10.5), QPointF(6, 13), QPointF(3, 13)});
    rect(3, 13, 18, 6, 1.5);
  } else if (name == QStringLiteral("clock")) {
    circle(12, 12, 8.5);
    line(12, 7, 12, 12);
    line(12, 12, 15.5, 13.5);
  } else if (name == QStringLiteral("rotate-ccw")) {
    p.drawArc(QRectF(5, 5, 14, 14), 120 * 16, 260 * 16);
    p.drawPolyline(QPolygonF{QPointF(5, 4), QPointF(5, 9.5), QPointF(10.5, 9.5)});
  } else if (name == QStringLiteral("wifi-off")) {
    p.drawArc(QRectF(5, 9, 14, 14), 45 * 16, 90 * 16);
    p.drawArc(QRectF(8.5, 12.5, 7, 7), 45 * 16, 90 * 16);
    dot(12, 18.5, 1.3);
    line(4, 4, 20, 20);
  } else if (name == QStringLiteral("sparkle")) {
    QPainterPath star;
    star.moveTo(12, 3);
    star.lineTo(13.8, 9.2);
    star.lineTo(20, 11);
    star.lineTo(13.8, 12.8);
    star.lineTo(12, 19);
    star.lineTo(10.2, 12.8);
    star.lineTo(4, 11);
    star.lineTo(10.2, 9.2);
    star.closeSubpath();
    p.drawPath(star);
  } else if (name == QStringLiteral("x") || name == QStringLiteral("maximize")) {
    if (name == QStringLiteral("maximize")) {
      rect(5, 5, 14, 14, 1.5);
    } else {
      line(6, 6, 18, 18);
      line(18, 6, 6, 18);
    }
  } else if (name == QStringLiteral("help")) {
    circle(12, 12, 9);
    QPainterPath question;
    question.moveTo(9.4, 9.6);
    question.quadTo(9.4, 6.6, 12, 6.6);
    question.quadTo(14.6, 6.6, 14.6, 9.4);
    question.quadTo(14.6, 11.6, 12, 12.4);
    question.lineTo(12, 14.2);
    p.drawPath(question);
    dot(12, 17.2, 1.15);
  } else if (name == QStringLiteral("brain")) {
    // Scalloped two-lobe outline with a centre seam (Lucide "brain",
    // simplified for small sizes).
    QPainterPath left;
    left.moveTo(12, 3);
    left.quadTo(9.8, 1.8, 8.2, 3.6);
    left.quadTo(5.6, 3.2, 5.2, 5.8);
    left.quadTo(2.9, 6.6, 3.9, 9.2);
    left.quadTo(2.4, 11.4, 4.2, 13.4);
    left.quadTo(3.9, 16.2, 6.4, 16.6);
    left.quadTo(7.2, 19.4, 9.7, 18.8);
    left.quadTo(11, 20.4, 12, 19);
    left.closeSubpath();
    p.drawPath(left);
    QPainterPath right;
    right.moveTo(12, 3);
    right.quadTo(14.2, 1.8, 15.8, 3.6);
    right.quadTo(18.4, 3.2, 18.8, 5.8);
    right.quadTo(21.1, 6.6, 20.1, 9.2);
    right.quadTo(21.6, 11.4, 19.8, 13.4);
    right.quadTo(20.1, 16.2, 17.6, 16.6);
    right.quadTo(16.8, 19.4, 14.3, 18.8);
    right.quadTo(13, 20.4, 12, 19);
    right.closeSubpath();
    p.drawPath(right);
    line(12, 3, 12, 15.5);
  } else if (name == QStringLiteral("bot")) {
    line(12, 8, 12, 4.5);
    circle(12, 3.4, 1.1);
    rect(4, 8, 16, 11, 2.5);
    line(2.5, 12.5, 4, 12.5);
    line(20, 12.5, 21.5, 12.5);
    dot(9, 13.5, 1.2);
    dot(15, 13.5, 1.2);
    line(9.5, 16.8, 14.5, 16.8);
  } else if (name == QStringLiteral("wrench")) {
    // Open jaw at top-right, handle running to the bottom-left.
    p.drawArc(QRectF(12.5, 2.5, 9, 9), 55 * 16, 270 * 16);
    line(17, 7, 20.3, 4.2);
    line(17, 7, 14.2, 9.8);
    line(14.2, 9.8, 5, 19);
    p.drawArc(QRectF(2.8, 16.8, 4.4, 4.4), 150 * 16, 180 * 16);
  } else if (name == QStringLiteral("hammer")) {
    p.save();
    p.translate(12, 12);
    p.rotate(-45);
    rect(-1.6, -1, 3.2, 11, 1.2);
    rect(-6, -10.5, 12, 7, 1.5);
    p.restore();
  } else if (name == QStringLiteral("bug")) {
    rect(7.5, 7.5, 9, 13.5, 4.5);
    p.drawArc(QRectF(9, 4.5, 6, 6), 0, 180 * 16);
    line(12, 12, 12, 21);
    line(7.5, 13.5, 2.25, 13.5);
    line(16.5, 13.5, 21.75, 13.5);
    line(7.8, 10.5, 3.75, 6.75);
    line(16.2, 10.5, 20.25, 6.75);
    line(7.8, 17.25, 3.75, 21);
    line(16.2, 17.25, 20.25, 21);
  } else if (name == QStringLiteral("hand")) {
    QPainterPath hand;
    hand.moveTo(7.5, 12.75);
    hand.lineTo(7.5, 5.7);
    hand.quadTo(7.5, 4.2, 9, 4.2);
    hand.quadTo(10.5, 4.2, 10.5, 5.7);
    hand.lineTo(10.5, 11.25);
    hand.lineTo(10.5, 4.2);
    hand.quadTo(10.5, 2.7, 12, 2.7);
    hand.quadTo(13.5, 2.7, 13.5, 4.2);
    hand.lineTo(13.5, 11.25);
    hand.lineTo(13.5, 5.25);
    hand.quadTo(13.5, 4.0, 15, 4.0);
    hand.quadTo(16.5, 4.0, 16.5, 5.25);
    hand.lineTo(16.5, 12);
    hand.lineTo(16.5, 7.8);
    hand.quadTo(16.5, 6.5, 18, 6.5);
    hand.quadTo(19.5, 6.5, 19.5, 7.8);
    hand.lineTo(19.5, 15);
    hand.quadTo(19.5, 19.2, 15.6, 19.2);
    hand.quadTo(12.6, 19.2, 10.5, 15.5);
    hand.lineTo(3.75, 13.95);
    hand.quadTo(3.0, 12.5, 4.2, 12.8);
    hand.closeSubpath();
    p.drawPath(hand);
  } else if (name == QStringLiteral("fast-forward") || name == QStringLiteral("ff")) {
    QPainterPath ff;
    ff.moveTo(3, 5.25);
    ff.lineTo(11.25, 12);
    ff.lineTo(3, 18.75);
    ff.closeSubpath();
    p.drawPath(ff);
    QPainterPath ff2;
    ff2.moveTo(12.75, 5.25);
    ff2.lineTo(21, 12);
    ff2.lineTo(12.75, 18.75);
    ff2.closeSubpath();
    p.drawPath(ff2);
  } else if (name == QStringLiteral("star") || name == QStringLiteral("star-filled")) {
    QPainterPath star;
    star.moveTo(12, 2.7);
    star.lineTo(14.85, 8.55);
    star.lineTo(21.3, 9.45);
    star.lineTo(16.65, 13.95);
    star.lineTo(17.7, 20.4);
    star.lineTo(12, 17.4);
    star.lineTo(6.3, 20.4);
    star.lineTo(7.35, 13.95);
    star.lineTo(2.7, 9.45);
    star.lineTo(9.15, 8.55);
    star.closeSubpath();
    if (name == QStringLiteral("star-filled")) {
      p.save();
      p.setBrush(p.pen().color());
      p.setPen(Qt::NoPen);
      p.drawPath(star);
      p.restore();
    } else {
      p.drawPath(star);
    }
  } else if (name == QStringLiteral("server")) {
    rect(2.25, 3, 19.5, 7.5, 2.25);
    rect(2.25, 13.5, 19.5, 7.5, 2.25);
    dot(6, 6.75, 0.9);
    dot(6, 17.25, 0.9);
  } else if (name == QStringLiteral("plan") || name == QStringLiteral("list-checks")) {
    p.drawPolyline(QPolygonF{QPointF(3, 6), QPointF(4.8, 7.8), QPointF(8.25, 4.5)});
    p.drawPolyline(QPolygonF{QPointF(3, 16.5), QPointF(4.8, 18.3), QPointF(8.25, 15)});
    line(12, 6, 21, 6);
    line(12, 12, 21, 12);
    line(12, 18, 21, 18);
  } else if (name == QStringLiteral("ask") || name == QStringLiteral("ask-bubble")) {
    p.drawEllipse(QPointF(12, 11), 8.4, 8.4);
    line(6.5, 18.0, 4.2, 21.3);
    line(4.2, 21.3, 5.0, 16.8);
    QPainterPath question;
    question.moveTo(9.45, 9.3);
    question.quadTo(9.45, 6.6, 12, 6.6);
    question.quadTo(14.55, 6.6, 14.55, 9.15);
    question.quadTo(14.55, 11.1, 12, 11.85);
    question.lineTo(12, 13.5);
    p.drawPath(question);
    dot(12, 15.9, 1.0);
  } else if (name == QStringLiteral("circle-alert")) {
    circle(12, 12, 9);
    line(12, 7.5, 12, 13.5);
    dot(12, 16.8, 1.15);
  } else if (name == QStringLiteral("dot")) {
    dot(12, 12, 3);
  } else {
    circle(12, 12, 6);
  }
}

} // namespace

static void paintIconVector(QPainter &painter, const QString &name, const QRectF &rect,
                            const QColor &color, qreal stroke)
{
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  const qreal scale = qMin(rect.width(), rect.height()) / 24.0;
  painter.translate(rect.center() - QPointF(12 * scale, 12 * scale));
  painter.scale(scale, scale);
  QPen pen(color, stroke);
  pen.setCapStyle(Qt::RoundCap);
  pen.setJoinStyle(Qt::RoundJoin);
  painter.setPen(pen);
  painter.setBrush(Qt::NoBrush);
  drawGlyph(painter, name);
  painter.restore();
}

// Shared raster cache for paintIcon() and iconPixmap(): one entry per
// (name, pixel size, colour, stroke, dpr), cleared wholesale past 768.
QPixmap cachedIconRaster(const QString &name, int px, qreal logical, qreal dpr,
                         const QColor &color, qreal stroke)
{
  static QHash<QString, QPixmap> cache;
  const QString key = name + QLatin1Char('#') + QString::number(px) + QLatin1Char('#')
      + QString::number(color.rgba(), 16) + QLatin1Char('#') + QString::number(qRound(stroke * 1000))
      + QLatin1Char('#') + QString::number(qRound(dpr * 100));
  if (const auto it = cache.constFind(key); it != cache.constEnd()) return it.value();
  QPixmap pixmap(px, px);
  pixmap.setDevicePixelRatio(dpr);
  pixmap.fill(Qt::transparent);
  QPainter raster(&pixmap);
  paintIconVector(raster, name, QRectF(0, 0, logical, logical), color, stroke);
  raster.end();
  if (cache.size() > memory::iconCacheLimit()) cache.clear();
  cache.insert(key, pixmap);
  return pixmap;
}

// paintIcon() runs in nearly every widget's paintEvent (buttons, chips,
// rows). Redrawing the vector glyph paths every repaint repeats the same
// path construction thousands of times while streaming; cache a rasterized
// pixmap per (name, pixel size, colour, stroke, dpr) and blit it instead.
// The cached raster is rendered at the exact target pixel size, so the
// result is visually identical to the vector draw at that size.
void paintIcon(QPainter &painter, const QString &name, const QRectF &rect,
               const QColor &color, qreal stroke)
{
  const qreal logical = qMin(rect.width(), rect.height());
  if (logical <= 0) return;
  const qreal dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
  const int px = qMax(1, qRound(logical * dpr));
  const QPixmap pixmap = cachedIconRaster(name, px, logical, dpr, color, stroke);
  const qreal drawn = pixmap.width() / dpr;
  painter.save();
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
  painter.drawPixmap(QRectF(rect.center() - QPointF(drawn / 2, drawn / 2), QSizeF(drawn, drawn)),
                     pixmap, QRectF(pixmap.rect()));
  painter.restore();
}

QPixmap iconPixmap(const QString &name, int size, const QColor &color,
                   qreal devicePixelRatio, qreal stroke)
{
  const int px = qMax(1, int(size * devicePixelRatio));
  return cachedIconRaster(name, px, size, devicePixelRatio, color, stroke);
}

QPixmap brandIconPixmap(const QString &name, int size, qreal devicePixelRatio,
                        const QColor &tintForBlack)
{
  QString resource;
  if (name == QStringLiteral("lazycoder"))
    resource = QStringLiteral(":/resources/logo.svg");
  else if (name == QStringLiteral("claude"))
    resource = QStringLiteral(":/resources/brand-claude.svg");
  else if (name == QStringLiteral("opencode"))
    resource = QStringLiteral(":/resources/brand-opencode.svg");
  else if (name == QStringLiteral("antigravity"))
    resource = QStringLiteral(":/resources/brand-antigravity.svg");
  else
    return iconPixmap(name, size, tintForBlack, devicePixelRatio);

  const int px = qMax(1, qRound(size * devicePixelRatio));
  // Cache: the model picker rasterizes the same brand mark for every row
  // on every open; decoding + scaling + tinting the SVG per row cost
  // ~ms each and dominated picker-open time. One entry per
  // (resource, pixel size, tint, dpr); cleared wholesale past 256.
  static QHash<QString, QPixmap> brandCache;
  const QString cacheKey = resource + QLatin1Char('#') + QString::number(px) + QLatin1Char('#')
      + QString::number(tintForBlack.rgba(), 16) + QLatin1Char('#')
      + QString::number(qRound(devicePixelRatio * 100));
  if (const auto it = brandCache.constFind(cacheKey); it != brandCache.constEnd())
    return it.value();
  const int brandLimit = qMax(16, memory::iconCacheLimit() / 3);
  if (brandCache.size() > brandLimit) brandCache.clear();
  QImage image(resource);
  if (image.isNull()) {
    return iconPixmap(name == QStringLiteral("lazycoder") ? QStringLiteral("code") : name, size,
                      tintForBlack, devicePixelRatio);
  }
  // Supersample before tinting/scaling so black-source logos (OpenCode)
  // recolor cleanly without haloing.
  image = image.convertToFormat(QImage::Format_ARGB32);
  const int target = qMax(px * 2, 32);
  image = image.scaled(target, target, Qt::KeepAspectRatio, Qt::SmoothTransformation);
  if (tintForBlack.isValid()) {
    for (int y = 0; y < image.height(); ++y) {
      QRgb *row = reinterpret_cast<QRgb *>(image.scanLine(y));
      for (int x = 0; x < image.width(); ++x) {
        const QRgb pixel = row[x];
        if (qRed(pixel) == 0 && qGreen(pixel) == 0 && qBlue(pixel) == 0 && qAlpha(pixel) > 0)
          row[x] = qRgba(tintForBlack.red(), tintForBlack.green(), tintForBlack.blue(), qAlpha(pixel));
      }
    }
  }
  QPixmap pixmap = QPixmap::fromImage(
      image.scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation));
  pixmap.setDevicePixelRatio(devicePixelRatio);
  if (brandCache.size() > 256) brandCache.clear();
  brandCache.insert(cacheKey, pixmap);
  return pixmap;
}

QIcon appIcon()
{
  QIcon icon;
  for (const int size : {16, 24, 32, 48, 64, 128, 256}) {
    const QPixmap pixmap = QPixmap(QStringLiteral(":/resources/app.png"))
                              .scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (!pixmap.isNull()) icon.addPixmap(pixmap);
  }
  return icon;
}

} // namespace lazycoder

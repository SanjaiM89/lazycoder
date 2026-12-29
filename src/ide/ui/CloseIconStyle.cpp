#include "ide/ui/CloseIconStyle.h"

#include <QPainter>
#include <QWidget>

namespace {

// Draw the glyph rather than shipping a pixmap: it stays crisp at any DPI and
// follows the palette instead of fighting it.
QIcon makeCloseIcon(const QColor &stroke, qreal ratio = 1.0) {
    QIcon icon;
    const int size = qRound(16 * ratio);
    const qreal inset = size * 0.29;
    const qreal width = qMax(qreal(1.4), size * 0.105);
    for (int step = 1; step <= 3; ++step) {
        const qreal s = size * (step == 1 ? 1.0 : (step == 2 ? 1.75 : 2.5));
        QPixmap pm(qCeil(s), qCeil(s));
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPen pen(stroke);
        pen.setWidthF(qMax(qreal(1.0), width * (s / size)));
        pen.setCapStyle(Qt::RoundCap);
        p.setPen(pen);
        const qreal pad = (s - (size - 2 * inset)) / 2.0 + inset;
        p.drawLine(QPointF(pad, pad), QPointF(s - pad, s - pad));
        p.drawLine(QPointF(s - pad, pad), QPointF(pad, s - pad));
        p.end();
        icon.addPixmap(pm, QIcon::Normal, QIcon::Off);
        icon.addPixmap(pm, QIcon::Normal, QIcon::On);
    }
    return icon;
}

} // namespace

CloseIconStyle::CloseIconStyle(QStyle *base, QColor normal, QColor hover)
    : QProxyStyle(base), m_normal(normal), m_hover(hover) {}

QIcon CloseIconStyle::standardIcon(StandardPixmap which, const QStyleOption *option,
                                   const QWidget *widget) const {
    if (which == SP_TitleBarCloseButton) return makeCloseIcon(m_normal);
    return QProxyStyle::standardIcon(which, option, widget);
}

QIcon CloseIconStyle::closeIcon() const { return makeCloseIcon(m_hover); }

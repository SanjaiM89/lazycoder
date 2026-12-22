// Native icon set drawn with QPainter in a 24x24 design space, matching the
// stroke-style iconography of the original client. No SVG or web assets are
// used at runtime.
#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QRectF>
#include <QString>

class QPainter;

namespace lazycoder {

void paintIcon(QPainter &painter, const QString &name, const QRectF &rect,
               const QColor &color, qreal stroke = 1.6);

QPixmap iconPixmap(const QString &name, int size, const QColor &color,
                   qreal devicePixelRatio = 1.0, qreal stroke = 1.6);

// Brand SVG pixmap for provider marks ("lazycoder", "claude", "opencode",
// "antigravity"); falls back to the monochrome glyph for other names.
// Pure-black source pixels (e.g. the OpenCode mark) are tinted with
// tintForBlack so the logo stays visible on dark surfaces.
QPixmap brandIconPixmap(const QString &name, int size, qreal devicePixelRatio,
                        const QColor &tintForBlack);

QIcon appIcon();

} // namespace lazycoder

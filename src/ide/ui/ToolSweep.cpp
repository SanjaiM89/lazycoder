#include "ide/ui/ToolSweep.h"

#include <QEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>

ToolSweep::ToolSweep(QWidget *parent) : QWidget(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    // The sweep is decorative: never take focus or intercept clicks.
    setFocusPolicy(Qt::NoFocus);
}

void ToolSweep::setTarget(QWidget *target) {
    m_target = target;
    if (!target) return;
    // QWidget has no geometry signal, so watch the target's events and resync
    // when the layout moves or resizes it.
    target->installEventFilter(this);
    syncToTarget();
}

bool ToolSweep::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_target
        && (event->type() == QEvent::Move || event->type() == QEvent::Resize)) {
        if (isVisible()) syncToTarget();
    }
    return QWidget::eventFilter(watched, event);
}

void ToolSweep::syncToTarget() {
    if (!m_target || !parentWidget()) return;
    const QPointF p = m_target->mapTo(parentWidget(), QPointF(0, 0));
    if (p == m_lastTargetPos && !geometry().isEmpty()) return;
    m_lastTargetPos = p;
    setGeometry(QRectF(p, QSizeF(m_target->width(), m_target->height())).toRect());
}

void ToolSweep::setSweepPos(qreal pos) {
    m_pos = pos;
    update();
}

void ToolSweep::start() {
    if (!m_target) return;
    m_lastTargetPos = QPointF();
    syncToTarget();
    if (!m_timer) {
        m_timer = new QTimer(this);
        m_timer->setInterval(24); // ~40fps, cheap: one small rect gradient
        connect(m_timer, &QTimer::timeout, this, &ToolSweep::tick);
    }
    setAttribute(Qt::WA_TransparentForMouseEvents);
    show();
    m_timer->start();
}

void ToolSweep::stop() {
    if (m_timer) m_timer->stop();
    m_pos = -1.0;
    hide();
}

void ToolSweep::tick() {
    syncToTarget();
    if (!isVisible()) return;
    if (m_pos < 0.0) m_pos = 0.0;
    // Sweep travels left-to-right, then wraps. Slight ease so it reads as a
    // single pass rather than a hard loop.
    m_pos += 0.018;
    if (m_pos > 1.25) m_pos = -0.15;
    update();
}

void ToolSweep::paintEvent(QPaintEvent *) {
    if (m_pos < 0.0 || !m_target) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal w = width();
    const qreal h = height();
    if (w <= 0 || h <= 0) return;
    // A soft moving highlight band across the whole row.
    const qreal bandW = qMax<qreal>(36.0, w * 0.28);
    const qreal x = m_pos * w - bandW * 0.5;
    QLinearGradient g(x, 0, x + bandW, 0);
    QColor tint(0x93, 0xc5, 0xfd);
    g.setColorAt(0.0, QColor(tint.red(), tint.green(), tint.blue(), 0));
    g.setColorAt(0.5, QColor(tint.red(), tint.green(), tint.blue(), 38));
    g.setColorAt(1.0, QColor(tint.red(), tint.green(), tint.blue(), 0));
    p.fillRect(rect(), g);
}

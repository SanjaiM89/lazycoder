#pragma once
#include <QObject>
#include <QPointF>
#include <QWidget>

class QPropertyAnimation;
class QTimer;
class QWidget;

// One left-to-right highlight sweep drawn across a running tool-call row.
//
// dsh draws a single shared sweep across the running atomic row's title,
// separators, summary and suffixes so a running call reads as one motion
// rather than several blinking bits. Settled rows stay static, so the sweep
// stops as soon as the call completes.
class ToolSweep : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal sweepPos READ sweepPos WRITE setSweepPos)

public:
    explicit ToolSweep(QWidget *parent = nullptr);
    // The row whose text the sweep travels across. The sweep resizes itself to
    // cover it and repaints when it moves.
    void setTarget(QWidget *target);
    void start();
    void stop();

    qreal sweepPos() const { return m_pos; }
    void setSweepPos(qreal pos);

protected:
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void tick();
    // Match the sweep's rectangle to the target row (renamed to avoid
    // QWidget::updateGeometry()).
    void syncToTarget();

    QWidget *m_target = nullptr;
    QPointF m_lastTargetPos;
    QTimer *m_timer = nullptr;
    qreal m_pos = -1.0; // normalized 0..1; negative = idle
};

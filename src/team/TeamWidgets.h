#pragma once
#include <QColor>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QString>
#include <QTimer>
#include <QWidget>
#include <QDateTime>
#include <cmath>
#include <functional>

namespace TeamTheme {
inline QColor card()        { return QColor("#222222"); }
inline QColor cardHover()   { return QColor("#282828"); }
inline QColor border()      { return QColor("#2e2e2e"); }
inline QColor borderHover() { return QColor("#7c8cff"); }
inline QColor text()        { return QColor("#ececec"); }
inline QColor muted()       { return QColor("#8a8a8a"); }
}

enum class TicketStatus { Waiting = 0, Working = 1, Review = 2, Done = 3 };

struct Ticket {
    QString id, title, owner, activity, diff;
    TicketStatus status;
    // Execution state (filled by TeamRunner; owner is the display label
    // derived from roleId + the role's model).
    QString roleId;
    QString reviewerRoleId;
    QString goal;
    QString check;
    QString feedback; // latest senior change-requests for a rework round
    QString summary;  // owner's final message for the current/last round
    int attempts = 0;
    QString waitingOn;
    QDateTime reviewStartedAt;
};

class TicketCard : public QWidget {
public:
    std::function<void()> onClick;

    explicit TicketCard(const Ticket& ticket, QWidget* parent = nullptr)
        : QWidget(parent), t_(ticket) {
        setAttribute(Qt::WA_Hover);
        setCursor(Qt::PointingHandCursor);
        setToolTip(t_.title);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        if (t_.status == TicketStatus::Working) {
            auto* timer = new QTimer(this);
            QObject::connect(timer, &QTimer::timeout, this, [this] {
                phase_ += 0.12;
                update();
            });
            timer->start(50);
        }
    }

    // Height comes from the font, so text is never cut off.
    QSize sizeHint() const override {
        return QSize(160, fontMetrics().height() * 3 + 40);
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool hover = underMouse();
        p.setPen(QPen(hover ? TeamTheme::borderHover() : TeamTheme::border(), 1));
        p.setBrush(hover ? TeamTheme::cardHover() : TeamTheme::card());
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);

        const int pad = 12, gap = 6;
        const int lh = fontMetrics().height();
        const int w = width() - pad * 2;
        int y = pad;

        QColor dot = statusColor();
        if (t_.status == TicketStatus::Working)
            dot.setAlpha(110 + int(145 * std::fabs(std::sin(phase_))));
        p.setPen(Qt::NoPen);
        p.setBrush(dot);
        p.drawEllipse(QPointF(pad + 4, y + lh / 2.0), 4, 4);

        p.setPen(TeamTheme::muted());
        p.drawText(QRect(pad + 16, y, w - 16, lh), Qt::AlignVCenter, t_.id);
        y += lh + gap;

        QFont bold = font();
        bold.setWeight(QFont::DemiBold);
        p.setFont(bold);
        p.setPen(TeamTheme::text());
        p.drawText(QRect(pad, y, w, lh), Qt::AlignVCenter,
                   QFontMetrics(bold).elidedText(t_.title, Qt::ElideRight, w));
        y += lh + gap;

        p.setFont(font());
        p.setPen(TeamTheme::muted());
        p.drawText(QRect(pad, y, w, lh), Qt::AlignVCenter,
                   fontMetrics().elidedText(t_.owner, Qt::ElideRight, w));
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClick)
            onClick();
    }

private:
    QColor statusColor() const {
        switch (t_.status) {
        case TicketStatus::Working: return QColor("#7c8cff");
        case TicketStatus::Review:  return QColor("#fbbf24");
        case TicketStatus::Done:    return QColor("#4ade80");
        default:                    return QColor("#6b6b6b");
        }
    }

    Ticket t_;
    double phase_ = 0.0;
};
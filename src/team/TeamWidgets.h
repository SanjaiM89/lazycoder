#pragma once
#include <QColor>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QPushButton>
#include <QPainter>
#include <QString>
#include <QTimer>
#include <QWidget>
#include <QDateTime>
#include <cmath>
#include <functional>
#include "core/theme.h"
#include "ui/glass_surfaces.h"

namespace TeamTheme {
inline QColor card()        { return lazycoder::ThemeManager::instance().theme().bgContainer; }
inline QColor cardHover()   { return lazycoder::ThemeManager::instance().theme().bgElevated; }
inline QColor border()      { return lazycoder::ThemeManager::instance().theme().border; }
inline QColor borderHover() { return lazycoder::ThemeManager::instance().theme().violet; }
inline QColor text()        { return lazycoder::ThemeManager::instance().theme().textPrimary; }
inline QColor muted()       { return lazycoder::ThemeManager::instance().theme().textSecondary; }
}

enum class TicketStatus { Waiting = 0, Working = 1, Review = 2, Done = 3, Blocked = 4, Failed = 5 };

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
    QString blockedReason;
    QStringList files;
    QStringList dependencies;
    QString checkOutput;
    bool checkPassed = false;
    int nudges = 0;
    QString verdictJson;
    QDateTime createdAt, updatedAt, lastOutputAt, reviewStartedAt;
};

inline QString teamElapsedText(const QDateTime& time)
{
    if (!time.isValid()) return QString();
    const qint64 secs = qMax<qint64>(0, time.secsTo(QDateTime::currentDateTime()));
    if (secs < 60) return QStringLiteral("%1s").arg(secs);
    if (secs < 3600) return QStringLiteral("%1m").arg(secs / 60);
    if (secs < 86400) return QStringLiteral("%1h").arg(secs / 3600);
    return QStringLiteral("%1d").arg(secs / 86400);
}

inline QString teamFormatTokensCompact(qint64 tokens)
{
    if (tokens < 1000) return QString::number(tokens);
    if (tokens < 1000000) {
        double value = double(tokens) / 1000.0;
        QString text = QString::number(value, 'f', value >= 100 ? 0 : 1);
        if (text.endsWith(QStringLiteral(".0"))) text.chop(2);
        return text + QStringLiteral("k");
    }
    double value = double(tokens) / 1000000.0;
    QString text = QString::number(value, 'f', value >= 100 ? 0 : 1);
    if (text.endsWith(QStringLiteral(".0"))) text.chop(2);
    return text + QStringLiteral("M");
}

class TicketCard : public QWidget {
    Q_OBJECT
public:
    std::function<void()> onClick;
    std::function<void()> onRetry;

    explicit TicketCard(const Ticket& ticket, QWidget* parent = nullptr)
        : QWidget(parent), t_(ticket) {
        setObjectName(QStringLiteral("ticketCard"));
        setAttribute(Qt::WA_Hover);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setProperty("ticketId", t_.id);
        syncProperties();
        retryButton_ = new QPushButton(QStringLiteral("Retry"), this);
        retryButton_->setObjectName(QStringLiteral("retryCardButton"));
        retryButton_->setCursor(Qt::PointingHandCursor);
        const bool glassRetry = lazycoder::backdrop::active();
        const lazycoder::Theme& retryTheme = lazycoder::ThemeManager::instance().theme();
        const QColor danger = retryTheme.danger;
        const QColor fg = glassRetry ? QColor(255, 255, 255, 235) : danger;
        retryButton_->setStyleSheet(
            QStringLiteral("QPushButton{background:rgba(%1,%2,%3,%4);color:%5;border:%6;border-radius:6px;padding:3px 10px;font-size:11px;}"
                           "QPushButton:hover{background:rgba(%1,%2,%3,%7);}")
                .arg(danger.red()).arg(danger.green()).arg(danger.blue())
                .arg(glassRetry ? 46 : 26)
                .arg(fg.name(QColor::HexArgb))
                .arg(glassRetry ? QStringLiteral("none")
                                : QStringLiteral("1px solid rgba(%1,%2,%3,110)")
                                      .arg(danger.red()).arg(danger.green()).arg(danger.blue()))
                .arg(glassRetry ? 78 : 44));
        QObject::connect(retryButton_, &QPushButton::clicked, this, [this] {
            if (onRetry) onRetry();
        });
        isBlocked_ = t_.status == TicketStatus::Blocked || t_.status == TicketStatus::Failed;
        retryButton_->setVisible(isBlocked_);
        pulseTimer_ = new QTimer(this);
        pulseTimer_->setInterval(50);
        QObject::connect(pulseTimer_, &QTimer::timeout, this, [this] {
            phase_ += 0.12;
            update();
        });
        if (t_.status == TicketStatus::Working) pulseTimer_->start();
        setToolTip(t_.title);
    }

    QString ticketId() const { return t_.id; }
    const Ticket& ticket() const { return t_; }
    void setTicket(const Ticket& ticket) {
        t_ = ticket;
        setToolTip(t_.title);
        setProperty("ticketId", t_.id);
        syncProperties();
        isBlocked_ = t_.status == TicketStatus::Blocked || t_.status == TicketStatus::Failed;
        if (retryButton_) retryButton_->setVisible(isBlocked_);
        if (t_.status == TicketStatus::Working) {
            if (pulseTimer_ && isVisible() && !pulseTimer_->isActive()) pulseTimer_->start();
        } else if (pulseTimer_) {
            pulseTimer_->stop();
        }
        updateGeometry();
        update();
    }

    QSize sizeHint() const override {
        const int lh = fontMetrics().height();
        const int lines = isBlocked_ ? 5 : 4;
        return QSize(170, 24 + lines * lh + (lines - 1) * 5 + (isBlocked_ ? 32 : 0));
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void showEvent(QShowEvent* event) override {
        QWidget::showEvent(event);
        if (t_.status == TicketStatus::Working && pulseTimer_ && !pulseTimer_->isActive())
            pulseTimer_->start();
    }
    void hideEvent(QHideEvent* event) override {
        if (pulseTimer_) pulseTimer_->stop();
        QWidget::hideEvent(event);
    }
    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        if (retryButton_) {
            const QSize hint = retryButton_->sizeHint();
            retryButton_->setGeometry(width() - 12 - hint.width(), height() - 8 - hint.height(),
                                      hint.width(), hint.height());
        }
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool hover = underMouse();
        const bool working = t_.status == TicketStatus::Working;
        const bool blocked = isBlocked_;
        const qreal pulse = 0.5 + 0.5 * std::sin(phase_);
        const bool glass = lazycoder::backdrop::active();
        const lazycoder::Theme& th = lazycoder::ThemeManager::instance().theme();
        const QColor ac = glass ? lazycoder::backdrop::accent() : th.violet;
        QColor border = glass ? th.borderTertiary : (hover ? TeamTheme::borderHover() : TeamTheme::border());
        if (glass && hover) border = th.alpha(ac, 0.80);
        if (blocked) border = th.danger;
        if (working) {
            border = QColor(ac.red(), ac.green(), ac.blue(), int(120 + 110 * (0.5 + 0.5 * std::sin(phase_))));
        }
        const QRectF cardBounds = QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75);
        if (glass) {
            lazycoder::backdrop::surface(this, p, cardBounds, 12, lazycoder::backdrop::Level::Card);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(border, working ? 1.5 : 1.0));
            p.drawRoundedRect(cardBounds, 12, 12);
            if (blocked) {
                p.setPen(Qt::NoPen);
                p.setBrush(th.alpha(th.danger, 0.10));
                p.drawRoundedRect(cardBounds, 12, 12);
            }
        } else {
            p.setPen(QPen(border, working ? 1.5 : 1.0));
            QColor bg = hover ? TeamTheme::cardHover() : TeamTheme::card();
            if (blocked) bg = th.dangerSoft;
            p.setBrush(bg);
            p.drawRoundedRect(cardBounds, 12, 12);
        }
        const QColor textPrimary = glass ? th.textPrimary : TeamTheme::text();
        const QColor textMuted = glass ? th.textMuted : TeamTheme::muted();
        const QColor blockedText = glass ? th.textPrimary : th.danger;

        const int pad = 12, gap = 5;
        const int lh = fontMetrics().height();
        const int w = width() - pad * 2;
        int y = pad;

        QColor dot = statusColor();
        if (working) dot.setAlpha(110 + int(145 * pulse));
        p.setPen(Qt::NoPen);
        p.setBrush(dot);
        p.drawEllipse(QPointF(pad + 4, y + lh / 2.0), 4, 4);

        p.setFont(font());
        p.setPen(blocked ? blockedText : textMuted);
        p.drawText(QRect(pad + 16, y, w - 16 - 70, lh), Qt::AlignVCenter, t_.id);
        const QDateTime elapsedFrom = t_.updatedAt.isValid() ? t_.updatedAt : t_.createdAt;
        const QString elapsed = elapsedFrom.isValid() ? teamElapsedText(elapsedFrom) : QString();
        if (!elapsed.isEmpty()) {
            p.setFont(QFont(font().family(), qMax(8, font().pointSize() - 1)));
            p.setPen(textMuted);
            p.drawText(QRect(width() - pad - 70, y, 70, lh), Qt::AlignRight | Qt::AlignVCenter, elapsed);
            p.setFont(font());
        }
        y += lh + gap;

        QFont bold = font();
        bold.setWeight(QFont::DemiBold);
        p.setFont(bold);
        p.setPen(textPrimary);
        p.drawText(QRect(pad, y, w, lh), Qt::AlignVCenter,
                   QFontMetrics(bold).elidedText(t_.title, Qt::ElideRight, w));
        y += lh + gap;

        p.setFont(font());
        p.setPen(textMuted);
        p.drawText(QRect(pad, y, w, lh), Qt::AlignVCenter,
                   fontMetrics().elidedText(t_.owner, Qt::ElideRight, w));
        y += lh + gap;

        QString waitText;
        if (blocked) {
            waitText = t_.status == TicketStatus::Failed ? QStringLiteral("Failed") : QStringLiteral("Blocked");
        } else if (!t_.waitingOn.trimmed().isEmpty()) {
            waitText = QStringLiteral("Waiting on ") + t_.waitingOn.trimmed();
        } else if (t_.status == TicketStatus::Review) {
            waitText = t_.activity.isEmpty() ? QStringLiteral("Review") : t_.activity;
        } else if (t_.status == TicketStatus::Done) {
            waitText = QStringLiteral("Done");
        } else if (t_.status == TicketStatus::Working) {
            waitText = t_.activity.isEmpty() ? QStringLiteral("Working…") : t_.activity;
        } else {
            waitText = t_.activity.isEmpty() ? QStringLiteral("Waiting to start") : t_.activity;
        }
        QString attempt = t_.attempts > 0
            ? QStringLiteral("Attempt %1").arg(t_.attempts)
            : QStringLiteral("New");
        if (t_.nudges > 0) attempt += QStringLiteral(" · %1 nudge%2").arg(t_.nudges).arg(t_.nudges == 1 ? QString() : QStringLiteral("s"));
        p.setPen(blocked ? blockedText : textMuted);
        p.drawText(QRect(pad, y, w, lh), Qt::AlignVCenter,
                   fontMetrics().elidedText(QStringLiteral("%1 · %2").arg(attempt, waitText),
                                            Qt::ElideRight, w));
        y += lh + gap;
        if (blocked) {
            p.setPen(th.danger);
            const QString reason = t_.blockedReason.isEmpty() ? t_.activity : t_.blockedReason;
            p.drawText(QRect(pad, y, w, lh), Qt::AlignVCenter,
                       fontMetrics().elidedText(QStringLiteral("Reason: ") + reason, Qt::ElideRight, w));
        }
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClick)
            onClick();
    }

private:
    void syncProperties() {
        QString status = QStringLiteral("waiting");
        switch (t_.status) {
        case TicketStatus::Working: status = QStringLiteral("working"); break;
        case TicketStatus::Review: status = QStringLiteral("review"); break;
        case TicketStatus::Done: status = QStringLiteral("done"); break;
        case TicketStatus::Blocked: status = QStringLiteral("blocked"); break;
        case TicketStatus::Failed: status = QStringLiteral("failed"); break;
        default: break;
        }
        setProperty("ticketStatus", status);
        setProperty("ticketTitle", t_.title);
        setProperty("ticketOwner", t_.owner);
        setProperty("ticketAttempts", t_.attempts);
        setProperty("ticketWaitingOn", t_.waitingOn);
        setProperty("ticketBlockedReason", t_.blockedReason);
        setProperty("ticketNudges", t_.nudges);
        setProperty("ticketCheckPassed", t_.checkPassed);
        setProperty("ticketCheckOutput", t_.checkOutput);
    }
    QColor statusColor() const {
        if (lazycoder::backdrop::active() && t_.status == TicketStatus::Working)
            return lazycoder::backdrop::accent();
        const lazycoder::Theme& th = lazycoder::ThemeManager::instance().theme();
        switch (t_.status) {
        case TicketStatus::Working: return th.violet;
        case TicketStatus::Review:  return th.warning;
        case TicketStatus::Done:    return th.success;
        case TicketStatus::Blocked:
        case TicketStatus::Failed:  return th.danger;
        default:                    return th.textMuted;
        }
    }

    Ticket t_;
    QPushButton* retryButton_ = nullptr;
    QTimer* pulseTimer_ = nullptr;
    bool isBlocked_ = false;
    double phase_ = 0.0;
};

#include "TeamChatWorkspace.h"
#include "TeamRunner.h"
#include "GenerativeUi.h"
#include "team/Memory.h"

#include <algorithm>
#include <QAction>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QJsonDocument>
#include <QMenu>
#include <QSet>
#include <QEnterEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyle>
#include <QTextCursor>
#include <QTimer>
#include <QVBoxLayout>

#include "core/conversationstore.h"
#include "core/theme.h"
#include "core/tokens.h"

using lazycoder::Theme;
using lazycoder::ThemeManager;
using lazycoder::uiFont;

namespace {

QString cssColor(const QColor& c)
{
    if (c.alpha() == 255) return c.name(QColor::HexRgb);
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha());
}

QColor readableTextColor(const QColor& bg)
{
    const double luminance = 0.299 * bg.red() + 0.587 * bg.green() + 0.114 * bg.blue();
    return luminance > 168 ? QColor(QStringLiteral("#1c1c1c")) : QColor(QStringLiteral("#ffffff"));
}

QColor roleAccentFor(const Role& role)
{
    if (role.id == QStringLiteral("pm") || role.kind == RoleKind::Manager)
        return QColor(QStringLiteral("#d97706"));
    if (role.kind == RoleKind::Lead)
        return QColor(QStringLiteral("#7c5cfc"));
    if (role.kind == RoleKind::Senior)
        return QColor(QStringLiteral("#0ea5a4"));
    static const QVector<QColor> juniors{
        QColor(QStringLiteral("#3b82f6")),
        QColor(QStringLiteral("#ec4899")),
        QColor(QStringLiteral("#10b981")),
        QColor(QStringLiteral("#f97316")),
        QColor(QStringLiteral("#8b5cf6")),
        QColor(QStringLiteral("#06b6d4")),
    };
    const uint h = qHash(role.id.isEmpty() ? role.name : role.id);
    return juniors.at(int(h % uint(juniors.size())));
}

QColor userAccent()
{
    return QColor(QStringLiteral("#3b82f6"));
}

QColor botAccent(const Theme& th)
{
    Q_UNUSED(th);
    return QColor(QStringLiteral("#64748b"));
}

QString initialsForName(const QString& name)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) return QStringLiteral("?");
    const QStringList parts = trimmed.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    if (parts.isEmpty()) return trimmed.left(1).toUpper();
    if (parts.size() == 1) return parts.first().left(2).toUpper();
    return (parts.at(0).left(1) + parts.at(1).left(1)).toUpper();
}

QString roleKindShort(RoleKind kind)
{
    if (kind == RoleKind::Manager) return QStringLiteral("PM");
    if (kind == RoleKind::Lead) return QStringLiteral("LEAD");
    if (kind == RoleKind::Senior) return QStringLiteral("SENIOR");
    return QStringLiteral("JUNIOR");
}

QString ticketStatusText(TicketStatus status)
{
    switch (status) {
    case TicketStatus::Waiting: return QStringLiteral("Waiting");
    case TicketStatus::Working: return QStringLiteral("Working");
    case TicketStatus::Review: return QStringLiteral("Review");
    case TicketStatus::Done: return QStringLiteral("Done");
    case TicketStatus::Blocked: return QStringLiteral("Blocked");
    case TicketStatus::Failed: return QStringLiteral("Failed");
    }
    return QStringLiteral("Waiting");
}

QString teamStateText(TeamRunner* runner)
{
    if (!runner || !runner->hasProject()) return QStringLiteral("No project");
    if (runner->planning()) return QStringLiteral("Planning");
    if (runner->paused()) return QStringLiteral("Paused");
    switch (runner->stage()) {
    case 0: return QStringLiteral("Planned");
    case 1: return QStringLiteral("Running");
    case 2: return QStringLiteral("Paused");
    case 3: return QStringLiteral("Finished");
    default: return QStringLiteral("Planned");
    }
}

QString timeFromMs(qint64 ms)
{
    if (ms <= 0) return QString();
    return QDateTime::fromMSecsSinceEpoch(ms).toString(QStringLiteral("HH:mm"));
}

QString truncateChatText(const QString& input, int maxChars = 4000)
{
    const QString text = input.trimmed();
    if (text.size() <= maxChars) return text;
    return text.left(maxChars) + QStringLiteral("\n…");
}

QString stripPromptPrefix(QString content, const QString& prompt)
{
    const QString p = prompt.trimmed();
    if (!p.isEmpty() && content.startsWith(p)) {
        const int sep = content.indexOf(QStringLiteral("\n---\n"), p.size());
        content = sep >= 0 ? content.mid(sep + 5) : content.mid(p.size());
    }
    int cut = -1;
    for (const QString& marker : {QStringLiteral("\n\nTEAM NOTES:\n"),
                                  QStringLiteral("\n\nSHARED TEAM CONTEXT"),
                                  QStringLiteral("\n\nTEAM RUNTIME:")}) {
        const int pos = content.indexOf(marker);
        if (pos >= 0 && (cut < 0 || pos < cut)) cut = pos;
    }
    if (cut >= 0) content.truncate(cut);
    return content.trimmed();
}

QColor stateDotColor(const QString& state)
{
    const Theme& th = ThemeManager::instance().theme();
    if (state == QStringLiteral("working")) return th.success;
    if (state == QStringLiteral("reviewing")) return th.info;
    if (state == QStringLiteral("blocked")) return th.danger;
    return th.alpha(th.textMuted, 0.7);
}

const Role* findRoleById(const QVector<Role>& roles, const QString& id)
{
    for (const Role& role : roles)
        if (role.id == id) return &role;
    return nullptr;
}

const Role* findRoleByAny(const QVector<Role>& roles, const QString& key)
{
    const QString trimmed = key.trimmed();
    if (trimmed.isEmpty()) return nullptr;
    for (const Role& role : roles) {
        if (role.id == trimmed || role.name.compare(trimmed, Qt::CaseInsensitive) == 0)
            return &role;
    }
    return nullptr;
}

QVector<Role> sortedRoles(const QVector<Role>& input)
{
    QVector<Role> all = input;
    const auto rank = [](const Role& role) {
        if (role.id == QStringLiteral("pm") || role.kind == RoleKind::Manager) return 0;
        if (role.kind == RoleKind::Lead) return 1;
        if (role.kind == RoleKind::Senior) return 2;
        return 3;
    };
    std::stable_sort(all.begin(), all.end(),
                     [&rank](const Role& a, const Role& b) { return rank(a) < rank(b); });
    return all;
}

void clearLayout(QLayout* layout)
{
    if (!layout) return;
    while (QLayoutItem* item = layout->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        if (QLayout* child = item->layout()) clearLayout(child);
        delete item;
    }
}

void repolish(QWidget* widget)
{
    if (!widget) return;
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

} // namespace

class TeamAvatar : public QWidget {
public:
    TeamAvatar(const QString& text, const QColor& bg, const QColor& fg, int size, bool square,
               QWidget* parent = nullptr)
        : QWidget(parent), text_(text), bg_(bg), fg_(fg), square_(square)
    {
        setFixedSize(size, size);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

    void setContent(const QString& text, const QColor& bg, const QColor& fg)
    {
        text_ = text;
        bg_ = bg;
        fg_ = fg;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath path;
        if (square_)
            path.addRoundedRect(r, width() * 0.28, height() * 0.28);
        else
            path.addEllipse(r);
        QLinearGradient gradient(r.topLeft(), r.bottomRight());
        gradient.setColorAt(0.0, bg_.lighter(112));
        gradient.setColorAt(1.0, bg_.darker(112));
        p.fillPath(path, gradient);
        p.setPen(QPen(QColor(255, 255, 255, 34), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);

        const qreal factor = text_.size() <= 1 ? 0.46 : (text_.size() <= 2 ? 0.36 : 0.27);
        QFont f = uiFont(qMax<qreal>(8.0, width() * factor), QFont::DemiBold);
        p.setFont(f);
        p.setPen(fg_);
        p.drawText(rect(), Qt::AlignCenter, text_);
    }

private:
    QString text_;
    QColor bg_;
    QColor fg_;
    bool square_ = false;
};

class TeamNavButton : public QPushButton {
public:
    enum class Kind { Channel, Role, Action };

    explicit TeamNavButton(Kind kind, QWidget* parent = nullptr)
        : QPushButton(parent), kind_(kind)
    {
        setFlat(true);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover);
        setFocusPolicy(Qt::NoFocus);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setStyleSheet(QStringLiteral("background: transparent; border: none; padding: 0; margin: 0;"));
    }

    Kind kind() const { return kind_; }
    bool isActive() const { return active_; }

    void setChannel(const QString& id, const QString& title, const QString& badge,
                    bool accentBadge = false)
    {
        id_ = id;
        title_ = title;
        badge_ = badge;
        accentBadge_ = accentBadge;
        glyph_ = QStringLiteral("#");
        hasStatus_ = false;
        update();
    }

    void setRole(const Role& role, const QString& state, const QString& subtitle,
                 const QString& badge = QString())
    {
        id_ = role.id;
        title_ = role.name;
        subtitle_ = subtitle;
        badge_ = badge;
        accentBadge_ = false;
        avatarText_ = initialsForName(role.name);
        avatarBg_ = roleAccentFor(role);
        avatarFg_ = readableTextColor(avatarBg_);
        statusColor_ = stateDotColor(state);
        hasStatus_ = true;
        update();
    }

    void setAction(const QString& glyph, const QString& title, const QString& subtitle = QString())
    {
        glyph_ = glyph;
        title_ = title;
        subtitle_ = subtitle;
        badge_.clear();
        hasStatus_ = false;
        update();
    }

    void setBadge(const QString& badge, bool accent = false)
    {
        badge_ = badge;
        accentBadge_ = accent;
        update();
    }

    void setActive(bool active)
    {
        if (active_ == active) return;
        active_ = active;
        update();
    }

    QSize sizeHint() const override
    {
        if (kind_ == Kind::Role) return QSize(220, 52);
        if (kind_ == Kind::Action) return QSize(220, 36);
        return QSize(220, 34);
    }

protected:
    void enterEvent(QEnterEvent* event) override
    {
        QPushButton::enterEvent(event);
        update();
    }

    void leaveEvent(QEvent* event) override
    {
        QPushButton::leaveEvent(event);
        update();
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const Theme& th = ThemeManager::instance().theme();
        const QRectF row = QRectF(rect()).adjusted(7, 1.5, -7, -1.5);
        if (active_) {
            QColor bg = th.violet;
            bg.setAlpha(th.dark ? 46 : 30);
            p.setPen(Qt::NoPen);
            p.setBrush(bg);
            p.drawRoundedRect(row, 8, 8);
        } else if (underMouse()) {
            p.setPen(Qt::NoPen);
            p.setBrush(th.bgHover);
            p.drawRoundedRect(row, 8, 8);
        }

        const int h = height();
        if (kind_ == Kind::Role) {
            const int avatarSize = 30;
            const int ax = 12;
            const int ay = (h - avatarSize) / 2;
            QRectF ar(ax, ay, avatarSize, avatarSize);
            QPainterPath avatarPath;
            avatarPath.addEllipse(ar);
            QLinearGradient gradient(ar.topLeft(), ar.bottomRight());
            gradient.setColorAt(0.0, avatarBg_.lighter(112));
            gradient.setColorAt(1.0, avatarBg_.darker(112));
            p.fillPath(avatarPath, gradient);
            p.setFont(uiFont(11, QFont::DemiBold));
            p.setPen(avatarFg_);
            p.drawText(ar, Qt::AlignCenter, avatarText_);
            if (hasStatus_) {
                const QPointF dot(ar.right() - 3.0, ar.bottom() - 3.0);
                p.setPen(QPen(th.bgContainer, 2.0));
                p.setBrush(statusColor_);
                p.drawEllipse(dot, 4.5, 4.5);
            }

            const int textX = 50;
            int badgeWidth = 0;
            if (!badge_.isEmpty()) {
                const QFont bf = uiFont(9.5, QFont::DemiBold);
                const int tw = QFontMetrics(bf).horizontalAdvance(badge_);
                badgeWidth = qMax(18, tw + 12) + 8;
                const QRectF pill(width() - 12 - badgeWidth + 4, (h - 18) / 2.0, badgeWidth - 4, 18);
                QColor pillBg = accentBadge_ ? th.violet : th.alpha(th.textPrimary, 0.10);
                if (accentBadge_) pillBg.setAlpha(40);
                p.setPen(Qt::NoPen);
                p.setBrush(pillBg);
                p.drawRoundedRect(pill, 9, 9);
                p.setFont(bf);
                p.setPen(accentBadge_ ? th.violet : th.textSecondary);
                p.drawText(pill, Qt::AlignCenter, badge_);
            }

            const int titleY = (h / 2) - 2;
            p.setFont(uiFont(13, active_ ? QFont::DemiBold : QFont::Normal));
            p.setPen(active_ ? th.violet : th.textPrimary);
            const QFontMetrics tf(p.font());
            const int avail = qMax(40, width() - textX - 12 - badgeWidth);
            p.drawText(QRect(textX, titleY - 9, avail, 18), Qt::AlignVCenter | Qt::AlignLeft,
                       tf.elidedText(title_, Qt::ElideRight, avail));

            p.setFont(uiFont(11));
            p.setPen(active_ ? th.textSecondary : th.textMuted);
            const QFontMetrics sf(p.font());
            p.drawText(QRect(textX, titleY + 9, avail, 16), Qt::AlignVCenter | Qt::AlignLeft,
                       sf.elidedText(subtitle_, Qt::ElideRight, avail));
            return;
        }

        if (kind_ == Kind::Channel) {
            p.setFont(uiFont(15, QFont::DemiBold));
            p.setPen(active_ ? th.violet : th.textMuted);
            p.drawText(QRect(12, 0, 18, h), Qt::AlignCenter, glyph_);

            int badgeWidth = 0;
            if (!badge_.isEmpty()) {
                const QFont bf = uiFont(9.5, QFont::DemiBold);
                const int tw = QFontMetrics(bf).horizontalAdvance(badge_);
                badgeWidth = qMax(20, tw + 12) + 8;
                const QRectF pill(width() - 12 - badgeWidth + 4, (h - 18) / 2.0, badgeWidth - 4, 18);
                QColor pillBg = accentBadge_ ? th.violet : th.alpha(th.textPrimary, 0.09);
                if (accentBadge_) pillBg.setAlpha(44);
                p.setPen(Qt::NoPen);
                p.setBrush(pillBg);
                p.drawRoundedRect(pill, 9, 9);
                p.setFont(bf);
                p.setPen(accentBadge_ ? th.violet : th.textSecondary);
                p.drawText(pill, Qt::AlignCenter, badge_);
            }

            p.setFont(uiFont(13, active_ ? QFont::DemiBold : QFont::Normal));
            p.setPen(active_ ? th.violet : th.textPrimary);
            const QFontMetrics tf(p.font());
            const int avail = qMax(40, width() - 36 - 12 - badgeWidth);
            p.drawText(QRect(34, 0, avail, h), Qt::AlignVCenter | Qt::AlignLeft,
                       tf.elidedText(title_, Qt::ElideRight, avail));
            return;
        }

        p.setFont(uiFont(13));
        p.setPen(th.textMuted);
        p.drawText(QRect(12, 0, 18, h), Qt::AlignCenter, glyph_);
        p.setFont(uiFont(12.5, QFont::Normal));
        p.setPen(th.textSecondary);
        const QFontMetrics af(p.font());
        p.drawText(QRect(34, 0, qMax(40, width() - 46), h), Qt::AlignVCenter | Qt::AlignLeft,
                   af.elidedText(title_, Qt::ElideRight, qMax(40, width() - 46)));
    }

private:
    Kind kind_ = Kind::Channel;
    QString id_;
    QString title_;
    QString subtitle_;
    QString badge_;
    QString glyph_;
    QString avatarText_;
    QColor avatarBg_;
    QColor avatarFg_;
    QColor statusColor_;
    bool active_ = false;
    bool accentBadge_ = false;
    bool hasStatus_ = false;
};

class TeamComposerEdit : public QPlainTextEdit {
public:
    std::function<void()> onSubmit;

    explicit TeamComposerEdit(QWidget* parent = nullptr) : QPlainTextEdit(parent)
    {
        setFrameShape(QFrame::NoFrame);
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setTabChangesFocus(true);
        setMinimumHeight(38);
        setMaximumHeight(96);
        setFixedHeight(38);
        QObject::connect(this, &QPlainTextEdit::textChanged, this, [this] {
            const int lines = qBound(1, document()->blockCount(), 4);
            setFixedHeight(qBound(38, 20 + lines * fontMetrics().lineSpacing(), 96));
        });
    }

protected:
    void keyPressEvent(QKeyEvent* event) override
    {
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
            && !(event->modifiers() & Qt::ShiftModifier)) {
            if (onSubmit) onSubmit();
            event->accept();
            return;
        }
        QPlainTextEdit::keyPressEvent(event);
    }
};



namespace {

struct ChatMessage {
    enum class Type { User, Bot, Ticket, Activity, Note, GenUi };
    Type type = Type::Bot;
    QString id;
    QString sender;
    QString badge;
    QString timeText;
    QString body;
    QString roleId;
    QString avatarGlyph;
    QString noteKind;
    QString noteEvidence;
    QString noteNext;
    QString noteTaskId;
    QString eventId;
    QString replyToId;
    QString replyToSender;
    QString replyTargetRoleId;
    QString targetRoleId;
    GenUiSpec genUi;
    Ticket ticket;
    qint64 timestamp = 0;
    bool compact = false;
    bool streaming = false;
};

struct FeedCallbacks {
    std::function<void(const QString&)> openTicket;
    std::function<void(const QString&)> retryTicket;
    std::function<void(const QString&, const QString&, const QString&)> replyTo;
    std::function<void(const QString&, const QString&)> genUiAction;
};

QString messageSearchText(const ChatMessage& m)
{
    QString hay = m.sender + QLatin1Char(' ') + m.badge + QLatin1Char(' ') + m.body + QLatin1Char(' ')
                  + m.noteKind + QLatin1Char(' ') + m.noteTaskId;
    if (m.type == ChatMessage::Type::GenUi) {
        hay += QLatin1Char(' ') + m.genUi.title + QLatin1Char(' ') + m.genUi.subtitle + QLatin1Char(' ')
               + m.genUi.body;
        for (const GenUiItem& item : m.genUi.items)
            hay += QLatin1Char(' ') + item.title + QLatin1Char(' ') + item.subtitle + QLatin1Char(' ')
                   + item.value + QLatin1Char(' ') + item.status + QLatin1Char(' ') + item.detail;
        for (const QStringList& row : m.genUi.rows) hay += QLatin1Char(' ') + row.join(QLatin1Char(' '));
    }
    if (m.type == ChatMessage::Type::Ticket) {
        hay += QLatin1Char(' ') + m.ticket.id + QLatin1Char(' ') + m.ticket.title + QLatin1Char(' ')
               + m.ticket.owner + QLatin1Char(' ') + m.ticket.activity + QLatin1Char(' ')
               + m.ticket.goal + QLatin1Char(' ') + ticketStatusText(m.ticket.status);
    }
    return hay;
}

QVector<ChatMessage> collectMessages(TeamRunner* runner, const QString& channel, const QString& search)
{
    QVector<ChatMessage> out;
    if (!runner || !runner->hasProject()) return out;
    const TeamProject& project = runner->project();
    const QVector<Role> roles = sortedRoles(runner->roles());
    const Role* pmRole = findRoleById(roles, QStringLiteral("pm"));
    const QString pmName = pmRole ? pmRole->name : QStringLiteral("Project Manager");
    const QString pmPrompt = pmRole ? pmRole->prompt : QString();

    if (channel == QStringLiteral("general")) {
        bool promptShown = false;
        if (!project.prompt.trimmed().isEmpty()) {
            ChatMessage m;
            m.type = ChatMessage::Type::User;
            m.id = QStringLiteral("project-prompt");
            m.sender = QStringLiteral("You");
            m.badge = QStringLiteral("YOU");
            m.timeText = project.startedAt.isValid() ? project.startedAt.toString(QStringLiteral("HH:mm")) : QString();
            m.body = truncateChatText(project.prompt, 4000);
            m.avatarGlyph = QStringLiteral("Y");
            m.timestamp = project.startedAt.isValid() ? project.startedAt.toMSecsSinceEpoch() : 0;
            out.append(m);
            promptShown = true;
        }

        const lazycoder::Session* pmSession = runner->roleSession(QStringLiteral("pm"));
        const int pmMessageCount = pmSession ? pmSession->messages.size() : 0;
        QVector<ChatMessage> timeline;
        QSet<QString> genUiEventSigs;
        QSet<QString> userEventTexts;
        for (const TeamChatEvent& e : project.chatEvents) {
            if (e.kind == QStringLiteral("user")) userEventTexts.insert(e.text.trimmed());
            if (e.kind == QStringLiteral("genui"))
                genUiEventSigs.insert(QString::fromUtf8(QJsonDocument(e.data).toJson(QJsonDocument::Compact)));
        }
        const auto badgeForRole = [&](const QString& roleId) {
            if (const Role* role = findRoleById(roles, roleId)) return roleKindShort(role->kind);
            return QStringLiteral("BOT");
        };
        const auto eventSenderName = [&](const QString& eventId) -> QString {
            if (eventId.isEmpty()) return QString();
            for (const TeamChatEvent& e : project.chatEvents)
                if (e.id == eventId) return e.senderName;
            return QString();
        };
        const auto appendGenUi = [&](QVector<ChatMessage>& target, const GenUiSpec& spec,
                                     const QString& id, const QString& senderName,
                                     const QString& roleId, const QString& eventId,
                                     qint64 timestamp, bool compact) {
            const QString sig = QString::fromUtf8(QJsonDocument(genUiSpecToJson(spec)).toJson(QJsonDocument::Compact));
            if (genUiEventSigs.contains(sig)) return;
            genUiEventSigs.insert(sig);
            ChatMessage g;
            g.type = ChatMessage::Type::GenUi;
            g.id = id;
            g.sender = senderName;
            g.badge = badgeForRole(roleId);
            g.roleId = roleId;
            g.eventId = eventId;
            g.replyTargetRoleId = roleId;
            g.timestamp = timestamp;
            g.timeText = timeFromMs(timestamp);
            g.genUi = spec;
            g.body = spec.title;
            g.compact = compact;
            target.append(g);
        };

        if (pmSession) {
            for (const lazycoder::Message& message : pmSession->messages) {
                if (message.role == QStringLiteral("user")) {
                    QString text = stripPromptPrefix(message.content, pmPrompt);
                    if (text.isEmpty()) continue;
                    if (promptShown && text == project.prompt.trimmed()) continue;
                    if (userEventTexts.contains(text)) continue;
                    ChatMessage m;
                    m.type = ChatMessage::Type::User;
                    m.id = QStringLiteral("pm-msg-") + message.id;
                    m.eventId = message.id;
                    m.sender = QStringLiteral("You");
                    m.badge = QStringLiteral("YOU");
                    m.timeText = timeFromMs(message.createdAt);
                    m.body = truncateChatText(text, 4000);
                    m.avatarGlyph = QStringLiteral("Y");
                    m.timestamp = message.createdAt;
                    timeline.append(m);
                } else if (message.role == QStringLiteral("assistant")) {
                    const QString text = message.content.trimmed();
                    if (text.isEmpty()) continue;
                    QString cleaned;
                    const QVector<GenUiSpec> specs = parseGenUiFromText(text, &cleaned);
                    if (!cleaned.trimmed().isEmpty()) {
                        ChatMessage m;
                        m.type = ChatMessage::Type::Bot;
                        m.id = QStringLiteral("pm-msg-") + message.id;
                        m.eventId = message.id;
                        m.sender = pmName;
                        m.badge = QStringLiteral("PM");
                        m.roleId = QStringLiteral("pm");
                        m.replyTargetRoleId = QStringLiteral("pm");
                        m.timeText = timeFromMs(message.createdAt);
                        m.body = truncateChatText(cleaned.trimmed(), 6000);
                        m.timestamp = message.createdAt;
                        timeline.append(m);
                    }
                    for (int i = 0; i < specs.size(); ++i)
                        appendGenUi(timeline, specs.at(i),
                                    QStringLiteral("genui-inline-%1-%2").arg(message.id).arg(i),
                                    pmName, QStringLiteral("pm"), message.id, message.createdAt, false);
                } else if (message.role == QStringLiteral("system")) {
                    const QString text = message.content.trimmed();
                    if (text.isEmpty()) continue;
                    ChatMessage m;
                    m.type = ChatMessage::Type::Bot;
                    m.compact = true;
                    m.id = QStringLiteral("pm-sys-") + message.id;
                    m.eventId = message.id;
                    m.sender = pmName;
                    m.badge = QStringLiteral("PM");
                    m.roleId = QStringLiteral("pm");
                    m.replyTargetRoleId = QStringLiteral("pm");
                    m.timeText = timeFromMs(message.createdAt);
                    m.body = truncateChatText(text, 1000);
                    m.timestamp = message.createdAt;
                    timeline.append(m);
                }
            }
        }

        for (const TeamChatEvent& e : project.chatEvents) {
            if (e.kind == QStringLiteral("genui")) {
                const GenUiSpec spec = parseGenUiSpec(e.data);
                if (!spec.valid) continue;
                ChatMessage m;
                m.type = ChatMessage::Type::GenUi;
                m.id = QStringLiteral("genui-") + e.id;
                m.sender = e.senderName;
                m.badge = badgeForRole(e.senderRoleId);
                m.roleId = e.senderRoleId;
                m.eventId = e.id;
                m.replyTargetRoleId = e.senderRoleId;
                m.targetRoleId = e.targetRoleId;
                m.timestamp = e.timestamp;
                m.timeText = timeFromMs(e.timestamp);
                m.genUi = spec;
                m.body = spec.title;
                m.compact = true;
                timeline.append(m);
            } else if (e.kind == QStringLiteral("user")) {
                ChatMessage m;
                m.type = ChatMessage::Type::User;
                m.id = QStringLiteral("event-") + e.id;
                m.eventId = e.id;
                m.sender = QStringLiteral("You");
                m.badge = QStringLiteral("YOU");
                m.avatarGlyph = QStringLiteral("Y");
                m.timeText = timeFromMs(e.timestamp);
                m.timestamp = e.timestamp;
                m.body = truncateChatText(e.text, 4000);
                m.targetRoleId = e.targetRoleId;
                m.replyToId = e.replyToId;
                m.replyToSender = e.data.value(QStringLiteral("replyToName")).toString();
                if (m.replyToSender.isEmpty()) m.replyToSender = eventSenderName(e.replyToId);
                timeline.append(m);
            } else if (e.kind == QStringLiteral("bot")) {
                QString cleaned;
                const QVector<GenUiSpec> specs = parseGenUiFromText(e.text, &cleaned);
                const QString text = cleaned.trimmed();
                if (!text.isEmpty()) {
                    ChatMessage m;
                    m.type = ChatMessage::Type::Bot;
                    m.id = QStringLiteral("event-") + e.id;
                    m.eventId = e.id;
                    m.sender = e.senderName;
                    m.badge = badgeForRole(e.senderRoleId);
                    m.roleId = e.senderRoleId;
                    m.replyTargetRoleId = e.senderRoleId;
                    m.targetRoleId = e.targetRoleId;
                    m.replyToId = e.replyToId;
                    m.replyToSender = eventSenderName(e.replyToId);
                    m.timeText = timeFromMs(e.timestamp);
                    m.timestamp = e.timestamp;
                    m.body = truncateChatText(text, 6000);
                    timeline.append(m);
                }
                for (int i = 0; i < specs.size(); ++i)
                    appendGenUi(timeline, specs.at(i),
                                QStringLiteral("genui-inline-%1-%2").arg(e.id).arg(i),
                                e.senderName, e.senderRoleId, e.id, e.timestamp, true);
            } else if (e.kind == QStringLiteral("bot-created")) {
                ChatMessage m;
                m.type = ChatMessage::Type::Bot;
                m.compact = true;
                m.id = QStringLiteral("event-") + e.id;
                m.eventId = e.id;
                m.sender = e.senderName;
                m.badge = badgeForRole(e.senderRoleId);
                m.roleId = e.senderRoleId;
                m.replyTargetRoleId = e.targetRoleId.isEmpty() ? e.senderRoleId : e.targetRoleId;
                m.targetRoleId = e.targetRoleId;
                m.timeText = timeFromMs(e.timestamp);
                m.timestamp = e.timestamp;
                m.body = truncateChatText(e.text, 1000);
                timeline.append(m);
            } else {
                ChatMessage m;
                m.type = ChatMessage::Type::Bot;
                m.compact = true;
                m.id = QStringLiteral("event-") + e.id;
                m.eventId = e.id;
                m.sender = e.senderName;
                m.badge = findRoleById(roles, e.senderRoleId) ? badgeForRole(e.senderRoleId) : QStringLiteral("SYSTEM");
                m.roleId = e.senderRoleId;
                m.replyTargetRoleId = findRoleById(roles, e.senderRoleId) ? e.senderRoleId : QString();
                m.targetRoleId = e.targetRoleId;
                m.timeText = timeFromMs(e.timestamp);
                m.timestamp = e.timestamp;
                m.body = truncateChatText(e.text, 2000);
                timeline.append(m);
            }
        }
        std::stable_sort(timeline.begin(), timeline.end(), [](const ChatMessage& a, const ChatMessage& b) {
            return a.timestamp < b.timestamp;
        });
        for (const ChatMessage& m : timeline) out.append(m);

        for (const QString& raw : runner->extraLog(QStringLiteral("pm"))) {
            const QString line = raw.trimmed();
            if (line.isEmpty()) continue;
            ChatMessage m;
            m.id = QStringLiteral("pm-extra-") + QString::number(out.size());
            m.roleId = QStringLiteral("pm");
            if (line.startsWith(QStringLiteral("You: "))) {
                m.type = ChatMessage::Type::User;
                m.sender = QStringLiteral("You");
                m.badge = QStringLiteral("YOU");
                m.avatarGlyph = QStringLiteral("Y");
                m.body = truncateChatText(line.mid(5), 4000);
            } else {
                m.type = ChatMessage::Type::Bot;
                m.compact = true;
                m.sender = pmName;
                m.badge = QStringLiteral("PM");
                m.replyTargetRoleId = QStringLiteral("pm");
                m.body = truncateChatText(line.startsWith(QStringLiteral("→ ")) ? line.mid(2) : line, 1000);
            }
            out.append(m);
        }

        if (pmMessageCount == 0 && project.chatEvents.isEmpty()) {
            ChatMessage welcome;
            welcome.type = ChatMessage::Type::Bot;
            welcome.id = QStringLiteral("pm-welcome");
            welcome.sender = pmName;
            welcome.badge = QStringLiteral("PM");
            welcome.roleId = QStringLiteral("pm");
            welcome.replyTargetRoleId = QStringLiteral("pm");
            welcome.body = QStringLiteral(
                "Welcome to %1. I'm your Project Manager — ask me for status, add or reprioritize work, "
                "or @mention any bot or reply to a bot message to talk to it directly.")
                .arg(project.name);
            out.append(welcome);
        }

        if (runner->roleRunning(QStringLiteral("pm"))) {
            const QString stream = runner->streamingText(QStringLiteral("pm")).trimmed();
            ChatMessage m;
            m.type = ChatMessage::Type::Bot;
            m.id = QStringLiteral("pm-live");
            m.eventId = QStringLiteral("pm-live");
            m.sender = pmName;
            m.badge = QStringLiteral("PM");
            m.roleId = QStringLiteral("pm");
            m.replyTargetRoleId = QStringLiteral("pm");
            m.streaming = true;
            m.timeText = timeFromMs(QDateTime::currentMSecsSinceEpoch());
            m.body = stream.isEmpty() ? QStringLiteral("Thinking…") : truncateChatText(stream, 6000);
            out.append(m);
        }
    } else if (channel == QStringLiteral("projects")) {
        QVector<TeamProject> all = runner->projects();
        const QString currentId = runner->hasProject() ? runner->project().id : QString();
        bool foundCurrent = false;
        for (TeamProject& p : all) {
            if (!currentId.isEmpty() && p.id == currentId) {
                p = runner->project();
                foundCurrent = true;
            }
        }
        if (runner->hasProject() && !foundCurrent) all.prepend(runner->project());
        if (all.isEmpty()) {
            ChatMessage m;
            m.type = ChatMessage::Type::Bot;
            m.compact = true;
            m.id = QStringLiteral("projects-empty");
            m.sender = QStringLiteral("LazyCoder Team");
            m.badge = QStringLiteral("TEAM");
            m.avatarGlyph = QStringLiteral("✦");
            m.body = QStringLiteral("No workspaces yet — create one to start tracking projects with generative UI.");
            out.append(m);
        } else {
            ChatMessage card;
            card.type = ChatMessage::Type::GenUi;
            card.id = QStringLiteral("projects-status");
            card.sender = QStringLiteral("LazyCoder Team");
            card.badge = QStringLiteral("PROJECTS");
            card.avatarGlyph = QStringLiteral("✦");
            card.genUi = genUiProjectsSpec(all, currentId);
            card.body = card.genUi.title;
            out.append(card);
        }
    } else if (channel == QStringLiteral("tickets")) {
        const QVector<Ticket>& tickets = runner->tickets();
        if (tickets.isEmpty()) {
            ChatMessage m;
            m.type = ChatMessage::Type::Bot;
            m.id = QStringLiteral("tickets-empty");
            m.sender = QStringLiteral("LazyCoder Team");
            m.badge = QStringLiteral("TEAM");
            m.avatarGlyph = QStringLiteral("✦");
            m.body = runner->planning()
                ? QStringLiteral("The tech lead is planning — tickets will appear here as soon as the plan lands.")
                : QStringLiteral("No tickets yet — make a plan with the tech lead to get the team started.");
            out.append(m);
        } else {
            int done = 0, working = 0, review = 0, blocked = 0;
            for (const Ticket& t : tickets) {
                switch (t.status) {
                case TicketStatus::Done: ++done; break;
                case TicketStatus::Working: ++working; break;
                case TicketStatus::Review: ++review; break;
                case TicketStatus::Blocked:
                case TicketStatus::Failed: ++blocked; break;
                default: break;
                }
            }
            QStringList parts;
            parts << QStringLiteral("%1 of %2 done").arg(done).arg(tickets.size());
            if (working) parts << QStringLiteral("%1 working").arg(working);
            if (review) parts << QStringLiteral("%1 in review").arg(review);
            if (blocked) parts << QStringLiteral("%1 blocked").arg(blocked);
            ChatMessage summary;
            summary.type = ChatMessage::Type::Bot;
            summary.compact = true;
            summary.id = QStringLiteral("tickets-summary");
            summary.sender = QStringLiteral("LazyCoder Team");
            summary.badge = QStringLiteral("TEAM");
            summary.avatarGlyph = QStringLiteral("✦");
            summary.body = parts.join(QStringLiteral(" · "));
            out.append(summary);

            ChatMessage board;
            board.type = ChatMessage::Type::GenUi;
            board.id = QStringLiteral("tickets-board");
            board.sender = QStringLiteral("LazyCoder Team");
            board.badge = QStringLiteral("GENUI");
            board.avatarGlyph = QStringLiteral("✦");
            board.genUi = genUiBoardSpec(tickets, project.name + QStringLiteral(" — live board"));
            board.body = board.genUi.title;
            out.append(board);

            QVector<Ticket> sorted = tickets;
            const auto rank = [](TicketStatus s) {
                switch (s) {
                case TicketStatus::Working: return 0;
                case TicketStatus::Review: return 1;
                case TicketStatus::Blocked: return 2;
                case TicketStatus::Failed: return 3;
                case TicketStatus::Waiting: return 4;
                case TicketStatus::Done: return 5;
                }
                return 4;
            };
            std::stable_sort(sorted.begin(), sorted.end(), [&rank](const Ticket& a, const Ticket& b) {
                const int ra = rank(a.status), rb = rank(b.status);
                if (ra != rb) return ra < rb;
                if (a.updatedAt.isValid() && b.updatedAt.isValid() && a.updatedAt != b.updatedAt)
                    return a.updatedAt > b.updatedAt;
                return a.id < b.id;
            });
            for (const Ticket& t : sorted) {
                const Role* owner = findRoleById(roles, t.roleId);
                ChatMessage m;
                m.type = ChatMessage::Type::Ticket;
                m.id = QStringLiteral("ticket-") + t.id;
                m.sender = owner ? owner->name : (t.owner.isEmpty() ? QStringLiteral("Team") : t.owner);
                m.badge = QStringLiteral("TICKET");
                m.roleId = t.roleId;
                m.timeText = t.updatedAt.isValid() ? t.updatedAt.toString(QStringLiteral("HH:mm")) : QString();
                m.timestamp = t.updatedAt.isValid() ? t.updatedAt.toMSecsSinceEpoch() : 0;
                m.ticket = t;
                m.body = t.title;
                out.append(m);
            }
        }
    } else if (channel == QStringLiteral("activity")) {
        const QStringList feed = runner->activityFeed();
        if (feed.isEmpty()) {
            ChatMessage m;
            m.type = ChatMessage::Type::Bot;
            m.compact = true;
            m.id = QStringLiteral("activity-empty");
            m.sender = QStringLiteral("LazyCoder Team");
            m.badge = QStringLiteral("TEAM");
            m.avatarGlyph = QStringLiteral("✦");
            m.body = QStringLiteral("No activity yet — hand-offs, reviews and state changes will appear here as the team works.");
            out.append(m);
        } else {
            const int start = qMax(0, feed.size() - 120);
            QVector<Role> byLength = roles;
            std::stable_sort(byLength.begin(), byLength.end(), [](const Role& a, const Role& b) {
                return a.name.size() > b.name.size();
            });
            for (int i = start; i < feed.size(); ++i) {
                QString body = feed.at(i).trimmed();
                if (body.isEmpty()) continue;
                QString time;
                if (body.size() >= 8 && body.at(2) == QLatin1Char(':') && body.at(5) == QLatin1Char(':')) {
                    time = body.left(5);
                    int sep = 8;
                    while (sep < body.size() && body.at(sep).isSpace()) ++sep;
                    body = body.mid(sep).trimmed();
                }
                ChatMessage m;
                m.type = ChatMessage::Type::Activity;
                m.compact = true;
                m.id = QStringLiteral("activity-%1").arg(i);
                m.timeText = time;
                m.body = truncateChatText(body, 2000);
                m.avatarGlyph = QStringLiteral("✦");
                if (body.startsWith(QStringLiteral("You:"), Qt::CaseInsensitive)
                    || body.startsWith(QStringLiteral("You "), Qt::CaseInsensitive)) {
                    m.sender = QStringLiteral("You");
                    m.badge = QStringLiteral("YOU");
                    m.avatarGlyph = QStringLiteral("Y");
                    if (body.startsWith(QStringLiteral("You:"), Qt::CaseInsensitive))
                        m.body = body.mid(4).trimmed();
                } else {
                    const Role* matched = nullptr;
                    QString matchedPrefix;
                    for (const Role& role : byLength) {
                        if (body.startsWith(role.name, Qt::CaseInsensitive)) {
                            matched = &role;
                            matchedPrefix = body.left(role.name.size());
                            break;
                        }
                    }
                    if (!matched && pmRole) {
                        if (body.startsWith(QStringLiteral("PM:"), Qt::CaseInsensitive)
                            || body.startsWith(QStringLiteral("PM "), Qt::CaseInsensitive)) {
                            matched = pmRole;
                            matchedPrefix = body.left(2);
                        }
                    }
                    if (matched) {
                        m.sender = matched->name;
                        m.badge = roleKindShort(matched->kind);
                        m.roleId = matched->id;
                        m.avatarGlyph.clear();
                        QString rest = body.mid(matchedPrefix.size());
                        if (rest.startsWith(QLatin1Char(':'))) rest = rest.mid(1);
                        rest = rest.trimmed();
                        if (!rest.isEmpty()) m.body = truncateChatText(rest, 2000);
                    } else {
                        m.sender = QStringLiteral("LazyCoder Team");
                        m.badge = QStringLiteral("TEAM");
                    }
                }
                out.append(m);
            }
        }
    } else if (channel == QStringLiteral("context")) {
        int done = 0, working = 0, review = 0, blocked = 0;
        for (const Ticket& t : runner->tickets()) {
            switch (t.status) {
            case TicketStatus::Done: ++done; break;
            case TicketStatus::Working: ++working; break;
            case TicketStatus::Review: ++review; break;
            case TicketStatus::Blocked:
            case TicketStatus::Failed: ++blocked; break;
            default: break;
            }
        }
        QStringList parts;
        parts << QStringLiteral("%1 of %2 tickets done").arg(done).arg(runner->tickets().size());
        if (working) parts << QStringLiteral("%1 working").arg(working);
        if (review) parts << QStringLiteral("%1 in review").arg(review);
        if (blocked) parts << QStringLiteral("%1 blocked").arg(blocked);
        if (runner->paused()) parts << QStringLiteral("paused");
        if (!runner->stopReason().isEmpty())
            parts << QStringLiteral("needs you: ") + runner->stopReason().left(140);
        else if (!runner->waitingReason().isEmpty())
            parts << QStringLiteral("waiting on: ") + runner->waitingReason().left(140);
        ChatMessage report;
        report.type = ChatMessage::Type::Bot;
        report.compact = true;
        report.id = QStringLiteral("context-report");
        report.sender = QStringLiteral("LazyCoder Team");
        report.badge = QStringLiteral("TEAM");
        report.avatarGlyph = QStringLiteral("✦");
        report.body = parts.join(QStringLiteral(" · "));
        out.append(report);

        const QString goal = project.goal.trimmed().isEmpty() ? project.prompt.trimmed() : project.goal.trimmed();
        if (!goal.isEmpty()) {
            ChatMessage brief;
            brief.type = ChatMessage::Type::Note;
            brief.id = QStringLiteral("context-goal");
            brief.sender = QStringLiteral("Project brief");
            brief.badge = QStringLiteral("PINNED");
            brief.avatarGlyph = QStringLiteral("▤");
            brief.noteKind = QStringLiteral("goal");
            brief.body = truncateChatText(goal, 1500);
            if (!project.prompt.trimmed().isEmpty() && project.prompt.trimmed() != goal)
                brief.noteEvidence = truncateChatText(project.prompt, 600);
            out.append(brief);
        }

        const QStringList checks = !project.lockedChecks.isEmpty() ? project.lockedChecks
                                                                   : project.acceptanceChecks;
        {
            ChatMessage checksMsg;
            checksMsg.type = ChatMessage::Type::Note;
            checksMsg.id = QStringLiteral("context-checks");
            checksMsg.sender = QStringLiteral("Acceptance checks");
            checksMsg.badge = QStringLiteral("PINNED");
            checksMsg.avatarGlyph = QStringLiteral("✓");
            checksMsg.noteKind = QStringLiteral("checks");
            checksMsg.body = checks.isEmpty() ? QStringLiteral("No acceptance checks defined yet.")
                                              : truncateChatText(checks.join(QStringLiteral("\n")), 1500);
            if (!checks.isEmpty()) {
                checksMsg.noteEvidence = project.checksApproved
                    ? QStringLiteral("Approved · locked on every iteration")
                    : QStringLiteral("Not approved yet");
            }
            if (!project.checkResults.isEmpty()) {
                const QString last = project.checkResults.last().trimmed();
                if (!last.isEmpty())
                    checksMsg.noteNext = truncateChatText(last, 500);
            }
            out.append(checksMsg);
        }

        const QString notesPath = project.folder + QStringLiteral("/.lazycoder/team/notes.jsonl");
        lazycoder::team::LocalBackend backend(notesPath);
        const QVector<lazycoder::team::Note> notes = backend.allNotes();
        if (notes.isEmpty()) {
            ChatMessage empty;
            empty.type = ChatMessage::Type::Bot;
            empty.compact = true;
            empty.id = QStringLiteral("context-notes-empty");
            empty.sender = QStringLiteral("LazyCoder Team");
            empty.badge = QStringLiteral("TEAM");
            empty.avatarGlyph = QStringLiteral("✦");
            empty.body = QStringLiteral(
                "No shared notes yet — decisions, interfaces and gotchas will appear here as roles share them.");
            out.append(empty);
        } else {
            const int start = qMax(0, notes.size() - 60);
            for (int i = start; i < notes.size(); ++i) {
                const lazycoder::team::Note& note = notes.at(i);
                const Role* role = findRoleByAny(roles, note.role);
                ChatMessage m;
                m.type = ChatMessage::Type::Note;
                m.id = QStringLiteral("note-") + (note.id.isEmpty() ? QString::number(i) : note.id);
                m.sender = role ? role->name
                                : (note.role.trimmed().isEmpty() ? QStringLiteral("Team") : note.role.trimmed());
                m.badge = role ? roleKindShort(role->kind) : QStringLiteral("NOTE");
                m.roleId = role ? role->id : QString();
                m.avatarGlyph = role ? QString() : QStringLiteral("✦");
                m.noteKind = note.kind;
                m.noteTaskId = note.taskId;
                m.body = truncateChatText(note.summary, 1200);
                m.noteEvidence = truncateChatText(note.evidence, 500);
                m.noteNext = truncateChatText(note.next, 400);
                out.append(m);
            }
        }
    }

    const QString needle = search.trimmed();
    if (!needle.isEmpty()) {
        QVector<ChatMessage> filtered;
        filtered.reserve(out.size());
        for (const ChatMessage& m : out) {
            if (messageSearchText(m).contains(needle, Qt::CaseInsensitive))
                filtered.append(m);
        }
        out = filtered;
    }
    return out;
}

QString avatarGlyphFor(const ChatMessage& m)
{
    if (!m.roleId.isEmpty()) return initialsForName(m.sender);
    if (!m.avatarGlyph.isEmpty()) return m.avatarGlyph;
    if (m.type == ChatMessage::Type::User || m.sender == QStringLiteral("You"))
        return QStringLiteral("Y");
    return initialsForName(m.sender);
}

QColor avatarColorFor(const ChatMessage& m, const QVector<Role>& roles)
{
    if (m.type == ChatMessage::Type::User || m.sender == QStringLiteral("You"))
        return userAccent();
    if (!m.roleId.isEmpty()) {
        if (const Role* role = findRoleById(roles, m.roleId))
            return roleAccentFor(*role);
    }
    if (m.avatarGlyph == QStringLiteral("▤") || m.avatarGlyph == QStringLiteral("✓"))
        return QColor(QStringLiteral("#b45309"));
    return botAccent(ThemeManager::instance().theme());
}

QWidget* buildChannelIntro(QWidget* parent, const QString& channel)
{
    QString title, desc;
    if (channel == QStringLiteral("projects")) {
        title = QStringLiteral("# projects");
        desc = QStringLiteral("Every workspace with live generative-UI status — switch, inspect or start a new one.");
    } else if (channel == QStringLiteral("tickets")) {
        title = QStringLiteral("# tickets");
        desc = QStringLiteral("The live board as generative UI inside chat — owner, checks, review state and retry actions.");
    } else if (channel == QStringLiteral("activity")) {
        title = QStringLiteral("# activity");
        desc = QStringLiteral("Hand-offs, reviews, iterations and system events as they happen.");
    } else if (channel == QStringLiteral("context")) {
        title = QStringLiteral("# shared-context");
        desc = QStringLiteral("Decisions, interfaces, gotchas and acceptance checks shared with every role.");
    } else {
        title = QStringLiteral("# general");
        desc = QStringLiteral("Talk to any bot with @mentions or replies — bots share compact context and render UI cards here.");
    }
    const Theme& th = ThemeManager::instance().theme();
    auto* widget = new QWidget(parent);
    widget->setObjectName(QStringLiteral("chatChannelIntro"));
    auto* h = new QHBoxLayout(widget);
    h->setContentsMargins(8, 6, 8, 10);
    h->setSpacing(14);
    auto* avatar = new TeamAvatar(QStringLiteral("#"), th.bgContainer, th.textPrimary, 52, true, widget);
    h->addWidget(avatar, 0, Qt::AlignTop);
    auto* v = new QVBoxLayout;
    v->setContentsMargins(0, 2, 0, 0);
    v->setSpacing(4);
    auto* titleLabel = new QLabel(title, widget);
    titleLabel->setObjectName(QStringLiteral("chatChannelIntroTitle"));
    auto* descLabel = new QLabel(desc, widget);
    descLabel->setObjectName(QStringLiteral("chatChannelIntroDesc"));
    descLabel->setWordWrap(true);
    v->addWidget(titleLabel);
    v->addWidget(descLabel);
    h->addLayout(v, 1);
    return widget;
}

QWidget* buildDateDivider(QWidget* parent, const QString& text)
{
    auto* row = new QWidget(parent);
    row->setObjectName(QStringLiteral("chatDateDivider"));
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(8, 8, 8, 8);
    h->setSpacing(10);
    auto* left = new QFrame(row);
    left->setObjectName(QStringLiteral("chatDateLine"));
    left->setFixedHeight(1);
    auto* label = new QLabel(text, row);
    label->setObjectName(QStringLiteral("chatDateLabel"));
    auto* right = new QFrame(row);
    right->setObjectName(QStringLiteral("chatDateLine"));
    right->setFixedHeight(1);
    h->addWidget(left, 1);
    h->addWidget(label);
    h->addWidget(right, 1);
    return row;
}

QPushButton* makeCompactButton(const QString& text, const QString& name, QWidget* parent)
{
    auto* button = new QPushButton(text, parent);
    button->setObjectName(name);
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus);
    return button;
}

QWidget* buildTicketCard(const Ticket& t, const QVector<Role>& roles, const FeedCallbacks& callbacks,
                         QWidget* parent)
{
    auto* card = new QFrame(parent);
    card->setObjectName(QStringLiteral("chatTicketCard"));
    card->setProperty("ticketId", t.id);
    const QString statusText = ticketStatusText(t.status);
    card->setProperty("ticketStatus", statusText);
    auto* v = new QVBoxLayout(card);
    v->setContentsMargins(14, 11, 14, 11);
    v->setSpacing(7);

    auto* top = new QHBoxLayout;
    top->setSpacing(8);
    auto* idLabel = new QLabel(t.id, card);
    idLabel->setObjectName(QStringLiteral("chatTicketId"));
    auto* titleLabel = new QLabel(t.title, card);
    titleLabel->setObjectName(QStringLiteral("chatTicketTitle"));
    titleLabel->setWordWrap(true);
    titleLabel->setTextFormat(Qt::PlainText);
    auto* statusPill = new QLabel(statusText, card);
    statusPill->setObjectName(QStringLiteral("chatStatusPill"));
    statusPill->setProperty("status", statusText);
    top->addWidget(idLabel, 0, Qt::AlignTop);
    top->addWidget(titleLabel, 1, Qt::AlignTop);
    top->addWidget(statusPill, 0, Qt::AlignTop);
    v->addLayout(top);

    if (!t.goal.trimmed().isEmpty() && t.goal.trimmed() != t.title.trimmed()) {
        auto* goal = new QLabel(QStringLiteral("Goal · ") + truncateChatText(t.goal, 320), card);
        goal->setObjectName(QStringLiteral("chatTicketGoal"));
        goal->setWordWrap(true);
        goal->setTextFormat(Qt::PlainText);
        v->addWidget(goal);
    }
    if (!t.activity.trimmed().isEmpty()) {
        auto* activity = new QLabel(truncateChatText(t.activity, 280), card);
        activity->setObjectName(QStringLiteral("chatTicketActivity"));
        activity->setWordWrap(true);
        activity->setTextFormat(Qt::PlainText);
        v->addWidget(activity);
    }
    if ((t.status == TicketStatus::Blocked || t.status == TicketStatus::Failed)
        && !t.blockedReason.trimmed().isEmpty()) {
        auto* blocked = new QLabel(QStringLiteral("⚠ ") + truncateChatText(t.blockedReason, 320), card);
        blocked->setObjectName(QStringLiteral("chatTicketBlocked"));
        blocked->setWordWrap(true);
        blocked->setTextFormat(Qt::PlainText);
        v->addWidget(blocked);
    }
    if (!t.feedback.trimmed().isEmpty()) {
        auto* feedback = new QLabel(QStringLiteral("Review feedback · ") + truncateChatText(t.feedback, 300), card);
        feedback->setObjectName(QStringLiteral("chatTicketMeta"));
        feedback->setWordWrap(true);
        feedback->setTextFormat(Qt::PlainText);
        v->addWidget(feedback);
    }

    auto* meta = new QHBoxLayout;
    meta->setSpacing(12);
    if (!t.check.trimmed().isEmpty()) {
        auto* check = new QLabel(
            QString(t.checkPassed ? QStringLiteral("✓ ") : QStringLiteral("✗ ")) + truncateChatText(t.check, 120),
            card);
        check->setObjectName(QStringLiteral("chatCheckLabel"));
        check->setProperty("passed", t.checkPassed ? QStringLiteral("true") : QStringLiteral("false"));
        check->setTextFormat(Qt::PlainText);
        if (!t.checkOutput.trimmed().isEmpty()) check->setToolTip(t.checkOutput.left(1500));
        meta->addWidget(check, 0);
    }
    QStringList facts;
    if (t.attempts > 0) facts << QStringLiteral("Attempts %1").arg(t.attempts);
    if (!t.reviewerRoleId.isEmpty()) {
        if (const Role* reviewer = findRoleById(roles, t.reviewerRoleId))
            facts << QStringLiteral("Reviewer %1").arg(reviewer->name);
    }
    if (t.nudges > 0) facts << QStringLiteral("Nudges %1").arg(t.nudges);
    if (!facts.isEmpty()) {
        auto* factLabel = new QLabel(facts.join(QStringLiteral(" · ")), card);
        factLabel->setObjectName(QStringLiteral("chatTicketMeta"));
        meta->addWidget(factLabel);
    }
    meta->addStretch(1);
    v->addLayout(meta);

    if (!t.files.isEmpty()) {
        QStringList shown = t.files.mid(0, 4);
        QString filesText = QStringLiteral("Files · ") + shown.join(QStringLiteral(", "));
        if (t.files.size() > shown.size())
            filesText += QStringLiteral(" +%1 more").arg(t.files.size() - shown.size());
        auto* files = new QLabel(filesText, card);
        files->setObjectName(QStringLiteral("chatTicketMeta"));
        files->setWordWrap(true);
        files->setTextFormat(Qt::PlainText);
        files->setToolTip(t.files.join(QStringLiteral("\n")));
        v->addWidget(files);
    }

    auto* actions = new QHBoxLayout;
    actions->setSpacing(8);
    auto* open = makeCompactButton(QStringLiteral("Open on board"), QStringLiteral("chatTicketOpen"), card);
    QObject::connect(open, &QPushButton::clicked, card, [callbacks, id = t.id] {
        if (callbacks.openTicket) callbacks.openTicket(id);
    });
    open->hide();
    actions->addWidget(open);
    if (t.status == TicketStatus::Blocked || t.status == TicketStatus::Failed) {
        auto* retry = makeCompactButton(QStringLiteral("Retry"), QStringLiteral("chatTicketRetry"), card);
        QObject::connect(retry, &QPushButton::clicked, card, [callbacks, id = t.id] {
            if (callbacks.retryTicket) callbacks.retryTicket(id);
        });
        actions->addWidget(retry);
    }
    actions->addStretch(1);
    v->addLayout(actions);
    return card;
}

QWidget* buildNoteCard(const ChatMessage& m, QWidget* parent)
{
    auto* card = new QFrame(parent);
    card->setObjectName(QStringLiteral("chatNoteCard"));
    auto* v = new QVBoxLayout(card);
    v->setContentsMargins(14, 11, 14, 11);
    v->setSpacing(6);

    auto* top = new QHBoxLayout;
    top->setSpacing(8);
    QString kind = m.noteKind.trimmed().toLower();
    if (kind.isEmpty()) kind = QStringLiteral("note");
    auto* kindLabel = new QLabel(kind.toUpper(), card);
    kindLabel->setObjectName(QStringLiteral("chatNoteKind"));
    kindLabel->setProperty("kind", kind);
    top->addWidget(kindLabel);
    if (!m.noteTaskId.trimmed().isEmpty()) {
        auto* task = new QLabel(m.noteTaskId.trimmed(), card);
        task->setObjectName(QStringLiteral("chatNoteTask"));
        top->addWidget(task);
    }
    top->addStretch(1);
    v->addLayout(top);

    auto* body = new QLabel(m.body, card);
    body->setObjectName(QStringLiteral("chatNoteBody"));
    body->setWordWrap(true);
    body->setTextFormat(Qt::PlainText);
    v->addWidget(body);

    if (!m.noteEvidence.trimmed().isEmpty()) {
        auto* evidence = new QLabel(QStringLiteral("Evidence · ") + m.noteEvidence, card);
        evidence->setObjectName(QStringLiteral("chatNoteMeta"));
        evidence->setWordWrap(true);
        evidence->setTextFormat(Qt::PlainText);
        v->addWidget(evidence);
    }
    if (!m.noteNext.trimmed().isEmpty()) {
        auto* next = new QLabel(QStringLiteral("Next · ") + m.noteNext, card);
        next->setObjectName(QStringLiteral("chatNoteMeta"));
        next->setWordWrap(true);
        next->setTextFormat(Qt::PlainText);
        v->addWidget(next);
    }
    return card;
}


QString genUiGlyphForType(const QString& type)
{
    if (type == QStringLiteral("board")) return QStringLiteral("▦");
    if (type == QStringLiteral("project-status")) return QStringLiteral("◈");
    if (type == QStringLiteral("stats")) return QStringLiteral("▥");
    if (type == QStringLiteral("table")) return QStringLiteral("▤");
    if (type == QStringLiteral("timeline")) return QStringLiteral("↕");
    if (type == QStringLiteral("progress")) return QStringLiteral("◐");
    if (type == QStringLiteral("chart")) return QStringLiteral("▁");
    if (type == QStringLiteral("list")) return QStringLiteral("≡");
    return QStringLiteral("✦");
}

QPushButton* makeGenUiActionButton(const GenUiAction& action, const FeedCallbacks& callbacks, QWidget* parent)
{
    const QString label = action.label.isEmpty() ? action.action : action.label;
    if (label.trimmed().isEmpty()) return nullptr;
    auto* button = new QPushButton(label, parent);
    button->setObjectName(QStringLiteral("chatGenUiAction"));
    button->setProperty("genUiAction", action.action);
    button->setProperty("genUiTarget", action.target);
    button->setProperty("tone", action.tone);
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus);
    QObject::connect(button, &QPushButton::clicked, button, [callbacks, action] {
        if (callbacks.genUiAction) callbacks.genUiAction(action.action, action.target);
    });
    return button;
}

double genUiNumericValue(const QString& text, bool* percent = nullptr)
{
    if (percent) *percent = text.contains(QLatin1Char('%'));
    static const QRegularExpression fraction(QStringLiteral("(\\d+(?:\\.\\d+)?)\\s*/\\s*(\\d+(?:\\.\\d+)?)"));
    const QRegularExpressionMatch fm = fraction.match(text);
    if (fm.hasMatch()) {
        const double total = fm.captured(2).toDouble();
        if (total > 0) return 100.0 * fm.captured(1).toDouble() / total;
    }
    static const QRegularExpression number(QStringLiteral("(\\d+(?:\\.\\d+)?)"));
    const QRegularExpressionMatch nm = number.match(text);
    if (nm.hasMatch()) return nm.captured(1).toDouble();
    return -1.0;
}

QWidget* buildGenUiItemWidget(const GenUiItem& item, const GenUiSpec& spec,
                              const QVector<Role>& roles, const FeedCallbacks& callbacks,
                              QWidget* parent, double chartMax = 0.0)
{
    Q_UNUSED(roles);
    auto* card = new QFrame(parent);
    card->setObjectName(QStringLiteral("chatGenUiItem"));
    card->setProperty("genUiStatus", item.status);
    auto* v = new QVBoxLayout(card);
    v->setContentsMargins(11, 9, 11, 9);
    v->setSpacing(5);

    auto* top = new QHBoxLayout;
    top->setSpacing(7);
    if (!item.badge.isEmpty()) {
        auto* badge = new QLabel(item.badge, card);
        badge->setObjectName(QStringLiteral("chatGenUiItemBadge"));
        top->addWidget(badge, 0, Qt::AlignTop);
    }
    auto* title = new QLabel(item.title.isEmpty() ? item.subtitle : item.title, card);
    title->setObjectName(QStringLiteral("chatGenUiItemTitle"));
    title->setWordWrap(true);
    title->setTextFormat(Qt::PlainText);
    top->addWidget(title, 1, Qt::AlignTop);
    if (!item.value.isEmpty() && spec.type != QStringLiteral("progress") && spec.type != QStringLiteral("chart")) {
        auto* value = new QLabel(item.value, card);
        value->setObjectName(QStringLiteral("chatGenUiValue"));
        top->addWidget(value, 0, Qt::AlignTop);
    }
    if (!item.status.isEmpty()) {
        auto* pill = new QLabel(item.status, card);
        pill->setObjectName(QStringLiteral("chatGenUiStatus"));
        pill->setProperty("status", item.status);
        top->addWidget(pill, 0, Qt::AlignTop);
    }
    v->addLayout(top);

    if (!item.subtitle.isEmpty() && item.subtitle != item.title) {
        auto* sub = new QLabel(item.subtitle, card);
        sub->setObjectName(QStringLiteral("chatGenUiItemSubtitle"));
        sub->setWordWrap(true);
        sub->setTextFormat(Qt::PlainText);
        v->addWidget(sub);
    }
    if (!item.detail.isEmpty() && item.detail != item.subtitle && item.detail != item.title) {
        auto* detail = new QLabel(truncateChatText(item.detail, 500), card);
        detail->setObjectName(QStringLiteral("chatGenUiItemDetail"));
        detail->setWordWrap(true);
        detail->setTextFormat(Qt::PlainText);
        v->addWidget(detail);
    }
    if (!item.fields.isEmpty()) {
        QStringList fields;
        for (const auto& field : item.fields) {
            fields << (field.first.isEmpty() ? field.second : field.first + QStringLiteral(": ") + field.second);
        }
        auto* meta = new QLabel(fields.join(QStringLiteral(" · ")), card);
        meta->setObjectName(QStringLiteral("chatGenUiMeta"));
        meta->setWordWrap(true);
        meta->setTextFormat(Qt::PlainText);
        v->addWidget(meta);
    }
    if (spec.type == QStringLiteral("progress") || spec.type == QStringLiteral("chart")) {
        bool percent = false;
        double numeric = genUiNumericValue(item.value, &percent);
        if (numeric >= 0) {
            double pct = numeric;
            if (spec.type == QStringLiteral("chart") && chartMax > 0) pct = 100.0 * numeric / chartMax;
            else if (!percent && spec.type == QStringLiteral("chart")) pct = numeric;
            auto* bar = new QProgressBar(card);
            bar->setObjectName(QStringLiteral("chatGenUiProgress"));
            bar->setTextVisible(false);
            bar->setFixedHeight(7);
            bar->setRange(0, 100);
            bar->setValue(qBound(0, int(pct + 0.5), 100));
            v->addWidget(bar);
        }
        if (!item.value.isEmpty()) {
            auto* value = new QLabel(item.value, card);
            value->setObjectName(QStringLiteral("chatGenUiValue"));
            v->addWidget(value);
        }
    }
    if (!item.actions.isEmpty()) {
        auto* actions = new QHBoxLayout;
        actions->setSpacing(7);
        for (const GenUiAction& action : item.actions) {
            if (QPushButton* button = makeGenUiActionButton(action, callbacks, card))
                actions->addWidget(button);
        }
        actions->addStretch(1);
        v->addLayout(actions);
    }
    return card;
}

QWidget* buildGenUiCard(const GenUiSpec& spec, const QVector<Role>& roles,
                        const FeedCallbacks& callbacks, QWidget* parent)
{
    auto* card = new QFrame(parent);
    card->setObjectName(QStringLiteral("chatGenUiCard"));
    card->setProperty("genUiType", spec.type);
    card->setProperty("genUiTitle", spec.title);
    card->setProperty("tone", spec.tone);
    auto* v = new QVBoxLayout(card);
    v->setContentsMargins(14, 12, 14, 12);
    v->setSpacing(8);

    auto* head = new QHBoxLayout;
    head->setSpacing(8);
    auto* glyph = new QLabel(spec.icon.isEmpty() ? genUiGlyphForType(spec.type) : spec.icon, card);
    glyph->setObjectName(QStringLiteral("chatGenUiGlyph"));
    glyph->setFixedSize(28, 28);
    glyph->setAlignment(Qt::AlignCenter);
    head->addWidget(glyph, 0, Qt::AlignTop);
    auto* titles = new QVBoxLayout;
    titles->setContentsMargins(0, 0, 0, 0);
    titles->setSpacing(1);
    auto* title = new QLabel(spec.title.isEmpty() ? QStringLiteral("Generated UI") : spec.title, card);
    title->setObjectName(QStringLiteral("chatGenUiTitle"));
    title->setWordWrap(true);
    title->setTextFormat(Qt::PlainText);
    titles->addWidget(title);
    if (!spec.subtitle.isEmpty()) {
        auto* sub = new QLabel(spec.subtitle, card);
        sub->setObjectName(QStringLiteral("chatGenUiSubtitle"));
        sub->setWordWrap(true);
        sub->setTextFormat(Qt::PlainText);
        titles->addWidget(sub);
    }
    head->addLayout(titles, 1);
    auto* typeBadge = new QLabel(spec.type.toUpper(), card);
    typeBadge->setObjectName(QStringLiteral("chatGenUiBadge"));
    head->addWidget(typeBadge, 0, Qt::AlignTop);
    v->addLayout(head);

    if (!spec.body.isEmpty()) {
        auto* body = new QLabel(truncateChatText(spec.body, 900), card);
        body->setObjectName(QStringLiteral("chatGenUiBody"));
        body->setWordWrap(true);
        body->setTextFormat(Qt::PlainText);
        v->addWidget(body);
    }

    if (spec.type == QStringLiteral("stats") && !spec.items.isEmpty()) {
        auto* grid = new QGridLayout;
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(8);
        int index = 0;
        for (const GenUiItem& item : spec.items) {
            auto* tile = new QFrame(card);
            tile->setObjectName(QStringLiteral("chatGenUiStat"));
            auto* tv = new QVBoxLayout(tile);
            tv->setContentsMargins(10, 8, 10, 8);
            tv->setSpacing(1);
            auto* value = new QLabel(item.value.isEmpty() ? item.title : item.value, tile);
            value->setObjectName(QStringLiteral("chatGenUiStatValue"));
            auto* label = new QLabel(item.value.isEmpty() ? item.subtitle : item.title, tile);
            label->setObjectName(QStringLiteral("chatGenUiStatLabel"));
            label->setWordWrap(true);
            tv->addWidget(value);
            tv->addWidget(label);
            if (!item.subtitle.isEmpty() && !item.value.isEmpty()) {
                auto* sub = new QLabel(item.subtitle, tile);
                sub->setObjectName(QStringLiteral("chatGenUiStatLabel"));
                sub->setWordWrap(true);
                tv->addWidget(sub);
            }
            grid->addWidget(tile, index / 2, index % 2);
            ++index;
        }
        v->addLayout(grid);
    } else if (spec.type == QStringLiteral("table") && !spec.rows.isEmpty()) {
        auto* grid = new QGridLayout;
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(10);
        grid->setVerticalSpacing(5);
        int rowOffset = 0;
        if (!spec.columns.isEmpty()) {
            for (int c = 0; c < spec.columns.size(); ++c) {
                auto* header = new QLabel(spec.columns.at(c), card);
                header->setObjectName(QStringLiteral("chatGenUiTableHeader"));
                header->setTextFormat(Qt::PlainText);
                grid->addWidget(header, 0, c);
            }
            rowOffset = 1;
        }
        for (int r = 0; r < spec.rows.size(); ++r) {
            const QStringList& row = spec.rows.at(r);
            for (int c = 0; c < row.size(); ++c) {
                auto* cell = new QLabel(row.at(c), card);
                cell->setObjectName(QStringLiteral("chatGenUiTableCell"));
                cell->setWordWrap(true);
                cell->setTextFormat(Qt::PlainText);
                grid->addWidget(cell, r + rowOffset, c);
            }
        }
        for (int c = 0; c < qMax(1, spec.columns.size()); ++c) grid->setColumnStretch(c, 1);
        v->addLayout(grid);
    } else if (spec.type == QStringLiteral("board") && !spec.items.isEmpty()) {
        QHash<QString, int> counts;
        for (const GenUiItem& item : spec.items)
            if (!item.status.isEmpty()) counts[item.status] += 1;
        auto* summary = new QHBoxLayout;
        summary->setSpacing(6);
        static const QStringList order{QStringLiteral("Working"), QStringLiteral("Review"),
                                       QStringLiteral("Blocked"), QStringLiteral("Waiting"),
                                       QStringLiteral("Done")};
        for (const QString& status : order) {
            if (!counts.contains(status)) continue;
            auto* chip = new QLabel(QStringLiteral("%1  %2").arg(status).arg(counts.value(status)), card);
            chip->setObjectName(QStringLiteral("chatGenUiCountChip"));
            chip->setProperty("status", status);
            summary->addWidget(chip);
        }
        summary->addStretch(1);
        v->addLayout(summary);
        for (const GenUiItem& item : spec.items)
            v->addWidget(buildGenUiItemWidget(item, spec, roles, callbacks, card));
    } else if (spec.type == QStringLiteral("project-status") && !spec.items.isEmpty()) {
        for (const GenUiItem& item : spec.items)
            v->addWidget(buildGenUiItemWidget(item, spec, roles, callbacks, card));
    } else if (!spec.items.isEmpty()) {
        double chartMax = 0.0;
        if (spec.type == QStringLiteral("chart")) {
            for (const GenUiItem& item : spec.items) {
                const double value = genUiNumericValue(item.value);
                if (value > chartMax) chartMax = value;
            }
        }
        for (const GenUiItem& item : spec.items)
            v->addWidget(buildGenUiItemWidget(item, spec, roles, callbacks, card, chartMax));
    } else if (!spec.rows.isEmpty()) {
        for (const QStringList& row : spec.rows) {
            auto* line = new QLabel(row.join(QStringLiteral(" · ")), card);
            line->setObjectName(QStringLiteral("chatGenUiItemDetail"));
            line->setWordWrap(true);
            line->setTextFormat(Qt::PlainText);
            v->addWidget(line);
        }
    }

    if (!spec.actions.isEmpty()) {
        auto* actions = new QHBoxLayout;
        actions->setSpacing(7);
        for (const GenUiAction& action : spec.actions) {
            if (QPushButton* button = makeGenUiActionButton(action, callbacks, card))
                actions->addWidget(button);
        }
        actions->addStretch(1);
        v->addLayout(actions);
    }
    return card;
}

QWidget* buildMessageWidget(QWidget* parent, const ChatMessage& m, const QVector<Role>& roles,
                            const FeedCallbacks& callbacks)
{
    auto* row = new QWidget(parent);
    row->setObjectName(QStringLiteral("chatMessage"));
    row->setAttribute(Qt::WA_Hover);
    row->setAttribute(Qt::WA_StyledBackground, true);
    row->setProperty("messageId", m.id);
    row->setProperty("messageType",
                     m.type == ChatMessage::Type::User ? QStringLiteral("user")
                     : m.type == ChatMessage::Type::Ticket ? QStringLiteral("ticket")
                     : m.type == ChatMessage::Type::Note ? QStringLiteral("note")
                     : m.type == ChatMessage::Type::Activity ? QStringLiteral("activity")
                     : m.type == ChatMessage::Type::GenUi ? QStringLiteral("genui")
                     : QStringLiteral("bot"));
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(8, m.compact ? 4 : 7, 8, m.compact ? 4 : 7);
    h->setSpacing(12);

    const int avatarSize = m.compact ? 28 : 36;
    const QColor avatarBg = avatarColorFor(m, roles);
    auto* avatar = new TeamAvatar(avatarGlyphFor(m), avatarBg, readableTextColor(avatarBg),
                                  avatarSize, false, row);
    h->addWidget(avatar, 0, Qt::AlignTop);

    auto* content = new QVBoxLayout;
    content->setContentsMargins(0, 0, 0, 0);
    content->setSpacing(3);

    auto* head = new QHBoxLayout;
    head->setSpacing(6);
    auto* sender = new QLabel(m.sender, row);
    sender->setObjectName(QStringLiteral("chatSender"));
    if (m.compact) sender->setProperty("compact", QStringLiteral("true"));
    head->addWidget(sender, 0, Qt::AlignVCenter);
    if (!m.badge.isEmpty()) {
        auto* badge = new QLabel(m.badge, row);
        badge->setObjectName(QStringLiteral("chatBadge"));
        head->addWidget(badge, 0, Qt::AlignVCenter);
    }
    if (!m.timeText.isEmpty()) {
        auto* time = new QLabel(m.timeText, row);
        time->setObjectName(QStringLiteral("chatTime"));
        head->addWidget(time, 0, Qt::AlignVCenter);
    }
    if (m.streaming) {
        auto* live = new QLabel(QStringLiteral("typing…"), row);
        live->setObjectName(QStringLiteral("chatTime"));
        head->addWidget(live, 0, Qt::AlignVCenter);
    }
    if (!m.targetRoleId.isEmpty()) {
        QString targetName = m.targetRoleId;
        if (const Role* target = findRoleById(roles, m.targetRoleId)) targetName = target->name;
        auto* recipient = new QLabel(QStringLiteral("→ ") + targetName, row);
        recipient->setObjectName(QStringLiteral("chatRecipient"));
        head->addWidget(recipient, 0, Qt::AlignVCenter);
    }
    if (!m.replyTargetRoleId.isEmpty() && !m.streaming && m.type != ChatMessage::Type::Ticket
        && m.type != ChatMessage::Type::Activity) {
        QString replySender = m.sender;
        if (m.sender == QStringLiteral("You") || m.replyTargetRoleId != m.roleId) {
            if (const Role* target = findRoleById(roles, m.replyTargetRoleId)) replySender = target->name;
        }
        auto* reply = makeCompactButton(QStringLiteral("↩ Reply"), QStringLiteral("chatReplyButton"), row);
        reply->setProperty("replyRoleId", m.replyTargetRoleId);
        reply->setProperty("replyMessageId", m.eventId);
        reply->setToolTip(QStringLiteral("Reply to %1").arg(replySender));
        QObject::connect(reply, &QPushButton::clicked, row, [callbacks, roleId = m.replyTargetRoleId,
                                                             eventId = m.eventId, replySender] {
            if (callbacks.replyTo) callbacks.replyTo(roleId, eventId, replySender);
        });
        head->addWidget(reply, 0, Qt::AlignVCenter);
    }
    head->addStretch(1);
    content->addLayout(head);

    if (m.type == ChatMessage::Type::Ticket) {
        content->addWidget(buildTicketCard(m.ticket, roles, callbacks, row));
    } else if (m.type == ChatMessage::Type::Note) {
        content->addWidget(buildNoteCard(m, row));
    } else if (m.type == ChatMessage::Type::GenUi) {
        if (!m.replyToSender.isEmpty()) {
            auto* quote = new QLabel(QStringLiteral("↳ Replying to ") + m.replyToSender, row);
            quote->setObjectName(QStringLiteral("chatReplyQuote"));
            quote->setTextFormat(Qt::PlainText);
            content->addWidget(quote, 0, Qt::AlignLeft);
        }
        if (m.genUi.valid) {
            content->addWidget(buildGenUiCard(m.genUi, roles, callbacks, row));
        } else if (!m.body.isEmpty()) {
            auto* body = new QLabel(m.body, row);
            body->setObjectName(QStringLiteral("chatBody"));
            body->setWordWrap(true);
            body->setTextFormat(Qt::PlainText);
            content->addWidget(body);
        }
    } else if (m.type == ChatMessage::Type::User) {
        auto* bubble = new QFrame(row);
        bubble->setObjectName(QStringLiteral("chatUserBubble"));
        auto* bv = new QVBoxLayout(bubble);
        bv->setContentsMargins(12, 9, 12, 9);
        bv->setSpacing(3);
        if (!m.replyToSender.isEmpty()) {
            auto* quote = new QLabel(QStringLiteral("↳ Replying to ") + m.replyToSender, bubble);
            quote->setObjectName(QStringLiteral("chatReplyQuote"));
            quote->setTextFormat(Qt::PlainText);
            quote->setWordWrap(true);
            bv->addWidget(quote);
        }
        auto* body = new QLabel(m.body, bubble);
        body->setObjectName(QStringLiteral("chatUserBubbleText"));
        body->setWordWrap(true);
        body->setTextFormat(Qt::PlainText);
        body->setTextInteractionFlags(Qt::TextSelectableByMouse);
        const QFontMetrics fm(uiFont(13));
        const int maxTextWidth = 640;
        const QRect natural = fm.boundingRect(QRect(0, 0, maxTextWidth, 100000), Qt::TextWordWrap, m.body);
        const int textWidth = qBound(48, natural.width() + 18, maxTextWidth);
        const QRect wrapped = fm.boundingRect(QRect(0, 0, qMax(24, textWidth - 2), 100000), Qt::TextWordWrap, m.body);
        body->setFixedWidth(textWidth);
        body->setMinimumHeight(wrapped.height() + 6);
        bubble->setFixedWidth(textWidth + 24);
        bv->addWidget(body);
        content->addWidget(bubble, 0, Qt::AlignLeft);
    } else {
        if (!m.replyToSender.isEmpty()) {
            auto* quote = new QLabel(QStringLiteral("↳ Replying to ") + m.replyToSender, row);
            quote->setObjectName(QStringLiteral("chatReplyQuote"));
            quote->setTextFormat(Qt::PlainText);
            content->addWidget(quote, 0, Qt::AlignLeft);
        }
        auto* body = new QLabel(m.body, row);
        if (m.streaming && m.body == QStringLiteral("Thinking…"))
            body->setObjectName(QStringLiteral("chatBodyMuted"));
        else if (m.compact)
            body->setObjectName(QStringLiteral("chatBodyCompact"));
        else
            body->setObjectName(QStringLiteral("chatBody"));
        body->setWordWrap(true);
        body->setTextFormat(Qt::PlainText);
        body->setTextInteractionFlags(Qt::TextSelectableByMouse);
        content->addWidget(body);
    }

    h->addLayout(content, 1);
    return row;
}

} // namespace

TeamChatWorkspace::TeamChatWorkspace(TeamRunner* runner, QWidget* parent)
    : QWidget(parent), runner_(runner)
{
    setObjectName(QStringLiteral("teamChatWorkspace"));
    setAttribute(Qt::WA_StyledBackground, true);
    buildUi();
    applyStyle();
    QObject::connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
        applyStyle();
        refresh();
    });
    refresh();
}

void TeamChatWorkspace::setRunner(TeamRunner* runner)
{
    runner_ = runner;
    refresh();
}

void TeamChatWorkspace::buildUi()
{
    const Theme& th = ThemeManager::instance().theme();
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    shell_ = new QFrame(this);
    shell_->setObjectName(QStringLiteral("teamChatShell"));
    shell_->setAttribute(Qt::WA_StyledBackground, true);
    auto* shellLayout = new QHBoxLayout(shell_);
    shellLayout->setContentsMargins(0, 0, 0, 0);
    shellLayout->setSpacing(0);
    root->addWidget(shell_);

    // ---- Left sidebar ----------------------------------------------------
    sidebar_ = new QFrame(shell_);
    sidebar_->setObjectName(QStringLiteral("chatSidebar"));
    sidebar_->setAttribute(Qt::WA_StyledBackground, true);
    sidebar_->setFixedWidth(238);
    auto* sideLayout = new QVBoxLayout(sidebar_);
    sideLayout->setContentsMargins(0, 0, 0, 0);
    sideLayout->setSpacing(0);

    auto* wsHeader = new QWidget(sidebar_);
    auto* wsRow = new QHBoxLayout(wsHeader);
    wsRow->setContentsMargins(14, 14, 10, 10);
    wsRow->setSpacing(10);
    workspaceAvatar_ = new TeamAvatar(QStringLiteral("LC"), th.violet, th.violetFg, 36, true, wsHeader);
    wsRow->addWidget(workspaceAvatar_, 0, Qt::AlignTop);
    auto* wsTexts = new QVBoxLayout;
    wsTexts->setContentsMargins(0, 0, 0, 0);
    wsTexts->setSpacing(1);
    workspaceName_ = new QLabel(QStringLiteral("Team workspace"), wsHeader);
    workspaceName_->setObjectName(QStringLiteral("chatWorkspaceName"));
    workspaceSub_ = new QLabel(QStringLiteral("No workspace open"), wsHeader);
    workspaceSub_->setObjectName(QStringLiteral("chatWorkspaceSub"));
    wsTexts->addWidget(workspaceName_);
    wsTexts->addWidget(workspaceSub_);
    wsRow->addLayout(wsTexts, 1);
    workspaceSwitch_ = new QPushButton(QStringLiteral("⇄"), wsHeader);
    workspaceSwitch_->setObjectName(QStringLiteral("chatWorkspaceSwitch"));
    workspaceSwitch_->setFixedSize(26, 26);
    workspaceSwitch_->setCursor(Qt::PointingHandCursor);
    workspaceSwitch_->setFocusPolicy(Qt::NoFocus);
    workspaceSwitch_->setToolTip(QStringLiteral("Switch or create workspace"));
    QObject::connect(workspaceSwitch_, &QPushButton::clicked, this, [this] {
        openWorkspaceMenu();
    });
    wsRow->addWidget(workspaceSwitch_, 0, Qt::AlignTop);
    sideLayout->addWidget(wsHeader);

    auto* searchRow = new QHBoxLayout;
    searchRow->setContentsMargins(12, 0, 12, 10);
    searchRow->setSpacing(0);
    search_ = new QLineEdit(sidebar_);
    search_->setObjectName(QStringLiteral("chatSearch"));
    search_->setPlaceholderText(QStringLiteral("Search this workspace"));
    search_->setClearButtonEnabled(true);
    search_->setFixedHeight(32);
    QObject::connect(search_, &QLineEdit::textChanged, this, [this](const QString& text) {
        searchText_ = text.trimmed();
        rebuildFeed();
    });
    searchRow->addWidget(search_, 1);
    sideLayout->addLayout(searchRow);

    auto* sideScroll = new QScrollArea(sidebar_);
    sideScroll->setObjectName(QStringLiteral("chatSidebarScroll"));
    sideScroll->setWidgetResizable(true);
    sideScroll->setFrameShape(QFrame::NoFrame);
    sideScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* sideContent = new QWidget;
    sideContent->setObjectName(QStringLiteral("chatSidebarContent"));
    auto* sideContentLayout = new QVBoxLayout(sideContent);
    sideContentLayout->setContentsMargins(8, 2, 8, 12);
    sideContentLayout->setSpacing(2);

    auto* channelsLabel = new QLabel(QStringLiteral("CHANNELS"), sideContent);
    channelsLabel->setObjectName(QStringLiteral("chatSectionLabel"));
    sideContentLayout->addWidget(channelsLabel);

    struct ChannelSpec { QString id, title, objectName; };
    const QVector<ChannelSpec> channelSpecs{
        {QStringLiteral("general"), QStringLiteral("general"), QStringLiteral("chatChannelGeneral")},
        {QStringLiteral("projects"), QStringLiteral("projects"), QStringLiteral("chatChannelProjects")},
        {QStringLiteral("tickets"), QStringLiteral("tickets"), QStringLiteral("chatChannelTickets")},
        {QStringLiteral("activity"), QStringLiteral("activity"), QStringLiteral("chatChannelActivity")},
        {QStringLiteral("context"), QStringLiteral("shared-context"), QStringLiteral("chatChannelContext")},
    };
    for (const ChannelSpec& spec : channelSpecs) {
        auto* button = new TeamNavButton(TeamNavButton::Kind::Channel, sideContent);
        button->setObjectName(spec.objectName);
        button->setProperty("channelId", spec.id);
        button->setChannel(spec.id, spec.title, QString());
        button->setToolTip(QStringLiteral("Open #%1").arg(spec.title));
        QObject::connect(button, &QPushButton::clicked, this, [this, id = spec.id] {
            selectChannel(id);
        });
        sideContentLayout->addWidget(button);
        channelButtons_.insert(spec.id, button);
    }

    auto* dmHeader = new QWidget(sideContent);
    auto* dmHeaderRow = new QHBoxLayout(dmHeader);
    dmHeaderRow->setContentsMargins(0, 0, 0, 0);
    dmHeaderRow->setSpacing(4);
    auto* dmLabel = new QLabel(QStringLiteral("DIRECT MESSAGES"), dmHeader);
    dmLabel->setObjectName(QStringLiteral("chatSectionLabel"));
    dmHeaderRow->addWidget(dmLabel);
    dmHeaderRow->addStretch(1);
    auto* addRole = new QPushButton(QStringLiteral("＋"), dmHeader);
    addRole->setObjectName(QStringLiteral("chatAddRoleButton"));
    addRole->setFixedSize(22, 22);
    addRole->setCursor(Qt::PointingHandCursor);
    addRole->setFocusPolicy(Qt::NoFocus);
    addRole->setToolTip(QStringLiteral("Add a teammate role"));
    QObject::connect(addRole, &QPushButton::clicked, this, [this] {
        if (onNewRole) onNewRole();
    });
    dmHeaderRow->addWidget(addRole);
    sideContentLayout->addSpacing(6);
    sideContentLayout->addWidget(dmHeader);

    roleListLayout_ = new QVBoxLayout;
    roleListLayout_->setContentsMargins(0, 0, 0, 0);
    roleListLayout_->setSpacing(2);
    sideContentLayout->addLayout(roleListLayout_);

    auto* toolsLabel = new QLabel(QStringLiteral("WORKSPACE"), sideContent);
    toolsLabel->setObjectName(QStringLiteral("chatSectionLabel"));
    sideContentLayout->addSpacing(8);
    sideContentLayout->addWidget(toolsLabel);

    sidebarBoardButton_ = new TeamNavButton(TeamNavButton::Kind::Action, sideContent);
    sidebarBoardButton_->setObjectName(QStringLiteral("chatSidebarBoardButton"));
    sidebarBoardButton_->setAction(QStringLiteral("▦"), QStringLiteral("Board view"));
    sidebarBoardButton_->setToolTip(QStringLiteral("Open the ticket board and team network"));
    QObject::connect(sidebarBoardButton_, &QPushButton::clicked, this, [this] {
        if (onOpenBoard) onOpenBoard();
    });
    sidebarBoardButton_->hide();
    sideContentLayout->addWidget(sidebarBoardButton_);

    sidebarNewButton_ = new TeamNavButton(TeamNavButton::Kind::Action, sideContent);
    sidebarNewButton_->setObjectName(QStringLiteral("chatSidebarNewButton"));
    sidebarNewButton_->setAction(QStringLiteral("＋"), QStringLiteral("New workspace"));
    sidebarNewButton_->setToolTip(QStringLiteral("Create a new team workspace"));
    QObject::connect(sidebarNewButton_, &QPushButton::clicked, this, [this] {
        if (onOpenSetup) onOpenSetup();
    });
    sideContentLayout->addWidget(sidebarNewButton_);

    sidebarSettingsButton_ = new TeamNavButton(TeamNavButton::Kind::Action, sideContent);
    sidebarSettingsButton_->setObjectName(QStringLiteral("chatSidebarSettingsButton"));
    sidebarSettingsButton_->setAction(QStringLiteral("⚙"), QStringLiteral("Workspace settings"));
    sidebarSettingsButton_->setToolTip(QStringLiteral("Workspace list and teammate roles"));
    QObject::connect(sidebarSettingsButton_, &QPushButton::clicked, this, [this] {
        if (onOpenSetup) onOpenSetup();
    });
    sideContentLayout->addWidget(sidebarSettingsButton_);
    sideContentLayout->addStretch(1);

    sideScroll->setWidget(sideContent);
    sideLayout->addWidget(sideScroll, 1);
    shellLayout->addWidget(sidebar_, 0);

    // ---- Center chat column ---------------------------------------------
    center_ = new QFrame(shell_);
    center_->setObjectName(QStringLiteral("chatCenter"));
    center_->setAttribute(Qt::WA_StyledBackground, true);
    auto* centerLayout = new QVBoxLayout(center_);
    centerLayout->setContentsMargins(0, 0, 0, 0);
    centerLayout->setSpacing(0);
    shellLayout->addWidget(center_, 1);

    header_ = new QFrame(center_);
    header_->setObjectName(QStringLiteral("chatHeader"));
    header_->setFixedHeight(64);
    auto* headerRow = new QHBoxLayout(header_);
    headerRow->setContentsMargins(20, 0, 16, 0);
    headerRow->setSpacing(10);
    headerGlyph_ = new QLabel(QStringLiteral("#"), header_);
    headerGlyph_->setObjectName(QStringLiteral("chatHeaderGlyph"));
    headerGlyph_->setFixedSize(34, 34);
    headerGlyph_->setAlignment(Qt::AlignCenter);
    headerRow->addWidget(headerGlyph_);
    auto* headerTexts = new QVBoxLayout;
    headerTexts->setContentsMargins(0, 0, 0, 0);
    headerTexts->setSpacing(0);
    headerTitle_ = new QLabel(QStringLiteral("general"), header_);
    headerTitle_->setObjectName(QStringLiteral("chatHeaderTitle"));
    headerTopic_ = new QLabel(QString(), header_);
    headerTopic_->setObjectName(QStringLiteral("chatHeaderTopic"));
    headerTexts->addWidget(headerTitle_);
    headerTexts->addWidget(headerTopic_);
    headerRow->addLayout(headerTexts, 1);
    statePill_ = new QLabel(header_);
    statePill_->setObjectName(QStringLiteral("chatStatePill"));
    statePill_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    headerRow->addWidget(statePill_, 0, Qt::AlignVCenter);
    progressLabel_ = new QLabel(header_);
    progressLabel_->setObjectName(QStringLiteral("chatProgressLabel"));
    headerRow->addWidget(progressLabel_, 0, Qt::AlignVCenter);
    pauseButton_ = new QPushButton(QStringLiteral("Pause"), header_);
    pauseButton_->setObjectName(QStringLiteral("chatPauseButton"));
    pauseButton_->setCursor(Qt::PointingHandCursor);
    pauseButton_->setFocusPolicy(Qt::NoFocus);
    QObject::connect(pauseButton_, &QPushButton::clicked, this, [this] {
        if (!runner_ || !runner_->hasProject()) return;
        runner_->setPaused(!runner_->paused());
        refresh();
    });
    headerRow->addWidget(pauseButton_, 0, Qt::AlignVCenter);
    boardButton_ = new QPushButton(QStringLiteral("▦ Board"), header_);
    boardButton_->setObjectName(QStringLiteral("chatBoardButton"));
    boardButton_->setCursor(Qt::PointingHandCursor);
    boardButton_->setFocusPolicy(Qt::NoFocus);
    boardButton_->setToolTip(QStringLiteral("Open the classic ticket board"));
    QObject::connect(boardButton_, &QPushButton::clicked, this, [this] {
        if (onOpenBoard) onOpenBoard();
    });
    boardButton_->hide();
    headerRow->addWidget(boardButton_, 0, Qt::AlignVCenter);
    detailsButton_ = new QPushButton(QStringLiteral("Details"), header_);
    detailsButton_->setObjectName(QStringLiteral("chatDetailsButton"));
    detailsButton_->setCheckable(true);
    detailsButton_->setChecked(true);
    detailsButton_->setCursor(Qt::PointingHandCursor);
    detailsButton_->setFocusPolicy(Qt::NoFocus);
    detailsButton_->setToolTip(QStringLiteral("Show or hide workspace context"));
    QObject::connect(detailsButton_, &QPushButton::toggled, this, [this](bool checked) {
        detailsUserToggled_ = true;
        detailsVisible_ = checked;
        updateContextVisibility();
    });
    headerRow->addWidget(detailsButton_, 0, Qt::AlignVCenter);
    centerLayout->addWidget(header_);

    bannerHolder_ = new QWidget(center_);
    auto* bannerLayout = new QVBoxLayout(bannerHolder_);
    bannerLayout->setContentsMargins(20, 10, 20, 0);
    bannerLayout->setSpacing(0);
    statusBanner_ = new QFrame(bannerHolder_);
    statusBanner_->setObjectName(QStringLiteral("chatStatusBanner"));
    auto* bannerRow = new QHBoxLayout(statusBanner_);
    bannerRow->setContentsMargins(12, 8, 10, 8);
    bannerRow->setSpacing(8);
    auto* bannerIcon = new QLabel(QStringLiteral("✦"), statusBanner_);
    bannerIcon->setObjectName(QStringLiteral("chatBannerIcon"));
    bannerRow->addWidget(bannerIcon, 0, Qt::AlignVCenter);
    bannerText_ = new QLabel(statusBanner_);
    bannerText_->setObjectName(QStringLiteral("chatBannerText"));
    bannerText_->setWordWrap(true);
    bannerRow->addWidget(bannerText_, 1);
    bannerAlt_ = new QPushButton(statusBanner_);
    bannerAlt_->setObjectName(QStringLiteral("chatBannerAlt"));
    bannerAlt_->setCursor(Qt::PointingHandCursor);
    bannerAlt_->setFocusPolicy(Qt::NoFocus);
    QObject::connect(bannerAlt_, &QPushButton::clicked, this, [this] {
        runBannerAction(bannerAltAction_);
    });
    bannerRow->addWidget(bannerAlt_);
    bannerMain_ = new QPushButton(statusBanner_);
    bannerMain_->setObjectName(QStringLiteral("chatBannerMain"));
    bannerMain_->setCursor(Qt::PointingHandCursor);
    bannerMain_->setFocusPolicy(Qt::NoFocus);
    QObject::connect(bannerMain_, &QPushButton::clicked, this, [this] {
        runBannerAction(bannerAction_);
    });
    bannerRow->addWidget(bannerMain_);
    bannerLayout->addWidget(statusBanner_);
    bannerHolder_->hide();
    centerLayout->addWidget(bannerHolder_);

    feedScroll_ = new QScrollArea(center_);
    feedScroll_->setObjectName(QStringLiteral("chatFeedScroll"));
    feedScroll_->setWidgetResizable(true);
    feedScroll_->setFrameShape(QFrame::NoFrame);
    feedScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    feedContainer_ = new QWidget;
    feedContainer_->setObjectName(QStringLiteral("chatFeedContainer"));
    feedLayout_ = new QVBoxLayout(feedContainer_);
    feedLayout_->setContentsMargins(20, 8, 20, 16);
    feedLayout_->setSpacing(4);
    feedLayout_->addStretch(1);
    feedScroll_->setWidget(feedContainer_);
    centerLayout->addWidget(feedScroll_, 1);

    auto* composerBar = new QFrame(center_);
    composerBar->setObjectName(QStringLiteral("chatComposerBar"));
    auto* composerBarLayout = new QVBoxLayout(composerBar);
    composerBarLayout->setContentsMargins(20, 10, 20, 14);
    composerBarLayout->setSpacing(6);
    replyBar_ = new QFrame(composerBar);
    replyBar_->setObjectName(QStringLiteral("chatReplyBar"));
    auto* replyRow = new QHBoxLayout(replyBar_);
    replyRow->setContentsMargins(10, 5, 8, 5);
    replyRow->setSpacing(8);
    replyLabel_ = new QLabel(replyBar_);
    replyLabel_->setObjectName(QStringLiteral("chatReplyLabel"));
    replyLabel_->setTextFormat(Qt::PlainText);
    replyRow->addWidget(replyLabel_, 1);
    replyCancel_ = new QPushButton(QStringLiteral("✕"), replyBar_);
    replyCancel_->setObjectName(QStringLiteral("chatReplyCancel"));
    replyCancel_->setCursor(Qt::PointingHandCursor);
    replyCancel_->setFocusPolicy(Qt::NoFocus);
    replyCancel_->setToolTip(QStringLiteral("Cancel reply"));
    QObject::connect(replyCancel_, &QPushButton::clicked, this, [this] {
        replyRoleId_.clear();
        replyEventId_.clear();
        replySender_.clear();
        updateReplyBar();
    });
    replyRow->addWidget(replyCancel_);
    replyBar_->hide();
    composerBarLayout->addWidget(replyBar_);
    composerCard_ = new QFrame(composerBar);
    composerCard_->setObjectName(QStringLiteral("chatComposerCard"));
    auto* composerRow = new QHBoxLayout(composerCard_);
    composerRow->setContentsMargins(10, 8, 8, 8);
    composerRow->setSpacing(8);
    composerTarget_ = new QLabel(QStringLiteral("PM"), composerCard_);
    composerTarget_->setObjectName(QStringLiteral("chatComposerTarget"));
    composerTarget_->setFixedSize(30, 30);
    composerTarget_->setAlignment(Qt::AlignCenter);
    composerTarget_->setToolTip(QStringLiteral("Messages in this channel route to your Project Manager"));
    composerRow->addWidget(composerTarget_, 0, Qt::AlignBottom);
    mentionButton_ = new QPushButton(QStringLiteral("@"), composerCard_);
    mentionButton_->setObjectName(QStringLiteral("chatMentionButton"));
    mentionButton_->setFixedSize(30, 30);
    mentionButton_->setCursor(Qt::PointingHandCursor);
    mentionButton_->setFocusPolicy(Qt::NoFocus);
    mentionButton_->setToolTip(QStringLiteral("Mention a bot (@tag)"));
    QObject::connect(mentionButton_, &QPushButton::clicked, this, [this] {
        auto* menu = new QMenu(this);
        menu->setObjectName(QStringLiteral("chatMentionMenu"));
        menu->setAttribute(Qt::WA_DeleteOnClose);
        const QVector<Role> all = sortedRoles(runner_ ? runner_->roles() : QVector<Role>{});
        for (const Role& role : all) {
            QAction* action = menu->addAction(QStringLiteral("@%1  ·  %2").arg(role.name, roleKindName(role.kind)));
            action->setObjectName(QStringLiteral("chatMentionAction_") + role.id);
            QObject::connect(action, &QAction::triggered, this, [this, name = role.name] {
                insertMention(name);
            });
        }
        if (all.isEmpty()) {
            QAction* none = menu->addAction(QStringLiteral("No bots available yet"));
            none->setEnabled(false);
        }
        menu->popup(mentionButton_->mapToGlobal(QPoint(0, -menu->sizeHint().height() - 4)));
    });
    composerRow->addWidget(mentionButton_, 0, Qt::AlignBottom);
    composerInput_ = new TeamComposerEdit(composerCard_);
    composerInput_->setObjectName(QStringLiteral("chatComposerInput"));
    composerInput_->setPlaceholderText(QStringLiteral("Message #general — ask your Project Manager anything…"));
    composerInput_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    composerInput_->onSubmit = [this] { sendComposer(); };
    QObject::connect(composerInput_, &QPlainTextEdit::textChanged, this, [this] {
        if (sendButton_) sendButton_->setEnabled(!composerInput_->toPlainText().trimmed().isEmpty());
    });
    composerRow->addWidget(composerInput_, 1, Qt::AlignBottom);
    createBotButton_ = new QPushButton(QStringLiteral("＋ Bot"), composerCard_);
    createBotButton_->setObjectName(QStringLiteral("chatCreateBotButton"));
    createBotButton_->setCursor(Qt::PointingHandCursor);
    createBotButton_->setFocusPolicy(Qt::NoFocus);
    createBotButton_->setToolTip(QStringLiteral("Create a bot or a sub-bot"));
    QObject::connect(createBotButton_, &QPushButton::clicked, this, [this] { openCreateBotDialog(); });
    composerRow->addWidget(createBotButton_, 0, Qt::AlignBottom);
    sendButton_ = new QPushButton(QStringLiteral("Send"), composerCard_);
    sendButton_->setObjectName(QStringLiteral("chatSendButton"));
    sendButton_->setCursor(Qt::PointingHandCursor);
    sendButton_->setFocusPolicy(Qt::NoFocus);
    sendButton_->setEnabled(false);
    QObject::connect(sendButton_, &QPushButton::clicked, this, [this] { sendComposer(); });
    composerRow->addWidget(sendButton_, 0, Qt::AlignBottom);
    composerBarLayout->addWidget(composerCard_);
    auto* composerHint = new QLabel(
        QStringLiteral("Enter to send · Shift+Enter for a new line · @mention a bot or reply to a message to talk directly · plain messages route to your PM"),
        composerBar);
    composerHint->setObjectName(QStringLiteral("chatComposerHint"));
    composerBarLayout->addWidget(composerHint);
    centerLayout->addWidget(composerBar);

    // ---- Right context pane ---------------------------------------------
    contextPane_ = new QFrame(shell_);
    contextPane_->setObjectName(QStringLiteral("chatContextPane"));
    contextPane_->setAttribute(Qt::WA_StyledBackground, true);
    contextPane_->setFixedWidth(284);
    auto* contextLayout = new QVBoxLayout(contextPane_);
    contextLayout->setContentsMargins(0, 0, 0, 0);
    contextLayout->setSpacing(0);
    contextScroll_ = new QScrollArea(contextPane_);
    contextScroll_->setObjectName(QStringLiteral("chatContextScroll"));
    contextScroll_->setWidgetResizable(true);
    contextScroll_->setFrameShape(QFrame::NoFrame);
    contextScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* contextContent = new QWidget;
    contextContent->setObjectName(QStringLiteral("chatContextContent"));
    auto* cv = new QVBoxLayout(contextContent);
    cv->setContentsMargins(16, 16, 16, 16);
    cv->setSpacing(10);

    auto* aboutLabel = new QLabel(QStringLiteral("ABOUT"), contextContent);
    aboutLabel->setObjectName(QStringLiteral("chatSectionLabel"));
    cv->addWidget(aboutLabel);
    contextName_ = new QLabel(contextContent);
    contextName_->setObjectName(QStringLiteral("chatContextName"));
    contextName_->setWordWrap(true);
    cv->addWidget(contextName_);
    contextFolder_ = new QLabel(contextContent);
    contextFolder_->setObjectName(QStringLiteral("chatContextFolder"));
    contextFolder_->setWordWrap(true);
    contextFolder_->setTextFormat(Qt::PlainText);
    cv->addWidget(contextFolder_);
    contextGoal_ = new QLabel(contextContent);
    contextGoal_->setObjectName(QStringLiteral("chatContextGoal"));
    contextGoal_->setWordWrap(true);
    contextGoal_->setTextFormat(Qt::PlainText);
    cv->addWidget(contextGoal_);

    auto* progressLabel = new QLabel(QStringLiteral("PROGRESS"), contextContent);
    progressLabel->setObjectName(QStringLiteral("chatSectionLabel"));
    cv->addWidget(progressLabel);
    progressBar_ = new QProgressBar(contextContent);
    progressBar_->setObjectName(QStringLiteral("chatProgressBar"));
    progressBar_->setTextVisible(false);
    progressBar_->setFixedHeight(8);
    progressBar_->setRange(0, 1);
    progressBar_->setValue(0);
    cv->addWidget(progressBar_);
    contextProgress_ = new QLabel(contextContent);
    contextProgress_->setObjectName(QStringLiteral("chatContextProgress"));
    cv->addWidget(contextProgress_);

    auto* stats = new QGridLayout;
    stats->setContentsMargins(0, 0, 0, 0);
    stats->setSpacing(8);
    const auto makeStat = [contextContent, stats](int row, int col, const QString& caption,
                                                  const QString& valueName) {
        auto* card = new QFrame(contextContent);
        card->setObjectName(QStringLiteral("chatStatCard"));
        auto* v = new QVBoxLayout(card);
        v->setContentsMargins(10, 8, 10, 8);
        v->setSpacing(1);
        auto* value = new QLabel(QStringLiteral("—"), card);
        value->setObjectName(valueName);
        value->setProperty("statValue", true);
        auto* cap = new QLabel(caption, card);
        cap->setObjectName(QStringLiteral("chatStatCaption"));
        v->addWidget(value);
        v->addWidget(cap);
        stats->addWidget(card, row, col);
        return value;
    };
    statDone_ = makeStat(0, 0, QStringLiteral("Done"), QStringLiteral("chatStatDone"));
    statSpend_ = makeStat(0, 1, QStringLiteral("Spend"), QStringLiteral("chatStatSpend"));
    statIteration_ = makeStat(1, 0, QStringLiteral("Iteration"), QStringLiteral("chatStatIteration"));
    statTokens_ = makeStat(1, 1, QStringLiteral("Tokens"), QStringLiteral("chatStatTokens"));
    cv->addLayout(stats);

    auto* ticketsLabel = new QLabel(QStringLiteral("ACTIVE TICKETS"), contextContent);
    ticketsLabel->setObjectName(QStringLiteral("chatSectionLabel"));
    cv->addWidget(ticketsLabel);
    contextTicketsLayout_ = new QVBoxLayout;
    contextTicketsLayout_->setContentsMargins(0, 0, 0, 0);
    contextTicketsLayout_->setSpacing(6);
    cv->addLayout(contextTicketsLayout_);

    auto* notesLabel = new QLabel(QStringLiteral("SHARED CONTEXT"), contextContent);
    notesLabel->setObjectName(QStringLiteral("chatSectionLabel"));
    cv->addWidget(notesLabel);
    contextNotes_ = new QLabel(contextContent);
    contextNotes_->setObjectName(QStringLiteral("chatContextNotes"));
    contextNotes_->setWordWrap(true);
    contextNotes_->setTextFormat(Qt::PlainText);
    cv->addWidget(contextNotes_);

    auto* teamLabel = new QLabel(QStringLiteral("TEAM"), contextContent);
    teamLabel->setObjectName(QStringLiteral("chatSectionLabel"));
    cv->addWidget(teamLabel);
    contextTeam_ = new QLabel(contextContent);
    contextTeam_->setObjectName(QStringLiteral("chatContextTeam"));
    contextTeam_->setWordWrap(true);
    cv->addWidget(contextTeam_);

    auto* projectsLabel = new QLabel(QStringLiteral("PROJECTS"), contextContent);
    projectsLabel->setObjectName(QStringLiteral("chatSectionLabel"));
    cv->addWidget(projectsLabel);
    contextProjects_ = new QLabel(contextContent);
    contextProjects_->setObjectName(QStringLiteral("chatContextProjects"));
    contextProjects_->setWordWrap(true);
    contextProjects_->setTextFormat(Qt::PlainText);
    cv->addWidget(contextProjects_);
    cv->addStretch(1);

    contextBoardButton_ = new QPushButton(QStringLiteral("Open board"), contextContent);
    contextBoardButton_->setObjectName(QStringLiteral("chatContextBoardButton"));
    contextBoardButton_->setCursor(Qt::PointingHandCursor);
    contextBoardButton_->setFocusPolicy(Qt::NoFocus);
    QObject::connect(contextBoardButton_, &QPushButton::clicked, this, [this] {
        if (onOpenBoard) onOpenBoard();
    });
    contextBoardButton_->hide();
    cv->addWidget(contextBoardButton_);
    contextSettingsButton_ = new QPushButton(QStringLiteral("Workspace settings"), contextContent);
    contextSettingsButton_->setObjectName(QStringLiteral("chatContextSettingsButton"));
    contextSettingsButton_->setCursor(Qt::PointingHandCursor);
    contextSettingsButton_->setFocusPolicy(Qt::NoFocus);
    QObject::connect(contextSettingsButton_, &QPushButton::clicked, this, [this] {
        if (onOpenSetup) onOpenSetup();
    });
    cv->addWidget(contextSettingsButton_);

    contextScroll_->setWidget(contextContent);
    contextLayout->addWidget(contextScroll_, 1);
    shellLayout->addWidget(contextPane_, 0);
}

void TeamChatWorkspace::applyStyle()
{
    const Theme& th = ThemeManager::instance().theme();
    const QString bgLayout = cssColor(th.bgLayout);
    const QString bgBase = cssColor(th.bgBase);
    const QString bgContainer = cssColor(th.bgContainer);
    const QString bgSubtle = cssColor(th.bgSubtle);
    const QString bgElevated = cssColor(th.bgElevated);
    const QString bgMuted = cssColor(th.bgMuted);
    const QString bgInset = cssColor(th.bgInset);
    const QString bgHover = cssColor(th.bgHover);
    const QString bgActive = cssColor(th.bgActive);
    const QString textPrimary = cssColor(th.textPrimary);
    const QString textSecondary = cssColor(th.textSecondary);
    const QString textMuted = cssColor(th.textMuted);
    const QString border = cssColor(th.border);
    const QString borderStrong = cssColor(th.borderStrong);
    const QString violet = cssColor(th.violet);
    const QString violetHover = cssColor(th.violetHover);
    const QString violetSoft = cssColor(th.violetSoft);
    const QString violetFg = cssColor(th.violetFg);
    const QString success = cssColor(th.success);
    const QString successSoft = cssColor(th.successSoft);
    const QString warning = cssColor(th.warning);
    const QString warningSoft = cssColor(th.warningSoft);
    const QString danger = cssColor(th.danger);
    const QString dangerSoft = cssColor(th.dangerSoft);
    const QString info = cssColor(th.info);
    const QString infoSoft = cssColor(th.infoSoft);
    const QString violetBorder = cssColor(th.alpha(th.violet, 0.45));
    const QString warningBorder = cssColor(th.alpha(th.warning, 0.45));
    const QString dangerBorder = cssColor(th.alpha(th.danger, 0.45));
    const QString scrollHandle = cssColor(th.alpha(th.textMuted, 0.35));

    QString q = QStringLiteral(R"(
#teamChatWorkspace { background: transparent; }
#teamChatWorkspace QLabel { background: transparent; }
#teamChatShell { background: @bgSubtle@; border: 1px solid @border@; border-radius: 14px; }
#chatSidebar { background: @bgContainer@; border-right: 1px solid @border@; border-top-left-radius: 14px; border-bottom-left-radius: 14px; }
#chatSidebar QScrollArea, #chatSidebar QScrollArea > QWidget > QWidget { background: transparent; border: none; }
#chatSidebar QLabel#chatSectionLabel { color: @textMuted@; font-size: 10px; font-weight: 600; padding: 8px 10px 4px 12px; }
#chatSidebarContent QLabel#chatSectionLabel { padding-left: 6px; }
QLabel#chatWorkspaceName { color: @textPrimary@; font-size: 13px; font-weight: 600; }
QLabel#chatWorkspaceSub { color: @textMuted@; font-size: 11px; }
QPushButton#chatWorkspaceSwitch { background: transparent; color: @textMuted@; border: none; border-radius: 6px; padding: 0; font-size: 14px; }
QPushButton#chatWorkspaceSwitch:hover { background: @bgHover@; color: @textPrimary@; }
QPushButton#chatAddRoleButton { background: transparent; color: @textMuted@; border: none; border-radius: 6px; padding: 0; font-size: 13px; }
QPushButton#chatAddRoleButton:hover { background: @bgHover@; color: @textPrimary@; }
QLineEdit#chatSearch { background: @bgInset@; color: @textPrimary@; border: 1px solid @border@; border-radius: 8px; padding: 5px 9px; font-size: 12px; }
QLineEdit#chatSearch:focus { border-color: @violet@; }
#chatCenter { background: @bgBase@; }
#chatHeader { background: transparent; border: none; border-bottom: 1px solid @border@; }
QLabel#chatHeaderGlyph { background: @bgContainer@; color: @textSecondary@; border: 1px solid @border@; border-radius: 10px; font-size: 18px; font-weight: 600; }
QLabel#chatHeaderTitle { color: @textPrimary@; font-size: 16px; font-weight: 600; }
QLabel#chatHeaderTopic { color: @textMuted@; font-size: 11px; }
QLabel#chatStatePill { border-radius: 9px; padding: 3px 9px; font-size: 11px; font-weight: 600; background: @bgMuted@; color: @textSecondary@; }
QLabel#chatStatePill[state="Running"] { background: @successSoft@; color: @success@; }
QLabel#chatStatePill[state="Planning"] { background: @infoSoft@; color: @info@; }
QLabel#chatStatePill[state="Paused"] { background: @warningSoft@; color: @warning@; }
QLabel#chatStatePill[state="Planned"] { background: @violetSoft@; color: @violet@; }
QLabel#chatStatePill[state="Finished"] { background: @bgMuted@; color: @textSecondary@; }
QLabel#chatProgressLabel { color: @textSecondary@; font-size: 11px; }
QPushButton#chatPauseButton, QPushButton#chatBoardButton, QPushButton#chatDetailsButton { background: @bgContainer@; color: @textPrimary@; border: 1px solid @border@; border-radius: 8px; padding: 5px 10px; font-size: 11px; font-weight: 500; }
QPushButton#chatPauseButton:hover, QPushButton#chatBoardButton:hover, QPushButton#chatDetailsButton:hover { background: @bgElevated@; border-color: @borderStrong@; }
QPushButton#chatPauseButton:pressed, QPushButton#chatBoardButton:pressed, QPushButton#chatDetailsButton:pressed { background: @bgActive@; }
QPushButton#chatDetailsButton:checked { background: @bgActive@; border-color: @borderStrong@; }
QPushButton#chatPauseButton:disabled, QPushButton#chatBoardButton:disabled, QPushButton#chatDetailsButton:disabled { color: @textMuted@; }
QFrame#chatStatusBanner { background: @violetSoft@; border: 1px solid @violetBorder@; border-radius: 10px; }
QFrame#chatStatusBanner[tone="warning"] { background: @warningSoft@; border-color: @warningBorder@; }
QFrame#chatStatusBanner[tone="danger"] { background: @dangerSoft@; border-color: @dangerBorder@; }
QFrame#chatStatusBanner[tone="info"] { background: @infoSoft@; border-color: @border@; }
QLabel#chatBannerIcon { color: @violet@; font-size: 13px; }
QLabel#chatBannerText { color: @textPrimary@; font-size: 12px; }
QPushButton#chatBannerMain { background: @violet@; color: @violetFg@; border: none; border-radius: 7px; padding: 5px 10px; font-size: 11px; font-weight: 600; }
QPushButton#chatBannerMain:hover { background: @violetHover@; }
QPushButton#chatBannerMain:disabled { background: @bgMuted@; color: @textMuted@; }
QPushButton#chatBannerAlt { background: transparent; color: @textSecondary@; border: 1px solid @borderStrong@; border-radius: 7px; padding: 5px 10px; font-size: 11px; }
QPushButton#chatBannerAlt:hover { background: @bgHover@; color: @textPrimary@; }
#chatFeedScroll { background: transparent; border: none; }
#chatFeedScroll > QWidget > QWidget { background: transparent; }
QWidget#chatMessage { background: transparent; border-radius: 10px; }
QWidget#chatMessage:hover { background: @bgHover@; }
QLabel#chatSender { color: @textPrimary@; font-size: 13px; font-weight: 600; }
QLabel#chatSender[compact="true"] { font-size: 12px; }
QLabel#chatBadge { background: @bgMuted@; color: @textSecondary@; border-radius: 4px; padding: 1px 5px; font-size: 9px; font-weight: 600; }
QLabel#chatTime { color: @textMuted@; font-size: 11px; }
QLabel#chatBody { color: @textPrimary@; font-size: 13px; }
QLabel#chatBodyCompact { color: @textSecondary@; font-size: 12px; }
QLabel#chatBodyMuted { color: @textMuted@; font-size: 13px; font-style: italic; }
QFrame#chatUserBubble { background: @bgContainer@; border: 1px solid @border@; border-top-left-radius: 4px; border-top-right-radius: 12px; border-bottom-left-radius: 12px; border-bottom-right-radius: 12px; }
QLabel#chatUserBubbleText { color: @textPrimary@; font-size: 13px; }
QWidget#chatChannelIntro { background: transparent; }
QLabel#chatChannelIntroTitle { color: @textPrimary@; font-size: 22px; font-weight: 600; }
QLabel#chatChannelIntroDesc { color: @textSecondary@; font-size: 13px; }
QFrame#chatDateLine { background: @border@; border: none; }
QLabel#chatDateLabel { color: @textMuted@; font-size: 11px; font-weight: 600; }
QFrame#chatTicketCard, QFrame#chatNoteCard { background: @bgContainer@; border: 1px solid @border@; border-radius: 12px; }
QFrame#chatTicketCard:hover, QFrame#chatNoteCard:hover { border-color: @borderStrong@; }
QLabel#chatTicketId { background: @violetSoft@; color: @violet@; border-radius: 6px; padding: 2px 6px; font-size: 10px; font-weight: 600; }
QLabel#chatTicketTitle { color: @textPrimary@; font-size: 13px; font-weight: 600; }
QLabel#chatTicketGoal { color: @textSecondary@; font-size: 12px; }
QLabel#chatTicketActivity { color: @textPrimary@; font-size: 12px; }
QLabel#chatTicketMeta { color: @textMuted@; font-size: 11px; }
QLabel#chatTicketBlocked { color: @danger@; font-size: 12px; font-weight: 500; }
QLabel#chatCheckLabel { font-size: 11px; font-weight: 500; }
QLabel#chatCheckLabel[passed="true"] { color: @success@; }
QLabel#chatCheckLabel[passed="false"] { color: @danger@; }
QLabel#chatStatusPill { border-radius: 8px; padding: 2px 8px; font-size: 10px; font-weight: 600; background: @bgMuted@; color: @textSecondary@; }
QLabel#chatStatusPill[status="Working"] { background: @infoSoft@; color: @info@; }
QLabel#chatStatusPill[status="Review"] { background: @violetSoft@; color: @violet@; }
QLabel#chatStatusPill[status="Done"] { background: @successSoft@; color: @success@; }
QLabel#chatStatusPill[status="Blocked"], QLabel#chatStatusPill[status="Failed"] { background: @dangerSoft@; color: @danger@; }
QPushButton#chatTicketOpen { background: @bgSubtle@; color: @textPrimary@; border: 1px solid @border@; border-radius: 7px; padding: 4px 10px; font-size: 11px; }
QPushButton#chatTicketOpen:hover { background: @bgHover@; border-color: @borderStrong@; }
QPushButton#chatTicketRetry { background: @violet@; color: @violetFg@; border: none; border-radius: 7px; padding: 4px 10px; font-size: 11px; font-weight: 600; }
QPushButton#chatTicketRetry:hover { background: @violetHover@; }
QLabel#chatNoteKind { border-radius: 6px; padding: 2px 6px; font-size: 9px; font-weight: 600; background: @bgMuted@; color: @textSecondary@; }
QLabel#chatNoteKind[kind="decision"] { background: @infoSoft@; color: @info@; }
QLabel#chatNoteKind[kind="interface"] { background: @violetSoft@; color: @violet@; }
QLabel#chatNoteKind[kind="gotcha"] { background: @warningSoft@; color: @warning@; }
QLabel#chatNoteKind[kind="blocker"] { background: @dangerSoft@; color: @danger@; }
QLabel#chatNoteKind[kind="result"] { background: @successSoft@; color: @success@; }
QLabel#chatNoteKind[kind="goal"], QLabel#chatNoteKind[kind="checks"] { background: @violetSoft@; color: @violet@; }
QLabel#chatNoteTask { color: @textMuted@; font-size: 10px; }
QLabel#chatNoteBody { color: @textPrimary@; font-size: 12px; }
QLabel#chatNoteMeta { color: @textSecondary@; font-size: 11px; }
)") + QStringLiteral(R"(
QFrame#chatEmptyState { background: @bgContainer@; border: 1px dashed @borderStrong@; border-radius: 12px; }
QLabel#chatEmptyTitle { color: @textPrimary@; font-size: 14px; font-weight: 600; }
QLabel#chatEmptyDesc { color: @textMuted@; font-size: 12px; }
QLabel#chatSearchSummary { color: @textMuted@; font-size: 11px; }
QFrame#chatComposerBar { background: transparent; border: none; border-top: 1px solid @border@; }
QFrame#chatComposerCard { background: @bgContainer@; border: 1px solid @borderStrong@; border-radius: 12px; }
QLabel#chatComposerTarget { background: @violetSoft@; color: @violet@; border-radius: 8px; font-size: 11px; font-weight: 700; }
QPlainTextEdit#chatComposerInput { background: transparent; border: none; color: @textPrimary@; font-size: 13px; padding: 2px 0; }
QPushButton#chatSendButton { background: @violet@; color: @violetFg@; border: none; border-radius: 8px; padding: 6px 14px; font-size: 12px; font-weight: 600; }
QPushButton#chatSendButton:hover { background: @violetHover@; }
QPushButton#chatSendButton:disabled { background: @bgMuted@; color: @textMuted@; }
QLabel#chatComposerHint { color: @textMuted@; font-size: 10px; }
#chatContextPane { background: @bgSubtle@; border-left: 1px solid @border@; border-top-right-radius: 14px; border-bottom-right-radius: 14px; }
#chatContextPane QScrollArea, #chatContextPane QScrollArea > QWidget > QWidget { background: transparent; border: none; }
#chatContextPane QLabel#chatSectionLabel { padding: 0; }
QLabel#chatContextName { color: @textPrimary@; font-size: 15px; font-weight: 600; }
QLabel#chatContextFolder { color: @textMuted@; font-size: 11px; }
QLabel#chatContextGoal { color: @textSecondary@; font-size: 12px; }
QProgressBar#chatProgressBar { background: @bgMuted@; border: none; border-radius: 4px; }
QProgressBar#chatProgressBar::chunk { background: @violet@; border-radius: 4px; }
QLabel#chatContextProgress { color: @textSecondary@; font-size: 11px; }
QFrame#chatStatCard { background: @bgContainer@; border: 1px solid @border@; border-radius: 9px; }
QLabel#chatStatDone, QLabel#chatStatSpend, QLabel#chatStatIteration, QLabel#chatStatTokens { color: @textPrimary@; font-size: 15px; font-weight: 600; }
QLabel#chatStatCaption { color: @textMuted@; font-size: 10px; }
QPushButton#chatContextTicket { background: @bgContainer@; color: @textPrimary@; border: 1px solid @border@; border-radius: 8px; padding: 7px 9px; font-size: 11px; text-align: left; }
QPushButton#chatContextTicket:hover { background: @bgHover@; border-color: @borderStrong@; }
QLabel#chatContextNoTickets { color: @textMuted@; font-size: 11px; }
QLabel#chatContextNotes { color: @textSecondary@; font-size: 11px; }
QLabel#chatContextTeam { color: @textSecondary@; font-size: 11px; }
QPushButton#chatContextBoardButton { background: @violet@; color: @violetFg@; border: none; border-radius: 8px; padding: 8px 12px; font-size: 12px; font-weight: 600; }
QPushButton#chatContextBoardButton:hover { background: @violetHover@; }
QPushButton#chatContextSettingsButton { background: @bgContainer@; color: @textSecondary@; border: 1px solid @border@; border-radius: 8px; padding: 7px 12px; font-size: 11px; }
QPushButton#chatContextSettingsButton:hover { background: @bgHover@; color: @textPrimary@; }
QPushButton#chatReplyButton { background: transparent; color: @textMuted@; border: 1px solid transparent; border-radius: 6px; padding: 1px 6px; font-size: 10px; font-weight: 500; }
QPushButton#chatReplyButton:hover { background: @bgSubtle@; color: @textPrimary@; border-color: @border@; }
QPushButton#chatMentionButton { background: @bgSubtle@; color: @textSecondary@; border: 1px solid @border@; border-radius: 8px; font-size: 14px; font-weight: 700; padding: 0; }
QPushButton#chatMentionButton:hover { background: @bgHover@; color: @violet@; border-color: @violetBorder@; }
QPushButton#chatCreateBotButton { background: @bgSubtle@; color: @textPrimary@; border: 1px solid @border@; border-radius: 8px; padding: 5px 9px; font-size: 11px; font-weight: 600; }
QPushButton#chatCreateBotButton:hover { background: @bgHover@; border-color: @borderStrong@; }
QFrame#chatReplyBar { background: @violetSoft@; border: 1px solid @violetBorder@; border-radius: 9px; }
QLabel#chatReplyLabel { color: @violet@; font-size: 11px; font-weight: 600; }
QPushButton#chatReplyCancel { background: transparent; color: @textSecondary@; border: none; border-radius: 5px; padding: 2px 6px; font-size: 11px; }
QPushButton#chatReplyCancel:hover { background: @bgHover@; color: @textPrimary@; }
QLabel#chatReplyQuote { color: @textMuted@; font-size: 10px; font-style: italic; }
QLabel#chatRecipient { color: @textMuted@; font-size: 10px; font-weight: 500; }
QFrame#chatGenUiCard { background: @bgContainer@; border: 1px solid @borderStrong@; border-radius: 12px; }
QFrame#chatGenUiCard[tone="success"] { border-color: @success@; }
QFrame#chatGenUiCard[tone="warning"] { border-color: @warning@; }
QFrame#chatGenUiCard[tone="danger"] { border-color: @danger@; }
QLabel#chatGenUiGlyph { background: @violetSoft@; color: @violet@; border-radius: 8px; font-size: 14px; font-weight: 700; }
QLabel#chatGenUiTitle { color: @textPrimary@; font-size: 13px; font-weight: 600; }
QLabel#chatGenUiSubtitle { color: @textMuted@; font-size: 11px; }
QLabel#chatGenUiBody { color: @textSecondary@; font-size: 12px; }
QLabel#chatGenUiBadge { background: @bgMuted@; color: @textSecondary@; border-radius: 5px; padding: 2px 6px; font-size: 9px; font-weight: 700; }
QFrame#chatGenUiItem { background: @bgSubtle@; border: 1px solid @border@; border-radius: 9px; }
QLabel#chatGenUiItemBadge { background: @violetSoft@; color: @violet@; border-radius: 5px; padding: 1px 5px; font-size: 9px; font-weight: 600; }
QLabel#chatGenUiItemTitle { color: @textPrimary@; font-size: 12px; font-weight: 600; }
QLabel#chatGenUiItemSubtitle { color: @textSecondary@; font-size: 11px; }
QLabel#chatGenUiItemDetail { color: @textSecondary@; font-size: 11px; }
QLabel#chatGenUiMeta { color: @textMuted@; font-size: 10px; }
QLabel#chatGenUiValue { color: @textPrimary@; font-size: 12px; font-weight: 600; }
QLabel#chatGenUiStatus { border-radius: 7px; padding: 1px 7px; font-size: 9px; font-weight: 600; background: @bgMuted@; color: @textSecondary@; }
QLabel#chatGenUiStatus[status="Working"], QLabel#chatGenUiCountChip[status="Working"] { background: @infoSoft@; color: @info@; }
QLabel#chatGenUiStatus[status="Review"], QLabel#chatGenUiCountChip[status="Review"] { background: @violetSoft@; color: @violet@; }
QLabel#chatGenUiStatus[status="Done"], QLabel#chatGenUiCountChip[status="Done"] { background: @successSoft@; color: @success@; }
QLabel#chatGenUiStatus[status="Blocked"], QLabel#chatGenUiStatus[status="Failed"], QLabel#chatGenUiCountChip[status="Blocked"] { background: @dangerSoft@; color: @danger@; }
QLabel#chatGenUiCountChip { border-radius: 7px; padding: 2px 7px; font-size: 10px; font-weight: 600; background: @bgMuted@; color: @textSecondary@; }
QPushButton#chatGenUiAction { background: @bgContainer@; color: @textPrimary@; border: 1px solid @border@; border-radius: 7px; padding: 4px 9px; font-size: 10px; font-weight: 600; }
QPushButton#chatGenUiAction:hover { background: @bgHover@; border-color: @borderStrong@; }
QPushButton#chatGenUiAction[tone="primary"] { background: @violet@; color: @violetFg@; border: none; }
QPushButton#chatGenUiAction[tone="primary"]:hover { background: @violetHover@; }
QFrame#chatGenUiStat { background: @bgSubtle@; border: 1px solid @border@; border-radius: 8px; }
QLabel#chatGenUiStatValue { color: @textPrimary@; font-size: 15px; font-weight: 600; }
QLabel#chatGenUiStatLabel { color: @textMuted@; font-size: 10px; }
QProgressBar#chatGenUiProgress { background: @bgMuted@; border: none; border-radius: 3px; }
QProgressBar#chatGenUiProgress::chunk { background: @violet@; border-radius: 3px; }
QLabel#chatGenUiTableHeader { color: @textMuted@; font-size: 10px; font-weight: 700; }
QLabel#chatGenUiTableCell { color: @textPrimary@; font-size: 11px; }
QLabel#chatContextProjects { color: @textSecondary@; font-size: 11px; }
QScrollBar:vertical { width: 8px; background: transparent; margin: 2px; }
QScrollBar::handle:vertical { background: @scrollHandle@; border-radius: 4px; min-height: 28px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
)");
    auto tok = [&q](const QString& key, const QString& value) { q.replace(key, value); };
    tok(QStringLiteral("@bgLayout@"), bgLayout);
    tok(QStringLiteral("@bgBase@"), bgBase);
    tok(QStringLiteral("@bgContainer@"), bgContainer);
    tok(QStringLiteral("@bgSubtle@"), bgSubtle);
    tok(QStringLiteral("@bgElevated@"), bgElevated);
    tok(QStringLiteral("@bgMuted@"), bgMuted);
    tok(QStringLiteral("@bgInset@"), bgInset);
    tok(QStringLiteral("@bgHover@"), bgHover);
    tok(QStringLiteral("@bgActive@"), bgActive);
    tok(QStringLiteral("@textPrimary@"), textPrimary);
    tok(QStringLiteral("@textSecondary@"), textSecondary);
    tok(QStringLiteral("@textMuted@"), textMuted);
    tok(QStringLiteral("@border@"), border);
    tok(QStringLiteral("@borderStrong@"), borderStrong);
    tok(QStringLiteral("@violet@"), violet);
    tok(QStringLiteral("@violetHover@"), violetHover);
    tok(QStringLiteral("@violetSoft@"), violetSoft);
    tok(QStringLiteral("@violetFg@"), violetFg);
    tok(QStringLiteral("@violetBorder@"), violetBorder);
    tok(QStringLiteral("@success@"), success);
    tok(QStringLiteral("@successSoft@"), successSoft);
    tok(QStringLiteral("@warning@"), warning);
    tok(QStringLiteral("@warningSoft@"), warningSoft);
    tok(QStringLiteral("@warningBorder@"), warningBorder);
    tok(QStringLiteral("@danger@"), danger);
    tok(QStringLiteral("@dangerSoft@"), dangerSoft);
    tok(QStringLiteral("@dangerBorder@"), dangerBorder);
    tok(QStringLiteral("@info@"), info);
    tok(QStringLiteral("@infoSoft@"), infoSoft);
    tok(QStringLiteral("@scrollHandle@"), scrollHandle);
    setStyleSheet(q);

    for (QLineEdit* edit : {search_}) {
        if (!edit) continue;
        QPalette pal = edit->palette();
        pal.setColor(QPalette::PlaceholderText, th.textMuted);
        edit->setPalette(pal);
    }
    if (composerInput_) {
        QPalette pal = composerInput_->palette();
        pal.setColor(QPalette::PlaceholderText, th.textMuted);
        composerInput_->setPalette(pal);
    }
    if (workspaceAvatar_) workspaceAvatar_->update();
    for (QWidget* w : findChildren<QWidget*>()) w->update();
}

void TeamChatWorkspace::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (!detailsUserToggled_) {
        const bool want = width() >= 1080;
        if (want != detailsVisible_) {
            detailsVisible_ = want;
            updateContextVisibility();
        }
    } else {
        updateContextVisibility();
    }
}

void TeamChatWorkspace::showChannel(const QString& channelId)
{
    selectChannel(channelId);
}

void TeamChatWorkspace::selectChannel(const QString& channelId)
{
    if (channelId != QStringLiteral("general") && channelId != QStringLiteral("projects")
        && channelId != QStringLiteral("tickets") && channelId != QStringLiteral("activity")
        && channelId != QStringLiteral("context"))
        return;
    channelId_ = channelId;
    activeRoleId_.clear();
    scrollToBottomNext_ = true;
    updateHeader();
    updateSidebar();
    updateComposerForChannel();
    rebuildFeed();
}

void TeamChatWorkspace::setActiveRole(const QString& roleId)
{
    activeRoleId_ = roleId;
    updateSidebar();
}

void TeamChatWorkspace::updateContextVisibility()
{
    if (!contextPane_) return;
    const bool visible = detailsUserToggled_ ? detailsVisible_ : (width() >= 1080);
    if (!detailsUserToggled_) detailsVisible_ = visible;
    contextPane_->setVisible(visible);
    if (detailsButton_) {
        const QSignalBlocker blocker(detailsButton_);
        detailsButton_->setChecked(visible);
        detailsButton_->setToolTip(visible ? QStringLiteral("Hide workspace context")
                                           : QStringLiteral("Show workspace context"));
    }
}

void TeamChatWorkspace::updateComposerForChannel()
{
    if (!composerInput_) return;
    QString placeholder;
    if (!replyRoleId_.isEmpty())
        placeholder = QStringLiteral("Reply to %1…").arg(replySender_.isEmpty() ? replyRoleId_ : replySender_);
    else if (channelId_ == QStringLiteral("projects"))
        placeholder = QStringLiteral("Ask PM about projects or create a workspace…");
    else if (channelId_ == QStringLiteral("tickets"))
        placeholder = QStringLiteral("Ask PM to add, split or reprioritize work…");
    else if (channelId_ == QStringLiteral("activity"))
        placeholder = QStringLiteral("Ask PM about progress or next steps…");
    else if (channelId_ == QStringLiteral("context"))
        placeholder = QStringLiteral("Ask PM to record a decision or update shared context…");
    else
        placeholder = QStringLiteral("Message #general — @mention a bot, reply, or ask your PM…");
    composerInput_->setPlaceholderText(placeholder);
    if (sendButton_)
        sendButton_->setEnabled(runner_ && runner_->hasProject()
                                && !composerInput_->toPlainText().trimmed().isEmpty());
    if (composerTarget_) {
        composerTarget_->setText(replyRoleId_.isEmpty() ? QStringLiteral("PM") : QStringLiteral("@"));
        composerTarget_->setToolTip(replyRoleId_.isEmpty()
            ? QStringLiteral("Messages route to your Project Manager unless you @mention or reply to a bot")
            : QStringLiteral("Replying to %1").arg(replySender_));
    }
}

void TeamChatWorkspace::updateReplyBar()
{
    if (!replyBar_) return;
    const bool active = !replyRoleId_.isEmpty();
    replyBar_->setVisible(active && runner_ && runner_->hasProject());
    if (active && replyLabel_) {
        replyLabel_->setText(QStringLiteral("↳ Replying to %1")
                                 .arg(replySender_.isEmpty() ? replyRoleId_ : replySender_));
    }
    updateComposerForChannel();
}

void TeamChatWorkspace::insertMention(const QString& name)
{
    if (!composerInput_ || name.trimmed().isEmpty()) return;
    QTextCursor cursor = composerInput_->textCursor();
    QString prefix;
    if (cursor.position() > 0) {
        const QString before = composerInput_->toPlainText().left(cursor.position());
        if (!before.endsWith(QLatin1Char(' ')) && !before.endsWith(QLatin1Char('\n'))
            && !before.endsWith(QLatin1Char('\t')))
            prefix = QStringLiteral(" ");
    }
    cursor.insertText(prefix + QLatin1Char('@') + name.trimmed() + QLatin1Char(' '));
    composerInput_->setTextCursor(cursor);
    composerInput_->setFocus();
}

void TeamChatWorkspace::openWorkspaceMenu()
{
    if (!workspaceSwitch_) return;
    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("chatWorkspaceMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    QVector<TeamProject> all = runner_ ? runner_->projects() : QVector<TeamProject>{};
    const QString currentId = runner_ && runner_->hasProject() ? runner_->project().id : QString();
    if (runner_ && runner_->hasProject()) {
        bool found = false;
        for (TeamProject& p : all) {
            if (p.id == currentId) {
                p = runner_->project();
                found = true;
            }
        }
        if (!found) all.prepend(runner_->project());
    }
    for (const TeamProject& p : all) {
        int done = 0;
        for (const Ticket& t : p.tickets)
            if (t.status == TicketStatus::Done) ++done;
        QAction* action = menu->addAction(
            QStringLiteral("%1  ·  %2 · %3/%4 done")
                .arg(p.name, genUiProjectStateText(p)).arg(done).arg(p.tickets.size()));
        action->setObjectName(QStringLiteral("chatWorkspaceAction_") + p.id);
        action->setCheckable(true);
        action->setChecked(p.id == currentId);
        QObject::connect(action, &QAction::triggered, this, [this, id = p.id] {
            if (runner_ && runner_->openProject(id)) {
                scrollToBottomNext_ = true;
                refresh();
            }
        });
    }
    if (!all.isEmpty()) menu->addSeparator();
    QAction* create = menu->addAction(QStringLiteral("＋ New workspace…"));
    create->setObjectName(QStringLiteral("chatWorkspaceNewAction"));
    QObject::connect(create, &QAction::triggered, this, [this] {
        if (onOpenSetup) onOpenSetup();
    });
    menu->popup(workspaceSwitch_->mapToGlobal(QPoint(0, workspaceSwitch_->height() + 4)));
}

void TeamChatWorkspace::openCreateBotDialog()
{
    if (!runner_ || !runner_->hasProject()) return;
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("chatCreateBotDialog"));
    dialog.setWindowTitle(QStringLiteral("Create a bot"));
    dialog.setMinimumWidth(420);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(10);
    auto* heading = new QLabel(QStringLiteral("Create a bot or sub-bot"), &dialog);
    heading->setObjectName(QStringLiteral("chatBotDialogTitle"));
    layout->addWidget(heading);
    auto* hint = new QLabel(QStringLiteral("Bots you create here join the team chat and sidebar immediately. "
                                           "Choose a parent bot to make this a sub-bot."), &dialog);
    hint->setObjectName(QStringLiteral("chatBotDialogHint"));
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* form = new QFormLayout;
    form->setSpacing(8);
    auto* nameEdit = new QLineEdit(&dialog);
    nameEdit->setObjectName(QStringLiteral("chatBotNameEdit"));
    nameEdit->setPlaceholderText(QStringLiteral("Bot name (e.g. Tester, Docs writer)"));
    form->addRow(QStringLiteral("Name"), nameEdit);
    auto* kindCombo = new QComboBox(&dialog);
    kindCombo->setObjectName(QStringLiteral("chatBotKindCombo"));
    kindCombo->addItem(QStringLiteral("Junior"), int(RoleKind::Junior));
    kindCombo->addItem(QStringLiteral("Senior"), int(RoleKind::Senior));
    kindCombo->addItem(QStringLiteral("Lead"), int(RoleKind::Lead));
    kindCombo->addItem(QStringLiteral("Manager"), int(RoleKind::Manager));
    form->addRow(QStringLiteral("Role kind"), kindCombo);
    auto* parentCombo = new QComboBox(&dialog);
    parentCombo->setObjectName(QStringLiteral("chatBotParentCombo"));
    parentCombo->addItem(QStringLiteral("You (top-level bot)"), QStringLiteral("user"));
    for (const Role& role : sortedRoles(runner_->roles())) {
        parentCombo->addItem(QStringLiteral("%1 · %2").arg(role.name, roleKindName(role.kind)), role.id);
    }
    form->addRow(QStringLiteral("Created by"), parentCombo);
    layout->addLayout(form);

    auto* promptEdit = new QPlainTextEdit(&dialog);
    promptEdit->setObjectName(QStringLiteral("chatBotPromptEdit"));
    promptEdit->setPlaceholderText(QStringLiteral("What should this bot do? (optional — a sensible default is used)"));
    promptEdit->setFixedHeight(92);
    layout->addWidget(new QLabel(QStringLiteral("Instructions"), &dialog));
    layout->addWidget(promptEdit);
    auto* error = new QLabel(&dialog);
    error->setObjectName(QStringLiteral("chatBotError"));
    error->setWordWrap(true);
    error->hide();
    layout->addWidget(error);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Create bot"));
    buttons->button(QDialogButtonBox::Ok)->setObjectName(QStringLiteral("chatBotCreateConfirm"));
    buttons->button(QDialogButtonBox::Cancel)->setObjectName(QStringLiteral("chatBotCreateCancel"));
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const QString name = nameEdit->text().trimmed();
        if (name.isEmpty()) {
            error->setText(QStringLiteral("Enter a name for the bot."));
            error->show();
            return;
        }
        const RoleKind kind = static_cast<RoleKind>(kindCombo->currentData().toInt());
        const QString parentId = parentCombo->currentData().toString();
        QString prompt = promptEdit->toPlainText().trimmed();
        if (prompt.isEmpty()) {
            prompt = QStringLiteral("You are %1, a %2 bot in the LazyCoder team. Work toward the project goal, "
                                    "share concise updates in team chat, and ask other bots for what you need.")
                         .arg(name, roleKindName(kind));
        }
        const QString createdBy = parentId == QStringLiteral("user") ? QStringLiteral("user") : parentId;
        const QString botId = runner_->createBot(name, kind, prompt, QString(), createdBy,
                                                 parentId == QStringLiteral("user") ? QString() : parentId);
        if (botId.isEmpty()) {
            error->setText(QStringLiteral("A bot named “%1” already exists or the details are invalid.").arg(name));
            error->show();
            return;
        }
        dialog.accept();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() == QDialog::Accepted) {
        if (channelId_ != QStringLiteral("general"))
            selectChannel(QStringLiteral("general"));
        else
            refresh();
    }
}

void TeamChatWorkspace::refresh()
{
    if (refreshing_) return;
    refreshing_ = true;
    updateContextPane();
    updateHeader();
    updateBanner();
    updateSidebar();
    updateComposerForChannel();
    rebuildFeed();
    updateContextVisibility();
    refreshing_ = false;
}

void TeamChatWorkspace::updateHeader()
{
    if (!headerTitle_) return;
    QString title = QStringLiteral("general");
    QString topic = QStringLiteral("Talk to any bot with @mentions or replies — or ask your PM");
    if (channelId_ == QStringLiteral("projects")) {
        title = QStringLiteral("projects");
        topic = QStringLiteral("All workspaces and their live status");
    } else if (channelId_ == QStringLiteral("tickets")) {
        title = QStringLiteral("tickets");
        topic = QStringLiteral("Ticket progress, checks and reviews");
    } else if (channelId_ == QStringLiteral("activity")) {
        title = QStringLiteral("activity");
        topic = QStringLiteral("Hand-offs, reviews and system events");
    } else if (channelId_ == QStringLiteral("context")) {
        title = QStringLiteral("shared-context");
        topic = QStringLiteral("Decisions, interfaces and acceptance checks");
    }
    headerTitle_->setText(title);
    headerTopic_->setText(topic);
    if (headerGlyph_) headerGlyph_->setText(QStringLiteral("#"));

    if (!runner_ || !runner_->hasProject()) {
        statePill_->setText(QStringLiteral("No project"));
        statePill_->setProperty("state", QStringLiteral("No project"));
        repolish(statePill_);
        progressLabel_->clear();
        if (pauseButton_) pauseButton_->setEnabled(false);
        return;
    }
    const TeamProject& project = runner_->project();
    const QString state = teamStateText(runner_);
    statePill_->setText(QStringLiteral("● ") + state);
    statePill_->setProperty("state", state);
    repolish(statePill_);
    int done = 0;
    for (const Ticket& t : runner_->tickets())
        if (t.status == TicketStatus::Done) ++done;
    progressLabel_->setText(runner_->planning() && runner_->tickets().isEmpty()
                                ? QStringLiteral("Planning…")
                                : QStringLiteral("%1 of %2 done").arg(done).arg(runner_->tickets().size()));
    if (pauseButton_) {
        pauseButton_->setEnabled(true);
        pauseButton_->setText(runner_->paused() ? QStringLiteral("Resume") : QStringLiteral("Pause"));
    }
    Q_UNUSED(project);
}

void TeamChatWorkspace::updateBanner()
{
    if (!bannerHolder_ || !statusBanner_) return;
    if (!runner_ || !runner_->hasProject()) {
        bannerHolder_->hide();
        return;
    }
    const TeamProject& project = runner_->project();
    const QVector<Ticket>& tickets = runner_->tickets();
    const bool planning = runner_->planning();
    const bool paused = runner_->paused();
    const QString stopReason = runner_->stopReason();
    const bool limitStop = stopReason.contains(QStringLiteral("iterations"), Qt::CaseInsensitive)
        || stopReason.contains(QStringLiteral("Cost cap"), Qt::CaseInsensitive)
        || stopReason.contains(QStringLiteral("Time cap"), Qt::CaseInsensitive)
        || stopReason.contains(QStringLiteral("improvement"), Qt::CaseInsensitive);
    int blocked = 0;
    for (const Ticket& t : tickets)
        if (t.status == TicketStatus::Blocked || t.status == TicketStatus::Failed) ++blocked;

    QString text, tone = QStringLiteral("info"), mainText, mainAction, altText, altAction;
    bool mainEnabled = true;
    bool show = true;
    if (planning) {
        text = QStringLiteral("Tech lead is planning… tickets will appear here as soon as the plan lands.");
        mainText = QStringLiteral("Planning…");
        mainAction = QStringLiteral("none");
        mainEnabled = false;
        tone = QStringLiteral("info");
    } else if (!stopReason.isEmpty() && !(paused && stopReason == QStringLiteral("Paused by user"))) {
        text = QStringLiteral("Stopped: ") + stopReason;
        tone = QStringLiteral("danger");
        if (limitStop) {
            mainText = QStringLiteral("Raise limit");
            mainAction = QStringLiteral("raiseLimit");
        } else {
            mainText = QStringLiteral("Resume");
            mainAction = QStringLiteral("resumeStop");
        }
    } else if (paused) {
        text = QStringLiteral("Team paused. Resume when ready — queued instructions stay queued.");
        tone = QStringLiteral("warning");
        mainText = QStringLiteral("Resume");
        mainAction = QStringLiteral("resumePause");
    } else if (runner_->stage() == 0 && tickets.isEmpty()) {
        text = QStringLiteral("No tickets yet — make a plan with the tech lead.");
        tone = QStringLiteral("info");
        mainText = QStringLiteral("Make plan");
        mainAction = QStringLiteral("makePlan");
        altText = QStringLiteral("Edit project");
        altAction = QStringLiteral("editProject");
    } else if (runner_->stage() == 0 && !tickets.isEmpty()) {
        text = QStringLiteral("Plan ready. Review the tickets, then approve and start.");
        tone = QStringLiteral("info");
        mainText = QStringLiteral("Approve and start");
        mainAction = QStringLiteral("approve");
        altText = QStringLiteral("View tickets");
        altAction = QStringLiteral("showTickets");
    } else if (blocked > 0 && runner_->stage() == 1 && !paused) {
        text = QStringLiteral("%1 ticket%2 need%3 attention — open #tickets to review or retry in chat.")
                   .arg(blocked)
                   .arg(blocked == 1 ? QString() : QStringLiteral("s"))
                   .arg(blocked == 1 ? QStringLiteral("s") : QString());
        tone = QStringLiteral("warning");
        mainText = QStringLiteral("View tickets");
        mainAction = QStringLiteral("showTickets");
    } else {
        show = false;
    }
    Q_UNUSED(project);

    bannerAction_ = mainAction;
    bannerAltAction_ = altAction;
    if (!show) {
        bannerHolder_->hide();
        return;
    }
    bannerHolder_->show();
    statusBanner_->setProperty("tone", tone);
    repolish(statusBanner_);
    bannerText_->setText(text);
    bannerMain_->setText(mainText);
    bannerMain_->setEnabled(mainEnabled);
    bannerMain_->setVisible(!mainText.isEmpty());
    if (altText.isEmpty()) {
        bannerAlt_->hide();
    } else {
        bannerAlt_->setText(altText);
        bannerAlt_->show();
    }
}

void TeamChatWorkspace::runBannerAction(const QString& action)
{
    if (!runner_ || !runner_->hasProject() || action.isEmpty() || action == QStringLiteral("none"))
        return;
    if (action == QStringLiteral("resumePause")) {
        runner_->setPaused(false);
    } else if (action == QStringLiteral("makePlan")) {
        runner_->makePlan();
    } else if (action == QStringLiteral("approve")) {
        runner_->approveAndStart();
    } else if (action == QStringLiteral("resumeStop")) {
        runner_->resumeAfterStop();
    } else if (action == QStringLiteral("raiseLimit")) {
        const QString reason = runner_->stopReason();
        int maxIter = runner_->maxIterations();
        double cost = runner_->costCapUsd();
        int minutes = runner_->timeCapMinutes();
        if (reason.contains(QStringLiteral("iterations"), Qt::CaseInsensitive)
            || reason.contains(QStringLiteral("improvement"), Qt::CaseInsensitive))
            maxIter = runner_->iteration() + 10;
        if (reason.contains(QStringLiteral("Cost cap"), Qt::CaseInsensitive) && cost > 0)
            cost *= 2.0;
        if (reason.contains(QStringLiteral("Time cap"), Qt::CaseInsensitive))
            minutes += 30;
        runner_->setLimits(maxIter, cost, minutes);
        runner_->resumeAfterStop();
    } else if (action == QStringLiteral("showTickets")) {
        selectChannel(QStringLiteral("tickets"));
        return;
    } else if (action == QStringLiteral("openBoard")) {
        if (onOpenBoard) onOpenBoard();
        return;
    } else if (action == QStringLiteral("editProject")) {
        if (onOpenSetup) onOpenSetup();
        return;
    }
    refresh();
}

void TeamChatWorkspace::updateSidebar()
{
    if (!workspaceName_) return;
    const Theme& th = ThemeManager::instance().theme();
    const bool hasProject = runner_ && runner_->hasProject();
    if (!hasProject) {
        workspaceName_->setText(QStringLiteral("Team workspace"));
        workspaceSub_->setText(QStringLiteral("No workspace open"));
        workspaceName_->setToolTip(QStringLiteral("No team workspace open"));
        if (workspaceAvatar_)
            workspaceAvatar_->setContent(QStringLiteral("LC"), th.violet, th.violetFg);
    } else {
        const TeamProject& project = runner_->project();
        const QString elidedName = QFontMetrics(uiFont(13, QFont::DemiBold))
                                       .elidedText(project.name, Qt::ElideRight, 132);
        workspaceName_->setText(elidedName.isEmpty() ? project.name : elidedName);
        workspaceName_->setToolTip(project.name + QLatin1Char('\n') + project.folder);
        workspaceSub_->setText(QStringLiteral("%1 teammates · %2")
                                   .arg(runner_->roles().size())
                                   .arg(teamStateText(runner_)));
        workspaceSub_->setToolTip(project.folder);
        if (workspaceAvatar_)
            workspaceAvatar_->setContent(initialsForName(project.name), th.violet, th.violetFg);
    }

    const int pmLive = hasProject && (runner_->roleRunning(QStringLiteral("pm")) || runner_->planning());
    int openTickets = 0;
    if (hasProject) {
        for (const Ticket& t : runner_->tickets())
            if (t.status != TicketStatus::Done) ++openTickets;
    }
    const int activityCount = hasProject ? runner_->activityFeed().size() : 0;

    const auto setChannelBadge = [this](const QString& id, const QString& badge, bool accent) {
        TeamNavButton* button = channelButtons_.value(id, nullptr);
        if (!button) return;
        button->setBadge(badge, accent);
        const bool active = activeRoleId_.isEmpty() && channelId_ == id;
        button->setActive(active);
        button->setProperty("active", active);
    };
    const int projectCount = hasProject
        ? qMax(1, int(runner_->projects().size())) : int(runner_->projects().size());
    setChannelBadge(QStringLiteral("general"), pmLive ? QStringLiteral("live") : QString(), true);
    setChannelBadge(QStringLiteral("projects"), projectCount > 0 ? QString::number(projectCount) : QString(), false);
    setChannelBadge(QStringLiteral("tickets"), openTickets > 0 ? QString::number(openTickets) : QString(), false);
    setChannelBadge(QStringLiteral("activity"),
                    activityCount > 0 ? QString::number(qMin(activityCount, 999)) : QString(), false);
    setChannelBadge(QStringLiteral("context"),
                    contextNoteCount_ > 0 ? QString::number(contextNoteCount_) : QString(), false);

    const QVector<Role> allRoles = sortedRoles(hasProject ? runner_->roles() : QVector<Role>{});
    QStringList ids;
    for (const Role& role : allRoles) ids.append(role.id);
    if (ids != roleOrder_) {
        clearLayout(roleListLayout_);
        roleButtons_.clear();
        roleOrder_ = ids;
        for (const Role& role : allRoles) {
            auto* button = new TeamNavButton(TeamNavButton::Kind::Role, nullptr);
            button->setObjectName(QStringLiteral("chatRoleItem"));
            button->setProperty("roleId", role.id);
            QObject::connect(button, &QPushButton::clicked, this, [this, id = role.id] {
                activeRoleId_ = id;
                updateSidebar();
                if (onOpenRole) onOpenRole(id);
            });
            roleListLayout_->addWidget(button);
            roleButtons_.insert(role.id, button);
        }
    }

    for (const Role& role : allRoles) {
        TeamNavButton* button = roleButtons_.value(role.id, nullptr);
        if (!button) continue;
        const QString state = runner_->roleState(role.id);
        const QString activity = runner_->roleActivity(role.id);
        const QString ticket = runner_->roleCurrentTicket(role.id);
        QString subtitle;
        if (role.kind == RoleKind::Lead && runner_->planning()) {
            subtitle = QStringLiteral("Planning…");
        } else if (state == QStringLiteral("blocked")) {
            subtitle = ticket.isEmpty() ? QStringLiteral("Blocked")
                                        : QStringLiteral("Blocked · ") + ticket.section(QLatin1Char(' '), 0, 0);
        } else if (!activity.isEmpty() && activity != QStringLiteral("Idle")) {
            subtitle = activity;
        } else if (state == QStringLiteral("working")) {
            subtitle = QStringLiteral("Working");
        } else if (state == QStringLiteral("reviewing")) {
            subtitle = QStringLiteral("Reviewing");
        } else {
            subtitle = QStringLiteral("Idle");
        }
        if (!role.parentId.isEmpty()) {
            const QString parentName = runner_->roleNameFor(role.parentId);
            subtitle = QStringLiteral("↳ %1").arg(subtitle);
            Q_UNUSED(parentName);
        }
        QString modelText = role.modelLabel.isEmpty() ? role.modelId : role.modelLabel;
        if (role.id == QStringLiteral("pm") && modelText.isEmpty()) modelText = QStringLiteral("Inherit");
        const TeamRoleUsage usage = runner_->roleUsage(role.id);
        const QString badge = state == QStringLiteral("blocked") ? QStringLiteral("!") : QString();
        button->setRole(role, state, subtitle, badge);
        button->setActive(activeRoleId_ == role.id);
        button->setProperty("roleState", state);
        button->setProperty("roleParentId", role.parentId);
        button->setProperty("roleModel", modelText);
        button->setProperty("currentTicket", ticket);
        button->setProperty("roleTokens", usage.totalTokens);
        button->setProperty("roleCost", usage.hasCost ? usage.cost : QVariant());
        const QString costText = usage.hasCost ? lazycoder::formatUsd(usage.cost) : QStringLiteral("—");
        const QString stateDisplay = state.left(1).toUpper() + state.mid(1);
        const QString ticketText = ticket.isEmpty() ? QStringLiteral("No ticket")
                                                    : QStringLiteral("Ticket ") + ticket;
        button->setToolTip(QStringLiteral("%1\n%2 · %3\n%4\n%5 tok · %6")
                               .arg(role.name, roleKindName(role.kind), modelText, stateDisplay + QStringLiteral(" · ") + ticketText,
                                    teamFormatTokensCompact(usage.totalTokens), costText));
    }
}

void TeamChatWorkspace::updateContextPane()
{
    if (!contextName_) return;
    const bool hasProject = runner_ && runner_->hasProject();
    if (!hasProject) {
        contextNoteCount_ = 0;
        contextName_->setText(QStringLiteral("No workspace open"));
        contextFolder_->clear();
        contextGoal_->clear();
        progressBar_->setRange(0, 1);
        progressBar_->setValue(0);
        contextProgress_->clear();
        statDone_->setText(QStringLiteral("—"));
        statSpend_->setText(QStringLiteral("—"));
        statIteration_->setText(QStringLiteral("—"));
        statTokens_->setText(QStringLiteral("—"));
        clearLayout(contextTicketsLayout_);
        contextNotes_->clear();
        contextTeam_->clear();
        if (contextProjects_) contextProjects_->clear();
        return;
    }
    const TeamProject& project = runner_->project();
    contextName_->setText(project.name);
    contextFolder_->setText(QFontMetrics(uiFont(11)).elidedText(project.folder, Qt::ElideMiddle, 244));
    contextFolder_->setToolTip(project.folder);
    const QString goal = project.goal.trimmed().isEmpty() ? project.prompt.trimmed() : project.goal.trimmed();
    contextGoal_->setText(goal.isEmpty() ? QStringLiteral("No goal set yet.")
                                         : truncateChatText(goal, 520));
    contextGoal_->setToolTip(goal);

    int done = 0;
    for (const Ticket& t : runner_->tickets())
        if (t.status == TicketStatus::Done) ++done;
    const int total = runner_->tickets().size();
    progressBar_->setRange(0, qMax(1, total));
    progressBar_->setValue(done);
    contextProgress_->setText(runner_->planning() && total == 0
                                  ? QStringLiteral("Planning…")
                                  : QStringLiteral("%1 of %2 done").arg(done).arg(total));
    statDone_->setText(QStringLiteral("%1 / %2").arg(done).arg(total));
    statSpend_->setText(QStringLiteral("$%1").arg(runner_->totalCostUsd(), 0, 'f', 4));
    statIteration_->setText(runner_->maxIterations() > 0
                                ? QStringLiteral("%1 / %2").arg(runner_->iteration()).arg(runner_->maxIterations())
                                : QString::number(runner_->iteration()));
    qint64 tokens = 0;
    for (const Role& role : runner_->roles())
        tokens += runner_->roleUsage(role.id).totalTokens;
    statTokens_->setText(teamFormatTokensCompact(tokens));

    clearLayout(contextTicketsLayout_);
    const QVector<Role> roles = sortedRoles(runner_->roles());
    QVector<Ticket> sorted = runner_->tickets();
    const auto rank = [](TicketStatus s) {
        switch (s) {
        case TicketStatus::Working: return 0;
        case TicketStatus::Review: return 1;
        case TicketStatus::Blocked: return 2;
        case TicketStatus::Failed: return 3;
        case TicketStatus::Waiting: return 4;
        case TicketStatus::Done: return 5;
        }
        return 4;
    };
    std::stable_sort(sorted.begin(), sorted.end(), [&rank](const Ticket& a, const Ticket& b) {
        const int ra = rank(a.status), rb = rank(b.status);
        if (ra != rb) return ra < rb;
        return a.id < b.id;
    });
    int shown = 0;
    for (const Ticket& t : sorted) {
        if (shown >= 4) break;
        const Role* owner = findRoleById(roles, t.roleId);
        const QString ownerName = owner ? owner->name : (t.owner.isEmpty() ? QStringLiteral("Team") : t.owner);
        auto* button = new QPushButton(
            QStringLiteral("● %1  %2\n%3 · %4")
                .arg(t.id, t.title, ticketStatusText(t.status), ownerName));
        button->setObjectName(QStringLiteral("chatContextTicket"));
        button->setProperty("ticketId", t.id);
        button->setProperty("ticketStatus", ticketStatusText(t.status));
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::NoFocus);
        button->setToolTip(QStringLiteral("Open %1 in #tickets chat").arg(t.id));
        QObject::connect(button, &QPushButton::clicked, this, [this] {
            selectChannel(QStringLiteral("tickets"));
        });
        contextTicketsLayout_->addWidget(button);
        ++shown;
    }
    if (sorted.isEmpty()) {
        auto* none = new QLabel(QStringLiteral("No tickets yet — planning will fill this in."));
        none->setObjectName(QStringLiteral("chatContextNoTickets"));
        none->setWordWrap(true);
        contextTicketsLayout_->addWidget(none);
    }

    const QString notesPath = project.folder + QStringLiteral("/.lazycoder/team/notes.jsonl");
    lazycoder::team::LocalBackend backend(notesPath);
    const QVector<lazycoder::team::Note> notes = backend.allNotes();
    contextNoteCount_ = notes.size();
    if (notes.isEmpty()) {
        contextNotes_->setText(QStringLiteral("No shared notes yet — decisions, interfaces and gotchas will appear here."));
        contextNotes_->setToolTip(QString());
    } else {
        QStringList lines;
        lines << QStringLiteral("%1 note%2 shared with every role")
                     .arg(notes.size())
                     .arg(notes.size() == 1 ? QString() : QStringLiteral("s"));
        for (int i = notes.size() - 1; i >= 0 && i >= notes.size() - 3; --i) {
            const lazycoder::team::Note& note = notes.at(i);
            lines << QStringLiteral("• [%1] %2 — %3")
                         .arg(note.kind.isEmpty() ? QStringLiteral("note") : note.kind,
                              note.role.isEmpty() ? QStringLiteral("team") : note.role,
                              truncateChatText(note.summary, 110).replace(QLatin1Char('\n'), QLatin1Char(' ')));
        }
        contextNotes_->setText(lines.join(QLatin1Char('\n')));
        contextNotes_->setToolTip(QStringLiteral("%1 notes shared").arg(notes.size()));
    }

    int working = 0, reviewing = 0, blocked = 0;
    for (const Role& role : roles) {
        const QString state = runner_->roleState(role.id);
        if (state == QStringLiteral("working")) ++working;
        else if (state == QStringLiteral("reviewing")) ++reviewing;
        else if (state == QStringLiteral("blocked")) ++blocked;
    }
    QStringList teamParts;
    teamParts << QStringLiteral("%1 teammate%2").arg(roles.size()).arg(roles.size() == 1 ? QString() : QStringLiteral("s"));
    if (working) teamParts << QStringLiteral("%1 working").arg(working);
    if (reviewing) teamParts << QStringLiteral("%1 reviewing").arg(reviewing);
    if (blocked) teamParts << QStringLiteral("%1 blocked").arg(blocked);
    if (runner_->paused()) teamParts << QStringLiteral("paused");
    if (runner_->stage() == 3) teamParts << QStringLiteral("finished");
    contextTeam_->setText(teamParts.join(QStringLiteral(" · ")));

    if (contextProjects_) {
        QVector<TeamProject> all = runner_->projects();
        bool foundCurrent = false;
        for (TeamProject& p : all) {
            if (p.id == project.id) { p = project; foundCurrent = true; }
        }
        if (!foundCurrent) all.prepend(project);
        QStringList lines;
        for (int i = 0; i < all.size() && i < 6; ++i) {
            const TeamProject& p = all.at(i);
            int done = 0;
            for (const Ticket& t : p.tickets)
                if (t.status == TicketStatus::Done) ++done;
            const QString marker = p.id == project.id ? QStringLiteral("● ") : QStringLiteral("○ ");
            lines << QStringLiteral("%1%2 — %3 · %4/%5 done")
                         .arg(marker, p.name, genUiProjectStateText(p))
                         .arg(done).arg(p.tickets.size());
        }
        if (all.size() > 6) lines << QStringLiteral("+%1 more").arg(all.size() - 6);
        contextProjects_->setText(lines.join(QLatin1Char('\n')));
    }
}

void TeamChatWorkspace::sendComposer()
{
    if (!runner_ || !runner_->hasProject() || !composerInput_) return;
    const QString text = composerInput_->toPlainText().trimmed();
    if (text.isEmpty()) return;
    composerInput_->clear();
    const QStringList mentions = runner_->mentionedRoleIds(text);
    if (!replyRoleId_.isEmpty() || !mentions.isEmpty()) {
        runner_->submitTeamMessage(text, replyRoleId_, replyEventId_, QStringLiteral("general"));
        replyRoleId_.clear();
        replyEventId_.clear();
        replySender_.clear();
        updateReplyBar();
    } else if (runner_->roleRunning(QStringLiteral("pm"))) {
        runner_->submitToRole(QStringLiteral("pm"), text, QStringLiteral("ask"));
    } else {
        runner_->submitPmMessage(text);
    }
    scrollToBottomNext_ = true;
    refresh();
}

void TeamChatWorkspace::rebuildFeed()
{
    if (!feedLayout_ || !feedContainer_) return;
    if (search_) searchText_ = search_->text().trimmed();

    const int oldValue = feedScroll_->verticalScrollBar()->value();
    const int oldMax = feedScroll_->verticalScrollBar()->maximum();
    const bool wasAtBottom = oldMax - oldValue < 48;
    const bool forceBottom = scrollToBottomNext_;
    scrollToBottomNext_ = false;

    clearLayout(feedLayout_);
    const QVector<Role> roles = sortedRoles(runner_ ? runner_->roles() : QVector<Role>{});
    FeedCallbacks callbacks;
    callbacks.openTicket = [this](const QString& id) {
        if (onOpenTicket) onOpenTicket(id);
    };
    callbacks.retryTicket = [this](const QString& id) {
        if (runner_) runner_->retryTicket(id);
        refresh();
    };
    callbacks.replyTo = [this](const QString& roleId, const QString& eventId, const QString& sender) {
        replyRoleId_ = roleId;
        replyEventId_ = eventId;
        replySender_ = sender;
        updateReplyBar();
        if (composerInput_) composerInput_->setFocus();
    };
    callbacks.genUiAction = [this](const QString& action, const QString& target) {
        if (!runner_ || !runner_->hasProject()) return;
        if (action == QStringLiteral("retry_ticket")) {
            runner_->retryTicket(target);
            refresh();
        } else if (action == QStringLiteral("open_role")) {
            if (onOpenRole) onOpenRole(target);
        } else if (action == QStringLiteral("switch_project")) {
            runner_->openProject(target);
            scrollToBottomNext_ = true;
            refresh();
        } else if (action == QStringLiteral("show_tickets")) {
            selectChannel(QStringLiteral("tickets"));
        } else if (action == QStringLiteral("new_workspace")) {
            if (onOpenSetup) onOpenSetup();
        } else if (action == QStringLiteral("approve")) {
            runner_->approveAndStart();
            refresh();
        } else if (action == QStringLiteral("resume")) {
            if (runner_->paused()) runner_->setPaused(false);
            else runner_->resumeAfterStop();
            refresh();
        } else if (action == QStringLiteral("open_ticket")) {
            if (onOpenTicket) onOpenTicket(target);
        } else {
            refresh();
        }
    };

    if (!runner_ || !runner_->hasProject()) {
        auto* empty = new QFrame(feedContainer_);
        empty->setObjectName(QStringLiteral("chatEmptyState"));
        auto* v = new QVBoxLayout(empty);
        v->setContentsMargins(20, 18, 20, 18);
        v->setSpacing(4);
        auto* title = new QLabel(QStringLiteral("No team workspace open"), empty);
        title->setObjectName(QStringLiteral("chatEmptyTitle"));
        auto* desc = new QLabel(QStringLiteral("Create or open a workspace to chat with your team."), empty);
        desc->setObjectName(QStringLiteral("chatEmptyDesc"));
        desc->setWordWrap(true);
        v->addWidget(title);
        v->addWidget(desc);
        feedLayout_->addWidget(empty);
        feedLayout_->addStretch(1);
        return;
    }

    const TeamProject& project = runner_->project();
    const QVector<ChatMessage> messages = collectMessages(runner_, channelId_, searchText_);
    if (!searchText_.isEmpty()) {
        auto* summary = new QLabel(
            QStringLiteral("Results for “%1” · %2 message%3")
                .arg(searchText_)
                .arg(messages.size())
                .arg(messages.size() == 1 ? QString() : QStringLiteral("s")),
            feedContainer_);
        summary->setObjectName(QStringLiteral("chatSearchSummary"));
        feedLayout_->addWidget(summary);
        if (messages.isEmpty()) {
            auto* empty = new QFrame(feedContainer_);
            empty->setObjectName(QStringLiteral("chatEmptyState"));
            auto* v = new QVBoxLayout(empty);
            v->setContentsMargins(20, 18, 20, 18);
            v->setSpacing(6);
            auto* title = new QLabel(QStringLiteral("No messages found"), empty);
            title->setObjectName(QStringLiteral("chatEmptyTitle"));
            auto* desc = new QLabel(
                QStringLiteral("Nothing in #%1 matches “%2”.").arg(channelId_, searchText_), empty);
            desc->setObjectName(QStringLiteral("chatEmptyDesc"));
            desc->setWordWrap(true);
            auto* clear = new QPushButton(QStringLiteral("Clear search"), empty);
            clear->setObjectName(QStringLiteral("chatClearSearch"));
            clear->setCursor(Qt::PointingHandCursor);
            clear->setFocusPolicy(Qt::NoFocus);
            QObject::connect(clear, &QPushButton::clicked, this, [this] {
                if (search_) search_->clear();
            });
            v->addWidget(title);
            v->addWidget(desc);
            v->addWidget(clear, 0, Qt::AlignLeft);
            feedLayout_->addWidget(empty);
        }
    } else {
        feedLayout_->addWidget(buildChannelIntro(feedContainer_, channelId_));
        QString dividerText = QStringLiteral("Today");
        if (channelId_ == QStringLiteral("projects")) {
            dividerText = QStringLiteral("Workspaces");
        } else if (channelId_ == QStringLiteral("tickets")) {
            dividerText = QStringLiteral("Current tickets");
        } else if (channelId_ == QStringLiteral("activity")) {
            dividerText = QStringLiteral("Recent activity");
        } else if (channelId_ == QStringLiteral("context")) {
            dividerText = QStringLiteral("Pinned & shared");
        } else if (project.startedAt.isValid()) {
            const QDate started = project.startedAt.date();
            dividerText = started == QDate::currentDate()
                ? QStringLiteral("Today")
                : started.toString(QStringLiteral("MMM d, yyyy"));
        }
        feedLayout_->addWidget(buildDateDivider(feedContainer_, dividerText));
    }

    for (const ChatMessage& m : messages)
        feedLayout_->addWidget(buildMessageWidget(feedContainer_, m, roles, callbacks));
    feedLayout_->addStretch(1);

    const bool shouldBottom = forceBottom || wasAtBottom;
    QTimer::singleShot(0, this, [this, shouldBottom, oldValue] {
        if (!feedScroll_) return;
        QScrollBar* bar = feedScroll_->verticalScrollBar();
        bar->setValue(shouldBottom ? bar->maximum() : qMin(oldValue, bar->maximum()));
    });
}

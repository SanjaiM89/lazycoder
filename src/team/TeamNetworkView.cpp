#include "TeamNetworkView.h"

#include "core/theme.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QFrame>
#include <QFontMetricsF>
#include <QSet>
#include <QStringList>
#include <algorithm>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtMath>

#include <cmath>

using lazycoder::theme;
using lazycoder::uiAnimationsEnabled;

namespace {

QColor withAlpha(QColor color, int alpha)
{
    color.setAlpha(alpha);
    return color;
}

QColor statusColor(const QString& status)
{
    const lazycoder::Theme& t = theme();
    const QString s = status.toLower();
    if (s.contains(QStringLiteral("working")) || s.contains(QStringLiteral("running"))
        || s.contains(QStringLiteral("planning")))
        return t.violet;
    if (s.contains(QStringLiteral("review"))) return t.info;
    if (s.contains(QStringLiteral("done")) || s.contains(QStringLiteral("complete")))
        return t.success;
    if (s.contains(QStringLiteral("blocked")) || s.contains(QStringLiteral("failed")))
        return t.danger;
    if (s.contains(QStringLiteral("paused"))) return t.warning;
    return t.textMuted;
}

QString roleKindLabel(const QString& kind)
{
    const QString k = kind.toLower();
    if (k == QStringLiteral("pm") || k == QStringLiteral("manager"))
        return QStringLiteral("Project manager");
    if (k == QStringLiteral("lead")) return QStringLiteral("Tech lead");
    if (k == QStringLiteral("senior")) return QStringLiteral("Senior reviewer");
    return QStringLiteral("Junior engineer");
}

QString roleIcon(const QString& kind)
{
    const QString k = kind.toLower();
    if (k == QStringLiteral("pm") || k == QStringLiteral("manager")) return QStringLiteral("bot");
    if (k == QStringLiteral("lead")) return QStringLiteral("command");
    if (k == QStringLiteral("senior")) return QStringLiteral("eye");
    return QStringLiteral("user");
}

} // namespace

// ------------------------------------------------------------------ Canvas
class TeamNetworkView::Canvas : public QWidget {
public:
    explicit Canvas(QWidget* parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("teamNetworkCanvas"));
        setMouseTracking(true);
        setFocusPolicy(Qt::ClickFocus);
        setMinimumSize(420, 320);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        lazycoder::repaintOnThemeChange(this);
        timer_.setInterval(50);
        connect(&timer_, &QTimer::timeout, this, [this] {
            phase_ = std::fmod(phase_ + 0.045, 1.0);
            update();
        });
    }

    void setModel(const TeamNetworkModel& model)
    {
        model_ = model;
        rebuild();
        update();
        if (!userAdjusted_ && !nodes_.isEmpty()) {
            fitted_ = true;
            QTimer::singleShot(0, this, [this] { if (!userAdjusted_) fitView(); });
        }
        bool live = false;
        for (const ChatNode& node : nodes_)
            if (node.live) { live = true; break; }
        if (live && uiAnimationsEnabled() && isVisible()) timer_.start();
        else timer_.stop();
    }

    void resetLayout()
    {
        userPos_.clear();
        userAdjusted_ = false;
        fitted_ = false;
        rebuild();
        fitView();
        update();
    }

    void select(const QString& id)
    {
        if (selectedId_ == id) return;
        selectedId_ = id;
        update();
    }

    QString selectedId() const { return selectedId_; }
    QString hoveredId() const { return hoveredId_; }

    QVector<QPointF> nodeCenters() const
    {
        QVector<QPointF> out;
        for (const ChatNode& node : nodes_) {
            const QPointF pos = nodePos(node);
            out.append(pos + QPointF(node.size.width() / 2.0, node.size.height() / 2.0));
        }
        return out;
    }
    QStringList nodeIds() const
    {
        QStringList ids;
        for (const ChatNode& node : nodes_) ids.append(node.id);
        return ids;
    }

    std::function<void(const QString&)> onSelect;
    std::function<void(const QString&)> onOpenRole;
    std::function<void(const QString&)> onOpenTicket;

protected:
    void showEvent(QShowEvent* event) override
    {
        QWidget::showEvent(event);
        bool live = false;
        for (const ChatNode& node : nodes_)
            if (node.live) { live = true; break; }
        if (live && uiAnimationsEnabled()) timer_.start();
        if (!userAdjusted_ && !nodes_.isEmpty() && width() > 80 && height() > 80) {
            fitted_ = true;
            QTimer::singleShot(0, this, [this] { if (!userAdjusted_) fitView(); });
        }
    }

    void hideEvent(QHideEvent* event) override
    {
        timer_.stop();
        QWidget::hideEvent(event);
    }

    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        if (!userAdjusted_ && !nodes_.isEmpty() && width() > 80 && height() > 80)
            fitView();
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        const lazycoder::Theme& t = theme();
        if (!lazycoder::backdrop::active()) p.fillRect(rect(), t.bgLayout);

        // Dotted n8n-style canvas grid, in widget space so it stays subtle
        // while panning.
        const qreal spacing = 24.0 * zoom_;
        if (spacing >= 9.0) {
            p.setPen(Qt::NoPen);
            p.setBrush(withAlpha(t.textMuted, lazycoder::backdrop::active() ? 34 : 22));
            const qreal step = qMax<qreal>(spacing, 16.0);
            const qreal offsetX = std::fmod(pan_.x(), step);
            const qreal offsetY = std::fmod(pan_.y(), step);
            for (qreal x = offsetX; x < width(); x += step)
                for (qreal y = offsetY; y < height(); y += step)
                    p.drawEllipse(QPointF(x, y), 1.0, 1.0);
        }

        if (nodes_.isEmpty()) {
            p.setFont(lazycoder::uiFont(13));
            p.setPen(t.textMuted);
            p.drawText(rect(), Qt::AlignCenter,
                       QStringLiteral("No team network yet — create a workspace and a plan to see roles, agents and shared context."));
            drawLegend(p);
            return;
        }

        p.save();
        p.translate(pan_);
        p.scale(zoom_, zoom_);

        // Edges first so cards sit on top.
        for (const Edge& edge : edges_) {
            const ChatNode* from = nodeById(edge.from);
            const ChatNode* to = nodeById(edge.to);
            if (!from || !to) continue;
            const QRectF a = nodeRect(*from);
            const QRectF b = nodeRect(*to);
            const QPointF start(a.center().x(), a.bottom());
            const QPointF end(b.center().x(), b.top());
            QPainterPath path(start);
            if (end.y() > start.y() + 12) {
                const qreal dy = (end.y() - start.y()) * 0.55;
                path.cubicTo(start + QPointF(0, dy), end - QPointF(0, dy), end);
            } else {
                // Same-row or upward link (context hub -> PM): curve sideways.
                const qreal dx = (end.x() - start.x()) * 0.45;
                const QPointF s(a.right(), a.center().y());
                const QPointF e(b.left(), b.center().y());
                path = QPainterPath(s);
                path.cubicTo(s + QPointF(dx, 0), e - QPointF(dx, 0), e);
            }
            QColor color = edge.color;
            if (edge.flow && uiAnimationsEnabled()) {
                QPen pen(withAlpha(color, 210), 2.0, Qt::SolidLine, Qt::RoundCap);
                pen.setDashPattern({5.0, 5.0});
                pen.setDashOffset(-phase_ * 20.0);
                p.setPen(pen);
            } else {
                QPen pen(withAlpha(color, edge.dashed ? 110 : 150), edge.dashed ? 1.5 : 1.8,
                         edge.dashed ? Qt::DashLine : Qt::SolidLine, Qt::RoundCap);
                p.setPen(pen);
            }
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
            if (!edge.dashed && end.y() > start.y() + 12) {
                p.setPen(Qt::NoPen);
                p.setBrush(withAlpha(color, 170));
                p.drawEllipse(end, 2.6, 2.6);
            }
        }

        for (const ChatNode& node : nodes_) drawNode(p, node);
        p.restore();

        drawControls(p);
        drawLegend(p);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) return;
        const QPointF pos = event->position();
        for (int i = 0; i < ctrlRects_.size(); ++i) {
            if (ctrlRects_.at(i).contains(pos)) {
                if (i == 0) zoomBy(1.16, ctrlRects_.at(i).center());
                else if (i == 1) zoomBy(1.0 / 1.16, ctrlRects_.at(i).center());
                else fitView();
                return;
            }
        }
        const QPointF scene = toScene(pos);
        const QString hit = nodeAt(scene);
        if (!hit.isEmpty()) {
            const ChatNode* node = nodeById(hit);
            if (node && !node->draggable) {
                selectedId_ = hit;
                if (onSelect) onSelect(hit);
                update();
                return;
            }
            selectedId_ = hit;
            draggingNode_ = hit;
            const QPointF origin = node ? nodePos(*node) : QPointF();
            dragOffset_ = scene - origin;
            if (onSelect) onSelect(hit);
            update();
            return;
        }
        draggingCanvas_ = true;
        lastMouse_ = pos;
        selectedId_.clear();
        if (onSelect) onSelect(QString());
        update();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        const QPointF pos = event->position();
        if (draggingCanvas_) {
            pan_ += pos - lastMouse_;
            lastMouse_ = pos;
            userAdjusted_ = true;
            update();
            return;
        }
        if (!draggingNode_.isEmpty()) {
            userPos_.insert(draggingNode_, toScene(pos) - dragOffset_);
            userAdjusted_ = true;
            update();
            return;
        }
        const QString hovered = nodeAt(toScene(pos));
        if (hovered != hoveredId_) {
            hoveredId_ = hovered;
            const ChatNode* node = nodeById(hovered);
            setCursor(hovered.isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
            setToolTip(node ? node->title + QStringLiteral("\n") + node->subtitle : QString());
            update();
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        Q_UNUSED(event);
        draggingCanvas_ = false;
        draggingNode_.clear();
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) return;
        const QString hit = nodeAt(toScene(event->position()));
        if (hit.isEmpty()) return;
        const ChatNode* node = nodeById(hit);
        if (!node) return;
        if (!node->roleId.isEmpty() && onOpenRole) onOpenRole(node->roleId);
        else if (!node->ticketId.isEmpty() && onOpenTicket) onOpenTicket(node->ticketId);
    }

    void wheelEvent(QWheelEvent* event) override
    {
        const QPointF pos = event->position();
        const qreal factor = event->angleDelta().y() > 0 ? 1.1 : 1.0 / 1.1;
        zoomBy(factor, pos);
        event->accept();
    }

private:
    struct ChatNode {
        QString id, kind, icon, title, subtitle, pill, roleId, ticketId;
        QSizeF size{246, 80};
        QColor accent;
        bool live = false;
        bool draggable = true;
        bool hub = false;
    };
    struct Edge {
        QString from, to;
        bool dashed = false;
        bool flow = false;
        QColor color;
    };

    void rebuild()
    {
        nodes_.clear();
        edges_.clear();
        const lazycoder::Theme& t = theme();

        const auto roleNode = [&](const TeamNetworkRole& role) {
            ChatNode node;
            node.id = QStringLiteral("role:") + role.id;
            node.kind = role.kind;
            node.icon = roleIcon(role.kind);
            node.title = role.name;
            node.subtitle = role.model.isEmpty() ? roleKindLabel(role.kind)
                                                 : role.model;
            const bool working = role.state.compare(QStringLiteral("working"), Qt::CaseInsensitive) == 0
                || role.state.compare(QStringLiteral("reviewing"), Qt::CaseInsensitive) == 0;
            node.pill = role.state.isEmpty() ? QStringLiteral("Idle") : role.state.left(1).toUpper() + role.state.mid(1);
            node.roleId = role.id;
            node.accent = statusColor(role.state);
            node.live = working;
            if (!role.ticketId.isEmpty()) node.pill += QStringLiteral(" · ") + role.ticketId;
            return node;
        };

        // Shared context hub (left) and project manager (top).
        QString pmId;
        const TeamNetworkRole* pmRole = nullptr;
        for (const TeamNetworkRole& role : model_.roles) {
            if (role.id == QStringLiteral("pm") || role.kind.compare(QStringLiteral("manager"), Qt::CaseInsensitive) == 0) {
                pmRole = &role;
                break;
            }
        }
        if (pmRole) {
            ChatNode pm = roleNode(*pmRole);
            pm.id = QStringLiteral("pm");
            pm.kind = QStringLiteral("pm");
            pm.icon = QStringLiteral("bot");
            pm.title = pmRole->name;
            pm.subtitle = pmRole->model.isEmpty() ? QStringLiteral("Orchestrator · inherits model")
                                                  : QStringLiteral("Orchestrator · ") + pmRole->model;
            pm.pill = model_.pmThinking ? QStringLiteral("Planning…")
                                        : (pmRole->state.isEmpty() ? QStringLiteral("Idle")
                                                                   : pmRole->state.left(1).toUpper() + pmRole->state.mid(1));
            pm.accent = model_.pmThinking ? t.violet : statusColor(pmRole->state);
            pm.live = model_.pmThinking || pmRole->state.compare(QStringLiteral("working"), Qt::CaseInsensitive) == 0;
            pm.size = QSizeF(292, 86);
            pmId = pm.id;
            nodes_.append(pm);
        } else {
            ChatNode pm;
            pm.id = QStringLiteral("pm");
            pm.kind = QStringLiteral("pm");
            pm.icon = QStringLiteral("bot");
            pm.title = QStringLiteral("Project Manager");
            pm.subtitle = QStringLiteral("Orchestrator");
            pm.pill = model_.pmThinking ? QStringLiteral("Planning…") : QStringLiteral("Idle");
            pm.accent = t.violet;
            pm.live = model_.pmThinking;
            pm.size = QSizeF(292, 86);
            pmId = pm.id;
            nodes_.append(pm);
        }

        ChatNode ctx;
        ctx.id = QStringLiteral("context");
        ctx.kind = QStringLiteral("context");
        ctx.icon = QStringLiteral("brain");
        ctx.title = QStringLiteral("Shared context");
        ctx.subtitle = model_.notes.isEmpty()
            ? QStringLiteral("Team notes sync here as roles work")
            : QStringLiteral("%1 note%2 shared with every role").arg(model_.notes.size()).arg(model_.notes.size() == 1 ? QString() : QStringLiteral("s"));
        ctx.pill = model_.notes.isEmpty() ? QStringLiteral("Empty") : QStringLiteral("Live");
        ctx.accent = model_.notes.isEmpty() ? t.textMuted : t.violet;
        ctx.size = QSizeF(292, 86);
        ctx.hub = true;
        ctx.live = !model_.notes.isEmpty();
        nodes_.append(ctx);

        // Role agents below the PM.
        QHash<QString, int> roleIndexById;
        QHash<QString, QString> roleIdByName;
        int roleSlot = 0;
        for (const TeamNetworkRole& role : model_.roles) {
            if (pmRole && role.id == pmRole->id) continue;
            roleIndexById.insert(role.id, roleSlot++);
            roleIdByName.insert(role.name, role.id);
        }
        // Sort non-PM roles: tech lead, senior, juniors in their given order.
        QVector<TeamNetworkRole> ordered;
        for (const TeamNetworkRole& role : model_.roles) {
            if (pmRole && role.id == pmRole->id) continue;
            ordered.append(role);
        }
        std::stable_sort(ordered.begin(), ordered.end(), [](const TeamNetworkRole& a, const TeamNetworkRole& b) {
            auto rank = [](const QString& kind) {
                const QString k = kind.toLower();
                if (k == QStringLiteral("lead")) return 0;
                if (k == QStringLiteral("senior")) return 1;
                return 2;
            };
            return rank(a.kind) < rank(b.kind);
        });
        roleSlot = 0;
        QHash<QString, int> slotById;
        for (const TeamNetworkRole& role : ordered) {
            slotById.insert(role.id, roleSlot++);
            nodes_.append(roleNode(role));
        }

        // Ticket / subagent nodes beneath their owning role.
        QHash<QString, int> childSlot;
        for (const TeamNetworkTicket& ticket : model_.tickets) {
            ChatNode node;
            node.id = QStringLiteral("ticket:") + ticket.id;
            node.kind = QStringLiteral("ticket");
            node.icon = ticket.status.compare(QStringLiteral("done"), Qt::CaseInsensitive) == 0
                ? QStringLiteral("check-circle") : QStringLiteral("list-checks");
            node.title = ticket.id + QStringLiteral(" · ") + ticket.title;
            node.subtitle = ticket.owner.isEmpty() ? QStringLiteral("Subagent · unassigned")
                                                   : QStringLiteral("Subagent · ") + ticket.owner;
            node.pill = ticket.status;
            node.ticketId = ticket.id;
            node.accent = statusColor(ticket.status);
            node.live = ticket.status.compare(QStringLiteral("working"), Qt::CaseInsensitive) == 0;
            node.size = QSizeF(240, 66);
            nodes_.append(node);
        }

        // Auto layout, computed from the user's dragged positions when set.
        const QPointF ctxDefault(36, 44);
        const QPointF pmDefault(360, 44);
        autoPos_.clear();
        autoPos_.insert(QStringLiteral("context"), ctxDefault);
        autoPos_.insert(QStringLiteral("pm"), pmDefault);
        const qreal rolesTop = 222;
        const qreal columnStep = 252;
        int totalSlots = qMax(1, slotById.size());
        for (const TeamNetworkRole& role : ordered) {
            const int slot = slotById.value(role.id);
            autoPos_.insert(QStringLiteral("role:") + role.id,
                            QPointF(36 + slot * columnStep, rolesTop));
        }
        for (const TeamNetworkTicket& ticket : model_.tickets) {
            QString ownerRole = ticket.roleId;
            if (ownerRole.isEmpty()) ownerRole = roleIdByName.value(ticket.owner);
            int slot = slotById.contains(ownerRole) ? slotById.value(ownerRole) : -1;
            QPointF base = slot >= 0 ? QPointF(36 + slot * columnStep, rolesTop)
                                     : pmDefault + QPointF(-252, 0);
            const int row = childSlot[ownerRole]++;
            base.ry() += 116 + row * 92;
            autoPos_.insert(QStringLiteral("ticket:") + ticket.id, base);
        }

        // Edges: context hub feeds the PM and every role with shared notes.
        edges_.append({QStringLiteral("context"), pmId, true, false, t.violet});
        QSet<QString> rolesWithNotes;
        for (const TeamNetworkNote& note : model_.notes) {
            if (note.role.isEmpty()) continue;
            if (roleIdByName.contains(note.role)) rolesWithNotes.insert(roleIdByName.value(note.role));
            else if (slotById.contains(note.role)) rolesWithNotes.insert(note.role);
        }
        for (const TeamNetworkRole& role : ordered) {
            const QString id = QStringLiteral("role:") + role.id;
            edges_.append({pmId, id, false, role.state.compare(QStringLiteral("working"), Qt::CaseInsensitive) == 0, t.borderStrong});
            if (rolesWithNotes.contains(role.id)) edges_.append({QStringLiteral("context"), id, true, false, t.violet});
        }
        for (const TeamNetworkTicket& ticket : model_.tickets) {
            QString ownerRole = ticket.roleId;
            if (ownerRole.isEmpty()) ownerRole = roleIdByName.value(ticket.owner);
            const QString from = slotById.contains(ownerRole)
                ? QStringLiteral("role:") + ownerRole : pmId;
            const bool working = ticket.status.compare(QStringLiteral("working"), Qt::CaseInsensitive) == 0;
            edges_.append({from, QStringLiteral("ticket:") + ticket.id, false, working, statusColor(ticket.status)});
        }
    }

    QPointF nodePos(const ChatNode& node) const
    {
        if (userPos_.contains(node.id)) return userPos_.value(node.id);
        return autoPos_.value(node.id, QPointF(36, 44));
    }
    QRectF nodeRect(const ChatNode& node) const
    {
        return QRectF(nodePos(node), node.size);
    }
    const ChatNode* nodeById(const QString& id) const
    {
        for (const ChatNode& node : nodes_)
            if (node.id == id) return &node;
        return nullptr;
    }
    QString nodeAt(const QPointF& scene) const
    {
        for (int i = nodes_.size() - 1; i >= 0; --i) {
            if (nodeRect(nodes_.at(i)).adjusted(-4, -4, 4, 4).contains(scene))
                return nodes_.at(i).id;
        }
        return QString();
    }
    QPointF toScene(const QPointF& widget) const
    {
        return (widget - pan_) / zoom_;
    }

    void zoomBy(qreal factor, const QPointF& anchor, bool user = true)
    {
        const qreal next = qBound<qreal>(0.5, zoom_ * factor, 1.9);
        if (qFuzzyCompare(next, zoom_)) return;
        pan_ = anchor - (anchor - pan_) * (next / zoom_);
        zoom_ = next;
        if (user) userAdjusted_ = true;
        update();
    }

    QRectF sceneBounds() const
    {
        QRectF bounds;
        for (const ChatNode& node : nodes_) {
            const QRectF r = nodeRect(node);
            bounds = bounds.isNull() ? r : bounds.united(r);
        }
        if (bounds.isNull()) return QRectF(0, 0, 800, 520);
        return bounds.adjusted(-36, -36, 36, 36);
    }

    void fitView()
    {
        if (nodes_.isEmpty() || width() < 60 || height() < 60) return;
        const QRectF bounds = sceneBounds();
        const qreal fit = qMin(width() / bounds.width(), height() / bounds.height());
        zoom_ = qBound<qreal>(0.5, fit * 0.95, 1.15);
        pan_ = QPointF(width() / 2.0, height() / 2.0)
            - bounds.center() * zoom_;
        if (pan_.x() > 24) pan_.setX(24);
        if (pan_.y() > 24) pan_.setY(24);
        update();
    }

    void drawNode(QPainter& p, const ChatNode& node)
    {
        const lazycoder::Theme& t = theme();
        const QRectF r = nodeRect(node);
        const bool selected = node.id == selectedId_;
        const bool hovered = node.id == hoveredId_;
        const bool glass = lazycoder::backdrop::active();

        // Soft drop shadow.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, glass ? 70 : 55));
        p.drawRoundedRect(r.translated(0, 3), 15, 15);

        const QColor fill = glass ? QColor(22, 24, 31, 232)
                                  : (hovered ? t.bgElevated : t.bgContainer);
        p.setBrush(fill);
        QColor border = glass ? QColor(255, 255, 255, 36) : t.border;
        if (hovered) border = glass ? QColor(255, 255, 255, 84) : t.borderStrong;
        if (selected) border = node.accent.isValid() && node.accent.alpha() > 0 ? node.accent : t.violet;
        p.setPen(QPen(border, selected ? 1.8 : 1.0));
        p.drawRoundedRect(r, 14, 14);

        // Accent rail on the left edge, n8n-style trigger strip.
        QPainterPath clip;
        clip.addRoundedRect(r, 14, 14);
        p.save();
        p.setClipPath(clip);
        p.fillRect(QRectF(r.left(), r.top(), 4, r.height()),
                   withAlpha(node.accent.isValid() ? node.accent : t.violet, node.live ? 235 : 150));
        if (node.hub) {
            // Shared-context hub: subtle violet wash so it reads as the
            // memory/context layer rather than another agent node.
            p.fillRect(r, withAlpha(t.violet, 14));
        }
        p.restore();

        // Icon tile.
        const QRectF tile(r.left() + 16, r.top() + (r.height() - 34) / 2.0, 34, 34);
        p.setPen(Qt::NoPen);
        p.setBrush(withAlpha(node.accent.isValid() ? node.accent : t.violet, 34));
        p.drawRoundedRect(tile, 10, 10);
        lazycoder::paintIcon(p, node.icon, tile.adjusted(9, 9, -9, -9),
                             node.accent.isValid() ? node.accent : t.violet, 1.7);

        // Title + subtitle.
        const qreal textLeft = tile.right() + 12;
        const QFont pillFont = lazycoder::uiFont(10, QFont::DemiBold);
        const qreal pillW = qBound<qreal>(46, QFontMetricsF(pillFont).horizontalAdvance(node.pill) + 28, 112);
        const QRectF pillRect(r.right() - pillW - 10, r.top() + 12, pillW, 20);
        const QRectF titleRect(textLeft, r.top() + 13, qMax<qreal>(40, pillRect.left() - textLeft - 8), 20);
        p.setFont(lazycoder::uiFont(13, QFont::DemiBold));
        p.setPen(t.textPrimary);
        p.drawText(titleRect, Qt::AlignVCenter | Qt::AlignLeft,
                   QFontMetricsF(p.font()).elidedText(node.title, Qt::ElideRight, titleRect.width()));
        const QRectF subRect(textLeft, r.top() + 35, qMax<qreal>(40, r.right() - textLeft - 14), 18);
        p.setFont(lazycoder::uiFont(11));
        p.setPen(t.textTertiary);
        p.drawText(subRect, Qt::AlignVCenter | Qt::AlignLeft,
                   QFontMetricsF(p.font()).elidedText(node.subtitle, Qt::ElideRight, subRect.width()));

        // Status pill with dot.
        const QColor pillColor = node.accent.isValid() ? node.accent : t.textMuted;
        p.setPen(Qt::NoPen);
        p.setBrush(withAlpha(pillColor, 38));
        p.drawRoundedRect(pillRect, 10, 10);
        p.setBrush(pillColor);
        const bool pulse = node.live && uiAnimationsEnabled();
        const qreal dotAlpha = pulse ? 0.55 + 0.45 * std::sin(phase_ * 6.283185307179586) : 1.0;
        p.setBrush(withAlpha(pillColor, int(dotAlpha * 255)));
        p.drawEllipse(QPointF(pillRect.left() + 10, pillRect.center().y()), 2.6, 2.6);
        p.setFont(pillFont);
        p.setPen(pillColor);
        p.drawText(pillRect.adjusted(17, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft,
                   QFontMetricsF(p.font()).elidedText(node.pill, Qt::ElideRight, pillRect.width() - 23));
    }

    void drawControls(QPainter& p)
    {
        const lazycoder::Theme& t = theme();
        ctrlRects_.clear();
        const qreal top = 12;
        const qreal rightEdge = width() - 12;
        const QRectF fitBox(rightEdge - 28, top, 28, 28);
        const QRectF zoomIn(rightEdge - 64, top, 28, 28);
        const QRectF zoomOut(rightEdge - 100, top, 28, 28);
        ctrlRects_ = {zoomIn, zoomOut, fitBox};
        const QStringList icons{QStringLiteral("plus"), QStringLiteral("minus"), QStringLiteral("maximize")};
        for (int i = 0; i < ctrlRects_.size(); ++i) {
            const QRectF box = ctrlRects_.at(i);
            const bool glass = lazycoder::backdrop::active();
            p.setPen(QPen(glass ? QColor(255, 255, 255, 40) : t.border, 1.0));
            p.setBrush(glass ? QColor(18, 20, 26, 200) : t.bgContainer);
            p.drawRoundedRect(box, 8, 8);
            lazycoder::paintIcon(p, icons.at(i), box.adjusted(7, 7, -7, -7), t.textSecondary, 1.7);
        }
    }

    void drawLegend(QPainter& p)
    {
        const lazycoder::Theme& t = theme();
        p.setFont(lazycoder::uiFont(10.5));
        p.setPen(withAlpha(t.textMuted, 210));
        const QRectF line(14, height() - 26, qMin<qreal>(width() - 140, 420), 16);
        p.drawText(line, Qt::AlignVCenter | Qt::AlignLeft,
                   QStringLiteral("Drag nodes · drag canvas to pan · scroll to zoom · double-click to open"));
    }

    TeamNetworkModel model_;
    QVector<ChatNode> nodes_;
    QVector<Edge> edges_;
    QHash<QString, QPointF> autoPos_;
    QHash<QString, QPointF> userPos_;
    QString selectedId_;
    QString hoveredId_;
    QString draggingNode_;
    QPointF dragOffset_;
    bool draggingCanvas_ = false;
    QPointF lastMouse_;
    QPointF pan_{0, 0};
    qreal zoom_ = 1.0;
    qreal phase_ = 0.0;
    bool fitted_ = false;
    bool userAdjusted_ = false;
    QTimer timer_;
    QVector<QRectF> ctrlRects_;
};

// ------------------------------------------------------------- TeamNetworkView
TeamNetworkView::TeamNetworkView(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("teamNetworkView"));
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);

    canvas_ = new Canvas(this);
    canvas_->onSelect = [this](const QString& id) {
        selectedId_ = id;
        updateInspector();
    };
    canvas_->onOpenRole = [this](const QString& roleId) {
        if (onOpenRoleChat) onOpenRoleChat(roleId);
    };
    canvas_->onOpenTicket = [this](const QString& ticketId) {
        if (onRetryTicket) onRetryTicket(ticketId);
    };
    layout->addWidget(canvas_, 1);

    inspector_ = new QFrame(this);
    inspector_->setObjectName(QStringLiteral("teamNetworkInspector"));
    inspector_->setFixedWidth(272);
    inspector_->setStyleSheet(QStringLiteral(
        "QFrame#teamNetworkInspector{background:rgba(255,255,255,10);"
        "border:1px solid rgba(255,255,255,28);border-radius:14px;}"));
    auto* box = new QVBoxLayout(inspector_);
    box->setContentsMargins(14, 14, 14, 14);
    box->setSpacing(8);

    inspectorKicker_ = new QLabel(inspector_);
    inspectorKicker_->setFont(lazycoder::uiFont(10, QFont::DemiBold));
    inspectorTitle_ = new QLabel(inspector_);
    inspectorTitle_->setFont(lazycoder::uiFont(15, QFont::DemiBold));
    inspectorTitle_->setWordWrap(true);
    inspectorMeta_ = new QLabel(inspector_);
    inspectorMeta_->setFont(lazycoder::uiFont(11.5));
    inspectorMeta_->setWordWrap(true);
    inspectorBody_ = new QLabel(inspector_);
    inspectorBody_->setFont(lazycoder::uiFont(12));
    inspectorBody_->setWordWrap(true);
    inspectorNotesTitle_ = new QLabel(QStringLiteral("Shared context notes"), inspector_);
    inspectorNotesTitle_->setFont(lazycoder::uiFont(11, QFont::DemiBold));
    inspectorNotes_ = new QLabel(inspector_);
    inspectorNotes_->setFont(lazycoder::uiFont(11.5));
    inspectorNotes_->setWordWrap(true);
    inspectorNotes_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    for (QLabel* label : {inspectorKicker_, inspectorTitle_, inspectorMeta_, inspectorBody_,
                          inspectorNotesTitle_, inspectorNotes_}) {
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }

    openChatButton_ = new QPushButton(QStringLiteral("Open role chat"), inspector_);
    openChatButton_->setCursor(Qt::PointingHandCursor);
    editRoleButton_ = new QPushButton(QStringLiteral("Edit role"), inspector_);
    editRoleButton_->setCursor(Qt::PointingHandCursor);
    retryButton_ = new QPushButton(QStringLiteral("Retry ticket"), inspector_);
    retryButton_->setCursor(Qt::PointingHandCursor);
    const auto styleButton = [](QPushButton* button, bool primary) {
        const lazycoder::Theme& t = theme();
        button->setStyleSheet(primary
            ? QStringLiteral("QPushButton{background:%1;color:%2;border:none;border-radius:8px;"
                             "padding:7px 12px;font-size:12px;font-weight:600;}"
                             "QPushButton:hover{background:%3;}")
                  .arg(t.violet.name(), t.violetFg.name(), t.violetHover.name())
            : QStringLiteral("QPushButton{background:rgba(255,255,255,12);color:%1;"
                             "border:1px solid rgba(255,255,255,34);border-radius:8px;"
                             "padding:7px 12px;font-size:12px;}"
                             "QPushButton:hover{background:rgba(255,255,255,24);}")
                  .arg(t.textPrimary.name(QColor::HexArgb)));
    };
    styleButton(openChatButton_, true);
    styleButton(editRoleButton_, false);
    styleButton(retryButton_, false);

    box->addWidget(inspectorKicker_);
    box->addWidget(inspectorTitle_);
    box->addWidget(inspectorMeta_);
    box->addWidget(inspectorBody_);
    box->addSpacing(4);
    box->addWidget(inspectorNotesTitle_);
    box->addWidget(inspectorNotes_);
    box->addStretch(1);
    box->addWidget(openChatButton_);
    box->addWidget(editRoleButton_);
    box->addWidget(retryButton_);
    layout->addWidget(inspector_);

    connect(openChatButton_, &QPushButton::clicked, this, [this] {
        const TeamNetworkRole* role = nullptr;
        for (const TeamNetworkRole& r : model_.roles)
            if (QStringLiteral("role:") + r.id == selectedId_ || (selectedId_ == QStringLiteral("pm") && r.id == QStringLiteral("pm"))) role = &r;
        if (role && onOpenRoleChat) onOpenRoleChat(role->id);
    });
    connect(editRoleButton_, &QPushButton::clicked, this, [this] {
        const TeamNetworkRole* role = nullptr;
        for (const TeamNetworkRole& r : model_.roles)
            if (QStringLiteral("role:") + r.id == selectedId_ || (selectedId_ == QStringLiteral("pm") && r.id == QStringLiteral("pm"))) role = &r;
        if (role && onEditRole) onEditRole(role->id);
    });
    connect(retryButton_, &QPushButton::clicked, this, [this] {
        if (selectedId_.startsWith(QStringLiteral("ticket:")) && onRetryTicket)
            onRetryTicket(selectedId_.mid(7));
    });

    const lazycoder::Theme& t = theme();
    inspectorKicker_->setStyleSheet(QStringLiteral("color:%1;letter-spacing:.08em;")
                                        .arg(t.textMuted.name(QColor::HexArgb)));
    inspectorTitle_->setStyleSheet(QStringLiteral("color:%1;").arg(t.textPrimary.name(QColor::HexArgb)));
    inspectorMeta_->setStyleSheet(QStringLiteral("color:%1;").arg(t.violet.name(QColor::HexArgb)));
    inspectorBody_->setStyleSheet(QStringLiteral("color:%1;").arg(t.textSecondary.name(QColor::HexArgb)));
    inspectorNotesTitle_->setStyleSheet(QStringLiteral("color:%1;").arg(t.textMuted.name(QColor::HexArgb)));
    inspectorNotes_->setStyleSheet(QStringLiteral("color:%1;").arg(t.textSecondary.name(QColor::HexArgb)));
    updateInspector();
}

void TeamNetworkView::setModel(const TeamNetworkModel& model)
{
    model_ = model;
    canvas_->setModel(model);
    if (!selectedId_.isEmpty() && selectedId_ != QStringLiteral("pm")
        && !selectedId_.startsWith(QStringLiteral("context"))
        && !selectedId_.startsWith(QStringLiteral("ticket:"))) {
        bool stillThere = false;
        for (const TeamNetworkRole& role : model_.roles)
            if (QStringLiteral("role:") + role.id == selectedId_) stillThere = true;
        if (!stillThere) selectedId_.clear();
    }
    canvas_->select(selectedId_);
    updateInspector();
}

void TeamNetworkView::resetLayout()
{
    canvas_->resetLayout();
}

void TeamNetworkView::updateInspector()
{
    if (!inspector_) return;
    const lazycoder::Theme& t = theme();
    const TeamNetworkRole* role = nullptr;
    const TeamNetworkTicket* ticket = nullptr;
    for (const TeamNetworkRole& r : model_.roles) {
        if (selectedId_ == QStringLiteral("role:") + r.id
            || (selectedId_ == QStringLiteral("pm") && r.id == QStringLiteral("pm")))
            role = &r;
    }
    if (selectedId_.startsWith(QStringLiteral("ticket:"))) {
        const QString ticketId = selectedId_.mid(7);
        for (const TeamNetworkTicket& tk : model_.tickets)
            if (tk.id == ticketId) ticket = &tk;
    }

    openChatButton_->setVisible(role != nullptr);
    editRoleButton_->setVisible(role != nullptr);
    retryButton_->setVisible(ticket != nullptr);
    inspectorNotesTitle_->setVisible(false);
    inspectorNotes_->setVisible(false);

    if (selectedId_ == QStringLiteral("context")) {
        inspectorKicker_->setText(QStringLiteral("SHARED CONTEXT"));
        inspectorTitle_->setText(QStringLiteral("Team memory"));
        inspectorMeta_->setText(QStringLiteral("%1 note%2 synced to every role")
                                    .arg(model_.notes.size())
                                    .arg(model_.notes.size() == 1 ? QString() : QStringLiteral("s")));
        inspectorBody_->setText(QStringLiteral(
            "Decisions, interfaces and gotchas each role writes are packed into TEAM NOTES and "
            "attached to the next turn of every role that needs them."));
        inspectorNotesTitle_->setText(QStringLiteral("Latest notes"));
        inspectorNotesTitle_->setVisible(true);
        inspectorNotes_->setVisible(true);
        if (model_.notes.isEmpty()) {
            inspectorNotes_->setText(QStringLiteral("No notes shared yet."));
        } else {
            QStringList lines;
            const int start = qMax(0, model_.notes.size() - 6);
            for (int i = model_.notes.size() - 1; i >= start; --i) {
                const TeamNetworkNote& note = model_.notes.at(i);
                lines << QStringLiteral("• [%1] %2 — %3")
                             .arg(note.kind.isEmpty() ? QStringLiteral("note") : note.kind,
                                  note.role.isEmpty() ? QStringLiteral("team") : note.role,
                                  note.summary.left(140));
            }
            inspectorNotes_->setText(lines.join(QStringLiteral("\n")));
        }
        return;
    }
    if (role) {
        const bool isPm = selectedId_ == QStringLiteral("pm");
        inspectorKicker_->setText(isPm ? QStringLiteral("ORCHESTRATOR") : QStringLiteral("ROLE AGENT"));
        inspectorTitle_->setText(role->name);
        inspectorMeta_->setText(QStringLiteral("%1 · %2")
                                    .arg(roleKindLabel(role->kind),
                                         role->model.isEmpty() ? QStringLiteral("inherits model") : role->model));
        QString body = QStringLiteral("State: %1").arg(role->state.isEmpty() ? QStringLiteral("idle") : role->state);
        if (!role->ticketId.isEmpty()) body += QStringLiteral("\nTicket: %1").arg(role->ticketId);
        if (!role->activity.isEmpty()) body += QStringLiteral("\nActivity: %1").arg(role->activity);
        inspectorBody_->setText(body);
        QStringList notes;
        for (int i = model_.notes.size() - 1; i >= 0 && notes.size() < 4; --i) {
            const TeamNetworkNote& note = model_.notes.at(i);
            if (note.role.compare(role->name, Qt::CaseInsensitive) == 0
                || note.role.compare(role->id, Qt::CaseInsensitive) == 0) {
                notes << QStringLiteral("• [%1] %2").arg(note.kind.isEmpty() ? QStringLiteral("note") : note.kind, note.summary.left(140));
            }
        }
        if (!notes.isEmpty()) {
            inspectorNotesTitle_->setText(QStringLiteral("Shared by this role"));
            inspectorNotesTitle_->setVisible(true);
            inspectorNotes_->setVisible(true);
            inspectorNotes_->setText(notes.join(QStringLiteral("\n")));
        }
        return;
    }
    if (ticket) {
        inspectorKicker_->setText(QStringLiteral("TICKET / SUBAGENT"));
        inspectorTitle_->setText(ticket->id + QStringLiteral(" · ") + ticket->title);
        inspectorMeta_->setText(QStringLiteral("%1 · %2")
                                    .arg(ticket->status,
                                         ticket->owner.isEmpty() ? QStringLiteral("unassigned") : ticket->owner));
        inspectorBody_->setText(QStringLiteral(
            "Tickets are the concrete work units a role spawns as subagents: each one runs with its "
            "own goal, files and check command. Double-click a blocked ticket to retry it."));
        return;
    }

    inspectorKicker_->setText(QStringLiteral("TEAM NETWORK"));
    inspectorTitle_->setText(model_.projectName.isEmpty() ? QStringLiteral("Team map") : model_.projectName);
    int activeRoles = 0;
    for (const TeamNetworkRole& r : model_.roles)
        if (r.state.compare(QStringLiteral("working"), Qt::CaseInsensitive) == 0
            || r.state.compare(QStringLiteral("reviewing"), Qt::CaseInsensitive) == 0)
            ++activeRoles;
    inspectorMeta_->setText(QStringLiteral("%1 role%2 · %3 ticket%4 · %5 shared note%6")
                                .arg(model_.roles.size())
                                .arg(model_.roles.size() == 1 ? QString() : QStringLiteral("s"))
                                .arg(model_.tickets.size())
                                .arg(model_.tickets.size() == 1 ? QString() : QStringLiteral("s"))
                                .arg(model_.notes.size())
                                .arg(model_.notes.size() == 1 ? QString() : QStringLiteral("s")));
    inspectorBody_->setText(QStringLiteral(
        "The live shape of the team: the manager plans and routes, role agents work tickets as "
        "subagents, and the shared-context hub feeds every turn. %1 role%2 active right now.")
        .arg(activeRoles)
        .arg(activeRoles == 1 ? QString() : QStringLiteral("s")));
}

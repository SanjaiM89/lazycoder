#include "ui/sidebar.h"

#include "platform/workspace.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"
#include "ui/glasscontextmenu.h"
#include "ui/filepreview.h"
#include "ui/icons.h"
#include "ui/motion.h"
#include "ui/widgets.h"

#include <QContextMenuEvent>
#include <QDateTime>
#include <QGraphicsOpacityEffect>
#include <QLineEdit>
#include <QLinearGradient>
#include <QPointer>
#include <QPropertyAnimation>
#include <QKeyEvent>
#include <QStyledItemDelegate>
#include <QTimer>

#include <cmath>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPushButton>
#include <QHeaderView>
#include <QLabel>
#include <QToolTip>
#include <QResizeEvent>
#include <QVariantAnimation>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QSettings>
#include <QDrag>
#include <QMimeData>
#include <QApplication>
#include <QtMath>
#include <climits>

namespace lazycoder {

namespace {

// ---- Geometry, measured from ZCode's project sidebar (logical px) ----
constexpr int kEdgePad = 8;       // px-2 / mx-2: side inset of nav and rows
constexpr int kNavRowH = 32;      // h-8 nav row
constexpr int kRowLead = 10;      // pl-2.5: leading slot offset inside a row
constexpr int kSlot = 16;         // leading 16px status slot
constexpr int kRowGap = 8;        // gap-2 between slot, title and actions
constexpr int kTaskRowH = 34;     // 32px row + 1px of air above and below (py-px)
constexpr int kProjectRowH = 32;  // h-8 project row
constexpr int kSectionHeadH = 28; // h-7 section header
constexpr int kListHeadH = 24;    // "Task list" header row
constexpr int kSectionGap = 12;   // gap-3 / pt-3 / pb-3 between regions
constexpr int kNestedPadTop = 4;  // pt-1 above a project's chat rows
constexpr int kDepthIndent = 14;  // extra indent per subagent nesting level
constexpr qreal kRadius = 8.0;    // rounded-lg
constexpr int kFadeWidth = 24;    // title fade instead of an ellipsis (1.5rem)

// Foreground-tinted overlays: ZCode hovers with the foreground colour at 5%
// and selects with it at 10% (surface-hover / selected).
QColor fadeWash(const Theme &t, qreal amount)
{
  if (t.dark || backdrop::active()) return QColor(255, 255, 255, int(26 * amount));
  return QColor(0, 0, 0, int(20 * amount));
}

QColor hoverWash(const Theme &t) { return fadeWash(t, 1.0); }

// ZCode's border at half strength: white at 10% on dark.
QColor hairlineColor(const Theme &t)
{
  return (t.dark || backdrop::active()) ? QColor(255, 255, 255, 13) : QColor(0, 0, 0, 15);
}

// Unread dots use ZCode's icon blue rather than the accent.
QColor unreadDotColor(const Theme &t)
{
  return (t.dark || backdrop::active()) ? QColor(0x80, 0xbe, 0xff) : t.info;
}

QColor statusColor(const Theme &t, TaskStatus status)
{
  switch (status) {
  case TaskStatus::Running: return t.textSecondary;
  case TaskStatus::NeedsApproval: return t.warning;
  case TaskStatus::NeedsAnswer: return t.info;
  case TaskStatus::Failed: return t.danger;
  case TaskStatus::Unread: return unreadDotColor(t);
  case TaskStatus::None: break;
  }
  return t.borderStrong;
}

// Which glyph the leading slot of a task row shows (exposed for tests).
QString leadingKey(bool running, TaskStatus status)
{
  if (running) return QStringLiteral("loading");
  switch (status) {
  case TaskStatus::Unread: return QStringLiteral("unread");
  case TaskStatus::NeedsApproval: return QStringLiteral("approval");
  case TaskStatus::NeedsAnswer: return QStringLiteral("answer");
  case TaskStatus::Failed: return QStringLiteral("failed");
  case TaskStatus::Running: return QStringLiteral("loading");
  case TaskStatus::None: break;
  }
  return QStringLiteral("none");
}

void paintText(QPainter &painter, const QRectF &rect, const QString &text, const QFont &font,
               const QColor &color, Qt::Alignment alignment = Qt::AlignVCenter | Qt::AlignLeft)
{
  painter.setFont(font);
  painter.setPen(color);
  const QFontMetrics metrics(font);
  const QString elided = metrics.elidedText(text, Qt::ElideRight, qMax(0, int(rect.width())));
  painter.drawText(rect, alignment, elided);
}

QString compactRelativeTime(qint64 epochMs)
{
  if (epochMs <= 0) return QStringLiteral("now");
  const qint64 delta = qMax<qint64>(0, QDateTime::currentMSecsSinceEpoch() - epochMs);
  if (delta < 60 * 1000LL) return QStringLiteral("now");
  if (delta < 60 * 60 * 1000LL) return QStringLiteral("%1m").arg(delta / (60 * 1000LL));
  if (delta < 24 * 60 * 60 * 1000LL) return QStringLiteral("%1h").arg(delta / (60 * 60 * 1000LL));
  const qint64 days = delta / (24 * 60 * 60 * 1000LL);
  if (days < 30) return QStringLiteral("%1d").arg(days);
  if (days < 365) return QStringLiteral("%1mo").arg(qMax<qint64>(1, days / 30));
  return QStringLiteral("%1y").arg(qMax<qint64>(1, days / 365));
}

// Title that fades out over its last 24px instead of ending in an ellipsis
// (ZCode's TaskTitleOverflowText). The text is painted into a transparent
// layer that is then faded, so it works over selected, hovered and glass
// backgrounds alike. The layer is cached per row while nothing changes.
void paintFadingText(QPainter &painter, const QRectF &rect, const QString &text, const QFont &font,
                     const QColor &color, QPixmap &cache, QString &cacheKey)
{
  if (rect.width() <= 1.0 || text.isEmpty()) return;
  const QFontMetrics metrics(font);
  const int width = int(rect.width());
  const int height = int(rect.height());
  if (metrics.horizontalAdvance(text) <= width) {
    cacheKey.clear();
    painter.setFont(font);
    painter.setPen(color);
    painter.drawText(rect, Qt::AlignVCenter | Qt::AlignLeft, text);
    return;
  }
  const qreal dpr = painter.device()->devicePixelRatioF();
  const QString key = text + QLatin1Char('|') + QString::number(width) + QLatin1Char('|')
      + QString::number(height) + QLatin1Char('|') + QString::number(color.rgba(), 16)
      + QLatin1Char('|') + QString::number(dpr);
  if (key != cacheKey || cache.isNull()) {
    cache = QPixmap(QSize(qMax(1, qCeil(width * dpr)), qMax(1, qCeil(height * dpr))));
    cache.setDevicePixelRatio(dpr);
    cache.fill(Qt::transparent);
    {
      QPainter layer(&cache);
      layer.setRenderHint(QPainter::TextAntialiasing, true);
      layer.setFont(font);
      layer.setPen(color);
      layer.drawText(QRectF(0, 0, width, height), Qt::AlignVCenter | Qt::AlignLeft, text);
      layer.setCompositionMode(QPainter::CompositionMode_DestinationOut);
      const qreal fadeLeft = width - kFadeWidth;
      QLinearGradient fade(fadeLeft, 0, width, 0);
      fade.setColorAt(0.0, QColor(Qt::transparent));
      fade.setColorAt(1.0, QColor(Qt::black));
      layer.fillRect(QRectF(fadeLeft, 0, kFadeWidth, height), fade);
    }
    cacheKey = key;
  }
  // drawPixmap(QRectF, pixmap, QRectF) takes the source rect in device
  // pixels, so a Retina cache would be stretched 2x. Draw by logical origin;
  // the pixmap's devicePixelRatio scales it correctly.
  painter.drawPixmap(rect.topLeft(), cache);
}

// ZCode text tiers mapped onto the theme. "Subtle" (~60% foreground) is for
// names and times, "subtlest" (~52%) for section titles. The charcoal dark
// and wallpaper tokens already sit there; the light tokens (#999 / #b3b3b3)
// would be too faint on the sidebar, so light uses explicit greys.
QColor subtleInk(const Theme &t)
{
  return (t.dark || backdrop::active()) ? t.textTertiary : QColor(0x62, 0x62, 0x62);
}
QColor subtlestInk(const Theme &t)
{
  return (t.dark || backdrop::active()) ? t.textMuted : QColor(0x74, 0x74, 0x74);
}
QColor currentInk(const Theme &t)
{
  return (t.dark || backdrop::active()) ? t.textSecondary : t.textPrimary;
}

// QLabel whose text colour follows the theme (re-applied on theme changes).
QLabel *tintedLabel(const QString &text, const QFont &font, QColor (*color)(const Theme &),
                    QWidget *parent)
{
  auto *label = new QLabel(text, parent);
  label->setFont(font);
  const auto sync = [label, color] {
    QPalette palette;
    palette.setColor(QPalette::WindowText, color(theme()));
    label->setPalette(palette);
  };
  sync();
  QObject::connect(&ThemeManager::instance(), &ThemeManager::changed, label, sync);
  return label;
}

// One-pixel divider between the navigation and the list (ZCode border-t at
// half strength).
class Hairline : public QWidget {
public:
  explicit Hairline(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedHeight(1);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.fillRect(rect(), hairlineColor(theme()));
  }
};

// Small pin marker after a pinned project's name.
class PinGlyph : public QWidget {
public:
  explicit PinGlyph(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedSize(12, 12);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setToolTip(QStringLiteral("Pinned project"));
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    paintIcon(p, QStringLiteral("pin"), QRectF(1, 1, 10, 10), subtlestInk(theme()));
  }
};

// 6px status dot on a collapsed project row (ZCode only marks closed
// projects; open rows carry their own status slots).
class ProjectStatusDot : public QWidget {
public:
  explicit ProjectStatusDot(TaskStatus status, QWidget *parent = nullptr)
      : QWidget(parent), status_(status)
  {
    setFixedSize(8, 8);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setObjectName(QStringLiteral("projectStatusDot"));
    setProperty("status", taskStatusKey(status));
    switch (status) {
    case TaskStatus::Running: setToolTip(QStringLiteral("Running")); break;
    case TaskStatus::NeedsApproval: setToolTip(QStringLiteral("Needs approval")); break;
    case TaskStatus::NeedsAnswer: setToolTip(QStringLiteral("Needs answer")); break;
    case TaskStatus::Failed: setToolTip(QStringLiteral("Failed")); break;
    case TaskStatus::Unread: setToolTip(QStringLiteral("Unread")); break;
    case TaskStatus::None: break;
    }
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    if (status_ == TaskStatus::None) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(statusColor(theme(), status_));
    p.drawEllipse(QPointF(width() / 2.0, height() / 2.0), 3.0, 3.0);
  }

private:
  TaskStatus status_ = TaskStatus::None;
};

// 24px ghost action revealed while a row is hovered (ZCode icon-sm ghost
// button with a 14px glyph).
class GhostIconButton : public QAbstractButton {
public:
  explicit GhostIconButton(const QString &iconName, QWidget *parent = nullptr)
      : QAbstractButton(parent), icon_(iconName)
  {
    setFixedSize(24, 24);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::NoFocus);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const bool hot = underMouse() || isDown();
    if (hot) {
      p.setPen(Qt::NoPen);
      p.setBrush(hoverWash(t));
      p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6.0, 6.0);
    }
    paintIcon(p, icon_, QRectF(5, 5, 14, 14), hot ? t.textPrimary : subtleInk(t));
  }

private:
  QString icon_;
};

// Primary navigation row (ZCode: h-8 rounded-lg pl-2.5, 16px icon, gap-2,
// 14px label, optional right-aligned shortcut hint).
class NavRow : public QAbstractButton {
public:
  NavRow(const QString &iconName, const QString &text, const QString &trailing = {}, QWidget *parent = nullptr)
      : QAbstractButton(parent), icon_(iconName), text_(text), trailing_(trailing)
  {
    setFixedHeight(kNavRowH);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setToolTip(text);
    setAccessibleName(text);
  }

  void setTrailing(const QString &trailing)
  {
    if (trailing_ == trailing) return;
    trailing_ = trailing;
    update();
  }

  void setActive(bool active)
  {
    active_ = active;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const bool hot = underMouse() || isDown();
    if (hot || active_) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(hoverWash(t));
      painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), kRadius, kRadius);
    }
    const qreal centerY = height() / 2.0;
    paintIcon(painter, icon_, QRectF(kRowLead, centerY - kSlot / 2.0, kSlot, kSlot), subtleInk(t));
    const qreal textLeft = kRowLead + kSlot + kRowGap;
    const qreal hintRoom = trailing_.isEmpty() ? 0.0 : 76.0;
    paintText(painter, QRectF(textLeft, 0, qMax(16.0, width() - textLeft - kRowLead - hintRoom), height()),
              text_, uiFont(14), t.textPrimary);
    if (!trailing_.isEmpty()) {
      painter.setFont(uiFont(10));
      painter.setPen(subtlestInk(t));
      painter.drawText(QRectF(width() - kRowLead - 72.0, 0, 72.0, height()),
                       Qt::AlignVCenter | Qt::AlignRight, trailing_);
    }
  }

private:
  QString icon_;
  QString text_;
  QString trailing_;
  bool active_ = false;
};

class TaskRow : public QAbstractButton {
  // Q_OBJECT so findChildren<TaskRow *>() works for in-place row updates
  // (setTasks metadata path / setActiveTask) instead of full rebuilds.
  Q_OBJECT
public:
  explicit TaskRow(const TaskSummary &task, QWidget *parent = nullptr)
      : QAbstractButton(parent), task_(task),
        hoverTransition_([this](qreal value) {
          hoverT_ = value;
          update();
        })
  {
    setFixedHeight(kTaskRowH);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setToolTip(task.title);
    setProperty("sessionId", task.id);
    setProperty("teamProjectId", task.teamProjectId);
    setProperty("teamRoleId", task.teamRoleId);
    setProperty("isPm", task.teamRoleId == QStringLiteral("pm"));
    setProperty("treeDepth", 0);
    syncStatusProperties();
  }
  void setActive(bool active)
  {
    if (active_ == active) return;
    active_ = active;
    update();
  }
  int depth() const { return depth_; }
  // Subagent children indent one step per level under their parent chat.
  void setTree(int depth, const QVector<bool> &, bool, bool)
  {
    depth_ = depth;
    setProperty("treeDepth", depth);
    update();
  }
  const TaskSummary &task() const { return task_; }
  // In-place refresh when only metadata changed; avoids tearing down and
  // recreating every row widget on each update.
  void setTask(const TaskSummary &task)
  {
    task_ = task;
    setToolTip(task.title);
    syncStatusProperties();
    animate(task.running);
    fadeKey_.clear();
    update();
  }

  void startRename()
  {
    if (renaming_) return;
    renaming_ = true;
    renameEdit_ = new QLineEdit(task_.title, this);
    renameEdit_->setObjectName(QStringLiteral("taskRenameEdit"));
    renameEdit_->setFont(uiFont(14));
    renameEdit_->setFrame(false);
    renameEdit_->setAccessibleName(QStringLiteral("Rename chat"));
    QPalette pal = renameEdit_->palette();
    pal.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent) : theme().bgContainer);
    pal.setColor(QPalette::Text, theme().textPrimary);
    renameEdit_->setPalette(pal);
    const int x = int(kRowLead + depth_ * kDepthIndent + kSlot + kRowGap);
    renameEdit_->setGeometry(x, 2, qMax(40, width() - x - kEdgePad), height() - 4);
    renameEdit_->installEventFilter(this);
    connect(renameEdit_, &QLineEdit::returnPressed, this, [this] { commitRename(); });
    connect(renameEdit_, &QLineEdit::editingFinished, this, [this] { commitRename(); });
    renameEdit_->selectAll();
    renameEdit_->show();
    renameEdit_->raise();
    renameEdit_->setFocus(Qt::OtherFocusReason);
    update();
  }

protected:
  void showEvent(QShowEvent *event) override
  {
    QAbstractButton::showEvent(event);
    if (wantAnimate_ && timer_ && !timer_->isActive()) timer_->start();
  }

  void hideEvent(QHideEvent *event) override
  {
    if (timer_) timer_->stop();
    hoverTransition_.snap(0.0);
    QAbstractButton::hideEvent(event);
  }

  void enterEvent(QEnterEvent *event) override
  {
    hover_ = true;
    hoverTransition_.setTarget(1.0, this);
    update();
    QAbstractButton::enterEvent(event);
  }

  void leaveEvent(QEvent *event) override
  {
    hover_ = false;
    hoverTransition_.snap(0.0);
    update();
    QAbstractButton::leaveEvent(event);
  }

  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (watched == renameEdit_ && event->type() == QEvent::KeyPress) {
      auto *key = static_cast<QKeyEvent *>(event);
      if (key->key() == Qt::Key_Escape) {
        cancelRename();
        return true;
      }
    }
    return QAbstractButton::eventFilter(watched, event);
  }

  void keyPressEvent(QKeyEvent *event) override
  {
    if (event->key() == Qt::Key_F2 && !renaming_) {
      startRename();
      event->accept();
      return;
    }
    QAbstractButton::keyPressEvent(event);
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    const Theme &t = theme();
    // 32px pill with 1px of air above and below (ZCode wraps each row in py-px).
    const QRectF pill = QRectF(rect()).adjusted(0.0, 1.0, 0.0, -1.0);
    if (active_) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.violetSoft);
      painter.drawRoundedRect(pill, kRadius, kRadius);
      painter.setBrush(t.violet);
      painter.drawRoundedRect(QRectF(3, pill.center().y() - 7, 2.5, 14), 1.25, 1.25);
    } else if (hoverT_ > 0.001) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(fadeWash(t, hoverT_));
      painter.drawRoundedRect(pill, kRadius, kRadius);
    }

    const qreal centerY = height() / 2.0;
    const qreal slotX = qreal(kRowLead + depth_ * kDepthIndent);
    const TaskStatus status = taskStatusFor(task_);
    // Row actions appear on hover only (ZCode), not on the selected row.
    const bool renaming = renaming_;
    const bool showMenu = (underMouse() || hover_) && !task_.running && !renaming;
    const bool showTime = !renaming && task_.updatedAt > 0 && width() >= 150;
    const QString timeStr = showTime ? compactRelativeTime(task_.updatedAt) : QString();
    const QFont timeFont = uiFont(12, QFont::Normal);
    const qreal timeW = showTime ? QFontMetrics(timeFont).horizontalAdvance(timeStr) : 0.0;
    // Right edge: pr-1 (4) + mr-0.5 (2) of space after the time label.
    const qreal right = width() - 6.0;
    const qreal menuX = right - (showTime ? timeW + kRowGap : 0.0) - (showMenu ? kSlot + 2.0 : 0.0);
    const qreal textRight = (showMenu ? menuX : right - (showTime ? timeW : 0.0)) - kRowGap;

    qreal textLeft = slotX + kSlot + kRowGap;
    if (task_.teamRoleId == QStringLiteral("pm")) {
      const QFont badgeFont = uiFont(9, QFont::DemiBold);
      const QString badge = QStringLiteral("PM");
      const qreal badgeW = qMax<qreal>(20.0, QFontMetricsF(badgeFont).horizontalAdvance(badge) + 8.0);
      const QRectF badgeRect(textLeft, centerY - 8.0, badgeW, 16.0);
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.alpha(t.accent, active_ ? 0.26 : 0.16));
      painter.drawRoundedRect(badgeRect, 4.0, 4.0);
      painter.setFont(badgeFont);
      painter.setPen(active_ ? t.accent : t.textSecondary);
      painter.drawText(badgeRect, Qt::AlignCenter, badge);
      textLeft += badgeW + 6.0;
    }

    if (!renaming) {
      paintFadingText(painter,
                      QRectF(textLeft, 1.0, qMax(16.0, textRight - textLeft), height() - 2.0),
                      task_.title, uiFont(14, QFont::Normal), t.textPrimary, fadeCache_, fadeKey_);
    }
    if (showTime) {
      painter.setFont(timeFont);
      painter.setPen(subtleInk(t));
      painter.drawText(QRectF(right - timeW - 2.0, 1.0, timeW + 2.0, height() - 2.0),
                       Qt::AlignRight | Qt::AlignVCenter, timeStr);
    }
    if (showMenu) {
      paintIcon(painter, QStringLiteral("more"),
                QRectF(menuX + 1.0, centerY - 7.0, 14, 14), subtleInk(t));
    }

    // Leading 16px slot: spinner while running, else a status dot, else empty.
    if (task_.running) {
      painter.setBrush(Qt::NoBrush);
      painter.setPen(QPen(subtleInk(t), 1.7, Qt::SolidLine, Qt::RoundCap));
      painter.drawArc(QRectF(slotX + 2.5, centerY - 5.5, 11.0, 11.0), -int(angle_) * 16, 270 * 16);
    } else if (status != TaskStatus::None) {
      const qreal radius = status == TaskStatus::Unread ? 3.5 : 3.0;
      painter.setPen(Qt::NoPen);
      painter.setBrush(statusColor(t, status));
      painter.drawEllipse(QPointF(slotX + kSlot / 2.0, centerY), radius, radius);
    }
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton && !renaming_)
      setFocus(Qt::MouseFocusReason);
    // The hover "more" glyph opens the task menu without selecting the row.
    if (event->button() == Qt::LeftButton && underMouse() && !renaming_ && !task_.running
        && event->position().x() >= menuLeft() - 2.0 && onMenu) {
      onMenu(event->globalPosition().toPoint());
      event->accept();
      return;
    }
    QAbstractButton::mousePressEvent(event);
  }

  void mouseDoubleClickEvent(QMouseEvent *event) override
  {
    // ZCode renames a task on double click (F2 still works).
    if (event->button() == Qt::LeftButton && !renaming_) {
      startRename();
      event->accept();
      return;
    }
    QAbstractButton::mouseDoubleClickEvent(event);
  }

public:
  void animate(bool running)
  {
    wantAnimate_ = running;
    if (running) {
      if (!timer_) {
        timer_ = new QTimer(this);
        // 33ms at 14deg/frame keeps the same pulse rate as 16ms at 7deg
        // with half the wakeups; only tick while the row is visible.
        timer_->setInterval(33);
        connect(timer_, &QTimer::timeout, this, [this] {
          angle_ = std::fmod(angle_ + 14.0, 360.0);
          update();
        });
      }
      if (isVisible() && !timer_->isActive()) timer_->start();
    } else if (timer_) {
      timer_->stop();
    }
  }

  void contextMenuEvent(QContextMenuEvent *event) override
  {
    if (onMenu) onMenu(event->globalPos());
  }

public:
  std::function<void(const QPoint &)> onMenu;
  std::function<void(const QString &, const QString &)> onRename;

private:
  // Left edge of the hover "more" glyph (same arithmetic as paintEvent).
  qreal menuLeft() const
  {
    const bool showTime = task_.updatedAt > 0 && width() >= 150;
    const qreal timeW = showTime
        ? QFontMetrics(uiFont(12, QFont::Normal)).horizontalAdvance(compactRelativeTime(task_.updatedAt))
        : 0.0;
    return width() - 6.0 - (showTime ? timeW + kRowGap : 0.0) - (kSlot + 2.0);
  }

  void syncStatusProperties()
  {
    const TaskStatus status = taskStatusFor(task_);
    setProperty("taskStatus", taskStatusKey(status));
    setProperty("leading", leadingKey(task_.running, status));
    setProperty("hasPreview", !task_.preview.isEmpty());
    setProperty("needsApproval", task_.needsApproval);
    setProperty("needsAnswer", task_.needsAnswer);
    setProperty("failed", task_.failed);
    setProperty("unread", task_.unread);
    QString description;
    if (task_.teamRoleId == QStringLiteral("pm")) description = QStringLiteral("Project manager chat");
    if (status != TaskStatus::None) {
      if (!description.isEmpty()) description += QStringLiteral(" · ");
      description += taskStatusKey(status);
    }
    setAccessibleDescription(description);
  }

  void commitRename()
  {
    if (!renameEdit_ || !renaming_) return;
    QLineEdit *edit = renameEdit_;
    renameEdit_ = nullptr;
    renaming_ = false;
    const QString title = edit->text().trimmed().left(60);
    edit->hide();
    edit->deleteLater();
    update();
    if (!title.isEmpty() && title != task_.title && onRename) {
      task_.title = title;
      setToolTip(title);
      onRename(task_.id, title);
    }
  }

  void cancelRename()
  {
    if (!renameEdit_) return;
    QLineEdit *edit = renameEdit_;
    renameEdit_ = nullptr;
    renaming_ = false;
    edit->hide();
    edit->deleteLater();
    update();
  }

  TaskSummary task_;
  bool active_ = false;
  bool hover_ = false;
  qreal hoverT_ = 0.0;
  motion::HoverTransition hoverTransition_;
  int depth_ = 0;
  bool wantAnimate_ = false;
  QTimer *timer_ = nullptr;
  qreal angle_ = 0;
  QLineEdit *renameEdit_ = nullptr;
  bool renaming_ = false;
  QPixmap fadeCache_;
  QString fadeKey_;
};

// Ordinary chats are flat; only real subagent children indent (TaskRow for
// depth > 0). This container deliberately draws no trunk/L-lines.
class ProjectChatsContainer : public QWidget {
public:
  explicit ProjectChatsContainer(bool current, QWidget *parent = nullptr)
      : QWidget(parent)
  {
    Q_UNUSED(current);
    setObjectName(QStringLiteral("projectChats"));
  }
};

// Middle-eliding item delegate for the file tree (full name via tooltip).
class ElideMiddleDelegate : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

protected:
  void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
  {
    QStyledItemDelegate::initStyleOption(option, index);
    option->textElideMode = Qt::ElideMiddle;
  }
};

// ZCode purpose-section header: 14px medium title in the subtlest tier that
// brightens on hover, a chevron for collapsible sections, hover actions.
class SectionHead : public QWidget {
  Q_OBJECT
public:
  SectionHead(const QString &text, bool collapsible, QWidget *parent = nullptr)
      : QWidget(parent), text_(text), collapsible_(collapsible)
  {
    setFixedHeight(kSectionHeadH);
    setAttribute(Qt::WA_Hover);
    if (collapsible_) setCursor(Qt::PointingHandCursor);
    setProperty("sectionTitle", text);
    setProperty("sectionCollapsible", collapsible);
    setProperty("sectionExpanded", true);
    auto *rowLayout = new QHBoxLayout(this);
    rowLayout->setContentsMargins(kEdgePad, 0, 4, 0); // ml-2 mr-1
    rowLayout->setSpacing(4);
    rowLayout->addStretch(1);
    repaintOnThemeChange(this);
  }

  // Right-aligned action, revealed while the header is hovered.
  void addAction(QAbstractButton *button)
  {
    button->hide();
    static_cast<QBoxLayout *>(layout())->addWidget(button, 0, Qt::AlignVCenter);
  }

  void setExpanded(bool expanded)
  {
    expanded_ = expanded;
    setProperty("sectionExpanded", expanded);
    update();
  }

  std::function<void()> onClick;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const int x = kEdgePad + kRowLead;
    const QFont font = uiFont(14, QFont::Medium);
    p.setFont(font);
    p.setPen(hot_ ? subtleInk(t) : subtlestInk(t));
    p.drawText(QRect(x, 0, qMax(0, width() - x), height()), Qt::AlignVCenter | Qt::AlignLeft, text_);
    if (collapsible_ && hot_) {
      const int textW = QFontMetrics(font).horizontalAdvance(text_);
      paintIcon(p, expanded_ ? QStringLiteral("chevron-down") : QStringLiteral("chevron-right"),
                QRectF(x + textW + 6, (height() - 14) / 2.0, 14, 14), subtlestInk(t));
    }
  }

  void enterEvent(QEnterEvent *event) override
  {
    hot_ = true;
    setActionsVisible(true);
    update();
    QWidget::enterEvent(event);
  }
  void leaveEvent(QEvent *event) override
  {
    hot_ = false;
    setActionsVisible(false);
    update();
    QWidget::leaveEvent(event);
  }
  void hideEvent(QHideEvent *event) override
  {
    hot_ = false;
    setActionsVisible(false);
    QWidget::hideEvent(event);
  }
  void mouseReleaseEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton && collapsible_ && rect().contains(event->position().toPoint())
        && onClick) {
      onClick();
      return;
    }
    QWidget::mouseReleaseEvent(event);
  }

private:
  void setActionsVisible(bool visible)
  {
    if (QLayout *rowLayout = layout()) {
      for (int i = 0; i < rowLayout->count(); ++i) {
        if (QWidget *w = rowLayout->itemAt(i)->widget()) w->setVisible(visible);
      }
    }
  }

  QString text_;
  bool collapsible_ = false;
  bool expanded_ = true;
  bool hot_ = false;
};

// ZCode project row: folder glyph + name in the subtle tier, a pin marker for
// pinned projects, a status dot while the row is collapsed, and hover actions
// (files / new chat / more). Click toggles, drag reorders.
class GroupHead : public QWidget {
  Q_OBJECT
public:
  GroupHead(const QString &root, const QString &groupKey, const QString &name, int count,
            bool collapsed, bool current, bool pinned, TaskStatus status, bool canViewFiles,
            QWidget *parent = nullptr)
      : QWidget(parent), root_(root), groupKey_(groupKey), name_(name), count_(count),
        collapsed_(collapsed), current_(current),
        hoverTransition_([this](qreal value) {
          hoverT_ = value;
          update();
        })
  {
    setFixedHeight(kProjectRowH);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setProperty("groupKey", groupKey);
    setProperty("projectTitle", name);
    setProperty("projectPinned", pinned);
    setProperty("projectStatus", taskStatusKey(status));
    setProperty("projectCollapsed", collapsed);
    setProperty("chatCount", count);
    setAccessibleName(name);
    repaintOnThemeChange(this);

    auto *rowLayout = new QHBoxLayout(this);
    rowLayout->setContentsMargins(kEdgePad, 0, kEdgePad, 0);
    rowLayout->setSpacing(4);
    rowLayout->addStretch(1);

    if (pinned) {
      auto *pin = new PinGlyph(this);
      pin->setObjectName(QStringLiteral("projectPinIcon"));
      rowLayout->addWidget(pin, 0, Qt::AlignVCenter);
    }

    dot_ = new ProjectStatusDot(status, this);
    dot_->setVisible(collapsed && status != TaskStatus::None);
    rowLayout->addWidget(dot_, 0, Qt::AlignVCenter);

    if (canViewFiles) {
      filesButton_ = new GhostIconButton(QStringLiteral("files"), this);
      filesButton_->setObjectName(QStringLiteral("projectFilesButton"));
      filesButton_->setToolTip(QStringLiteral("Project files"));
      filesButton_->hide();
      connect(filesButton_, &QAbstractButton::clicked, this, [this] {
        if (onFiles) onFiles();
      });
      rowLayout->addWidget(filesButton_, 0, Qt::AlignVCenter);
    }

    plusButton_ = new GhostIconButton(QStringLiteral("plus"), this);
    plusButton_->setObjectName(QStringLiteral("projectAddButton"));
    plusButton_->setToolTip(QStringLiteral("New chat in ") + name);
    plusButton_->hide();
    connect(plusButton_, &QAbstractButton::clicked, this, [this] {
      if (onNew) onNew(root_);
    });
    rowLayout->addWidget(plusButton_, 0, Qt::AlignVCenter);

    moreButton_ = new GhostIconButton(QStringLiteral("more"), this);
    moreButton_->setObjectName(QStringLiteral("projectMenuButton"));
    moreButton_->setToolTip(QStringLiteral("Project actions"));
    moreButton_->hide();
    connect(moreButton_, &QAbstractButton::clicked, this, [this] {
      if (onMenu) onMenu(moreButton_->mapToGlobal(QPoint(0, moreButton_->height())));
    });
    rowLayout->addWidget(moreButton_, 0, Qt::AlignVCenter);
    setToolTip(root.isEmpty() ? QStringLiteral("Chats without a project") : root);
  }

  QString projectKey() const { return groupKey_; }
  std::function<void()> onToggle;
  std::function<void()> onFiles;
  std::function<void(const QString &)> onNew;
  std::function<void(const QPoint &)> onMenu;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF row(kEdgePad, 0.0, width() - 2 * kEdgePad, height());
    if (hoverT_ > 0.001) {
      p.setPen(Qt::NoPen);
      p.setBrush(fadeWash(t, hoverT_));
      p.drawRoundedRect(row, kRadius, kRadius);
    }
    const qreal centerY = height() / 2.0;
    paintIcon(p, collapsed_ ? QStringLiteral("folder") : QStringLiteral("folder-open"),
              QRectF(row.left() + kRowLead, centerY - kSlot / 2.0, kSlot, kSlot), subtleInk(t));

    // The name ends before the first visible trailing item (pin, dot, actions).
    qreal textRight = row.right() - 6.0;
    if (QLayout *rowLayout = layout()) {
      for (int i = 0; i < rowLayout->count(); ++i) {
        QWidget *w = rowLayout->itemAt(i)->widget();
        if (w && !w->isHidden()) textRight = qMin(textRight, qreal(w->geometry().left()) - 6.0);
      }
    }
    const qreal textLeft = row.left() + kRowLead + kSlot + kRowGap;
    paintText(p, QRectF(textLeft, 0, qMax(16.0, textRight - textLeft), height()), name_, uiFont(14),
              current_ ? currentInk(t) : subtleInk(t));
  }

  void enterEvent(QEnterEvent *) override
  {
    hoverTransition_.setTarget(1.0, this);
    if (filesButton_) filesButton_->show();
    if (plusButton_) plusButton_->show();
    if (moreButton_) moreButton_->show();
    update();
  }
  void leaveEvent(QEvent *) override
  {
    hoverTransition_.snap(0.0);
    if (filesButton_) filesButton_->hide();
    if (plusButton_) plusButton_->hide();
    if (moreButton_) moreButton_->hide();
    update();
  }
  void hideEvent(QHideEvent *event) override
  {
    hoverTransition_.snap(0.0);
    QWidget::hideEvent(event);
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton) {
      dragStart_ = event->pos();
      dragged_ = false;
    }
    QWidget::mousePressEvent(event);
  }

  void mouseMoveEvent(QMouseEvent *event) override
  {
    if ((event->buttons() & Qt::LeftButton) && !dragged_
        && (event->pos() - dragStart_).manhattanLength() >= QApplication::startDragDistance()) {
      dragged_ = true;
      dragging_ = true;
      QDrag *drag = new QDrag(this);
      QMimeData *mime = new QMimeData;
      mime->setText(groupKey_);
      drag->setMimeData(mime);
      drag->exec(Qt::MoveAction);
      dragging_ = false;
    }
    QWidget::mouseMoveEvent(event);
  }

  void mouseReleaseEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton && !dragged_ && onToggle) onToggle();
    dragged_ = false;
    QWidget::mouseReleaseEvent(event);
  }

  void contextMenuEvent(QContextMenuEvent *event) override
  {
    if (onMenu) onMenu(event->globalPos());
  }

private:
  ProjectStatusDot *dot_ = nullptr;
  GhostIconButton *filesButton_ = nullptr;
  GhostIconButton *plusButton_ = nullptr;
  GhostIconButton *moreButton_ = nullptr;
  QString root_;
  QString groupKey_;
  QString name_;
  int count_ = 0;
  bool collapsed_ = false;
  bool current_ = false;
  qreal hoverT_ = 0.0;
  motion::HoverTransition hoverTransition_;
  QPoint dragStart_;
  bool dragging_ = false;
  bool dragged_ = false;
};

QString scheduleLabel(const QString &schedule)
{
  if (schedule == QStringLiteral("hourly")) return QStringLiteral("Every hour");
  if (schedule == QStringLiteral("daily")) return QStringLiteral("Every day");
  if (schedule == QStringLiteral("weekly")) return QStringLiteral("Every week");
  return QStringLiteral("On demand");
}

class AutomationRow : public QAbstractButton {
public:
  explicit AutomationRow(const AutomationSummary &automation, QWidget *parent = nullptr)
      : QAbstractButton(parent), automation_(automation)
  {
    setFixedHeight(44);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setToolTip(automation.title);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    if (underMouse()) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(hoverWash(t));
      painter.drawRoundedRect(QRectF(rect()).adjusted(0, 1, 0, -1), kRadius, kRadius);
    }
    paintIcon(painter, QStringLiteral("bolt"), QRectF(kRowLead, 7, 16, 16),
              automation_.enabled ? t.accent : t.textMuted);
    paintText(painter, QRectF(kRowLead + kSlot + kRowGap, 3, width() - 52, 20), automation_.title,
              uiFont(14), automation_.enabled ? t.textPrimary : t.textMuted);
    const QString meta = scheduleLabel(automation_.schedule) + QStringLiteral(" · ")
        + (automation_.lastRun > 0 ? relativeTime(automation_.lastRun) : QStringLiteral("never run"));
    paintText(painter, QRectF(kRowLead + kSlot + kRowGap, 23, width() - 68, 16), meta, uiFont(12),
              subtleInk(t));
    if (automation_.enabled) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.success);
      painter.drawEllipse(QPointF(width() - 18, height() / 2.0), 2.6, 2.6);
    }
  }

  void contextMenuEvent(QContextMenuEvent *event) override
  {
    if (onMenu) onMenu(event->globalPos());
  }

public:
  std::function<void(const QPoint &)> onMenu;

private:
  AutomationSummary automation_;
};

// Account row (ZCode footer): 32px avatar, 14px medium name over a 12px plan
// line; opens the profile menu.
class ProfileRow : public QAbstractButton {
public:
  explicit ProfileRow(QWidget *parent = nullptr) : QAbstractButton(parent)
  {
    setFixedHeight(36);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setAccessibleName(QStringLiteral("Account"));
  }
  void setProfile(const QString &name, const QString &plan, const QString &color)
  {
    name_ = name;
    plan_ = plan;
    color_ = QColor(color);
    update();
  }
  void setPhoto(const QPixmap &pixmap)
  {
    photo_ = pixmap;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    const Theme &t = theme();
    if (underMouse()) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(hoverWash(t));
      painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), kRadius, kRadius);
    }
    const QRectF avatar(0, 2, 32, 32);
    if (!photo_.isNull()) {
      QPainterPath clip;
      clip.addEllipse(avatar);
      painter.save();
      painter.setClipPath(clip);
      painter.drawPixmap(avatar, photo_.scaled(64, 64, Qt::KeepAspectRatioByExpanding,
                                              Qt::SmoothTransformation),
                         QRectF(16, 16, 32, 32));
      painter.restore();
    } else {
      // No account colour: ZCode's fallback disc (base surface + ring).
      const bool own = color_.isValid();
      painter.setPen(own ? Qt::NoPen : QPen(hairlineColor(t), 1.0));
      painter.setBrush(own ? color_ : (t.dark ? t.bgBase : t.bgContainer));
      painter.drawEllipse(avatar.adjusted(0.5, 0.5, -0.5, -0.5));
      painter.setPen(own ? t.primaryFg : t.textPrimary);
      painter.setFont(uiFont(12, QFont::DemiBold));
      painter.drawText(avatar, Qt::AlignCenter, name_.left(1).toUpper());
    }
    const qreal textLeft = avatar.right() + kRowGap;
    paintText(painter, QRectF(textLeft, 1, qMax(16.0, width() - textLeft), 18), name_,
              uiFont(14, QFont::Medium), t.textPrimary);
    paintText(painter, QRectF(textLeft, 18, qMax(16.0, width() - textLeft), 17), plan_, uiFont(12),
              t.textTertiary);
  }

private:
  QString name_ = QStringLiteral("Not signed in");
  QString plan_ = QStringLiteral("Website sign-in required");
  QColor color_;
  QPixmap photo_;
};

// Flat text action aligned with row titles ("Show more": ZCode ml-8.5, 14px,
// subtlest tier, no background).
QPushButton *makeGhostAction(const QString &text, QWidget *parent)
{
  auto *button = new QPushButton(text, parent);
  button->setFlat(true);
  button->setCursor(Qt::PointingHandCursor);
  button->setFont(uiFont(14, QFont::Normal));
  button->setFixedHeight(28);
  button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  const auto applyStyle = [button] {
    const Theme &t = theme();
    const QString fgNormal = subtlestInk(t).name();
    const QString fgHot = t.textPrimary.name();
    button->setStyleSheet(
        QStringLiteral("QPushButton { border: none; background: transparent; color: %1;"
                       "  padding: 0 8px 0 34px; text-align: left; }"
                       "QPushButton:hover { color: %2; }")
            .arg(fgNormal, fgHot));
  };
  applyStyle();
  QObject::connect(&ThemeManager::instance(), &ThemeManager::changed, button, applyStyle);
  return button;
}

} // namespace

// ----------------------------------------------------------------- Sidebar
Sidebar::Sidebar(QWidget *parent) : QWidget(parent)
{
  setAttribute(Qt::WA_StyledBackground, false);
  setFocusPolicy(Qt::StrongFocus);
  repaintOnThemeChange(this);

  slideHost_ = new QWidget(this);
  outerLayout_ = new QVBoxLayout(slideHost_);
  outerLayout_->setSpacing(0);
  applyFrame();
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, &Sidebar::applyFrame);

  // Search fields sit on the sidebar surface: an inset well on charcoal,
  // transparent over the wallpaper.
  const auto styleSearchField = [](QLineEdit *field) { applySearchFieldStyle(field); };

  // ---- Primary navigation (ZCode: flex flex-col gap-1 px-2 py-3)
  auto *nav = new QWidget(slideHost_);
  auto *navLayout = new QVBoxLayout(nav);
  navLayout->setContentsMargins(kEdgePad, kSectionGap, kEdgePad, kSectionGap);
  navLayout->setSpacing(4);
  auto *newTask = new NavRow(QStringLiteral("plus"), QStringLiteral("New task"),
                             QStringLiteral("Ctrl+N"), nav);
  newTask->setObjectName(QStringLiteral("navNewTask"));
  auto *inbox = new NavRow(QStringLiteral("inbox"), QStringLiteral("Inbox"), {}, nav);
  inbox->setObjectName(QStringLiteral("navInbox"));
  inboxNav_ = inbox;
  auto *automations = new NavRow(QStringLiteral("bolt"), QStringLiteral("Automations"), {}, nav);
  automations->setObjectName(QStringLiteral("navAutomations"));
  automationsNav_ = automations;
  auto *teamMode = new NavRow(QStringLiteral("user"), QStringLiteral("Team Mode"), {}, nav);
  teamMode->setObjectName(QStringLiteral("navTeamMode"));
  teamMode_ = teamMode;
  connect(newTask, &QAbstractButton::clicked, this, [this] {
    // A new task lands in the task list, like every nav row that leaves a view.
    if (view_ != QStringLiteral("tasks")) {
      activateView(QStringLiteral("tasks"));
      emit viewChanged(QStringLiteral("tasks"));
    }
    emit newTaskRequested();
  });
  connect(inbox, &QAbstractButton::clicked, this, &Sidebar::inboxRequested);
  connect(automations, &QAbstractButton::clicked, this, [this] {
    // The row is a toggle: clicking it while Automations is open returns to
    // the task list.
    if (view_ == QStringLiteral("automations")) {
      activateView(QStringLiteral("tasks"));
      emit viewChanged(QStringLiteral("tasks"));
      return;
    }
    emit automationsRequested();
  });
  connect(teamMode, &QAbstractButton::clicked, this, &Sidebar::teamRequested);
  navLayout->addWidget(newTask);
  navLayout->addWidget(inbox);
  navLayout->addWidget(automations);
  navLayout->addWidget(teamMode);
  outerLayout_->addWidget(nav);

  outerLayout_->addWidget(new Hairline(slideHost_));

  // ---- Task list header (stays put above the scrolling list)
  listHead_ = new QWidget(slideHost_);
  listHead_->setObjectName(QStringLiteral("taskListHead"));
  listHead_->setFixedHeight(kSectionGap + kListHeadH + 8); // pt-3 above, pb-2 below
  auto *listHeadLayout = new QHBoxLayout(listHead_);
  listHeadLayout->setContentsMargins(kEdgePad, kSectionGap, kEdgePad, 8);
  listHeadLayout->setSpacing(4);
  auto *listTitle = tintedLabel(QStringLiteral("Task list"), uiFont(14, QFont::Medium), &subtleInk,
                                listHead_);
  listTitle->setObjectName(QStringLiteral("taskListTitle"));
  listTitle->setContentsMargins(kRowLead, 0, 0, 0);
  listHeadLayout->addWidget(listTitle, 1);
  auto *searchButton = new IconButton(QStringLiteral("search"), 14, listHead_);
  searchButton->setObjectName(QStringLiteral("taskSearchButton"));
  searchButton->setFixedSize(kListHeadH, kListHeadH);
  searchButton->setRadius(6);
  searchButton->setToolTip(QStringLiteral("Search chats"));
  searchButton->setAccessibleName(QStringLiteral("Search chats"));
  connect(searchButton, &QAbstractButton::clicked, this, [this] { revealTaskSearch(!searchOpen_); });
  listHeadLayout->addWidget(searchButton, 0, Qt::AlignVCenter);
  auto *optionsButton = new IconButton(QStringLiteral("sliders"), 14, listHead_);
  optionsButton->setObjectName(QStringLiteral("taskListOptionsButton"));
  optionsButton->setFixedSize(kListHeadH, kListHeadH);
  optionsButton->setRadius(6);
  optionsButton->setToolTip(QStringLiteral("Task list options"));
  optionsButton->setAccessibleName(QStringLiteral("Task list options"));
  connect(optionsButton, &QAbstractButton::clicked, this, [this, optionsButton] {
    showListOptions(optionsButton->mapToGlobal(QPoint(optionsButton->width() + 4, 0)));
  });
  listHeadLayout->addWidget(optionsButton, 0, Qt::AlignVCenter);
  outerLayout_->addWidget(listHead_);

  // Inline chat search, revealed by the header's search button. Filters the
  // list by title and recent message text, and shows matching chats even when
  // their project row is collapsed.
  searchRow_ = new QWidget(slideHost_);
  searchRow_->setObjectName(QStringLiteral("taskSearchRow"));
  auto *searchLayout = new QHBoxLayout(searchRow_);
  searchLayout->setContentsMargins(kEdgePad, 0, kEdgePad, 8);
  taskSearch_ = new QLineEdit(searchRow_);
  taskSearch_->setObjectName(QStringLiteral("taskSearch"));
  taskSearch_->setPlaceholderText(QStringLiteral("Search chats…"));
  taskSearch_->setClearButtonEnabled(true);
  taskSearch_->setFont(uiFont(13));
  taskSearch_->setFixedHeight(32);
  taskSearch_->addAction(QIcon(iconPixmap(QStringLiteral("search"), 14, theme().textMuted,
                                         devicePixelRatioF())),
                        QLineEdit::LeadingPosition);
  styleSearchField(taskSearch_);
  searchLayout->addWidget(taskSearch_);
  searchRow_->hide();
  taskSearch_->installEventFilter(this);
  connect(taskSearch_, &QLineEdit::textChanged, this, [this](const QString &text) {
    emit taskSearchActiveChanged(!text.trimmed().isEmpty());
    rebuildTasks();
  });

  auto *scroll = new ScrollArea(slideHost_);
  scroll->setBackgroundRole(true);
  auto *content = new QWidget;
  auto *contentLayout = new QVBoxLayout(content);
  // ZCode scroll content: flex flex-col gap-3 pb-3.
  contentLayout->setContentsMargins(0, 0, 0, kSectionGap);
  contentLayout->setSpacing(kSectionGap);

  // ---- tasks view
  tasksPanel_ = new QWidget(content);
  auto *tasksLayout = new QVBoxLayout(tasksPanel_);
  tasksLayout->setContentsMargins(0, 0, 0, 0);
  tasksLayout->setSpacing(kSectionGap);

  // A section is a 28px header over rows inset by 8px (ZCode px-2).
  struct SectionWidgets {
    QWidget *box;
    SectionHead *head;
    QWidget *host;
    QVBoxLayout *rows;
  };
  const auto makeSection = [&](const QString &title, const QString &id, bool collapsible,
                               int hostLeft, int hostRight) {
    auto *box = new QWidget(tasksPanel_);
    auto *boxLayout = new QVBoxLayout(box);
    boxLayout->setContentsMargins(0, 0, 0, 0);
    boxLayout->setSpacing(0);
    auto *head = new SectionHead(title, collapsible, box);
    head->setObjectName(id + QStringLiteral("Head"));
    auto *host = new QWidget(box);
    host->setObjectName(id + QStringLiteral("Host"));
    auto *rows = new QVBoxLayout(host);
    rows->setContentsMargins(hostLeft, 0, hostRight, 0);
    rows->setSpacing(0);
    boxLayout->addWidget(head);
    boxLayout->addWidget(host);
    tasksLayout->addWidget(box);
    return SectionWidgets{box, head, host, rows};
  };

  // Actionable sections above Pinned: hidden when empty, never duplicate a
  // chat shown in Pinned or a project group.
  const SectionWidgets needsYou = makeSection(QStringLiteral("Needs you"), QStringLiteral("needsYou"),
                                              false, kEdgePad, kEdgePad);
  needsYouHead_ = needsYou.head;
  needsYouHost_ = needsYou.host;
  const SectionWidgets running = makeSection(QStringLiteral("Running"), QStringLiteral("running"),
                                             false, kEdgePad, kEdgePad);
  runningHead_ = running.head;
  runningHost_ = running.host;
  const SectionWidgets pinned = makeSection(QStringLiteral("Pinned"), QStringLiteral("pinned"), false,
                                            kEdgePad, kEdgePad);
  pinnedHead_ = pinned.head;
  pinnedHost_ = pinned.host;

  // Projects: one row per project with its chats nested below; the header
  // toggles every project at once and adds a workspace folder.
  const SectionWidgets projects = makeSection(QStringLiteral("Projects"), QStringLiteral("projects"),
                                              true, 0, 0);
  projectsHead_ = projects.head;
  projectsSection_ = projects.box;
  taskHost_ = projects.host;
  taskHost_->setObjectName(QStringLiteral("taskHost"));
  taskHost_->setAcceptDrops(true);
  taskHost_->installEventFilter(this);
  auto *toggleProjects = new GhostIconButton(QStringLiteral("list-checks"), projects.head);
  toggleProjects->setObjectName(QStringLiteral("projectsToggleButton"));
  toggleProjects->setToolTip(QStringLiteral("Expand or collapse all projects"));
  projects.head->addAction(toggleProjects);
  connect(toggleProjects, &QAbstractButton::clicked, this,
          [this] { setAllProjectsExpanded(!anyProjectExpanded_); });
  auto *addWorkspace = new GhostIconButton(QStringLiteral("plus"), projects.head);
  addWorkspace->setObjectName(QStringLiteral("addWorkspaceButton"));
  addWorkspace->setToolTip(QStringLiteral("Add workspace folder"));
  projects.head->addAction(addWorkspace);
  connect(addWorkspace, &QAbstractButton::clicked, this, &Sidebar::projectAddRequested);
  projects.head->onClick = [this] {
    if (!projectGroupKeys_.isEmpty()) setAllProjectsExpanded(!anyProjectExpanded_);
  };

  // Tasks: chats that belong to no project.
  const SectionWidgets tasksSection = makeSection(QStringLiteral("Tasks"), QStringLiteral("tasks"),
                                                  false, kEdgePad, 0);
  tasksHead_ = tasksSection.head;
  tasksSection_ = tasksSection.box;
  looseHost_ = tasksSection.host;
  auto *newTaskHere = new GhostIconButton(QStringLiteral("plus"), tasksSection.head);
  newTaskHere->setObjectName(QStringLiteral("tasksAddButton"));
  newTaskHere->setToolTip(QStringLiteral("New task"));
  tasksSection.head->addAction(newTaskHere);
  connect(newTaskHere, &QAbstractButton::clicked, this, &Sidebar::newTaskRequested);
  noLooseLabel_ = tintedLabel(QStringLiteral("No tasks"), uiFont(14, QFont::Normal), &subtlestInk,
                              tasksSection.box);
  noLooseLabel_->setObjectName(QStringLiteral("noLooseTasks"));
  noLooseLabel_->setContentsMargins(kEdgePad + 26, 8, kEdgePad, 0); // px-8.5 py-2
  tasksSection.box->layout()->addWidget(noLooseLabel_);

  tasksNoResults_ = tintedLabel(QStringLiteral("No matching chats"), uiFont(14, QFont::Normal),
                                &subtlestInk, tasksPanel_);
  tasksNoResults_->setContentsMargins(kEdgePad + 26, 8, kEdgePad, 8);
  tasksNoResults_->hide();
  tasksLayout->addWidget(tasksNoResults_);

  auto *empty = new QWidget(tasksPanel_);
  auto *emptyLayout = new QVBoxLayout(empty);
  emptyLayout->setContentsMargins(10, 18, 10, 10);
  emptyLayout->setSpacing(6);
  auto *emptyArt = new QLabel(empty);
  emptyArt->setAlignment(Qt::AlignCenter);
  const QPixmap art(QStringLiteral(":/resources/empty-discussion.webp"));
  if (!art.isNull()) emptyArt->setPixmap(art.scaled(72, 72, Qt::KeepAspectRatio, Qt::SmoothTransformation));
  auto *emptyText = new QLabel(QStringLiteral("No tasks yet.\nStart with an outcome."), empty);
  emptyText->setAlignment(Qt::AlignCenter);
  emptyText->setFont(uiFont(12));
  QPalette emptyPalette;
  emptyPalette.setColor(QPalette::WindowText, theme().textMuted);
  emptyText->setPalette(emptyPalette);
  emptyLayout->addWidget(emptyArt);
  emptyLayout->addWidget(emptyText);
  tasksEmpty_ = empty;
  tasksLayout->addWidget(empty);
  tasksLayout->addStretch(1);
  contentLayout->addWidget(tasksPanel_);

  // ---- files view
  filesPanel_ = new QWidget(content);
  auto *filesLayout = new QVBoxLayout(filesPanel_);
  filesLayout->setContentsMargins(0, 0, 0, 0);
  filesLayout->setSpacing(2);
  auto *filesHead = new QWidget(filesPanel_);
  auto *filesHeadLayout = new QHBoxLayout(filesHead);
  filesHeadLayout->setContentsMargins(kEdgePad, 4, kEdgePad, 4);
  filesHeadLayout->setSpacing(4);
  auto *filesBack = new IconButton(QStringLiteral("arrow-left"), 14, filesHead);
  filesBack->setObjectName(QStringLiteral("filesBackButton"));
  filesBack->setFixedSize(kListHeadH, kListHeadH);
  filesBack->setRadius(6);
  filesBack->setToolTip(QStringLiteral("Back to task list"));
  filesBack->setAccessibleName(QStringLiteral("Back to task list"));
  connect(filesBack, &QAbstractButton::clicked, this, [this] {
    activateView(QStringLiteral("tasks"));
    emit viewChanged(QStringLiteral("tasks"));
  });
  filesHeadLayout->addWidget(filesBack, 0, Qt::AlignVCenter);
  filesTitle_ = tintedLabel(QStringLiteral("Project files"), uiFont(14, QFont::Medium), &subtleInk,
                            filesHead);
  filesTitle_->setObjectName(QStringLiteral("filesTitle"));
  filesHeadLayout->addWidget(filesTitle_, 1);
  auto *refresh = new IconButton(QStringLiteral("refresh"), 14, filesHead);
  refresh->setObjectName(QStringLiteral("filesRefreshButton"));
  refresh->setFixedSize(kListHeadH, kListHeadH);
  refresh->setRadius(6);
  refresh->setToolTip(QStringLiteral("Refresh"));
  refresh->setAccessibleName(QStringLiteral("Refresh"));
  connect(refresh, &QAbstractButton::clicked, this, &Sidebar::refreshFiles);
  filesHeadLayout->addWidget(refresh, 0, Qt::AlignVCenter);
  filesLayout->addWidget(filesHead);

  // Inline workspace search: matching relative paths are listed flat while
  // the field holds text; clearing restores the tree.
  auto *fileSearchRow = new QWidget(filesPanel_);
  auto *fileSearchLayout = new QHBoxLayout(fileSearchRow);
  fileSearchLayout->setContentsMargins(kEdgePad, 0, kEdgePad, 4);
  fileSearch_ = new QLineEdit(fileSearchRow);
  fileSearch_->setObjectName(QStringLiteral("fileSearch"));
  fileSearch_->setPlaceholderText(QStringLiteral("Search project files…"));
  fileSearch_->setClearButtonEnabled(true);
  fileSearch_->setFont(uiFont(13));
  fileSearch_->setFixedHeight(32);
  fileSearch_->addAction(QIcon(iconPixmap(QStringLiteral("search"), 14, theme().textMuted,
                                         devicePixelRatioF())),
                         QLineEdit::LeadingPosition);
  styleSearchField(fileSearch_);
  fileSearchLayout->addWidget(fileSearch_);
  filesLayout->addWidget(fileSearchRow);

  fileSearchTimer_ = new QTimer(this);
  fileSearchTimer_->setSingleShot(true);
  fileSearchTimer_->setInterval(160);
  connect(fileSearchTimer_, &QTimer::timeout, this,
          [this] { filterFiles(fileSearch_ ? fileSearch_->text() : QString()); });
  connect(fileSearch_, &QLineEdit::textChanged, this, [this] {
    if (fileSearchTimer_) fileSearchTimer_->start();
  });

  fileTree_ = new FileTree(filesPanel_);
  fileTree_->onFileActivated = [this](const QString &path) {
    emit fileOpenRequested(path);
  };
  fileTree_->onFolderToggled = [this](const QString &path) {
    Q_UNUSED(path);
  };
  fileTree_->onFolderExpand = [this](const QString &path, FileTree *tree, FileTreeRow *row) {
    populateFiles(path, tree, row);
  };
  fileTree_->onContextMenu = [this](const QString &path, bool isDir, const QPoint &globalPos) {
    QVector<GlassMenuItem> items;
    GlassMenuItem openItem;
    openItem.label = isDir ? QStringLiteral("Open folder") : QStringLiteral("Open file");
    openItem.onSelect = [this, path, isDir] {
      if (isDir) emit fileOpenFolderRequested(path);
      else emit fileOpenRequested(path);
    };
    GlassMenuItem revealItem;
    revealItem.label = QStringLiteral("Reveal in file manager");
    revealItem.onSelect = [this, path, isDir] {
      emit fileActionRequested(QStringLiteral("reveal"), path, isDir);
    };
    GlassMenuItem renameItem;
    renameItem.label = QStringLiteral("Rename\u2026");
    renameItem.onSelect = [this, path, isDir] {
      emit fileActionRequested(QStringLiteral("rename"), path, isDir);
    };
    GlassMenuItem removeItem;
    removeItem.label = QStringLiteral("Move to trash");
    removeItem.destructive = true;
    removeItem.onSelect = [this, path, isDir] {
      emit fileActionRequested(QStringLiteral("delete"), path, isDir);
    };
    items << openItem << revealItem << GlassMenuItem::separator() << renameItem << removeItem;
    showGlassMenu(this, items, globalPos, QStringLiteral("File actions"));
  };
  filesLayout->addWidget(fileTree_, 1);

  filesEmpty_ = new QWidget(filesPanel_);
  auto *filesEmptyLayout = new QVBoxLayout(filesEmpty_);
  filesEmptyLayout->setContentsMargins(10, 18, 10, 10);
  filesEmptyLayout->setSpacing(8);
  auto *filesEmptyText = new QLabel(QStringLiteral("Open a project folder to browse files."), filesEmpty_);
  filesEmptyText->setAlignment(Qt::AlignCenter);
  filesEmptyText->setWordWrap(true);
  filesEmptyText->setFont(uiFont(13));
  QPalette filesEmptyPalette;
  filesEmptyPalette.setColor(QPalette::WindowText, theme().textTertiary);
  filesEmptyText->setPalette(filesEmptyPalette);
  filesEmptyLayout->addWidget(filesEmptyText);
  auto *openFolderButton = new PillButton(QStringLiteral("Open folder"), QString(), filesEmpty_);
  connect(openFolderButton, &QAbstractButton::clicked, this, &Sidebar::projectSwitchRequested);
  filesEmptyLayout->addWidget(openFolderButton, 0, Qt::AlignHCenter);
  filesEmptyLayout->addStretch(1);
  filesLayout->addWidget(filesEmpty_);
  contentLayout->addWidget(filesPanel_);

  // ---- automations view
  automationsPanel_ = new QWidget(content);
  auto *automationsLayout = new QVBoxLayout(automationsPanel_);
  automationsLayout->setContentsMargins(0, 0, 0, 0);
  automationsLayout->setSpacing(kSectionGap);
  auto *automationsHead = new QWidget(automationsPanel_);
  auto *automationsHeadLayout = new QHBoxLayout(automationsHead);
  automationsHeadLayout->setContentsMargins(kEdgePad, 4, kEdgePad, 0);
  automationsHeadLayout->setSpacing(4);
  automationsHeadLayout->addWidget(tintedLabel(QStringLiteral("Automations"), uiFont(14, QFont::Medium),
                                               &subtlestInk, automationsHead), 1);
  auto *automationNew = new IconButton(QStringLiteral("plus"), 14, automationsHead);
  automationNew->setObjectName(QStringLiteral("automationNewButton"));
  automationNew->setFixedSize(kListHeadH, kListHeadH);
  automationNew->setRadius(6);
  automationNew->setToolTip(QStringLiteral("New automation"));
  automationNew->setAccessibleName(QStringLiteral("New automation"));
  connect(automationNew, &QAbstractButton::clicked, this, &Sidebar::automationNewRequested);
  automationsHeadLayout->addWidget(automationNew, 0, Qt::AlignVCenter);
  automationsLayout->addWidget(automationsHead);

  auto *automationHost = new QWidget(automationsPanel_);
  auto *automationHostLayout = new QVBoxLayout(automationHost);
  automationHostLayout->setContentsMargins(kEdgePad, 0, kEdgePad, 0);
  automationHostLayout->setSpacing(0);
  automationHost->setObjectName(QStringLiteral("automationHost"));
  automationList_ = automationHost;
  automationsLayout->addWidget(automationHost);

  auto *automationsEmpty = new QWidget(automationsPanel_);
  auto *emptyAutomationsLayout = new QVBoxLayout(automationsEmpty);
  emptyAutomationsLayout->setContentsMargins(10, 14, 10, 10);
  emptyAutomationsLayout->setSpacing(8);
  auto *automationHint = new QLabel(QStringLiteral("Repeat a prompt on demand or on a schedule."), automationsEmpty);
  automationHint->setAlignment(Qt::AlignCenter);
  automationHint->setWordWrap(true);
  automationHint->setFont(uiFont(13));
  QPalette hintPalette;
  hintPalette.setColor(QPalette::WindowText, theme().textTertiary);
  automationHint->setPalette(hintPalette);
  emptyAutomationsLayout->addWidget(automationHint);
  auto *createAutomation = new PillButton(QStringLiteral("Create automation"), QStringLiteral("plus"), automationsEmpty);
  connect(createAutomation, &QAbstractButton::clicked, this, &Sidebar::automationNewRequested);
  emptyAutomationsLayout->addWidget(createAutomation, 0, Qt::AlignHCenter);
  automationsEmpty_ = automationsEmpty;
  automationsLayout->addWidget(automationsEmpty);
  automationsLayout->addStretch(1);
  contentLayout->addWidget(automationsPanel_);
  automationsPanel_->hide();

  scroll->setWidget(content);
  // QScrollArea::setWidget() turns autoFillBackground on for the host; keep
  // the sidebar content transparent so the glass panel shows through.
  content->setAutoFillBackground(false);
  outerLayout_->addWidget(searchRow_);
  outerLayout_->addWidget(scroll, 1);

  // ---- Account footer (ZCode: px-4 pt-2 pb-4; profile, sidebar toggle,
  // settings).
  auto *foot = new QWidget(slideHost_);
  auto *footLayout = new QHBoxLayout(foot);
  footLayout->setContentsMargins(16, 8, 12, 16);
  footLayout->setSpacing(6);
  auto *profile = new ProfileRow(foot);
  connect(profile, &QAbstractButton::clicked, this, &Sidebar::profileRequested);
  profileRow_ = profile;
  footLayout->addWidget(profile, 1);
  footLayout->addSpacing(2);
  auto *collapse = new IconButton(QStringLiteral("panel-left"), 16, foot);
  collapse->setObjectName(QStringLiteral("sidebarCollapseButton"));
  collapse->setFixedSize(28, 28);
  collapse->setRadius(8);
  collapse->setToolTip(QStringLiteral("Collapse sidebar (Ctrl+B)"));
  collapse->setAccessibleName(QStringLiteral("Collapse sidebar"));
  connect(collapse, &QAbstractButton::clicked, this, &Sidebar::collapseRequested);
  footLayout->addWidget(collapse, 0, Qt::AlignVCenter);
  auto *settings = new IconButton(QStringLiteral("settings"), 16, foot);
  settings->setObjectName(QStringLiteral("sidebarSettingsButton"));
  settings->setFixedSize(28, 28);
  settings->setRadius(8);
  settings->setToolTip(QStringLiteral("Settings (Ctrl+,)"));
  settings->setAccessibleName(QStringLiteral("Settings"));
  connect(settings, &QAbstractButton::clicked, this, &Sidebar::settingsRequested);
  footLayout->addWidget(settings, 0, Qt::AlignVCenter);
  outerLayout_->addWidget(foot);

  projectOrder_ = QSettings().value(QStringLiteral("sidebar/projectOrder")).toStringList();
  pinnedProjects_ = QSettings().value(QStringLiteral("sidebar/pinnedProjects")).toStringList();
  {
    const QVariantMap stored =
        QSettings().value(QStringLiteral("sidebar/projectExpansion")).toMap();
    for (auto it = stored.constBegin(); it != stored.constEnd(); ++it)
      projectExpansion_.insert(it.key(), it.value().toBool());
  }
  setWorkspace({});
  setTasks({});
  activateView(view_);
}

// The wallpaper theme keeps the floating glass card; charcoal themes draw the
// sidebar as a flush full-height panel (ZCode) with a hairline on its right.
void Sidebar::applyFrame()
{
  // Flush mode leaves the last pixel column to the hairline so the scroll
  // area never paints over it.
  if (outerLayout_)
    outerLayout_->setContentsMargins(backdrop::active() ? QMargins(8, 4, 4, 8) : QMargins(0, 0, 1, 0));
}

void Sidebar::paintFrame(QPainter &painter) const
{
  const Theme &t = theme();
  if (backdrop::active()) {
    backdrop::paintGlass(const_cast<Sidebar *>(this), painter,
                         QRectF(8.0, 4.0, width() - 12.0, height() - 12.0), 16, backdrop::TintPanel);
    return;
  }
  painter.setPen(Qt::NoPen);
  painter.setBrush(t.dark ? t.bgContainer : t.bgSubtle);
  painter.drawRect(QRectF(0, 0, width(), height()));
  painter.fillRect(width() - 1, 0, 1, height(), hairlineColor(t));
}

void Sidebar::revealTaskSearch(bool show)
{
  if (!taskSearch_ || !searchRow_) return;
  searchOpen_ = show;
  if (!show) taskSearch_->clear();
  if (show && view_ != QStringLiteral("tasks")) activateView(QStringLiteral("tasks"));
  searchRow_->setVisible(show);
  if (show) taskSearch_->setFocus(Qt::OtherFocusReason);
}

void Sidebar::setAllProjectsExpanded(bool expanded)
{
  if (projectGroupKeys_.isEmpty()) return;
  for (const QString &key : projectGroupKeys_) setProjectExpanded(key, expanded);
  rebuildTasks();
}

// "Task list" options: the workspace switcher and list-wide actions that the
// old Workspaces header used to carry, plus search and settings.
void Sidebar::showListOptions(const QPoint &globalPosition)
{
  QVector<GlassMenuItem> items;
  const auto addItem = [&items](const QString &label, const QString &shortcut,
                                const std::function<void()> &run, bool disabled = false) {
    GlassMenuItem item;
    item.label = label;
    item.shortcut = shortcut;
    item.disabled = disabled;
    item.onSelect = run;
    items.append(item);
  };
  if (!workspace_.isEmpty()) {
    GlassMenuItem current;
    current.isHeader = true;
    current.label = QFileInfo(QDir::cleanPath(workspace_)).fileName();
    current.sublabel = QDir::toNativeSeparators(QDir::cleanPath(workspace_));
    items.append(current);
  }
  addItem(QStringLiteral("Search chats"), QString(), [this] { revealTaskSearch(true); });
  addItem(QStringLiteral("Search everything"), QStringLiteral("Ctrl K"),
          [this] { emit searchRequested(); });
  addItem(QStringLiteral("Project files"), QString(), [this] {
    activateView(QStringLiteral("files"));
    refreshFiles();
    emit viewChanged(QStringLiteral("files"));
  }, workspace_.isEmpty());
  items.append(GlassMenuItem::separator());
  addItem(QStringLiteral("Switch workspace…"), QString(),
          [this] { emit projectSwitchRequested(); });
  addItem(QStringLiteral("Add workspace folder…"), QString(),
          [this] { emit projectAddRequested(); });
  if (!workspace_.isEmpty()) {
    addItem(QStringLiteral("Workspace actions…"), QString(), [this, globalPosition] {
      emit projectMenuRequested(workspace_, globalPosition);
    });
  }
  items.append(GlassMenuItem::separator());
  addItem(showAllTasks_ ? QStringLiteral("Show fewer chats") : QStringLiteral("Show all chats"),
          QString(), [this] {
            showAllTasks_ = !showAllTasks_;
            rebuildTasks();
          });
  if (!projectGroupKeys_.isEmpty()) {
    addItem(anyProjectExpanded_ ? QStringLiteral("Collapse all projects")
                                : QStringLiteral("Expand all projects"),
            QString(), [this] { setAllProjectsExpanded(!anyProjectExpanded_); });
  }
  items.append(GlassMenuItem::separator());
  addItem(QStringLiteral("Settings"), QStringLiteral("Ctrl ,"), [this] { emit settingsRequested(); });
  showGlassMenu(this, items, globalPosition, QStringLiteral("Task list"));
}

Sidebar::~Sidebar() = default;

void Sidebar::setWorkspace(const QString &path)
{
  const bool changed = path != workspace_;
  workspace_ = path;
  if (taskSearch_) {
    const QString name = path.isEmpty() ? QString() : QFileInfo(QDir::cleanPath(path)).fileName();
    taskSearch_->setPlaceholderText(name.isEmpty() ? QStringLiteral("Search chats…")
                                                  : QStringLiteral("Search chats in %1…").arg(name));
  }
  if (filesTitle_) {
    filesTitle_->setText(path.isEmpty()
                             ? QStringLiteral("Project files")
                             : QFileInfo(QDir::cleanPath(path)).fileName());
  }
  if (filesEmpty_) filesEmpty_->setVisible(path.isEmpty());
  if (fileTree_) fileTree_->setVisible(!path.isEmpty());
  // refreshFiles() clears the whole tree; running it on every
  // refreshSidebar() collapsed the user's expanded folders and churned
  // widgets. Only (re)build when the workspace actually changed (or the
  // tree is still empty). Expanded folders populate fresh from disk on
  // expand, so contents stay correct.
  const bool searching = fileSearch_ && !fileSearch_->text().trimmed().isEmpty();
  if (searching && !path.isEmpty()) {
    fileSearchActive_ = false;
    filterFiles(fileSearch_->text());
  } else if (changed || !fileTree_ || fileTree_->isEmpty()) {
    refreshFiles();
  }
  // Current project opens by default unless the user explicitly collapsed it.
  if (changed && !workspace_.isEmpty()) {
    ensureDefaultExpansion(workspace_);
    rebuildTasks();
  }
}

bool Sidebar::isProjectExpanded(const QString &key) const
{
  return projectExpansion_.value(key, false);
}

void Sidebar::saveProjectExpansion() const
{
  QVariantMap stored;
  for (auto it = projectExpansion_.constBegin(); it != projectExpansion_.constEnd(); ++it)
    stored.insert(it.key(), it.value());
  QSettings().setValue(QStringLiteral("sidebar/projectExpansion"), stored);
}

void Sidebar::setProjectExpanded(const QString &key, bool expanded)
{
  if (key.isEmpty()) return;
  if (projectExpansion_.value(key, false) == expanded && projectExpansion_.contains(key)) return;
  projectExpansion_[key] = expanded;
  saveProjectExpansion();
}

void Sidebar::ensureDefaultExpansion(const QString &key)
{
  if (key.isEmpty() || projectExpansion_.contains(key)) return;
  projectExpansion_.insert(key, true);
  saveProjectExpansion();
}

void Sidebar::setTasks(const QVector<TaskSummary> &tasks)
{
  const auto sameIdentity = [this, &tasks] {
    if (tasks.size() != tasks_.size()) return false;
    for (qsizetype i = 0; i < tasks.size(); ++i) {
      const TaskSummary &a = tasks.at(i);
      const TaskSummary &b = tasks_.at(i);
      if (a.id != b.id || a.workspace != b.workspace || a.pinned != b.pinned
          || a.running != b.running || a.needsApproval != b.needsApproval
          || a.needsAnswer != b.needsAnswer || a.failed != b.failed || a.unread != b.unread
          || a.parentId != b.parentId || a.teamProjectId != b.teamProjectId
          || a.teamRoleId != b.teamRoleId || a.projectTitle != b.projectTitle)
        return false;
    }
    return true;
  };
  const auto sameFull = [this, &tasks] {
    if (tasks.size() != tasks_.size()) return false;
    for (qsizetype i = 0; i < tasks.size(); ++i) {
      const TaskSummary &a = tasks.at(i);
      const TaskSummary &b = tasks_.at(i);
      if (a.id != b.id || a.title != b.title || a.mode != b.mode || a.workspace != b.workspace
          || a.updatedAt != b.updatedAt || a.pinned != b.pinned || a.running != b.running
          || a.needsApproval != b.needsApproval || a.needsAnswer != b.needsAnswer
          || a.failed != b.failed || a.unread != b.unread || a.preview != b.preview
          || a.parentId != b.parentId || a.searchText != b.searchText
          || a.teamProjectId != b.teamProjectId || a.teamRoleId != b.teamRoleId
          || a.projectTitle != b.projectTitle)
        return false;
    }
    return true;
  };

  if (sameFull()) {
    tasks_ = tasks;
    // A live query depends on searchText, which a metadata-only update may change.
    if (!taskQuery().isEmpty()) rebuildTasks();
    return;
  }

  // Same identities and grouping flags: update existing row widgets by id
  // in place instead of recreating every row for title/preview/time/order edits.
  const bool metadataOnly = sameIdentity();
  tasks_ = tasks;
  if (metadataOnly && taskQuery().isEmpty()) {
    QHash<QString, TaskRow *> byId;
    for (TaskRow *row : findChildren<TaskRow *>()) byId.insert(row->task().id, row);
    for (const TaskSummary &task : tasks_) {
      if (TaskRow *row = byId.value(task.id)) {
        row->setTask(task);
        row->setActive(task.id == activeTask_);
      }
    }
    return;
  }
  rebuildTasks();
}

void Sidebar::rebuildTasks()
{
  if (!pinnedHost_ || !taskHost_ || !needsYouHost_ || !runningHost_ || !looseHost_) return;
  auto *pinnedLayout = static_cast<QVBoxLayout *>(pinnedHost_->layout());
  auto *taskLayout = static_cast<QVBoxLayout *>(taskHost_->layout());
  auto *needsYouLayout = static_cast<QVBoxLayout *>(needsYouHost_->layout());
  auto *runningLayout = static_cast<QVBoxLayout *>(runningHost_->layout());
  auto *looseLayout = static_cast<QVBoxLayout *>(looseHost_->layout());

  // Reuse row widgets by session id across rebuilds so title/running/pinned
  // and order updates mutate existing rows instead of recreating every row.
  QHash<QString, TaskRow *> reusedRows;
  QHash<QString, QPoint> oldCenters;
  const bool hadRowsBefore = !findChildren<TaskRow *>().isEmpty();
  for (TaskRow *row : findChildren<TaskRow *>()) {
    // Cancel any in-flight slide/rise animations and opacity effects before
    // detaching so reused rows never keep stale geometry from a prior layout.
    for (QPropertyAnimation *anim : row->findChildren<QPropertyAnimation *>()) {
      anim->stop();
      anim->deleteLater();
    }
    if (row->graphicsEffect()) row->setGraphicsEffect(nullptr);
    if (row->isVisible()) oldCenters.insert(row->task().id, row->mapToGlobal(row->rect().center()));
    reusedRows.insert(row->task().id, row);
    row->hide();
    row->setParent(nullptr);
  }

  const auto clear = [](QVBoxLayout *layout) {
    while (layout->count() > 0) {
      QLayoutItem *item = layout->takeAt(0);
      if (QWidget *widget = item->widget()) {
        if (!qobject_cast<TaskRow *>(widget)) widget->deleteLater();
      }
      delete item;
    }
  };
  clear(needsYouLayout);
  clear(runningLayout);
  clear(pinnedLayout);
  clear(taskLayout);
  clear(looseLayout);

  SidebarModelInput input;
  input.tasks = tasks_;
  input.workspace = workspace_;
  input.searchQuery = taskQuery();
  input.projectOrder = projectOrder_;
  input.pinnedProjects = pinnedProjects_;
  for (auto it = projectExpansion_.constBegin(); it != projectExpansion_.constEnd(); ++it) {
    if (it.value()) input.expandedProjects.insert(it.key());
  }
  input.showAllProjects = showAllProjects_;
  input.showAll = showAllTasks_;
  input.nowMs = QDateTime::currentMSecsSinceEpoch();
  input.projectChatLimit = 5;
  const SidebarModelResult model = buildSidebarModel(input);
  if (taskQuery().isEmpty()) projectOrder_ = model.projectOrder;

  const auto makeRow = [this, &reusedRows](const TaskSummary &task, QWidget *host) {
    TaskRow *row = reusedRows.take(task.id);
    if (!row) {
      row = new TaskRow(task, host);
      row->onMenu = [this, id = task.id](const QPoint &position) {
        emit taskMenuRequested(id, position);
      };
      row->onRename = [this](const QString &id, const QString &title) {
        emit taskRenamed(id, title);
      };
      connect(row, &QAbstractButton::clicked, this,
              [this, id = task.id] { emit taskActivated(id); });
    } else {
      row->setTask(task);
    }
    row->setActive(task.id == activeTask_);
    row->animate(task.running);
    row->setTree(0, {}, false, false);
    row->show();
    return row;
  };

  // ---- Needs you / Running (hidden when empty; model guarantees no duplicates)
  const auto renderSection = [&](const QString &key, QWidget *head, QWidget *host,
                                 QVBoxLayout *layout) {
    bool populated = false;
    for (const SidebarSection &section : model.sections) {
      if (section.key != key) continue;
      populated = !section.rows.isEmpty();
      for (const SidebarChatNode &node : section.rows)
        layout->addWidget(makeRow(node.task, host));
    }
    if (QWidget *box = head->parentWidget()) box->setVisible(populated);
    host->setVisible(populated);
  };
  renderSection(QStringLiteral("needs-you"), needsYouHead_, needsYouHost_, needsYouLayout);
  renderSection(QStringLiteral("running"), runningHead_, runningHost_, runningLayout);

  // ---- Pinned: all pinned chats reachable (no six-row cap)
  for (const SidebarChatNode &node : model.pinnedRows)
    pinnedLayout->addWidget(makeRow(node.task, pinnedHost_));
  const bool hasPinned = !model.pinnedRows.isEmpty();
  if (QWidget *box = pinnedHead_->parentWidget()) box->setVisible(hasPinned);
  pinnedHost_->setVisible(hasPinned);

  // ---- Projects: a ZCode project row with its chats nested below. Chats
  // that belong to no project render under Tasks instead.
  const auto isLoose = [](const SidebarProjectGroup &group) {
    return group.root.isEmpty() && !group.isTeam;
  };
  projectGroupKeys_.clear();
  anyProjectExpanded_ = false;
  bool hasProjects = false;
  for (const SidebarProjectGroup &group : model.projects) {
    if (isLoose(group)) continue;
    hasProjects = true;
    projectGroupKeys_.append(group.key);
    if (group.expanded) anyProjectExpanded_ = true;

    const bool showChildren = group.expanded && group.visibleCount > 0;
    auto *card = new QWidget(taskHost_);
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(0, 0, 0, 0);
    cardLayout->setSpacing(0);

    auto *head = new GroupHead(group.root, group.key, group.title, group.chatCount,
                               !group.expanded, group.isCurrent, group.pinned, group.status,
                               group.isCurrent, card);
    if (group.isTeam)
      head->setToolTip(QStringLiteral("Open team board for ") + group.title);
    const QString groupKey = group.key;
    const QString root = group.root;
    const QString teamId = group.teamProjectId;
    const bool isTeamGroup = group.isTeam;
    head->onToggle = [this, groupKey, root, teamId, isTeamGroup] {
      if (!isTeamGroup) emit projectSelected(root);
      if (isTeamGroup) {
        setProjectExpanded(groupKey, true);
        emit teamProjectClicked(teamId.isEmpty() ? root : teamId);
      } else {
        setProjectExpanded(groupKey, !isProjectExpanded(groupKey));
      }
      rebuildTasks();
    };
    head->onFiles = [this] {
      activateView(QStringLiteral("files"));
      refreshFiles();
      emit viewChanged(QStringLiteral("files"));
    };
    head->onNew = [this, root](const QString &) { emit projectNewRequested(root); };
    head->onMenu = [this, groupKey](const QPoint &position) {
      emit projectMenuRequested(groupKey, position);
    };
    cardLayout->addWidget(head);

    if (showChildren) {
      auto *chatsHost = new ProjectChatsContainer(group.isCurrent, card);
      auto *chatsLayout = new QVBoxLayout(chatsHost);
      chatsLayout->setContentsMargins(kEdgePad, kNestedPadTop, kEdgePad, 0);
      chatsLayout->setSpacing(0);
      const auto addNode = [&](const SidebarChatNode &node) {
        TaskRow *row = makeRow(node.task, chatsHost);
        row->setTree(node.depth, node.ancestors, node.hasNextSibling, node.hasChildren);
        chatsLayout->addWidget(row);
      };
      for (const SidebarChatNode &node : group.pmRows) addNode(node);
      for (const SidebarDateSection &section : group.dateSections)
        for (const SidebarChatNode &node : section.rows) addNode(node);
      if (group.hiddenCount > 0) {
        auto *showMore = makeGhostAction(QStringLiteral("Show more"), chatsHost);
        showMore->setObjectName(QStringLiteral("showMoreChats"));
        showMore->setToolTip(QStringLiteral("Show %1 more chats").arg(group.hiddenCount));
        connect(showMore, &QPushButton::clicked, this, [this, groupKey] {
          showAllProjects_.insert(groupKey);
          rebuildTasks();
        });
        chatsLayout->addWidget(showMore, 0, Qt::AlignLeft);
      }
      cardLayout->addWidget(chatsHost);
    }
    taskLayout->addWidget(card);
    card->show();
  }
  static_cast<SectionHead *>(projectsHead_)->setExpanded(anyProjectExpanded_);

  // ---- Tasks: chats without a project, flat under their own header.
  int looseCount = 0;
  for (const SidebarProjectGroup &group : model.projects) {
    if (!isLoose(group)) continue;
    const QString groupKey = group.key;
    const auto addNode = [&](const SidebarChatNode &node) {
      looseLayout->addWidget(makeRow(node.task, looseHost_));
      ++looseCount;
    };
    for (const SidebarChatNode &node : group.pmRows) addNode(node);
    for (const SidebarDateSection &section : group.dateSections)
      for (const SidebarChatNode &node : section.rows) addNode(node);
    if (group.hiddenCount > 0) {
      auto *showMore = makeGhostAction(QStringLiteral("Show more"), looseHost_);
      showMore->setObjectName(QStringLiteral("showMoreChats"));
      showMore->setToolTip(QStringLiteral("Show %1 more chats").arg(group.hiddenCount));
      connect(showMore, &QPushButton::clicked, this, [this, groupKey] {
        showAllProjects_.insert(groupKey);
        rebuildTasks();
      });
      looseLayout->addWidget(showMore, 0, Qt::AlignLeft);
    }
  }

  for (TaskRow *row : reusedRows) row->deleteLater();

  // ---- Section visibility
  const bool searching = !taskQuery().isEmpty();
  const bool noMatches = searching && !model.hasVisibleTasks;
  // First run (no workspace, no chats) shows the onboarding empty state
  // instead of two empty headers.
  const bool firstRun = tasks_.isEmpty() && workspace_.isEmpty();
  projectsSection_->setVisible(hasProjects && !noMatches && !firstRun);
  tasksSection_->setVisible(!noMatches && !firstRun);
  noLooseLabel_->setVisible(looseCount == 0);
  if (tasksNoResults_) tasksNoResults_->setVisible(noMatches);
  tasksEmpty_->setVisible(firstRun);

  // Sidebar fade-in motion on newly revealed rows (pure opacity — never move
  // rows via pos/geometry while QVBoxLayout manages them, which caused rows to
  // stack/overlap inside freshly expanded project folders).
  if (hadRowsBefore && isVisible() && !tasks_.isEmpty() && lazycoder::uiAnimationsEnabled()) {
    QVector<QPointer<TaskRow>> animRows;
    for (TaskRow *row : findChildren<TaskRow *>()) {
      if (row->isVisible() && !oldCenters.contains(row->task().id))
        animRows.append(row);
    }
    if (!animRows.isEmpty()) {
      QTimer::singleShot(0, this, [animRows]() {
        if (!lazycoder::uiAnimationsEnabled()) return;
        for (const QPointer<TaskRow> &ptr : animRows) {
          TaskRow *row = ptr.data();
          if (!row || !row->isVisible()) continue;
          motion::animateRowIn(row, motion::SidebarMoveMs, 0);
        }
      });
    }
  }
}

QString Sidebar::taskQuery() const
{
  return taskSearch_ ? taskSearch_->text().trimmed().toLower() : QString();
}

void Sidebar::setTeamModeActive(bool active)
{
  if (auto *row = dynamic_cast<NavRow *>(teamMode_))
    row->setActive(active);
}

void Sidebar::setActiveTask(const QString &id)
{
  const bool changed = activeTask_ != id;
  activeTask_ = id;
  if (changed && !id.isEmpty()) {
    for (const TaskSummary &task : tasks_) {
      if (task.id != id) continue;
      const QString key = sidebarGroupKeyFor(task);
      // Active chat opens by default unless its project was explicitly collapsed.
      if (!projectExpansion_.contains(key)) {
        projectExpansion_.insert(key, true);
        saveProjectExpansion();
        rebuildTasks();
        return;
      }
      break;
    }
  }
  // Highlight-only change: flip the flag on existing rows in place.
  for (TaskRow *row : findChildren<TaskRow *>()) row->setActive(row->task().id == id);
}

void Sidebar::setInboxCount(int count)
{
  inboxCount_ = qMax(0, count);
  if (auto *row = dynamic_cast<NavRow *>(inboxNav_))
    row->setTrailing(inboxCount_ > 0 ? QString::number(inboxCount_) : QString());
}

void Sidebar::setAutomations(const QVector<AutomationSummary> &automations)
{
  automations_ = automations;
  rebuildAutomations();
}

void Sidebar::rebuildAutomations()
{
  auto *host = automationList_;
  if (!host) return;
  if (QLayout *layout = host->layout()) {
    while (QLayoutItem *item = layout->takeAt(0)) {
      if (QWidget *widget = item->widget()) widget->deleteLater();
      delete item;
    }
  }
  for (const AutomationSummary &automation : automations_) {
    auto *row = new AutomationRow(automation, host);
    connect(row, &QAbstractButton::clicked, this, [this, id = automation.id] {
      emit automationEditRequested(id);
    });
    row->onMenu = [this, id = automation.id](const QPoint &position) {
      QVector<GlassMenuItem> items;
      GlassMenuItem runItem;
      runItem.label = QStringLiteral("Run now");
      runItem.onSelect = [this, id] { emit automationRunRequested(id); };
      GlassMenuItem editItem;
      editItem.label = QStringLiteral("Edit\u2026");
      editItem.onSelect = [this, id] { emit automationEditRequested(id); };
      GlassMenuItem toggleItem;
      toggleItem.label = QStringLiteral("Enable / disable");
      toggleItem.onSelect = [this, id] { emit automationToggleRequested(id); };
      GlassMenuItem removeItem;
      removeItem.label = QStringLiteral("Delete");
      removeItem.destructive = true;
      removeItem.onSelect = [this, id] { emit automationDeleteRequested(id); };
      items << runItem << editItem << toggleItem << GlassMenuItem::separator() << removeItem;
      showGlassMenu(this, items, position, QStringLiteral("Automation actions"));
    };
    host->layout()->addWidget(row);
  }
  automationsEmpty_->setVisible(automations_.isEmpty());
}

void Sidebar::refreshFiles()
{
  if (!fileTree_) return;
  fileSearchActive_ = false;
  fileTree_->clear();
  if (workspace_.isEmpty() || !QFileInfo(workspace_).isDir()) return;
  auto *root = fileTree_->addFolder(nullptr, QFileInfo(workspace_).fileName(), QString(), true);
  root->setIconColor(theme().accent);
  root->setChecked(true);
}

// Workspace search: flat, matching relative paths while the field holds text.
// The walk prunes heavy directories in WorkspaceService, so results stay cheap
// even in a big checkout.
void Sidebar::filterFiles(const QString &query)
{
  if (!fileTree_) return;
  const QString trimmed = query.trimmed();
  if (trimmed.isEmpty()) {
    if (!fileSearchActive_) return;
    refreshFiles();
    return;
  }
  if (workspace_.isEmpty() || !QFileInfo(workspace_).isDir()) return;
  fileSearchActive_ = true;
  fileTree_->clear();
  const QStringList matches = WorkspaceService(workspace_).searchFiles(trimmed, 400);
  std::vector<FileNode> entries;
  for (const QString &entry : matches) {
    const bool isDir = entry.endsWith(QLatin1Char('/'));
    const QString path = isDir ? entry.left(entry.size() - 1) : entry;
    FileNode n;
    n.type = isDir ? FileNode::Type::Folder : FileNode::Type::File;
    n.name = QFileInfo(path).fileName();
    n.path = path;
    n.loaded = true;
    entries.push_back(n);
  }
  fileTree_->setFlatEntries(entries);
  if (matches.isEmpty()) {
    // leave empty state implicit
  }
}

void Sidebar::populateFiles(const QString &relative, FileTree *tree, FileTreeRow *row)
{
  if (!tree || !row) return;
  const WorkspaceService workspace(workspace_);
  for (const QString &entry : workspace.tree(relative, 800)) {
    const bool isDir = entry.endsWith(QLatin1Char('/'));
    const QString name = isDir ? entry.left(entry.size() - 1) : entry;
    const QString path = relative.isEmpty() ? name : relative + QLatin1Char('/') + name;
    FileTreeRow *child = nullptr;
    if (isDir) {
      child = tree->addFolder(row, QFileInfo(path).fileName(), path, true,
                              changedFiles_.contains(path));
      child->setIconColor(theme().accent);
    } else {
      child = tree->addFile(row, QFileInfo(path).fileName(), path);
      child->setIconColor(theme().textTertiary);
      if (changedFiles_.contains(path)) child->setChanged(true);
    }
  }
}

// explorer.js setActive: highlight the file open in the editor tab.
void Sidebar::setActiveFile(const QString &relativePath)
{
  if (!fileTree_) return;
  if (relativePath.isEmpty()) {
    fileTree_->select(QString());
    return;
  }
  fileTree_->select(relativePath);
}

// explorer.js setChanged: dot files the agent modified in the tree.
void Sidebar::setChangedFiles(const QStringList &relativePaths)
{
  changedFiles_ = QSet<QString>(relativePaths.begin(), relativePaths.end());
  if (!fileTree_) return;
  for (auto it = fileTree_->rows().constBegin(); it != fileTree_->rows().constEnd(); ++it) {
    FileTreeRow *r = it.value();
    if (!r) continue;
    r->setChanged(changedFiles_.contains(it.key()));
  }
}

void Sidebar::setProfilePhoto(const QPixmap &pixmap)
{
  static_cast<ProfileRow *>(profileRow_)->setPhoto(pixmap);
}

void Sidebar::setProfile(const QString &name, const QString &plan, const QString &color)
{
  static_cast<ProfileRow *>(profileRow_)->setProfile(name, plan, color);
}

void Sidebar::activateView(const QString &view)
{
  view_ = view;
  const bool tasks = view == QStringLiteral("tasks");
  if (tasksPanel_) tasksPanel_->setVisible(tasks);
  if (listHead_) listHead_->setVisible(tasks);
  if (searchRow_) searchRow_->setVisible(tasks && searchOpen_);
  if (filesPanel_) filesPanel_->setVisible(view == QStringLiteral("files"));
  if (automationsPanel_) automationsPanel_->setVisible(view == QStringLiteral("automations"));
  if (auto *row = dynamic_cast<NavRow *>(automationsNav_))
    row->setActive(view == QStringLiteral("automations"));
}

void Sidebar::setView(const QString &view)
{
  activateView(view);
}

void Sidebar::setCollapsed(bool collapsed)
{
  if (collapsed_ == collapsed) return;
  collapsed_ = collapsed;

  int startX = 0;
  const int endX = collapsed ? -targetWidth_ : 0;
  if (collapseAnim_) {
    if (collapseAnim_->state() == QAbstractAnimation::Running)
      startX = collapseAnim_->currentValue().toInt();
    collapseAnim_->stop();
    collapseAnim_->deleteLater();
    collapseAnim_ = nullptr;
  } else {
    startX = collapsed ? 0 : -targetWidth_;
  }
  if (slideGhost_) {
    slideGhost_->deleteLater();
    slideGhost_ = nullptr;
  }

  // RAM cache key for the rendered floating sidebar card (reused on repeated
  // toggles so we skip expensive QWidget::render() completely).
  const auto renderCardPixmap = [this, hostParent = parentWidget()] {
    const qreal dpr = devicePixelRatioF();
    const int h = height() > 40 ? height() : (hostParent ? hostParent->height() : 600);
    const QSize logical(qMax(1, targetWidth_), qMax(1, h));
    quint64 key = 1469598103934665603ULL;
    const auto mix = [&key](quint64 v) { key ^= v + 0x9e3779b97f4a7c15ULL + (key << 6) + (key >> 2); };
    mix(quint64(logical.width()));
    mix(quint64(logical.height()));
    mix(quint64(dpr * 100));
    mix(qHash(theme().name));
    mix(backdrop::active() ? 1 : 0);
    mix(qHash(backdrop::currentPath()));
    mix(quint64(backdrop::blurPercent()));
    mix(qHash(view_));
    mix(qHash(activeTask_));
    mix(quint64(tasks_.size()));
    mix(qHash(workspace_));
    if (snapshotCache_.contains(key)) {
      snapshotCacheOrder_.removeAll(key);
      snapshotCacheOrder_.append(key);
      return snapshotCache_.value(key);
    }
    QPixmap pm(logical * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (backdrop::active()) {
      const QRectF card(8.0, 4.0, logical.width() - 12.0, logical.height() - 12.0);
      backdrop::paintGlass(this, p, card, 16, backdrop::TintPanel);
    } else {
      // Charcoal themes: flush panel on the chrome tier (dark) / recessed
      // (light) with a hairline on its right.
      const Theme &t = theme();
      p.setPen(Qt::NoPen);
      p.setBrush(t.dark ? t.bgContainer : t.bgSubtle);
      p.drawRect(QRectF(0, 0, logical.width(), logical.height()));
      p.fillRect(logical.width() - 1, 0, 1, logical.height(), hairlineColor(t));
    }
    if (slideHost_) {
      slideHost_->setGeometry(0, 0, logical.width(), logical.height());
      slideHost_->render(&p, QPoint(), QRegion(), QWidget::DrawChildren);
    }
    p.end();
    snapshotCache_.insert(key, pm);
    snapshotCacheOrder_.append(key);
    while (snapshotCacheOrder_.size() > 6)
      snapshotCache_.remove(snapshotCacheOrder_.takeFirst());
    return pm;
  };

  QWidget *hostParent = parentWidget();
  if (!uiAnimationsEnabled() || !hostParent || !hostParent->isVisible()) {
    slideAnimating_ = false;
    slideSnapshot_ = QPixmap();
    setFixedWidth(collapsed ? 0 : targetWidth_);
    if (slideHost_) {
      slideHost_->setGeometry(0, 0, targetWidth_, height());
      slideHost_->setVisible(!collapsed);
    }
    setVisible(!collapsed);
    return;
  }

  // Zero-relayout overlay slide: the cached QPixmap slides over the content
  // pane as a lightweight sibling widget, so ThreadView resizes AT MOST ONCE
  // instead of 60 times during the animation.
  class GhostSheet : public QWidget {
  public:
    QPixmap pix;
    explicit GhostSheet(QWidget *p) : QWidget(p)
    {
      setAttribute(Qt::WA_TransparentForMouseEvents);
      setAttribute(Qt::WA_NoSystemBackground);
    }
  protected:
    void paintEvent(QPaintEvent *) override
    {
      QPainter p(this);
      p.drawPixmap(0, 0, pix);
    }
  };

  slideSnapshot_ = renderCardPixmap();
  const int cardH = qMax(1, height() > 40 ? height() : hostParent->height());
  const QPoint basePos = mapTo(hostParent, QPoint(0, 0));

  auto *ghost = new GhostSheet(hostParent);
  ghost->pix = slideSnapshot_;
  ghost->setGeometry(basePos.x() + startX, basePos.y(), targetWidth_, cardH);
  ghost->raise();
  ghost->show();
  slideGhost_ = ghost;
  slideAnimating_ = true;

  // On close: hide immediately so the main pane expands once, while the
  // cached ghost smoothly slides out off the left edge.
  // On open: keep the main pane steady while the ghost slides smoothly in,
  // then swap in the real Sidebar once landed.
  if (collapsed) {
    setFixedWidth(0);
    hide();
  } else {
    setFixedWidth(0);
    hide();
  }

  auto *animation = new QVariantAnimation(this);
  collapseAnim_ = animation;
  animation->setObjectName(QStringLiteral("sidebarCollapse"));
  animation->setDuration(collapsed ? 200 : 240);
  animation->setEasingCurve(collapsed ? QEasingCurve::OutCubic : QEasingCurve::OutQuart);
  animation->setStartValue(startX);
  animation->setEndValue(endX);
  connect(animation, &QVariantAnimation::valueChanged, this, [this, basePos](const QVariant &v) {
    if (slideGhost_) slideGhost_->move(basePos.x() + v.toInt(), basePos.y());
  });
  connect(animation, &QVariantAnimation::finished, this, [this, animation, collapsed] {
    if (collapseAnim_ != animation) return;
    collapseAnim_ = nullptr;
    slideAnimating_ = false;
    if (slideGhost_) {
      slideGhost_->hide();
      slideGhost_->deleteLater();
      slideGhost_ = nullptr;
    }
    if (!collapsed) {
      setFixedWidth(targetWidth_);
      if (slideHost_) {
        slideHost_->setGeometry(0, 0, targetWidth_, height());
        slideHost_->show();
      }
      show();
    }
  });
  animation->start(QAbstractAnimation::DeleteWhenStopped);
}

void Sidebar::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  if (slideHost_ && !slideAnimating_)
    slideHost_->setGeometry(width() - targetWidth_, 0, targetWidth_, height());
}

void Sidebar::setWidth(int width)
{
  targetWidth_ = qBound(264, width, 420);
  if (!collapsed_) {
    setFixedWidth(targetWidth_);
    if (slideHost_) slideHost_->setGeometry(0, 0, targetWidth_, height());
  }
}

void Sidebar::mousePressEvent(QMouseEvent *event)
{
  if (event->button() == Qt::LeftButton && event->position().x() >= width() - 7) {
    resizing_ = true;
    resizeStartX_ = event->globalPosition().x();
    resizeStartWidth_ = width();
    event->accept();
    return;
  }
  QWidget::mousePressEvent(event);
}

void Sidebar::mouseMoveEvent(QMouseEvent *event)
{
  if (resizing_) {
    const int width = int(resizeStartWidth_ + (event->globalPosition().x() - resizeStartX_));
    setWidth(width);
    event->accept();
    return;
  }
  setCursor(event->position().x() >= width() - 7 ? Qt::SplitHCursor : Qt::ArrowCursor);
  QWidget::mouseMoveEvent(event);
}

void Sidebar::mouseReleaseEvent(QMouseEvent *event)
{
  if (resizing_) {
    resizing_ = false;
    emit widthChanged(width());
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

void Sidebar::keyPressEvent(QKeyEvent *event)
{
  if (event->key() == Qt::Key_F2 && !activeTask_.isEmpty()) {
    for (TaskRow *row : findChildren<TaskRow *>()) {
      if (row->task().id == activeTask_) {
        row->startRename();
        event->accept();
        return;
      }
    }
  }
  QWidget::keyPressEvent(event);
}

void Sidebar::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  paintFrame(painter);
  if (resizing_) {
    painter.setPen(QPen(theme().primary, 1.5));
    painter.drawLine(width() - 3, 18, width() - 3, height() - 18);
  }
}

bool Sidebar::eventFilter(QObject *watched, QEvent *event)
{
  // Escape in the chat search: clear the query first, then close the field.
  if (watched == taskSearch_ && event->type() == QEvent::KeyPress) {
    if (static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
      if (!taskSearch_->text().isEmpty()) taskSearch_->clear();
      else revealTaskSearch(false);
      return true;
    }
  }
  if (watched == taskHost_) {
    if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
      auto *de = static_cast<QDragMoveEvent *>(event);
      if (de->mimeData()->hasText()) {
        draggingProject_ = de->mimeData()->text();
        // compute insertion index
        QPoint pos = (event->type() == QEvent::DragMove)
                         ? (de->position().toPoint())
                         : QPoint(0, 0);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        if (event->type() == QEvent::DragMove) pos = static_cast<QDragMoveEvent *>(event)->pos();
#endif
        // iterate children
        QList<QWidget *> cards;
        for (int i = 0; i < taskHost_->layout()->count(); ++i) {
          if (QWidget *w = taskHost_->layout()->itemAt(i)->widget()) cards.append(w);
        }
        // find GroupHeads
        int insertion = cards.size();
        for (int i = 0; i < cards.size(); ++i) {
          QWidget *w = cards[i];
          QRect r = w->geometry();
          if (pos.y() < r.center().y()) { insertion = i; break; }
        }
        dropInsertIndex_ = insertion;
        if (!dropIndicator_) {
          dropIndicator_ = new QWidget(taskHost_);
          dropIndicator_->setFixedHeight(2);
          dropIndicator_->setStyleSheet(QStringLiteral("background:#80beff;"));
        }
        dropIndicator_->setParent(taskHost_);
        int y = 0;
        if (insertion < cards.size()) y = cards[insertion]->geometry().top();
        else if (!cards.isEmpty()) y = cards.last()->geometry().bottom();
        dropIndicator_->setGeometry(0, y - 1, taskHost_->width(), 2);
        dropIndicator_->show();
        dropIndicator_->raise();
        de->setDropAction(Qt::MoveAction);
        de->accept();
        return true;
      }
    }
    if (event->type() == QEvent::DragLeave) {
      dropInsertIndex_ = -1;
      if (dropIndicator_) dropIndicator_->hide();
      return true;
    }
    if (event->type() == QEvent::Drop) {
      auto *de = static_cast<QDropEvent *>(event);
      if (de->mimeData()->hasText()) {
        const QString root = de->mimeData()->text();
        QList<GroupHead *> heads;
        for (int i = 0; i < taskHost_->layout()->count(); ++i) {
          if (QWidget *card = taskHost_->layout()->itemAt(i)->widget()) {
            if (auto *head = card->findChild<GroupHead *>()) heads.append(head);
          }
        }
        const QString targetKey =
            (dropInsertIndex_ >= 0 && dropInsertIndex_ < heads.size())
                ? heads.at(dropInsertIndex_)->projectKey()
                : QString();
        int from = projectOrder_.indexOf(root);
        if (from >= 0 && dropInsertIndex_ >= 0) {
          QString moved = root;
          projectOrder_.removeAt(from);
          int insert = targetKey.isEmpty() ? projectOrder_.size()
                                           : projectOrder_.indexOf(targetKey);
          if (insert < 0) insert = projectOrder_.size();
          projectOrder_.insert(insert, moved);
          saveProjectOrder();
          rebuildTasks();
        }
        dropInsertIndex_ = -1;
        draggingProject_.clear();
        if (dropIndicator_) dropIndicator_->hide();
        de->setDropAction(Qt::IgnoreAction);
        de->accept();
        return true;
      }
    }
  }
  return QWidget::eventFilter(watched, event);
}

void Sidebar::saveProjectOrder() const
{
  QSettings().setValue(QStringLiteral("sidebar/projectOrder"), projectOrder_);
}

bool Sidebar::isProjectPinned(const QString &projectKey) const
{
  return pinnedProjects_.contains(projectKey);
}

void Sidebar::setProjectPinned(const QString &projectKey, bool pinned)
{
  if (projectKey.isEmpty()) return;
  if (pinned) {
    if (!pinnedProjects_.contains(projectKey)) pinnedProjects_.append(projectKey);
  } else {
    pinnedProjects_.removeAll(projectKey);
  }
  savePinnedProjects();
  rebuildTasks();
}

void Sidebar::savePinnedProjects() const
{
  QSettings().setValue(QStringLiteral("sidebar/pinnedProjects"), pinnedProjects_);
}

} // namespace lazycoder

#include "sidebar.moc"
